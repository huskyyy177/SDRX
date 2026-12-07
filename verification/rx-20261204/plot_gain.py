from pathlib import Path
import json
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.ticker import MultipleLocator
from matplotlib.font_manager import FontProperties
out=Path(__file__).resolve().parent
raw=json.loads((out.parent/'rx-upgrade-20261203/captures.json').read_text()); sweep=raw['relative_sweep']
plt.rcParams.update({'font.family':['Microsoft YaHei','DejaVu Sans'],'axes.unicode_minus':False,'axes.spines.right':False,'axes.spines.top':False,'font.size':10})
fig,axes=plt.subplots(1,2,figsize=(9,3.8),sharey=True)
for ax,f in zip(axes,[95000000,104300000]):
    rows=[r for r in sweep if r['hz']==f]; n=len(raw['gains'])
    x=np.array(raw['gains'])/10
    for data,color,label,style in [(rows[:n],'#076785','升档','o-'),(rows[n:][::-1],'#a44c27','降档','x--')]:
        y=np.array([r['level_dbfs'] for r in data]); ax.plot(x,y,style,color=color,ms=3.8,lw=1.25,label=label)
    ax.set_title(f'{f/1e6:.1f} MHz',loc='left',fontweight='bold',pad=8); ax.set_xlabel('驱动报告的增益档位 (dB)'); ax.grid(axis='y',alpha=.2); ax.xaxis.set_major_locator(MultipleLocator(5))
axes[0].set_ylabel('170 kHz 通带积分功率 (dBFS)'); axes[1].legend(frameon=False,loc='lower right'); fig.suptitle('FC0013 广播信道的相对增益扫描',x=.08,y=.97,ha='left',fontsize=15,fontweight='bold'); fig.text(.08,.02,'2026-12-03   ·   2.048 MSa/s   ·   每路 23 档，各升降一次   ·   天线输入电平未知',fontsize=9,color='#454e54');fig.subplots_adjust(top=.76,bottom=.22,left=.09,right=.98,wspace=.13);fig.savefig(out/'gain-sweep.png',dpi=180)
