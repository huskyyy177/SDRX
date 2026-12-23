//! ETI(NI) Mode I ensemble -> timed DQPSK baseband, no device access.
use decdab_core::crc::crc16_ok;
use decdab_fec::{conv::{self, Plan, EepSet, UEP_TABLE}, prbs::Prbs, timeint::TimeInterleaver};
use decdab_ofdm::{params::{bin, CARRIERS, BITS_PER_SYMBOL, FFT, FRAME, NULL, GUARD, CIF_BITS}, tables::{prs_bins, carrier}};
use rustfft::{Fft, FftPlanner, num_complex::Complex32 as Iq};
use std::{ffi::{CStr, c_char}, fs::File, io::{Read, Seek, SeekFrom}, path::Path, ptr, slice, sync::Arc};

const RECORD: usize = 6144;
struct Sub { descriptor: [u8;4], plan: Plan, delay: TimeInterleaver }
struct Encoder {
    data: File, frame: [u8;RECORD], remaining: u64, frames: u64,
    components: Vec<Sub>, fic_plan: Plan, prbs: Prbs,
    fft: Arc<dyn Fft<f32>>, carriers: Vec<Iq>, work: Vec<Iq>, fft_scratch: Vec<Iq>,
    bits: Vec<u8>, mother: Vec<u8>, coded: Vec<u8>, delayed: Vec<u8>,
    fic: Vec<u8>, msc: Vec<u8>, samples: Vec<Iq>, at: usize,
}
fn field(b: &[u8], at: usize) -> usize { (((b[at] & 3) as usize)<<8) | b[at+1] as usize }
fn prepare(desc: [u8;4]) -> Option<Sub> {
    let bytes=field(&desc,2)*8;
    if bytes==0 || bytes%3!=0 { return None; }
    let kbps=bytes/3;
    let profile=desc[2]>>2;
    let plan=if profile&32!=0 {
        let level=(profile&3) as usize;
        match (profile>>2)&7 {
            0 if kbps%8==0 => Plan::eep(EepSet::A,level as u8+1,kbps/8*[12,8,6,4][level])?,
            1 if kbps%32==0 => Plan::eep(EepSet::B,level as u8+1,kbps/32*[27,21,18,15][level])?,
            _ => return None,
        }
    } else {
        let level=(profile&7)+1;
        let idx=UEP_TABLE.iter().position(|row| row.1==level && row.2 as usize==kbps)?;
        Plan::uep(idx)?
    };
    if plan.info_bits()!=8*bytes || field(&desc,0)*64 + plan.coded_bits()>CIF_BITS { return None; }
    let delay=TimeInterleaver::new(plan.coded_bits());
    Some(Sub { descriptor:desc, plan, delay })
}
fn encode(data:&[u8], prbs:&Prbs, plan:&Plan, bits:&mut Vec<u8>, mother:&mut Vec<u8>, coded:&mut Vec<u8>) {
    bits.clear();
    for b in data { for shift in (0..8).rev() { bits.push((b>>shift)&1); } }
    prbs.apply(bits);
    mother.clear(); conv::encode(bits,mother);
    coded.clear(); plan.puncture(mother,coded);
}
impl Encoder {
    fn open(path:&Path) -> Option<Self> {
        let mut data=File::open(path).ok()?;
        let size=data.metadata().ok()?.len();
        if size<4*RECORD as u64 || size%RECORD as u64!=0 { return None; }
        // The four CIFs in a transmission frame must start at FP 0 or 4.
        let mut head=[0u8;8];
        let mut start=0;
        for i in 0..4 {
            start=i*RECORD as u64;
            data.seek(SeekFrom::Start(start)).ok()?;
            data.read_exact(&mut head).ok()?;
            if (head[6]>>5)%4==0 { break; }
        }
        if (head[6]>>5)%4!=0 { return None; }
        let frames=(size-start)/RECORD as u64/4*4;
        if frames==0 { return None; }
        data.seek(SeekFrom::Start(start)).ok()?;
        let fft=FftPlanner::new().plan_fft_inverse(FFT);
        let fft_scratch=vec![Iq::default();fft.get_inplace_scratch_len()];
        let mut enc=Encoder { data,frame:[0;RECORD], remaining:frames,frames,
            components:Vec::new(), fic_plan:Plan::fic(), prbs:Prbs::default(),
            fft,fft_scratch,carriers:vec![Iq::default();FFT],work:vec![Iq::default();FFT],
            bits:Vec::new(),mother:Vec::new(),coded:Vec::new(),delayed:Vec::new(),
            fic:Vec::with_capacity(3*BITS_PER_SYMBOL),msc:Vec::with_capacity(4*CIF_BITS),samples:Vec::with_capacity(FRAME),at:0 };
        enc.modulate()?;
        Some(enc)
    }
    fn read_cif(&mut self,index:usize) -> Option<()> {
        if self.remaining==0 {
            self.data.seek(SeekFrom::Current(-(self.frames as i64 * RECORD as i64))).ok()?;
            self.remaining=self.frames;
        }
        self.data.read_exact(&mut self.frame).ok()?;
        self.remaining-=1;
        let f=&self.frame;
        let sync=&f[1..4];
        if f[0]!=0xff || (sync!=[0x07,0x3a,0xb6] && sync!=[0xf8,0xc5,0x49]) || f[5]&128==0 || ((f[6]>>3)&3)!=1 || usize::from(f[6]>>5)%4!=index { return None; }
        let n=usize::from(f[5]&127);
        let header=12+4*n;
        let end=8+4*(usize::from(f[6]&7)*256+usize::from(f[7]));
        if end+8>RECORD || header+96>end || !crc16_ok(&f[4..header]) || !crc16_ok(&f[header..end+2]) { return None; }
        let descriptors=&f[8..8+4*n];
        if n!=self.components.len() || self.components.iter().zip(descriptors.chunks_exact(4)).any(|(s, d)| s.descriptor!=d) {
            let mut occupied=[false;864];
            self.components.clear();
            for d in descriptors.chunks_exact(4) {
                let sub=prepare(d.try_into().ok()?)?;
                let start=field(d,0);
                let slots=occupied.get_mut(start..start+sub.plan.coded_bits()/64)?;
                if slots.iter().any(|x| *x) { return None; }
                slots.fill(true);
                self.components.push(sub);
            }
        }
        encode(&f[header..header+96],&self.prbs,&self.fic_plan,&mut self.bits,&mut self.mother,&mut self.coded);
        self.fic.extend_from_slice(&self.coded);
        let base=self.msc.len(); self.msc.resize(base+CIF_BITS,0);
        // Fill unallocated CUs with the prescribed pseudorandom sequence.
        let mut reg=0x1ffu16;
        for v in &mut self.msc[base..] { let bit=((reg>>8)^(reg>>4))&1; reg=((reg<<1)|bit)&511; *v=bit as u8; }
        let mut pos=header+96;
        for sub in &mut self.components {
            let len=field(&sub.descriptor,2)*8;
            if pos+len>end { return None; }
            encode(&f[pos..pos+len],&self.prbs,&sub.plan,&mut self.bits,&mut self.mother,&mut self.coded);
            sub.delay.push(&self.coded,&mut self.delayed);
            let offset=base+field(&sub.descriptor,0)*64;
            self.msc[offset..offset+self.delayed.len()].copy_from_slice(&self.delayed);
            pos+=len;
        }
        (pos==end).then_some(())
    }
    fn modulate(&mut self) -> Option<()> {
        self.fic.clear(); self.msc.clear();
        for i in 0..4 { self.read_cif(i)?; }
        self.samples.clear(); self.samples.resize(NULL,Iq::default());
        self.carriers.copy_from_slice(prs_bins());
        for symbol in 0..76 {
            if symbol!=0 {
                let (area,number)=if symbol<=3 { (&self.fic,symbol-1) } else { (&self.msc,symbol-4) };
                let bits=&area[number*BITS_PER_SYMBOL..(number+1)*BITS_PER_SYMBOL];
                const G:f32=std::f32::consts::FRAC_1_SQRT_2;
                for (i,&k) in carrier().iter().enumerate() {
                    let re=if bits[i]==0 { G } else { -G };
                    let im=if bits[i+CARRIERS]==0 { G } else { -G };
                    self.carriers[bin(i32::from(k))]*=Iq::new(re,im);
                }
            }
            self.work.copy_from_slice(&self.carriers);
            self.fft.process_with_scratch(&mut self.work,&mut self.fft_scratch);
            for z in &mut self.work { *z*=0.22/(CARRIERS as f32).sqrt(); }
            self.samples.extend_from_slice(&self.work[FFT-GUARD..]);
            self.samples.extend_from_slice(&self.work);
        }
        self.at=0;
        Some(())
    }
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_eti_open(name:*const c_char)->*mut Encoder {
    if name.is_null() { return ptr::null_mut(); }
    let Ok(path)=unsafe{CStr::from_ptr(name)}.to_str() else { return ptr::null_mut() };
    Encoder::open(Path::new(path)).map_or(ptr::null_mut(),|e|Box::into_raw(Box::new(e)))
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_eti_read(p:*mut Encoder,dest:*mut Iq,count:usize)->i32 {
    let Some(enc)=(unsafe{p.as_mut()}) else { return -1 };
    if dest.is_null() || count>1048576 { return -1; }
    let mut out=unsafe{slice::from_raw_parts_mut(dest,count)};
    while !out.is_empty() {
        if enc.at==enc.samples.len() && enc.modulate().is_none() { return -1; }
        let n=out.len().min(enc.samples.len()-enc.at);
        out[..n].copy_from_slice(&enc.samples[enc.at..enc.at+n]); enc.at+=n; out=&mut out[n..];
    }
    count as i32
}
#[unsafe(no_mangle)]
unsafe extern "C" fn sdrx_eti_free(p:*mut Encoder) { if !p.is_null() { drop(unsafe{Box::from_raw(p)}); } }

#[unsafe(no_mangle)]
pub extern "C" fn sdrx_codec_abi() -> u32 { 1 }
