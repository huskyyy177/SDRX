"""Generate the SDRX demo DAB ensemble with a 1 kHz MP2 programme (ffmpeg needed to regenerate)."""
import argparse
from binascii import crc_hqx
from pathlib import Path
import subprocess


def with_crc(data):
    return data + (crc_hqx(data, 0xffff) ^ 0xffff).to_bytes(2, 'big')


def fig(kind, payload):
    return bytes([kind * 32 + len(payload)]) + payload


def fib(*groups):
    return with_crc(b''.join(groups).ljust(30, b'\xff'))


def make_demo(encoder, output):
    frames = 8
    kbps = 128
    audio = subprocess.check_output([encoder, '-v', 'error', '-f', 'lavfi', '-i', 'sine=frequency=1000:sample_rate=48000',
                                     '-frames:a', str(frames), '-ac', '2', '-codec:a', 'mp2', '-b:a', '128k', '-f', 'mp2', '-'])
    frame_bytes = kbps * 3
    if len(audio) != frames * frame_bytes:
        raise ValueError('Expected 48 kHz MPEG-1 Layer II frames')
    ensemble, service = b'\x5a\x01', b'\x5a\x02'
    label = lambda ext, code, name: fig(1, bytes([ext]) + code + name.ljust(16) + b'\xf0\x00')
    # One EEP-3A component. 128 kb/s uses 96 capacity units.
    sub = fig(0, bytes([1, 0, 0, 0x88, 96]))
    component = fig(0, b'\x02' + service + b'\x01\x00\x02')
    with output.open('wb') as f:
        for n in range(frames):
            fc = bytes([n, 0x81, (n << 5) | 8, 26 + frame_bytes//4])
            stc = bytes([0, 0, 0x22 << 2, frame_bytes//8])
            fic = (fib(fig(0, b'\0'+ensemble+bytes([0,n])),sub,component)
                   + fib(label(0, ensemble, b'SDRX Ensemble')) + fib(label(1, service, b'SDRX Tone')))
            sync = bytes.fromhex('ff 07 3a b6' if n%2==0 else 'ff f8 c5 49')
            eti = sync + with_crc(fc+stc+b'\xff\xff') + with_crc(fic+audio[n*frame_bytes:(n+1)*frame_bytes]) + b'\xff'*6
            f.write(eti.ljust(6144, b'\x55'))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--ffmpeg', default='ffmpeg')
    ap.add_argument('--output', type=Path, default=Path(__file__).resolve().parents[1]/'demo/dab_sdrx.eti')
    args = ap.parse_args()
    make_demo(args.ffmpeg, args.output)
