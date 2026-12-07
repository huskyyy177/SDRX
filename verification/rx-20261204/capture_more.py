from pathlib import Path
import sys, json, datetime, hashlib
import numpy as np
out = Path(__file__).resolve().parent
sys.path.insert(0,str(out.parent/'rx-upgrade-20261203'))
import capture as rx
from capture import dll, dev, fs, check, read, C
rx.out = out
check(dll.rtlsdr_open(C.byref(dev),0))
rows=[]
try:
    check(dll.rtlsdr_set_sample_rate(dev,fs)); check(dll.rtlsdr_set_tuner_gain_mode(dev,1))
    start=datetime.datetime.now().astimezone().isoformat()
    for hz, gain in [(95000000,197),(95000000,-99),(98800000,197),(93100000,197),(90400000,197),(104300000,197)]:
        rows.append(rx.cap(hz,hz-230000,8,gain))
    # Repeat the only candidate with a second DDC and include a nearby quiet control in each recording.
    check(dll.rtlsdr_set_direct_sampling(dev,1)); lo=9707000
    check(dll.rtlsdr_set_center_freq(dev,lo)); check(dll.rtlsdr_reset_buffer(dev)); read(262144)
    name='am-1-9600000-alt.cu8'; h=hashlib.sha256()
    with (out/name).open('wb') as file:
        for _ in range(125):
            b=read(65536); file.write(b); h.update(b)
    rows.append(dict(file=name,hz=9600000,lo=lo,direct=1,fs=fs,samples=8192000,sha256=h.hexdigest()))
    (out/'captures.json').write_text(json.dumps(dict(start=start,tuner=dll.rtlsdr_get_tuner_type(dev),captures=rows),indent=2))
finally:
    dll.rtlsdr_set_center_freq(dev,94770000); dll.rtlsdr_set_direct_sampling(dev,0); dll.rtlsdr_close(dev)
