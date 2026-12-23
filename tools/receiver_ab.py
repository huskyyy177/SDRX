"""Compare receiver modes on identical cu8/cf32 input using sdrx_rx_replay."""
import argparse
import json
from pathlib import Path
import subprocess

import numpy as np
from scipy import signal


def db(power):
    return 10 * np.log10(max(float(power), 1e-30))


def compare(replay, source, output, rate, offset, mode='WFM', width=180000,
            form='cu8', features=('bypass', 'echo'), reference=None, exercise=False):
    output.mkdir(parents=True, exist_ok=True)
    results = []
    for feature in features:
        prefix = output / feature
        subprocess.run([str(replay), str(source), form, str(rate), str(offset), mode,
                        str(width), feature, str(prefix)] + (["--exercise"] if exercise else []), check=True, stdout=subprocess.DEVNULL)
        blocks = np.atleast_1d(np.genfromtxt(str(prefix) + '.csv', delimiter=',', names=True))
        all_blocks = blocks
        blocks = blocks[blocks['input_samples'] > rate * 0.5]
        audio = np.fromfile(str(prefix) + '.lr', '<f4').reshape(-1, 2)[24000:]
        if not len(blocks) or not len(audio):
            raise ValueError('recording must extend beyond the 0.5-second warm-up')
        mono = audio.mean(axis=1, dtype=np.float64)
        row = dict(feature=feature, level_dbfs=np.median(blocks['channel_dbfs']).item(),
                   audio_rms_dbfs=db(np.mean(mono ** 2)), samples=int(len(mono)))
        if mode == 'WFM':
            if 'rds_groups' in blocks.dtype.names:
                valid = all_blocks[all_blocks['rds_groups'] > 0]
                row.update(rds_groups=int(valid['rds_groups'].max()) if len(valid) else 0,
                           first_group_ms=1000 * float(valid['input_samples'][0])/rate if len(valid) else None,
                           first_pi=int(valid['rds_pi'][0]) if len(valid) else None,
                           rds_bad_blocks=int(all_blocks['rds_bad'].max()),
                           empty_audio_blocks=int((blocks['audio_frames'] == 0).sum()))
            if_rate = blocks['if_rate'][0]
            mpx = np.fromfile(str(prefix) + '.mpx', '<f4')[int(0.5*if_rate):]
            nfft = min(32768, len(mpx))
            if nfft < if_rate / 80:
                raise ValueError('not enough scored multiplex samples to resolve the pilot')
            f, p = signal.welch(mpx.astype(np.float64), if_rate, nperseg=nfft, noverlap=nfft // 2)
            peak = (abs(f-19000) <= 80)
            floor = (abs(f-19000) >= 250) & (abs(f-19000) <= 800)
            row.update(pilot_db_over_floor=db(p[peak].max()/np.median(p[floor])),
                       pilot_hz=float(f[peak][p[peak].argmax()]),
                       lock_fraction=blocks['locked'].mean().item(),
                       mean_blend=blocks['blend'].mean().item())
        if reference is not None:
            # Fixed sample alignment and level. The same captured programme without
            # the injected impairment supplies a reference, including its original noise.
            ref=np.fromfile(reference,'<f4').reshape(-1,2)[24000:].mean(axis=1,dtype=np.float64)
            if len(ref) != len(mono): raise ValueError('reference duration differs')
            row['audio_error_db']=db(np.mean((mono-ref)**2)/np.mean(ref**2))
            row['audio_correlation']=np.corrcoef(mono,ref)[0,1].item()
        results.append(row)
    (output/'metrics.json').write_text(json.dumps(results,indent=2),encoding='utf-8')
    return results


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('replay',type=Path); p.add_argument('source',type=Path); p.add_argument('output',type=Path)
    p.add_argument('--rate',required=True,type=int); p.add_argument('--offset',required=True,type=int)
    p.add_argument('--mode',choices=('WFM','AM'),default='WFM'); p.add_argument('--width',type=int,help='Hz (default 180000 for WFM, 8500 for AM)')
    p.add_argument('--format',choices=('cu8','cf32'),default='cu8'); p.add_argument('--reference',type=Path)
    args=p.parse_args()
    if args.width is None:
        args.width = 180000 if args.mode == 'WFM' else 8500
    features=('bypass','echo') if args.mode=='WFM' else ('bypass','sync','fade')
    print(json.dumps(compare(args.replay.resolve(),args.source,args.output,args.rate,args.offset,args.mode,
                             args.width,args.format,features,args.reference),indent=2))
