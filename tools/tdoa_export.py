"""Export measured arrival differences, never inferred UTC or a location guess."""
import argparse
import csv
import json
from decimal import Decimal, ROUND_HALF_EVEN
from pathlib import Path


def arrival(meta, sample):
    path = Path(meta)
    doc = json.loads(path.read_text(encoding='utf-8'), parse_float=Decimal)
    if path.suffix == '.sigmf-meta':
        g = doc['global']
        captures = doc['captures']
        stride = {'cf32_le': 8, 'ci16_le': 4, 'cu8': 2}.get(g['core:datatype'])
        if len(captures) != 1 or captures[0]['core:sample_start'] != 0 or not stride or g.get('core:num_channels', 1) != 1:
            raise ValueError('Only single-channel, single-capture SDRX IQ segments are supported')
        c = captures[0]
        stamp, offset = c.get('sdrx:device_time_ns'), c.get('sdrx:block_sample_offset', 0)
        size = path.with_suffix('.sigmf-data').stat().st_size
        if size % stride: raise ValueError('Incomplete complex sample')
        frames, rate, hz = size // stride, g['core:sample_rate'], c['core:frequency']
    else:
        if doc['signal_type'] != 'iq' or not doc['complete'] or doc['recording_frames_dropped']:
            raise ValueError('Incomplete or non-IQ recording')
        stamp, offset = doc['rf_block_time_ns'], doc['rf_block_sample_offset']
        frames, rate, hz = doc['sample_count'], doc.get('sample_rate_exact',doc['sample_rate']), doc['center_frequency_hz']
    if stamp is None or sample < 0 or sample >= frames or not 0 < rate <= 100_000_000:
        raise ValueError('Missing hardware time, invalid sample rate, or event outside the recording')
    # Never round an imprecise floating-point timestamp into an apparently exact epoch.
    if isinstance(stamp,bool) or not (isinstance(stamp,int) or (isinstance(stamp,str) and stamp.removeprefix('-').isdecimal())):
        raise ValueError('Hardware timestamp must be integer nanoseconds')
    if type(offset) is not int or offset < 0 or not 1 <= hz < 10**10:
        raise ValueError('Invalid block offset or RF frequency')
    return int(stamp) + int(((offset + sample) * Decimal(10**9) / Decimal(rate)).to_integral_value(rounding=ROUND_HALF_EVEN)), hz


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--common-clock', required=True, help='Operator-confirmed common epoch/PPS domain; not just a shared 10 MHz clock')
    p.add_argument('--station', action='append', nargs=5, required=True, metavar=('ID','META','SAMPLE','LAT','LON'))
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    if not args.common_clock.strip() or len({s[0] for s in args.station}) != len(args.station) or len(args.station)<2: p.error('At least two distinct stations in a named common clock domain required')
    rows=[]
    for name, meta, index, lat, lon in args.station:
        try:
            t,hz=arrival(meta,int(index)); lat,lon=float(lat),float(lon)
        except (ValueError,TypeError,KeyError,OSError,ArithmeticError) as exc:
            p.error(f'{name}: {exc}')
        if not (-90<=lat<=90 and -180<=lon<=180): p.error('Invalid station coordinates')
        if not rows: t0,f0=t,hz
        if abs(hz-f0)>1: p.error('Mismatched RF center frequencies')
        rows.append((name,lat,lon,index,t,t-t0,args.common_clock))
    with args.output.open('x',encoding='utf-8',newline='') as f:
        writer=csv.writer(f);writer.writerow(('station','latitude','longitude','event_sample','device_arrival_ns','tdoa_ns_vs_first','clock_domain'));writer.writerows(rows)


if __name__ == '__main__': main()
