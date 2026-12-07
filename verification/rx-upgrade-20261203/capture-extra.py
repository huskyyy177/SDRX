from capture import *
check(dll.rtlsdr_open(C.byref(dev),0))
try:
    check(dll.rtlsdr_set_sample_rate(dev,fs)); check(dll.rtlsdr_set_tuner_gain_mode(dev,1))
    rows=[cap(hz,lo,4,g) for hz,lo,g in [(25800000,25941000,197),(95000000,94770000,-99),(95000000,94770000,58),(93100000,92870000,197)]]
    (out/'extra.json').write_text(json.dumps(rows,indent=2))
finally: dll.rtlsdr_close(dev)
