from pathlib import Path
import json
import numpy as np
out=Path(__file__).resolve().parent
rows=[]
for base,target in [(out,'fm-ab.json'),(out.parent/'rx-upgrade-20261203','results.json')]:
    groups=json.loads((base/target).read_text())
    for key,stats in groups.items():
        if not key.split('-')[0].isnumeric() or stats[0]['lock_fraction']<0.98 or stats[0]['pilot_db_over_floor']<23: continue
        prefix=base/'ab'/key/'bypass'; blocks=np.genfromtxt(str(prefix)+'.csv',delimiter=',',names=True)
        rate=blocks['if_rate'][0]; x=np.fromfile(str(prefix)+'.mpx','<f4')[int(rate*.5):]; nwin=int(rate*.125)
        frames=x[:len(x)//nwin*nwin].reshape(-1,nwin); n=np.arange(nwin); t=(np.arange(len(frames))+.5)*nwin/rate
        times=np.arange(len(frames))*nwin/rate
        tone=(frames@(np.hanning(nwin)*np.exp(-2j*np.pi*19000*n/rate)))*np.exp(-2j*np.pi*19000*times)
        phase=np.unwrap(np.angle(tone)); slope,b=np.polyfit(t,phase,1); offset=slope/(2*np.pi); residual=np.std(phase-(slope*t+b));
        # Independent 1-second estimates expose short-record uncertainty and actual changes in pilot frequency.
        local=[np.polyfit(t[i:i+8],phase[i:i+8],1)[0]/(2*np.pi) for i in range(0,len(frames)-7,8)]
        rows.append(dict(recording=key,date=base.name,seconds=len(frames)*.125,pilot_hz=round(19000+offset,4),relative_ppm=round(offset/19000*1e6,2),phase_rms_rad=round(float(residual),4),one_second_offset_hz=[round(float(f),3) for f in local]))
(out/'pilot-clock.json').write_text(json.dumps(rows,indent=2)); print(json.dumps(rows,indent=2))
