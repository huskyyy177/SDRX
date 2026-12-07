import QtQuick
import SDRX 1.0

Canvas {
    id: plot
    property var frame: ({})
    property bool constellation: false
    property var rows: []
    property string axisKey: ""
    onVisibleChanged: { rows=[]; axisKey=""; if (visible) ingest() }
    onFrameChanged: if (visible) ingest()
    function ingest() {
        if (!constellation) {
            const f=frame, trace=f.trace
            if (!trace || !trace.length) { rows=[]; requestPaint(); return }
            const key=[f.frequency,f.firstHz,f.lastHz,f.generation].join("/")
            if (key!==axisKey) { rows=[]; axisKey=key }
            const samples=[], n=Math.min(112,trace.length)
            for (let i=0; i<n; ++i) {
                let peak=-200
                for (let j=Math.floor(i*trace.length/n);j<Math.floor((i+1)*trace.length/n);++j) peak=Math.max(peak,trace[j])
                samples.push(peak)
            }
            rows=rows.slice(-39).concat([samples])
        }
        requestPaint()
    }
    onPaint: {
        const ctx=getContext("2d");ctx.reset();ctx.fillStyle=Theme.bg.toString();ctx.fillRect(0,0,width,height)
        const i=frame.scopeI || [], q=frame.scopeQ || [], pad=20
        ctx.font="12px sans-serif"; ctx.fillStyle=Theme.textMuted.toString();ctx.strokeStyle=Theme.border.toString()
        if (constellation) {
            const radius=Math.max(1,Math.min(width,height)/2-pad), x=width/2, y=height/2
            ctx.beginPath();ctx.arc(x,y,radius,0,Math.PI*2);ctx.moveTo(x-radius,y);ctx.lineTo(x+radius,y);ctx.moveTo(x,y-radius);ctx.lineTo(x,y+radius);ctx.stroke()
            ctx.fillText("I",x+radius+4,y);ctx.fillText("Q",x+5,y-radius)
            const scale=Math.max(.00001,...i.map(Math.abs),...q.map(Math.abs));ctx.fillStyle=Theme.accent.toString()
            for (let n=0;n<i.length;++n) ctx.fillRect(x+i[n]/scale*radius-1,y-q[n]/scale*radius-1,2.5,2.5)
        } else {
            const span=(width-2*pad)*.78, depth=(width-2*pad)-span, baseline=height-32
            for (let r=0;r<rows.length;++r) {
                const age=(rows.length-1-r)/39, left=pad+depth*age, bottom=baseline-age*height*.43
                const row=rows[r]; ctx.beginPath(); ctx.moveTo(left,bottom)
                for (let c=0;c<row.length;++c) ctx.lineTo(left+span*c/(row.length-1),bottom-height*.41*Math.max(0,Math.min(1,(row[c]+120)/120)))
                ctx.lineTo(left+span,bottom);ctx.closePath();ctx.fillStyle=Theme.bg.toString();ctx.fill();ctx.strokeStyle=Qt.tint(Theme.accent,Qt.rgba(0,0,0,.48*age)).toString();ctx.stroke()
            }
            ctx.fillStyle=Theme.textMuted.toString()
            if (frame.firstHz!==undefined) {ctx.fillText((frame.firstHz/1000).toFixed(1)+" kHz",pad,height-9);ctx.fillText((frame.lastHz/1000).toFixed(1)+" kHz",pad+span-40,height-9)}
        }
    }
}
