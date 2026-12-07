"""Build the optional Windows DVB-T/T2 modem with Rust MSVC and Python 3.12+."""
from pathlib import Path
from rust_modem import build_modem

if __name__ == '__main__':
    build_modem(Path(__file__).resolve().parents[1], __doc__,
                'terrestrial',
                'decdvbt',
                'CasualArclamp/DecDVB-T',
                'aa721993b5e45b0654094648c42dc39cbaf76a92',
                '6fc5975159b458c999beb7149ac54ec883cb856630d517167d9d9b2dfcf06806',
                'sdrx-terrestrial',
                'terrestrial-bridge',
                ['decdvbt-core', 'decdvbt-mod', 'decdvbt-rx', 'decdvbt-ts'])
