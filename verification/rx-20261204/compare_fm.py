from pathlib import Path
import json,sys
out=Path(__file__).resolve().parent
root=out.parents[1];sys.path.insert(0,str(root/'tools'))
from receiver_ab import compare
replay=root/'build/bin/Release/sdrx_rx_replay.exe'
rows={}
for r in json.loads((out/'captures.json').read_text())['captures']:
    if r['hz']<87500000:continue
    key=Path(r['file']).stem
    rows[key]=compare(replay,out/r['file'],out/'ab'/key,r['fs'],r['hz']-r['lo'])
    print(key,rows[key],flush=True)
(out/'fm-ab.json').write_text(json.dumps(rows,indent=2))
