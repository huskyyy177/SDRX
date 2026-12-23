"""Exercise SDRX's Windows IQ publisher, recorder, scanner and FFT with an RTL USB receiver."""
import argparse
import json
import mmap
import os
from pathlib import Path
import socket
import statistics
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


def measure_recording(path, bits, fmt, require_timeline=False):
    payload = path.read_bytes()
    events = []
    if fmt == 'wav':
        assert payload[:4] == b'RIFF' and payload[8:12] == b'WAVE'
        assert struct.unpack_from('<I', payload, 4)[0] + 8 == len(payload)
        data = None
        pos = 12
        while pos + 8 <= len(payload):
            tag, size = struct.unpack_from('<4sI', payload, pos)
            chunk = payload[pos+8:pos+8+size]
            assert len(chunk) == size
            if tag == b'fmt ':
                code, channels, rate, _, align, depth = struct.unpack_from('<HHIIHH', chunk)
                assert (code, channels, align, depth) == (3 if bits == 32 else 1, 2, bits // 4, bits)
            if tag == b'data':
                data = chunk
            if tag == b'sdre':
                events = json.loads(chunk)
            pos += 8 + size + (size & 1)
        assert data is not None, 'missing WAV data'
        payload = data
        if events and Path(str(path) + '.json').exists():
            assert json.loads(Path(str(path) + '.json').read_text(encoding='utf-8'))['rf_events'] == events
    else:
        meta = json.loads(path.with_suffix('.sigmf-meta').read_text(encoding='utf-8'))
        assert meta['global']['core:datatype'] == {32:'cf32_le', 16:'ci16_le', 8:'cu8'}[bits]
        assert meta['captures'][0]['core:frequency'] == 94770000
        rate = meta['global']['core:sample_rate']
        events = [a for a in meta.get('annotations', []) if 'sdrx:rf' in a]
    stride = bits // 4
    assert rate == 2048000 and len(payload) % stride == 0
    pairs = np.frombuffer(payload, dtype={32:'<f4', 16:'<i2', 8:'u1'}[bits]).astype('float64')
    if bits == 8:
        pairs = (pairs - 127.5) / 128  # same unsigned IQ midpoint as IqSampleFormat
    if bits == 16:
        pairs /= 32768
    rms = float(np.sqrt(np.mean(pairs ** 2)))
    assert np.isfinite(pairs).all() and rms > 0 and len(payload) > rate * stride // 8
    report = dict(format=fmt, bits=bits, frames=len(payload)//stride, data_bytes=len(payload), rate=rate, rms=rms)
    if events:
        offsets = [e['core:sample_start'] for e in events]
        assert offsets[0] == 0 and offsets == sorted(set(offsets)) and offsets[-1] <= report['frames']
        origin = events[0]['sdrx:rf']
        assert origin['center_hz'] == 94770000 and origin['revision'] > 0
        assert all(not e['sdrx:rf']['writer_dropped'] for e in events)
        if require_timeline:
            assert abs(origin['gain_db'] - 29.0) < .01, 'expected 19.1 dB tuner gain (29 dB Soapy total)'
        report.update(source_index=origin['source_index'], rf_events=len(events), rf_revision=origin['revision'],
                      index_exact=origin['source_index_exact'], hardware_gain_db=origin.get('gain_db'))
    return report


def fft_sweep(cmd, option):
    """Observe steady-state CPU spectra and exercise hot display edits at 4M."""
    rows = []
    for exponent in range(10, 23):
        n = 1 << exponent
        option('display.fft_size', number=n)
        # Allow for the 80 ms settings timer, the stats timer and two full windows.
        time.sleep(1 + 2 * n / 2048000)
        first = cmd()
        start = time.monotonic()
        fps, load = [], []
        duration = 10 if n == 4194304 else 5
        while time.monotonic() - start < duration:
            if n == 4194304:
                option('display.smoothing', number=.5 if len(fps) % 2 else .6)
            time.sleep(.25)
            state = cmd()
            assert state['running'] and state['receiving'] and not state['gpuFft'], state
            assert state['fftSize'] == n and state['sampleRate'] == 2048000, state
            fps.append(state['fftFps'])
            load.append(state['fftLoadPercent'])
        elapsed = time.monotonic() - start
        frames = int(state['spectrumFrames']) - int(first['spectrumFrames'])
        skipped = int(state['skippedFftWindows']) - int(first['skippedFftWindows'])
        assert frames >= 2 and statistics.median(fps) > 0, state
        rows.append(dict(points=n, seconds=round(elapsed, 3), frames=frames, skipped_windows=skipped,
                         measured_fps=round(frames / elapsed, 4), reported_fps=round(statistics.median(fps), 4),
                         worker_load_percent=round(statistics.median(load), 3),
                         dropped_samples=int(state['droppedSamples']), overflows=int(state['sourceOverflows']),
                         spectrum_drops=int(state['spectrumQueueDroppedSamples']), mix_drops=int(state['mixDroppedFrames'])))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('exe', type=Path)
    ap.add_argument('report', type=Path)
    ap.add_argument('--fft-sweep', action='store_true', help='Also measure all 13 CPU display sizes on live USB IQ')
    ap.add_argument('--require-timeline', action='store_true', help='Require source positions and the embedded SDRX event list')
    args = ap.parse_args()
    exe = args.exe.resolve(strict=True)
    result = {'recordings': []}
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
device_gain=29.0
hardware_agc=false
rtl_agc=false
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
            duration = 180 if args.fft_sweep else 25
            child = subprocess.Popen([str(exe), '--headless', '--duration', str(duration), '--config-dir', str(root), '--ws-port', str(ws), '--rigctl-port', str(rig), '--iq-shm', key], cwd=exe.parent, stdout=log, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)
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
                    if args.fft_sweep:
                        result['fft_sweep'] = fft_sweep(cmd, option)
                        option('display.fft_size', number=262144)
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
                            result['recordings'].append(measure_recording(new,bits,fmt,args.require_timeline))
                            if args.require_timeline:
                                assert result['recordings'][-1].get('rf_events'), (fmt,bits,'missing event list')
                    assert cmd('setScanning', enabled=True)['scanning']
                    seen = []
                    until = time.monotonic()+1.2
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
                    result['source_overflows'] = int(st['sourceOverflows'])
                    result['spectrum_queue_dropped_samples'] = int(st['spectrumQueueDroppedSamples'])
                    result['mix_dropped_frames'] = int(st['mixDroppedFrames'])
                    result['skipped_windows'] = int(st.get('skippedFftWindows',0))
                    assert not cmd('setReceiving', enabled=False)['running']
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
