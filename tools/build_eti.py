"""Build the optional Mode I ETI(NI) modulator with Rust MSVC and Python 3.12+."""
from pathlib import Path
from rust_modem import build_modem

if __name__ == '__main__':
    build_modem(Path(__file__).resolve().parents[1], __doc__,
                'eti',
                'decdab',
                'CasualArclamp/DecDAB',
                'bb308fdb4d5e6fc719dd786057ea0e988358e658',
                '7988ceedeb61dda37c450eaa867de3e13e0ddf023a217015b9ddfec1f4bb24c6',
                'sdrx-eti',
                'eti-modulator',
                ['decdab-core', 'decdab-fec', 'decdab-ofdm', 'rustfft'])
