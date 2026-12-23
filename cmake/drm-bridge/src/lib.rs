use decdrm_engine::{InputFormat,ReceiverConfig,Session,SessionEvent};
use decdrm_station::{Station,StationConfig,SignalFormat};
use std::collections::VecDeque;
use std::ffi::{c_char,CStr};
use std::{ptr,slice};

struct Radio {
    session: Session,
    requested: String,
    audio: VecDeque<i16>,
    sample_rate: i32,
    labels: String,
}

unsafe fn string(p:*const c_char)->String {
    if p.is_null() { return String::new() }
    unsafe {CStr::from_ptr(p)}.to_string_lossy().into_owned()
}

#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_open(name:*const c_char)->*mut Radio {
    let config=ReceiverConfig {input:InputFormat::Iq{swap:false},channels:2,..Default::default()};
    let radio=Radio {session:Session::new(config),requested:unsafe {string(name)},audio:VecDeque::new(),sample_rate:48000,labels:String::new()};
    Box::into_raw(Box::new(radio))
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_close(p:*mut Radio) { if !p.is_null() {drop(unsafe {Box::from_raw(p)})} }
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_push(p:*mut Radio, iq:*const f32, n:i32)->i32 {
    if p.is_null() || iq.is_null() || !(1..=1048576).contains(&n) {return 0}
    let r=unsafe {&mut *p};
    for event in r.session.push(unsafe {slice::from_raw_parts(iq,n as usize*2)}) {
        match event {
            SessionEvent::ServicesChanged => {
                let services=r.session.service_views();
                r.labels=services.iter().map(|s|s.label.as_str()).collect::<Vec<_>>().join(" / ");
                if !r.requested.is_empty() {
                    if let Some(service)=services.iter().find(|s| s.is_audio && s.label==r.requested) {
                        if r.session.selected_service()!=Some(service.short_id) { r.session.select_service(service.short_id); }
                    }
                }
            }
            SessionEvent::Audio(frame) => {
                if !r.requested.is_empty() && !r.session.ensemble().services().any(|s|
                    Some(s.short_id)==r.session.current_audio_service() && s.label.as_deref()==Some(&r.requested)) { continue }
                if frame.channels<1 || frame.channels>2 {continue}
                if r.sample_rate!=frame.sample_rate as i32 || r.audio.len()+2*frame.frames()>192000 {r.audio.clear()}
                r.sample_rate=frame.sample_rate as i32;
                for sample in frame.samples.chunks_exact(frame.channels as usize) {
                    let quantize=|v:f32| (v.clamp(-1.0,1.0)*32767.0) as i16;
                    r.audio.push_back(quantize(sample[0]));r.audio.push_back(quantize(sample[sample.len()-1]));
                }
            }
            _=>{}
        }
    }
    n
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_read(p:*mut Radio, pcm:*mut i16, capacity:i32, rate:*mut i32, text:*mut u8, length:i32)->i32 {
    let r=unsafe {&mut *p};
    let description=format!("DRM30 · {:?}  {}  {}",r.session.status().state,r.labels,r.session.text().unwrap_or(""));
    let mut bytes=(length.saturating_sub(1) as usize).min(description.len());
    while !description.is_char_boundary(bytes) {bytes-=1}
    if length>0 {unsafe {ptr::copy_nonoverlapping(description.as_ptr(),text,bytes);*text.add(bytes)=0;}}
    unsafe {*rate=r.sample_rate};
    let count=r.audio.len().min(capacity.max(0) as usize)&!1;
    for (dst,s) in unsafe {slice::from_raw_parts_mut(pcm,count)}.iter_mut().zip(r.audio.drain(..count)) {*dst=s;}
    count as i32
}

#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_tx_open(path:*const c_char, tone:f64, text:*const c_char)->*mut Station {
    let config=r#"
        [channel]
        mode="B"
        occupancy=3
        interleaving="short"
        [[service]]
        label="SDRX"
        id=0x534458
        [service.audio]
        codec="he-aac"
        core_rate=12000
        input={tone_hz=1000}
    "#;
    let Ok(mut cfg)=StationConfig::from_toml_str(config) else {return ptr::null_mut()};
    cfg.output.format=SignalFormat::Iq;
    let audio=cfg.services[0].audio.as_mut().unwrap();
    let file=unsafe {string(path)};
    if file.is_empty(){audio.input.tone_hz=Some(tone);} else {audio.input.tone_hz=None;audio.input.file=Some(file.into());}
    let message=unsafe {string(text)};
    if !message.is_empty(){audio.text=vec![message];}
    match Station::new(cfg) {Ok(s)=>Box::into_raw(Box::new(s)), Err(e)=>{eprintln!("SDRX DRM: {e}"); ptr::null_mut()}}
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_tx_close(p:*mut Station) {if !p.is_null() {drop(unsafe {Box::from_raw(p)})}}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_drm_tx_frame(p:*mut Station,out:*mut f32,capacity:i32)->i32 {
    let s=unsafe {&mut *p};
    let Ok(iq)=s.transmit_frame() else {return 0};
    if iq.len()>capacity.max(0) as usize {return 0}
    unsafe {ptr::copy_nonoverlapping(iq.as_ptr(),out,iq.len())};
    (iq.len()/2) as i32
}

#[unsafe(no_mangle)]
pub extern "C" fn sdrx_codec_abi() -> u32 { 1 }
