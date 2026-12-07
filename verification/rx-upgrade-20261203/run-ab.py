from pathlib import Path
import sys,json
import numpy as np
from scipy import signal
root=Path(__file__).resolve().parents[2]; sys.path.insert(0,str(root/'tools'))
from receiver_ab import compare,db
out=Path(__file__).resolve().parent; replay=root/'build/bin/Release/sdrx_rx_replay.exe'; fs=2048000
manifest=json.loads((out/'captures.json').read_text()); caps=manifest['captures']+json.loads((out/'extra.json').read_text()); rows={}
def test(name,file,offset=230000,mode='WFM',width=180000,fmt='cu8',ref=None):
    modes=('bypass','echo') if mode=='WFM' else ('bypass','sync','fade')
    results=compare(replay,file,out/'ab'/name,fs,offset,mode,width,fmt,modes,ref)
    rows[name]=results; (out/'results.json').write_text(json.dumps(rows,indent=2)); print(name,results,flush=True)
def iq(path): return ((np.fromfile(path,'u1').astype('f')-127.5)/128).view('F')
for row in caps:
    if row['hz']<87500000: continue
    test(f"{row['hz']}-{row['tuner_readback_tenths_db']}",out/row['file'])
x=iq(out/caps[0]['file']); interferer=iq(out/caps[1]['file']); n=len(x); ref=out/'ab/95000000-197/bypass.lr'
# Delay is in RF input samples, not in decimated IF samples.
delay=24; echo=x.copy(); echo[delay:]+=0.55*np.exp(0.8j)*x[:-delay]; file=out/'controlled-echo.cf32'; echo.tofile(file); del echo
test('echo-24',file,fmt='cf32',ref=ref)
def channel_power(iq):
    f,p=signal.welch(iq[:fs],fs,nperseg=8192,return_onesided=False); return p[np.abs(f-230000)<=90000].sum()*fs/8192
ratio=(channel_power(x)/channel_power(interferer)*10**(-8/10))**0.5
file=out/'controlled-cochannel.cf32'; (x+ratio*interferer).astype('F').tofile(file); test('cochannel-minus8',file,fmt='cf32',ref=ref)
# Real 11 m noise plus a controlled AM programme with carrier dropouts, delay and offset.
noise=iq(out/'25800000-26100000-197.cu8'); t=np.arange(n)/fs
prog=np.fromfile(ref,'<f4').reshape(-1,2).mean(axis=1); prog=signal.sosfilt(signal.butter(6,2700,fs=48000,output='sos'),prog); prog=signal.resample_poly(prog,128,3)[:n]; prog=np.pad(prog,(0,n-len(prog)),mode='edge'); prog/=max(np.max(np.abs(prog)),1e-6)
offset=-300000; carrier=np.exp(2j*np.pi*(offset+75)*t).astype('F'); clean=(0.045*(1+0.78*prog)*carrier).astype('F'); file=out/'controlled-am-clean.cf32'; 
if not file.exists(): clean.tofile(file)
test('am-reference',file,offset,'AM',8500,'cf32'); amref=out/'ab/am-reference/bypass.lr'
# Selective carrier fade, with programme sidebands left in place.
fading=1-0.94*np.maximum(0,np.cos(2*np.pi*1.1*t))**4; wanted=(0.045*(fading+0.78*prog)*carrier).astype('F'); wanted[36:]+=0.42j*wanted[:-36].copy(); wanted+=noise; wanted+=(0.006*np.exp(2j*np.pi*(offset+1400)*t)).astype('F');file=out/'controlled-am-fade.cf32'; 
if not file.exists(): wanted.tofile(file)
test('am-fade-noise-interference',file,offset,'AM',8500,'cf32',amref)
