"""Dual-tuning RF peaks and conjugate sideband coherence on the retained FC0013 IQ."""
from pathlib import Path
import json, sys, hashlib
import numpy as np
from scipy import signal, ndimage
here=Path(__file__).resolve().parent
previous=here.parent/'rx-upgrade-20261203'
fs=2048000

def iq(path):
    return ((np.fromfile(path,'u1').astype('f')-127.5)/128).view('F')

def spectrum(path,lo,low,high):
    z=iq(path)
    f,p=signal.welch(z,fs,nperseg=65536,return_onesided=False)
    f=lo+np.fft.fftshift(f); db=10*np.log10(np.maximum(np.fft.fftshift(p),1e-30)); score=db-ndimage.median_filter(db,121)
    ix,_=signal.find_peaks(score,height=8,distance=5)
    return [(float(f[j]),float(score[j])) for j in ix if low<=f[j]<=high and abs(f[j]-lo)>5000]

def sidebands(path,lo,carrier):
    z=iq(path); rate=16000
    offset=carrier-lo
    phase=np.exp(-2j*np.pi*offset*np.arange(len(z))/fs).astype('F')
    z=signal.resample_poly(z*phase,1,128)[512:-512].astype('D')
    f,p=signal.periodogram(z,rate,window='hann',return_onesided=False); j=np.argmax(np.where(abs(f)<=500,p,0)); dx=rate/len(z)
    lp=np.log(np.maximum(p[(np.arange(j-1,j+2))%len(p)],1e-30)); delta=f[j]+np.clip(0.5*(lp[0]-lp[2])/(lp[0]+lp[2]-2*lp[1]),-.5,.5)*dx
    z*=np.exp(-2j*np.pi*delta*np.arange(len(z))/rate)
    size=1024; chunks=z[:len(z)//size*size].reshape(-1,size); X=np.fft.fft(chunks*np.hanning(size),axis=1)
    freq=np.fft.fftfreq(size,1/rate); bins=np.where((freq>=300)&(freq<=2800))[0]
    up=X[:,bins]; low=X[:,-bins]; pbin=np.mean(abs(X)**2,axis=0); coh=abs(np.mean(up*low,axis=0))**2/(pbin[bins]*pbin[-bins]+1e-30)
    adjacent=(abs(freq)>=5000)&(abs(freq)<=7500)
    carrier_snr=10*np.log10(pbin[0]/np.median(pbin[(abs(freq)>=150)&(abs(freq)<=3000)]))
    return dict(file=path.name,nominal_hz=carrier,lo_hz=lo,peak_hz=round(carrier+delta,2),carrier_db_over_local_15_625hz_bin=round(float(carrier_snr),2),sideband_db_over_outer=round(float(10*np.log10(np.mean(pbin[np.r_[bins,-bins]])/np.median(pbin[adjacent]))),2),mean_sideband_coherence=round(float(np.mean(coh)),4),noise_coherence_expectation=round(1/len(chunks),4),accepted_segments=len(chunks))

def match(a,b):
    return [dict(hz0=hz,hz1=y,db0=round(v,2),db1=round(w,2)) for hz,v in a for y,w in b if abs(hz-y)<=95]

paths=[(previous/'25800000-26100000-197.cu8',26100000),(previous/'25800000-25941000-197.cu8',25941000)]
peaks=[spectrum(p,lo,25670000,26100000) for p,lo in paths]
matched=[m for m in match(*peaks) if all(abs(m['hz0']-lo)>5000 for _,lo in paths)]
shortwave=[sidebands(p,lo,25800000) for p,lo in paths]
for m in sorted(matched,key=lambda x:-min(x['db0'],x['db1']))[:3]:
    shortwave.extend(sidebands(p,lo,round((m['hz0']+m['hz1'])/2)) for p,lo in paths)
new=[(here/'am-1-9600000.cu8',9457000),(here/'am-1-9600000-alt.cu8',9707000)]
output=dict(analysis='Simultaneous upper vs conjugate-lower AM spectra, 300-2800 Hz. Nonoverlapping 1024-sample Hann segments at 16 kHz. Outer control 5-7.5 kHz.',survey11m=dict(peaks_each=[len(x) for x in peaks],both=matched,analysis=shortwave),direct31m=[sidebands(p,lo,hz) for p,lo in new for hz in [9600000,9611000]])
remaining=here/'remaining-bands'
more=json.loads((remaining/'am-candidates.json').read_text())+json.loads((remaining/'repeats.json').read_text())
output['direct75m']=[sidebands(remaining/r['file'],r['lo'],hz) for r in more for hz in (r['hz'],r['hz']+11000)]
(here/'am-analysis.json').write_text(json.dumps(output,indent=2)); print(json.dumps(output,indent=2))
