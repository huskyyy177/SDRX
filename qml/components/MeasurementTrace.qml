// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import SDRX 1.0

// Explicit x coordinates retain symbol times and gaps in the carrier mask.
Rectangle {
    id: root
    required property var samples        // [x, y, x, y, ...], null y breaks a line
    property string xUnit: ""
    property string yUnit: ""
    property bool positive: false
    property bool dots: false
    property bool wrapPhase: false
    property real marker: NaN
    signal selected(real value)
    color: Theme.bg
    radius: 6
    border.color: Theme.border
    property real xMin: 0
    property real xMax: 1
    readonly property real plotLeft: 64*Theme.uiScale
    readonly property real span: Math.max(1,width-plotLeft-18)
    function refresh() { if (visible && canvas.available) canvas.requestPaint() }
    onSamplesChanged: refresh()
    onMarkerChanged: refresh()
    onVisibleChanged: refresh()
    onXUnitChanged: refresh()
    onYUnitChanged: refresh()
    Canvas {
        id: canvas
        anchors.fill: parent
        onPaint: {
            const c=getContext("2d"), a=root.samples, left=root.plotLeft, span=root.span
            const top=22, h=height-top-26
            c.clearRect(0,0,width,height)
            if (!a || a.length<4 || h<20) return
            let lo=Infinity, hi=-Infinity
            for (let j=1; j<a.length; j+=2) if (a[j]!==null && isFinite(a[j])) {
                lo=Math.min(lo,a[j]); hi=Math.max(hi,a[j])
            }
            if (!isFinite(lo)) return
            const margin=Math.max(0.001,(hi-lo)*0.09)
            lo=root.positive ? 0 : lo-margin
            hi+=margin
            root.xMin=a[0]
            root.xMax=Math.max(root.xMin+0.000001,a[a.length-2])
            function x(v) { return left+span*(v-root.xMin)/(root.xMax-root.xMin) }
            function y(v) { return top+h*(hi-v)/(hi-lo) }
            function line(x1,y1,x2,y2) { c.beginPath(); c.moveTo(x1,y1); c.lineTo(x2,y2); c.stroke() }
            c.globalAlpha=1
            c.lineWidth=1
            c.strokeStyle=Theme.border.toString()
            c.fillStyle=Theme.textMuted.toString()
            c.font=Math.max(11,Theme.smallSize)+"px '"+Theme.fontMono+"'"
            c.textAlign="left"
            c.fillText(root.yUnit,9,14)
            c.textAlign="right"
            for (let j=0;j<=3;++j) {
                const v=lo+(hi-lo)*j/3
                line(left,y(v),left+span,y(v))
                c.fillText(v.toFixed(hi-lo<1 ? 3 : hi-lo<30 ? 2 : 1),left-7,y(v)+3)
            }
            const count=Math.max(1,Math.min(5,Math.floor(span/(94*Theme.uiScale))))
            for (let j=0;j<=count;++j) {
                const v=root.xMin+(root.xMax-root.xMin)*j/count
                line(x(v),top,x(v),top+h)
                c.textAlign=j===count ? "right" : j ? "center" : "left"
                c.fillText(v.toFixed(root.xUnit==="ms" ? 2 : 0)+" "+root.xUnit,x(v),height-7)
            }
            if (lo<0 && hi>0) {
                c.strokeStyle=Theme.textMuted.toString()
                line(left,y(0),left+span,y(0))
            }
            c.strokeStyle=Theme.accent.toString()
            c.fillStyle=Theme.accent.toString()
            c.lineWidth=1.4
            c.beginPath()
            let connected=false, prev=0, closest=-1, distance=Infinity
            for (let i=0;i<a.length;i+=2) {
                const v=a[i+1]
                if (v===null || !isFinite(v)) { connected=false; continue }
                const xx=x(a[i]), yy=y(v)
                if (root.dots) c.fillRect(xx-1.7,yy-1.7,3.4,3.4)
                else if (connected && (!root.wrapPhase || Math.abs(v-prev)<180)) c.lineTo(xx,yy)
                else c.moveTo(xx,yy)
                connected=true
                prev=v
                const d=Math.abs(xx-hover.mouseX)
                if (d<distance) { closest=i; distance=d }
            }
            c.stroke()
            c.strokeStyle=Theme.warning.toString()
            if (root.marker>=root.xMin && root.marker<=root.xMax)
                line(x(root.marker),top,x(root.marker),top+h)
            if (hover.containsMouse && closest>=0) {
                const xx=x(a[closest])
                c.strokeStyle=Theme.textMuted.toString()
                line(xx,top,xx,top+h)
                c.fillStyle=Theme.text.toString()
                c.textAlign="right"
                c.fillText(a[closest].toFixed(root.xUnit==="ms" ? 3 : 0)+" "+root.xUnit+"    "+
                           a[closest+1].toFixed(3)+" "+root.yUnit,width-12,14)
            }
        }
    }
    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        onPositionChanged: root.refresh()
        onExited: root.refresh()
        onClicked: mouse => {
            const u=Math.max(0,Math.min(1,(mouse.x-root.plotLeft)/root.span))
            root.selected(root.xMin+u*(root.xMax-root.xMin))
        }
    }
}
