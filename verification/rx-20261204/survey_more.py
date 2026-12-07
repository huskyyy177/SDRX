from pathlib import Path
import sys
out=Path(__file__).resolve().parent/'remaining-bands'
out.mkdir(exist_ok=True)
sys.path.insert(0,str(out.parents[1]/'rx-upgrade-20261203'))
import capture
capture.out=out
from capture import *
from scipy.ndimage import median_filter
bands=[(2300000,2495000),(3200000,3400000),(3900000,4000000),(4750000,4995000),(5005000,5060000),(15100000,15800000),(17480000,17900000),(18900000,19020000),(21450000,21850000),(25670000,26100000)]
rows=[]; spectrum={}
check(dll.rtlsdr_open(C.byref(dev),0))
try:
    check(dll.rtlsdr_set_sample_rate(dev,fs)); check(dll.rtlsdr_set_tuner_gain_mode(dev,1))
    for direct in (1,2):
        check(dll.rtlsdr_set_direct_sampling(dev,direct)); print('direct',direct,dll.rtlsdr_get_direct_sampling(dev),flush=True)
        for low,high in bands:
            pairs=[]
            for k,shift in enumerate((-117000,151000)):
                lo=(low+high)//2+shift; check(dll.rtlsdr_set_center_freq(dev,lo));check(dll.rtlsdr_reset_buffer(dev));read(131072)
                z=((read(524288).astype('f')-127.5)/128).view('F'); f,p=signal.welch(z,fs,nperseg=32768,return_onesided=False); f=lo+np.fft.fftshift(f); p=10*np.log10(np.maximum(np.fft.fftshift(p),1e-25)); med=median_filter(p,97); score=p-med
                ix,_=signal.find_peaks(score,height=8,distance=10); ix=[j for j in ix if low<=f[j]<=high and abs(f[j]-lo)>10000]; pairs.append([(float(f[j]),float(score[j])) for j in ix]); spectrum[f'{direct}_{low}_{k}']=np.array([f,p,score])
            for hz,score0 in pairs[0]:
                matched=[x for x in pairs[1] if abs(x[0]-hz)<=190];
                if matched: rows.append(dict(direct=direct,band=low,hz=int(hz),score0=round(score0,2),score1=round(max(x[1] for x in matched),2)))
    rows.sort(key=lambda r:-min(r['score0'],r['score1']));(out/'am-survey.json').write_text(json.dumps(rows,indent=2));np.savez_compressed(out/'am-survey.npz',**spectrum); print('candidates',rows[:18],flush=True)
    results=[]
    for row in rows:
        if len(results)>=4:break
        if min(row['score0'],row['score1'])<10 or any(abs(row['hz']-r['hz'])<9000 for r in results):continue
        check(dll.rtlsdr_set_direct_sampling(dev,row['direct']));hz=row['hz'];lo=hz-143000;check(dll.rtlsdr_set_center_freq(dev,lo));check(dll.rtlsdr_reset_buffer(dev));read(262144)
        p=out/f"am-{row['direct']}-{hz}.cu8"; h=hashlib.sha256()
        with p.open('wb') as file:
            for _ in range(125):
                b=read(65536); file.write(b); h.update(b)
        results.append(dict(row,file=p.name,lo=lo,sha256=h.hexdigest(),samples=8192000))
    (out/'am-candidates.json').write_text(json.dumps(results,indent=2))
finally:
    dll.rtlsdr_set_center_freq(dev,94770000); dll.rtlsdr_set_direct_sampling(dev,0); dll.rtlsdr_close(dev)
