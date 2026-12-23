"""Check native demodulator audio and helper-process failure recovery using the shipped executable."""
import argparse
import json
import struct
import subprocess
import tempfile
import time
from pathlib import Path

import numpy as np
import psutil
from websockets.sync.client import connect

from verify_iq_formats import free_ports


def tone(path):
    data = path.read_bytes()
    pos = 12
    while pos + 8 <= len(data):
        tag, size = struct.unpack_from('<4sI', data, pos)
        chunk = data[pos + 8:pos + 8 + size]
        if tag == b'fmt ':
            fmt, channels, rate = struct.unpack_from('<HHI', chunk)
            assert (fmt, channels, rate) == (1, 2, 48000)
        if tag == b'data':
            audio = np.frombuffer(chunk, dtype='<i2').reshape(-1, channels).mean(axis=1) / 32768
            break
        pos += 8 + size + (size & 1)
    assert len(audio) >= 24000
    audio = audio[4800:]
    spectrum = np.abs(np.fft.rfft((audio - audio.mean()) * np.hanning(len(audio))))
    freqs = np.fft.rfftfreq(len(audio), 1 / rate)
    peak = freqs[np.argmax(spectrum[1:]) + 1]
    assert abs(peak - 180) < 6, (path, peak)
    return dict(frames=len(audio) + 4800, peak_hz=round(peak, 2), rms=float(np.sqrt(np.mean(audio ** 2))))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', type=Path)
    parser.add_argument('report', type=Path)
    args = parser.parse_args()
    exe = args.executable.resolve()
    report = {}
    with tempfile.TemporaryDirectory(prefix='sdrx-worker-') as tmp:
        root = Path(tmp)
        (root / 'config.toml').write_text(f"""schema_version=3
recording_directory='{root.as_posix()}'
[source]
type='demo'
demo_mode='am'
center_frequency=100000000.0
[demod]
mode='AM'
offset_hz=25000.0
bandwidth_hz=10000.0
[audio]
muted=true
plugins_enabled=false
squelch_enabled=false
[recording]
audio_bits=16
audio_channels=2
pre_seconds=0
""", encoding='utf8')
        ws, rig = free_ports()
        with subprocess.Popen([str(exe), '--headless', '--duration', '30', '--config-dir', tmp, '--ws-port', str(ws), '--rigctl-port', str(rig)], cwd=exe.parent, creationflags=subprocess.CREATE_NO_WINDOW) as child:
            try:
                until = time.monotonic() + 8
                while True:
                    try:
                        client = connect(f'ws://127.0.0.1:{ws}', open_timeout=1)
                        break
                    except OSError:
                        if child.poll() is not None or time.monotonic() > until:
                            raise
                        time.sleep(.05)
                with client:
                    def cmd(operation='getState', **args):
                        client.send(json.dumps({operation: args}))
                        reply = json.loads(client.recv(timeout=3))
                        assert 'error' not in reply, reply
                        return reply

                    def record(mode):
                        assert cmd('setMode', name=mode)['mode'] == mode
                        time.sleep(.3)
                        before = set(root.glob('*.wav'))
                        assert cmd('setRecording', kind='AUDIO', enabled=True)['recordingAudio']
                        time.sleep(1.0)
                        assert not cmd('setRecording', kind='AUDIO', enabled=False)['recordingAudio']
                        path, = set(root.glob('*.wav')) - before
                        return tone(path)

                    report['custom_mode'] = record('X-ENVELOPE')
                    before = int(cmd()['spectrumFrames'])
                    workers = [p for p in psutil.Process(child.pid).children() if Path(p.exe()) == exe and '--plugin-worker' in p.cmdline() and p.cmdline()[-1] == str(child.pid)]
                    assert len(workers) >= 2, "Expected a separate helper for each plugin"
                    target, = [p for p in workers if Path(p.cmdline()[2]).stem == 'envelope_demod']
                    survivors = [p for p in workers if p.pid != target.pid]
                    report['isolated_workers'] = len(workers)
                    target.terminate()
                    target.wait(timeout=4)
                    report['builtin_after_worker_exit'] = record('AM')
                    after = int(cmd()['spectrumFrames'])
                    assert all(p.is_running() for p in survivors)
                    report['surviving_workers'] = len(survivors)
                    assert after > before
                    report['spectrum_frames_after_exit'] = after - before
                    cmd('setReceiving', enabled=False)
                assert child.wait(timeout=6) == 0
            finally:
                if child.poll() is None:
                    child.terminate()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='utf8')
    print(json.dumps(report))


if __name__ == '__main__':
    main()
