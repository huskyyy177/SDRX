from pathlib import Path
import sys,json,hashlib
import numpy as np
from scipy import signal,ndimage
out=Path(__file__).resolve().parent
sys.path.insert(0,str(out.parent/'rx-upgrade-20261203')); from capture import dll,dev,fs,C,check,read,tune
rows=[]
check(dll.rtlsdr_open(C.byref(dev),0))
try:
    check(dll.rtlsdr_set_sample_rate(dev,fs)); check(dll.rtlsdr_set_tuner_gain_mode(dev,1))
    for hz in [93100000,95000000,98800000,104300000,89600000,102400000]:
        pair=[]
        for lo in (hz-170000,hz+210000):
            tune(lo,197); raw=read(2097152); z=((raw.astype('f')-127.5)/128).view('F'); f,p=signal.welch(z,fs,nperseg=65536,return_onesided=False); f=lo+np.fft.fftshift(f); db=10*np.log10(np.maximum(np.fft.fftshift(p),1e-30)); score=db-ndimage.median_filter(db,81)
            peaks=signal.find_peaks(score,height=9,distance=4)[0]; peaks=[(f[i],score[i]) for i in peaks if 200<abs(f[i]-hz)<81000]; pair.append((lo,raw,peaks))
        matches=[(f0,f1,s0,s1) for f0,s0 in pair[0][2] for f1,s1 in pair[1][2] if abs(f0-f1)<=120]
        if matches:
            pairs=[]
            for lo,raw,peaks in pair:
                name=f'line-{hz}-{lo}.cu8'; (out/name).write_bytes(raw.tobytes());pairs.append(dict(file=name,lo=lo,fs=fs,samples=len(raw)//2,sha256=hashlib.sha256(raw).hexdigest()))
            rows.append(dict(hz=hz,matches=[[float(v) for v in m] for m in matches],pairs=pairs))
        print(hz,[len(p[2]) for p in pair],[(round(m[0]),round(m[2],1),round(m[3],1)) for m in matches],flush=True)
finally:dll.rtlsdr_close(dev)
(out/'fm-lines.json').write_text(json.dumps(rows,indent=2))
