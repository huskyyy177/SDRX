from pathlib import Path
import sys,json,subprocess
import numpy as np
from scipy import signal
out=Path(__file__).resolve().parent; root=out.parents[1]; replay=root/'build/bin/Release/sdrx_rx_replay.exe'
rows=[]; work=out/'notch'; work.mkdir(exist_ok=True)
for station in json.loads((out/'fm-lines.json').read_text()):
    m=max(station['matches'],key=lambda x:min(x[2],x[3])); notch=(m[0]+m[1])/2-station['hz']
    for r in station['pairs']:
        features={}; power={}
        for name,options in [('bypass',[]),('notch',['--if-notch',str(notch),'250'])]:
            target=work/(Path(r['file']).stem+'-'+name)
            argv=[str(replay),str(out/r['file']),'cu8',str(r['fs']),str(station['hz']-r['lo']),'WFM','180000','bypass',str(target),'--dump-if']+options
            subprocess.run(argv,check=True,stdout=subprocess.DEVNULL)
            stats=np.genfromtxt(str(target)+'.csv',delimiter=',',names=True); rate=stats['if_rate'][0]; z=np.fromfile(str(target)+'.if','<c8')[int(.2*rate):]
            f,p=signal.welch(z,rate,nperseg=32768,return_onesided=False); line=abs(f-notch)<=24; ref=(abs(f-notch)>=1000)&(abs(f-notch)<=3000)
            power[name]=(p[line].sum(),np.mean(p[ref])); features[name]=dict(peak_over_floor_db=round(float(10*np.log10(p[line].max()/np.median(p[ref]))),2),bin_hz=rate/32768)
        rows.append(dict(file=r['file'],frequency_hz=station['hz'],notch_hz=notch,width_hz=250,**features,line_power_change_db=round(float(10*np.log10(power['notch'][0]/power['bypass'][0])),2),nearby_power_change_db=round(float(10*np.log10(power['notch'][1]/power['bypass'][1])),3)))
(out/'notch-ab.json').write_text(json.dumps(rows,indent=2)); print(json.dumps(rows,indent=2))
