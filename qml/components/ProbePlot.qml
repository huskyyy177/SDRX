import QtQuick
import SDRX 1.0

Rectangle {
    id: root
    property var frame: ({})
    property var history: []
    property bool timeline: false
    property bool multiplex: false
    property string unit: "dBFS"
    property real floorDb: -120
    property real ceilingDb: 0
    property real cursorHz: NaN
    property var notches: []
    property string emptyText: qsTranslate("SDRX", "等待完整采样窗…")
    readonly property bool hasData: timeline ? history.length > 0 : !!frame.trace && frame.trace.length > 1
    color: Theme.bg
    radius: 6
    border.color: Theme.border
    function paint() { if (visible && plot.available) plot.requestPaint() }
    onFrameChanged: paint()
    onHistoryChanged: paint()
    onNotchesChanged: paint()
    onTimelineChanged: paint()
    onMultiplexChanged: paint()
    onFloorDbChanged: paint()
    onCeilingDbChanged: paint()
    onCursorHzChanged: paint()
    onUnitChanged: paint()
    onVisibleChanged: paint()
    Canvas {
        id: plot
        anchors.fill: parent; anchors.margins: 5
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            const left = 47, top = 22, w = width - left - 13, h = height - top - 27
            if (w < 20 || h < 10) return
            const f = root.frame, hist = root.history, timed = root.timeline
            let x0 = timed && hist.length ? hist[0].time : Number(f.firstHz || 0)
            let x1 = timed && hist.length ? hist[hist.length-1].time : Number(f.lastHz ?? 1)
            if (x1 <= x0) x1 = x0 + 1
            let y0 = root.floorDb, y1 = Math.max(y0+.001,root.ceilingDb)
            if (timed) {
                y0 = 0; y1 = 20
                for (const point of hist) if (point.valid) { y0 = Math.min(y0, 10*Math.floor(point.db/10)); y1 = Math.max(y1, 10*Math.ceil(point.db/10)) }
            }
            function x(v) { return left + w*(v - x0)/(x1 - x0) }
            function y(v) { return top + h*(1 - Math.max(0, Math.min(1, (v-y0)/(y1-y0)))) }
            function line(ax,ay,bx,by) { ctx.beginPath(); ctx.moveTo(ax,ay); ctx.lineTo(bx,by); ctx.stroke() }
            ctx.font = Math.max(11, Theme.smallSize) + "px '" + Theme.fontMono + "'"; ctx.lineWidth = 1; ctx.fillStyle = Theme.textMuted.toString()
            ctx.textAlign = "left"
            ctx.fillText(timed ? "SNR · dB" : root.unit, 2, 12)
            ctx.textAlign = "right"
            const divisions = Math.max(1, Math.min(4, Math.floor(h / (Math.max(11, Theme.smallSize)+3))))
            for (let i=0; i<=divisions; ++i) {
                const v = y0 + (y1-y0)*i/divisions
                ctx.strokeStyle = Theme.border.toString(); line(left,y(v),left+w,y(v)); ctx.fillText(Math.round(v),left-6,y(v)+4)
            }
            if (!root.hasData) return
            const ticks = []
            if (root.multiplex) {
                const step = 19000 * Math.max(1, Math.ceil(x1 / (19000 * 8)))
                for (let v=0; v<=x1; v+=step) ticks.push(v)
            }
            else {
                const count = Math.min(4,Math.max(1,Math.floor(w/(95*Theme.uiScale))))
                for (let j=0;j<=count;++j) ticks.push(x0+(x1-x0)*j/count)
            }
            for (const v of ticks) {
                const px=x(v)
                ctx.strokeStyle=Theme.border.toString(); line(px,top,px,top+h)
                const label=timed ? v.toFixed(x1-x0 < 5 ? 1 : 0)+" s" : Math.abs(x1-x0)>3000 ? (Math.abs(v)<50 ? 0 : v/1000).toFixed(1)+" kHz" : v.toFixed(x1-x0 < 4 ? 2 : x1-x0<40 ? 1 : 0)+" Hz"
                ctx.textAlign=px>left+w-28 ? "right" : px<left+16 ? "left" : "center"
                ctx.fillText(label,px,top+h+18)
            }
            if (!timed && x0 < 0 && x1 > 0) { ctx.strokeStyle=Theme.textMuted.toString(); line(x(0),top,x(0),top+h) }
            ctx.save(); ctx.beginPath(); ctx.rect(left,top,w,h); ctx.clip()
            for (const n of root.notches) {
                ctx.fillStyle=Theme.warning.toString(); ctx.globalAlpha=0.19
                ctx.fillRect(x(n.offset-n.width/2),top,Math.max(2,w*n.width/(x1-x0)),h)
            }
            ctx.globalAlpha=1; ctx.strokeStyle=Theme.accent.toString(); ctx.lineWidth=1.6; ctx.beginPath()
            if (timed) {
                let linked=false
                for (const point of hist) {
                    if (!point.valid) { linked=false; continue }
                    const px=x(point.time), py=y(point.db)
                    if (linked) ctx.lineTo(px,py); else { ctx.moveTo(px-1,py); ctx.lineTo(px,py) }
                    linked=true
                }
            } else {
                for (let i=0;i<f.trace.length;++i) {
                    const px=left+w*i/(f.trace.length-1), py=y(f.trace[i]); if (i) ctx.lineTo(px,py); else ctx.moveTo(px,py)
                }
            }
            ctx.stroke()
            if (!timed && isFinite(root.cursorHz)) {
                ctx.strokeStyle=Theme.warning.toString()
                line(x(root.cursorHz),top,x(root.cursorHz),top+h)
            }
            ctx.restore()
        }
    }
    Text {
        visible: !root.hasData; anchors.centerIn: parent
        text: root.emptyText; color: Theme.textMuted; font.pixelSize: Theme.bodySize
    }
}
