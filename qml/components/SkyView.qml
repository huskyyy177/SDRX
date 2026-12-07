import QtQuick
import SDRX 1.0

Item {
    id: sky
    property var bodies: []
    property string selectedId: ""
    readonly property var aboveHorizon: bodies.filter(b => Number.isFinite(b.az) && Number.isFinite(b.el) && b.el >= 0 && b.el <= 90)
    readonly property var selected: aboveHorizon.find(b => b.id === selectedId) || null
    onAboveHorizonChanged: {
        if (selectedId && !aboveHorizon.some(b => b.id === selectedId)) selectedId = ""
        if (canvas.available && visible) canvas.requestPaint()
    }
    readonly property real labelSize: Math.round(12 * Theme.uiScale)
    readonly property string labelFont: labelSize + 'px "' + Theme.fontSans + '"'
    readonly property real radius: Math.max(1, Math.min(width - 6 * labelSize, height - 3.6 * labelSize) / 2)
    onLabelFontChanged: if (canvas.available && visible) canvas.requestPaint()
    function project(az,el) {
        const a=az*Math.PI/180, r=radius*(90-el)/90
        return Qt.point(width/2 + r*Math.sin(a),height/2-r*Math.cos(a))
    }
    onSelectedIdChanged: if (canvas.available) canvas.requestPaint()
    onVisibleChanged: if (visible && canvas.available) canvas.requestPaint()
    Canvas {
        id:canvas; objectName:"skyCanvas"; anchors.fill:parent
        onPaint: {
            const ctx=getContext("2d"), cx=width/2, cy=height/2, r=sky.radius
            ctx.reset(); ctx.fillStyle="#0d1c2b"; ctx.fillRect(0,0,width,height)
            ctx.font=sky.labelFont; ctx.lineWidth=1
            for (const el of [0,30,60]) {
                ctx.strokeStyle=el===0?"#6f8ca0":"#3a5167"; ctx.beginPath();ctx.arc(cx,cy,r*(90-el)/90,0,2*Math.PI);ctx.stroke()
                if (el>0) {ctx.fillStyle="#a6bdca";ctx.fillText(el+"°",cx+3,cy-r*(90-el)/90-2)}
            }
            for (let az=0;az<360;az+=45) {
                const edge=sky.project(az,0); ctx.strokeStyle="#34485a";ctx.beginPath();ctx.moveTo(cx,cy);ctx.lineTo(edge.x,edge.y);ctx.stroke()
            }
            ctx.fillStyle="#d4e6f2";ctx.textAlign="center";ctx.fillText("N",cx,cy-r-5);ctx.fillText("S",cx,cy+r+sky.labelSize+3)
            ctx.fillText("E",cx+r+sky.labelSize+2,cy+4);ctx.fillText("W",cx-r-sky.labelSize-2,cy+4)
            for (const b of sky.aboveHorizon) {
                const p=sky.project(b.az,b.el)
                ctx.fillStyle=b.color;ctx.beginPath();ctx.arc(p.x,p.y,5,0,2*Math.PI);ctx.fill()
                if (b.id===sky.selectedId) {ctx.strokeStyle="#eef6fa";ctx.beginPath();ctx.arc(p.x,p.y,9,0,2*Math.PI);ctx.stroke()}
                const onRight=p.x+ctx.measureText(b.id).width+12>width
                ctx.textAlign=onRight?"right":"left";ctx.fillText(b.id,p.x+(onRight?-8:8),p.y-5)
            }
        }
    }
    MouseArea {
        anchors.fill:parent
        onClicked:e=>{
            let closest="", best=16*Theme.uiScale
            for (const body of sky.aboveHorizon) {
                const p=sky.project(body.az,body.el), d=Math.hypot(e.x-p.x,e.y-p.y)
                if (d<best) {best=d;closest=body.id}
            }
            sky.selectedId=closest
        }
    }
}
