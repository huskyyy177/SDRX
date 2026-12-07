from pathlib import Path
import sys,subprocess,json,hashlib
out=Path(__file__).resolve().parent; root=out.parents[1]
# Three frequencies labelled as time/frequency standards in the project's band plan.
for hf in (5000000,10000000,15000000):
    p=subprocess.run([sys.executable,str(root/'tools/rtl_carrier_calibration.py'),'--reference-hz',str(hf),'--direct','1','--output',str(out/f'ppm-{hf}.json')],capture_output=True,text=True)
    if p.returncode not in (0,1) or not (out/f'ppm-{hf}.json').exists(): raise RuntimeError(p.stderr)
    print(hf,p.returncode,json.loads((out/f'ppm-{hf}.json').read_text()).get('error','verified'),flush=True)
# Repeat the extra-band candidate with the same ADC branch and a different LO.
sys.path.insert(0,str(out.parent/'rx-upgrade-20261203')); from capture import dll,dev,fs,C,check,read
remaining=out/'remaining-bands'; rows=json.loads((remaining/'am-candidates.json').read_text())
check(dll.rtlsdr_open(C.byref(dev),0))
try:
    check(dll.rtlsdr_set_sample_rate(dev,fs)); new=[]
    for r in rows:
        hz=r['hz'];lo=hz+107000
        check(dll.rtlsdr_set_direct_sampling(dev,r['direct']));check(dll.rtlsdr_set_center_freq(dev,lo));check(dll.rtlsdr_reset_buffer(dev));read(262144)
        name=f'am-{r["direct"]}-{hz}-alt.cu8'; h=hashlib.sha256()
        with (remaining/name).open('wb') as file:
            for i in range(125):
                b=read(65536); file.write(b); h.update(b)
        new.append(dict(r,file=name,lo=lo,sha256=h.hexdigest()))
    (remaining/'repeats.json').write_text(json.dumps(new,indent=2))
finally:
    dll.rtlsdr_set_center_freq(dev,94770000); dll.rtlsdr_set_direct_sampling(dev,0); dll.rtlsdr_close(dev)
