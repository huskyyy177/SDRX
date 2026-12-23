use decdvbt_core::{Iq, dvbt::{Bandwidth, Mode}};
use decdvbt_mod::{Modulator, t2::{T2Config as Tx2Config, T2Modulator}, ts::TsSource};
use decdvbt_rx::{receiver::{Receiver, ReceiverConfig}, t2::receiver::{T2Receiver, T2Config}};
use std::{ffi::{c_char, CStr}, fs::File, io::{BufReader, Read, Seek}, path::Path, ptr, slice};
use std::sync::{Arc, atomic::{AtomicBool, Ordering}};

fn bandwidth(khz: i32) -> Option<Bandwidth> {
    Some(match khz { 1712 => Bandwidth::Mhz1_7, 6000 => Bandwidth::Mhz6,
        7000 => Bandwidth::Mhz7, 8000 => Bandwidth::Mhz8, _ => return None })
}
enum Decoder { T(Receiver), T2(T2Receiver) }
struct Rx { decoder: Decoder, samples: u64, ts: Vec<u8> }
type Sink = unsafe extern "C" fn(*mut std::ffi::c_void, *const u8, usize) -> i32;

#[unsafe(no_mangle)]
extern "C" fn sdrx_tv_rx_new(t2: i32, khz: i32, rate: f64) -> *mut Rx {
    let Some(bw) = bandwidth(khz) else { return ptr::null_mut() };
    if !(rate >= f64::from(khz)*1000. && rate <= 100e6) { return ptr::null_mut() }
    let decoder = if t2 != 0 {
        let mut config = T2Config::new(rate, 0.);
        config.bandwidth = bw;
        config.realtime = false;
        Decoder::T2(T2Receiver::new(config))
    } else if bw.dvbt() {
        let mut config = ReceiverConfig::new(rate, 0.);
        config.bandwidth = bw;
        Decoder::T(Receiver::new(config))
    } else { return ptr::null_mut() };
    Box::into_raw(Box::new(Rx { decoder, samples: 0, ts: Vec::new() }))
}

// An empty block flushes outstanding FEC work before the output file closes.
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_rx_push(p: *mut Rx, iq: *const Iq, count: usize, ctx: *mut std::ffi::c_void, sink: Sink) -> i32 {
    let Some(rx) = (unsafe { p.as_mut() }) else { return -1 };
    if count > 1048576 || (iq.is_null() && count != 0) { return -1 }
    let x = if count == 0 { &[] } else { unsafe { slice::from_raw_parts(iq, count) } };
    rx.ts.clear();
    match &mut rx.decoder {
        Decoder::T(d) => { if count > 0 { d.push(x, rx.samples); } d.take_ts(&mut rx.ts); }
        Decoder::T2(d) => { if count == 0 { d.flush(); } else { d.push(x, rx.samples); } d.take_ts(&mut rx.ts); }
    }
    rx.samples += count as u64;
    if rx.ts.is_empty() { return 0; }
    if unsafe { sink(ctx, rx.ts.as_ptr(), rx.ts.len()) } == 0 { return -1; }
    (rx.ts.len() / 188) as i32
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_rx_free(p: *mut Rx) { if !p.is_null() { drop(unsafe { Box::from_raw(p) }); } }

// Stream from disk. Only complete transport packets are passed to the modulator.
struct PacketFile { reader: BufReader<File>, left: u64, packets: u64, error: Arc<AtomicBool> }
impl TsSource for PacketFile {
    fn next_packet(&mut self, out: &mut [u8; 188]) {
        if self.left == 0 && self.reader.rewind().is_ok() { self.left = self.packets; }
        if self.left == 0 || self.reader.read_exact(out).is_err() || out[0] != 0x47 {
            self.error.store(true, Ordering::Relaxed);
            out.fill(0xff); out[..4].copy_from_slice(&[0x47, 0x1f, 0xff, 0x10]);
        } else { self.left -= 1; }
    }
}
enum Encoder { T(Modulator), T2(T2Modulator) }
struct Tx { encoder: Encoder, error: Arc<AtomicBool>, block: Vec<Iq>, at: usize }

#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_tx_new(t2: i32, khz: i32, name: *const c_char) -> *mut Tx {
    let Some(bw) = bandwidth(khz) else { return ptr::null_mut() };
    if name.is_null() { return ptr::null_mut(); }
    let Ok(path) = unsafe { CStr::from_ptr(name) }.to_str() else { return ptr::null_mut() };
    let Ok(file) = File::open(Path::new(path)) else { return ptr::null_mut() };
    let Ok(stat) = file.metadata() else { return ptr::null_mut() };
    if !stat.is_file() || stat.len() < 188 || stat.len()%188 != 0 { return ptr::null_mut(); }
    let error = Arc::new(AtomicBool::new(false));
    let ts = Box::new(PacketFile { reader: BufReader::new(file), left: stat.len()/188, packets: stat.len()/188, error: error.clone() });
    let encoder = if t2 != 0 {
        let Ok(mut cfg) = Tx2Config::parse("2k-1/8-pp2-qpsk-1/2-short-rot") else { return ptr::null_mut() };
        cfg.bandwidth = bw;
        let Ok(enc) = T2Modulator::new(cfg, ts) else { return ptr::null_mut() };
        Encoder::T2(enc)
    } else if bw.dvbt() {
        let Ok(mut mode) = Mode::parse("qpsk-1/2-2k-1/8") else { return ptr::null_mut() };
        mode.bandwidth = bw;
        let Ok(enc) = Modulator::new(mode, None, ts) else { return ptr::null_mut() };
        Encoder::T(enc)
    } else { return ptr::null_mut() };
    Box::into_raw(Box::new(Tx { encoder, error, block: Vec::new(), at: 0 }))
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_tx_read(p: *mut Tx, dest: *mut Iq, count: usize) -> i32 {
    let Some(tx) = (unsafe { p.as_mut() }) else { return -1 };
    if dest.is_null() || count > 1048576 { return -1; }
    let mut output = unsafe { slice::from_raw_parts_mut(dest, count) };
    while !output.is_empty() {
        if tx.at == tx.block.len() {
            tx.block.clear();
            match &mut tx.encoder { Encoder::T(t) => t.next_symbol(&mut tx.block), Encoder::T2(t) => t.next_frame(&mut tx.block) }
            if tx.block.is_empty() || tx.error.load(Ordering::Relaxed) { return -1; }
            tx.at = 0;
        }
        let n = output.len().min(tx.block.len() - tx.at);
        // Leave headroom for OFDM's peak-to-average ratio at the DAC.
        for (dst, src) in output[..n].iter_mut().zip(&tx.block[tx.at..tx.at+n]) { *dst = *src * 0.22; }
        tx.at += n;
        output = &mut output[n..];
    }
    count as i32
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_tx_free(p: *mut Tx) { if !p.is_null() { drop(unsafe { Box::from_raw(p) }); } }

// Read-only DVB programme guide, shared by the satellite and terrestrial workbench.
use decdvbt_ts::TsAnalyser;
type GuideItem = unsafe extern "C" fn(*mut std::ffi::c_void, u16, i64, u32, *const u8, usize, *const u8, usize);
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_tv_guide(path:*const c_char, ctx:*mut std::ffi::c_void, item:GuideItem) -> i32 {
    if path.is_null() { return -1; }
    let Ok(name) = unsafe { CStr::from_ptr(path) }.to_str() else { return -1; };
    let Ok(file) = File::open(name) else { return -1; };
    let mut input = BufReader::with_capacity(64*1024,file);
    let mut guide = TsAnalyser::new();
    let mut pkt = [0u8;188];
    let mut packets = 0;
    // Bound CPU and memory even for large or continuously growing captures.
    while packets < 128*1024 && input.read_exact(&mut pkt).is_ok() {
        if pkt[0] != 0x47 { return -1; }
        guide.packet(&pkt);
        packets+=1;
    }
    for service in guide.programmes.values().take(256) {
        let id=service.number;
        let name=service.name.as_deref().unwrap_or("");
        let provider=service.provider.as_deref().unwrap_or("");
        unsafe { item(ctx,id,-1,0,name.as_ptr(),name.len(),provider.as_ptr(),provider.len()); }
        if let Some(events)=guide.epg.services.get(&id) {
            let mut list:Vec<_>=events.values().collect();
            list.sort_unstable_by_key(|e|e.start);
            for event in list.into_iter().take(128) {
                unsafe { item(ctx,id,event.start,event.duration_s,event.name.as_ptr(),event.name.len(),event.text.as_ptr(),event.text.len()); }
            }
        }
    }
    packets
}

#[unsafe(no_mangle)]
pub extern "C" fn sdrx_codec_abi() -> u32 { 1 }
