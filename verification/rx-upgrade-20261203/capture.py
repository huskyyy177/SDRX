from pathlib import Path
import ctypes as C, os, sys, json, hashlib, datetime
import numpy as np
from scipy import signal

out=Path(__file__).resolve().parent
libdir=out.parents[0]/'bin/Release'
search=os.add_dll_directory(str(libdir)); dll=C.CDLL(str(libdir/'rtlsdr.dll'))
dev=C.c_void_p(); fs=2048000

def check(code):
    if code: raise RuntimeError(f'librtlsdr status {code}')
def read(n):
    data=np.empty(2*n,dtype=np.uint8); used=C.c_int(); check(dll.rtlsdr_read_sync(dev,data.ctypes.data_as(C.c_void_p),data.nbytes,C.byref(used)))
    if used.value!=data.nbytes: raise IOError(f'short read {used.value}/{data.nbytes}')
    return data
def tune(lo,g):
    check(dll.rtlsdr_set_center_freq(dev,lo)); check(dll.rtlsdr_set_tuner_gain(dev,g)); check(dll.rtlsdr_reset_buffer(dev)); read(262144)
def cap(hz,lo,sec,g):
    tune(lo,g); p=out/f'{hz}-{lo}-{g}.cu8'; h=hashlib.sha256(); rail=0
    with p.open('wb') as f:
        for _ in range(round(fs*sec/65536)):
            data=read(65536); rail+=np.count_nonzero((data==0)|(data==255)); f.write(data); h.update(data)
    row=dict(file=p.name,hz=hz,lo=lo,hz_requested_gain_tenths_db=g,tuner_readback_tenths_db=dll.rtlsdr_get_tuner_gain(dev),fs=dll.rtlsdr_get_sample_rate(dev),samples=p.stat().st_size//2,rails_fraction=rail/p.stat().st_size,sha256=h.hexdigest()); print(row,flush=True);return row

def level(hz,g):
    tune(hz-230000,g); data=read(262144); z=((data.astype(np.float32)-127.5)/128).view(np.complex64); f,p=signal.welch(z,fs=fs,nperseg=4096,return_onesided=False); return round(10*np.log10(p[np.abs(f-230000)<85000].sum()*fs/4096),3).item()
if __name__ == '__main__':
    check(dll.rtlsdr_open(C.byref(dev),0))
    try:
        check(dll.rtlsdr_set_sample_rate(dev,fs)); check(dll.rtlsdr_set_tuner_gain_mode(dev,1)); n=dll.rtlsdr_get_tuner_gains(dev,None); gains=(C.c_int*n)(); dll.rtlsdr_get_tuner_gains(dev,gains)
        rows=[]; levels=[]; gain=max(gains); stamp=datetime.datetime.now().astimezone().isoformat(); print('tuner type',dll.rtlsdr_get_tuner_type(dev),'gains',list(gains),flush=True)
        for hz in [95000000,89600000,98800000,102400000,104300000,90400000]: rows.append(cap(hz,hz-230000,4,gain))
        for hz in [95000000,104300000]:
            for seq in [list(gains),list(reversed(gains))]:
                for g in seq: levels.append(dict(hz=hz,requested_tenths_db=g,level_dbfs=level(hz,g),readback_tenths_db=dll.rtlsdr_get_tuner_gain(dev)))
        # The project's 11 metre broadcast allocation is within a single IQ span.
        try: rows.append(cap(25800000,26100000,4,gain))
        except RuntimeError as err: print('11 m capture:',err,flush=True)
        (out/'captures.json').write_text(json.dumps(dict(start=stamp,tuner=dll.rtlsdr_get_tuner_type(dev),gains=list(gains),captures=rows,relative_sweep=levels),indent=2))
    finally: dll.rtlsdr_close(dev)
