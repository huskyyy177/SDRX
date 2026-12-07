"""Exercise SDRX's Windows IQ publisher, recorder, scanner and FFT with an RTL USB receiver."""
import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import socket
import sys
import struct
import subprocess
import tempfile
import time
import uuid

import numpy as np
from websockets.sync.client import connect


def free_ports():
    with socket.socket() as ws, socket.socket() as rig:
        ws.bind(('127.0.0.1', 0))
        rig.bind(('127.0.0.1', 0))
        return ws.getsockname()[1], rig.getsockname()[1]


def shared_block(ring):
    magic, version, count, size, capacity, seq = struct.unpack_from('<8s4IQ', ring)
    assert (magic, version, count, size, capacity) == (b'SDRXIQ1\0', 1, 32, 32832, 4096)
    pos = 64 + (seq - 1) % count * size
    guard, session, rate, center, n = struct.unpack_from('<QQddI', ring, pos)
    assert guard == 2 * seq and 0 < n <= capacity
    iq = np.frombuffer(ring[pos + 64:pos + 64 + n * 8], dtype='<f4')
    assert struct.unpack_from('<Q', ring, pos)[0] == guard and np.isfinite(iq).all()
    return dict(sequence=seq, session=session, rate=rate, center=center, frames=n, rms=float(np.sqrt(np.mean(iq ** 2))))


def measure_recording(path, bits, fmt):
    payload = path.read_bytes()
    if fmt == 'wav':
        assert payload[:4] == b'RIFF' and payload[8:12] == b'WAVE'
        pos = 12
        while pos + 8 <= len(payload):
            tag, size = struct.unpack_from('<4sI', payload, pos)
            chunk = payload[pos+8:pos+8+size]
            assert len(chunk) == size
            if tag == b'fmt ':
                code, channels, rate, _, align, depth = struct.unpack_from('<HHIIHH', chunk)
                assert (code, channels, align, depth) == (3 if bits == 32 else 1, 2, bits // 4, bits)
            if tag == b'data':
                payload = chunk
                break
            pos += 8 + size + (size & 1)
        else:
            raise AssertionError('missing WAV data')
    else:
        meta = json.loads(path.with_suffix('.sigmf-meta').read_text(encoding='utf-8'))
        assert meta['global']['core:datatype'] == {32:'cf32_le', 16:'ci16_le', 8:'cu8'}[bits]
        assert meta['captures'][0]['core:frequency'] == 94770000
        rate = meta['global']['core:sample_rate']
    stride = bits // 4
    assert rate == 2048000 and len(payload) % stride == 0
    pairs = np.frombuffer(payload, dtype={32:'<f4', 16:'<i2', 8:'u1'}[bits]).astype('float64')
    if bits == 8:
        pairs = (pairs - 128) / 128
    if bits == 16:
        pairs /= 32768
    rms = float(np.sqrt(np.mean(pairs ** 2)))
    assert np.isfinite(pairs).all() and rms > 0 and len(payload) > rate * stride // 8
    return dict(format=fmt, bits=bits, frames=len(payload)//stride, data_bytes=len(payload), rate=rate, rms=rms)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('exe', type=Path)
    ap.add_argument('report', type=Path)
    args = ap.parse_args()
    exe = args.exe.resolve(strict=True)
    result = {'sha256': hashlib.sha256(exe.read_bytes()).hexdigest(), 'recordings': []}
    with tempfile.TemporaryDirectory(prefix='sdrx-fc0013-') as tmp:
        root = Path(tmp)
        (root/'config.toml').write_text(f"""schema_version=3
recording_directory='{root.as_posix()}'
[source]
type='rtl_usb'
soapy_profile='rtl_usb'
device_args='driver=rtlsdr'
center_frequency=94770000.0
soapy_sample_rate=2048000.0
device_gain=19.1
bias_tee=false
[demod]
mode='WFM'
offset_hz=230000.0
bandwidth_hz=180000.0
[audio]
muted=true
squelch_enabled=true
squelch_db=0.0
plugins_enabled=false
[display]
fft_size=262144
gpu_fft=true
[scan]
mode=1
start_hz=94900000.0
end_hz=95100000.0
step_hz=50000.0
hold_seconds=1.0
dwell_ms=60
hang_ms=0
excluded_hz=[95000000]
[recording]
pre_seconds=0
""", encoding='utf-8')
        ws, rig = free_ports()
        key = 'verify-' + uuid.uuid4().hex
        with (root/'run.log').open('wb') as log:
            child = subprocess.Popen([str(exe), '--headless', '--duration', '75', '--config-dir', str(root), '--ws-port', str(ws), '--rigctl-port', str(rig), '--iq-shm', key], cwd=exe.parent, stdout=log, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                deadline = time.monotonic() + 15
                while True:
                    try:
                        client = connect(f'ws://127.0.0.1:{ws}', open_timeout=1)
                        break
                    except OSError:
                        if child.poll() is not None or time.monotonic() > deadline:
                            raise RuntimeError((root/'run.log').read_text(errors='replace')[-4000:])
                        time.sleep(.08)
                with client:
                    def cmd(operation='getState', **payload):
                        client.send(json.dumps({operation:payload}))
                        reply = json.loads(client.recv(timeout=5))
                        assert 'error' not in reply, (operation, payload, reply)
                        return reply
                    def wait_for(predicate, seconds=9):
                        end = time.monotonic() + seconds
                        while True:
                            st = cmd()
                            if predicate(st): return st
                            if time.monotonic() > end: raise AssertionError(st)
                            time.sleep(.05)
                    def option(key, **value): return cmd('setOption', key=key, **value)
                    st = wait_for(lambda s:s['receiving'] and int(s['spectrumFrames']) >= 2)
                    assert st['source'] == 'rtl_usb' and int(st['frequencyHz']) == 95000000
                    result.update(source=st['source'], tuned_hz=int(st['frequencyHz']), dbfs=st['channelDbfs'], gpu_active=st['gpuFft'], fft_points=st['fftSize'])
                    with mmap.mmap(-1, 64 + 32 * 32832, tagname='Local\\SDRX-IQ-'+key, access=mmap.ACCESS_READ) as ring:
                        a = shared_block(ring)
                        time.sleep(.15)
                        b = shared_block(ring)
                        assert a['sequence'] < b['sequence'] and a['session'] == b['session'] and b['rate'] == 2048000 and b['center'] == 94770000 and min(a['rms'],b['rms']) > 0
                        result['shared_iq'] = [a,b]
                    sample = exe.parent/'tools'/'read_shared_iq.py'
                    if sample.is_file():
                        result['shipped_reader'] = subprocess.check_output([sys.executable,str(sample),key],text=True,timeout=9).strip()
                        assert 'complex_rms=' in result['shipped_reader']
                    option('display.gpu_fft', flag=False)
                    start = int(st['spectrumFrames'])
                    st = wait_for(lambda s:not s['gpuFft'] and int(s['spectrumFrames']) >= start+2)
                    result['cpu_fallback_frames'] = int(st['spectrumFrames'])
                    for fmt in ('sigmf','wav'):
                        option('recording.sigmf', flag=fmt=='sigmf')
                        suffix = '*.sigmf-data' if fmt=='sigmf' else '*.wav'
                        for bits in (32,16,8):
                            previous = set(root.glob(suffix))
                            option('recording.iq_bits', number=bits)
                            assert cmd('setRecording', kind='IQ', enabled=True)['recordingIq']
                            time.sleep(.45)
                            assert not cmd('setRecording', kind='IQ', enabled=False)['recordingIq']
                            new, = set(root.glob(suffix))-previous
                            result['recordings'].append(measure_recording(new,bits,fmt))
                    assert cmd('setScanning', enabled=True)['scanning']
                    seen = []
                    until = time.monotonic()+3.5
                    while time.monotonic() < until:
                        f = int(cmd()['frequencyHz'])
                        if not seen or f != seen[-1]: seen.append(f)
                        time.sleep(.025)
                    cmd('setScanning', enabled=False)
                    assert len(set(seen)) >= 2 and 95000000 not in seen, seen
                    result['scan_hz'] = seen
                    # Four narrow VFOs at distinct flat bin centres within the same hardware passband.
                    for n in range(4):
                        if n: cmd('addVfo'); cmd('selectVfo', index=n)
                        cmd('setMode', name='NFM', bandwidthHz=10000)
                        cmd('tune', frequencyHz=94770000+n*64000)
                    st = wait_for(lambda s:s['channelizedVfos'] >= 4)
                    result['channelized_vfos'] = st['channelizedVfos']
                    result['dropped_samples'] = int(st['droppedSamples'])
                    cmd('setReceiving', enabled=False)
                assert child.wait(timeout=8) == 0
            finally:
                if child.poll() is None: child.terminate(); child.wait(timeout=8)
        result['tuner'] = 'FC0013' if 'FC0013' in (root/'run.log').read_text(errors='replace') else None
        assert result['tuner']
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(result,indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
