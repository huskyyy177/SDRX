import QtQuick
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id:plot
    objectName:"satellitePassPlot"
    property bool compact:false
    required property var forecast
    readonly property var samples:forecast.passPath || []
    readonly property var peak:forecast.peak || null
    visible:!!forecast.passPath
    spacing:3
    function utcTime(p) { return new Date(p.time).toISOString().slice(11,19) }
    Text {
        Layout.fillWidth:true; color:Theme.text; font.family:Theme.fontSans; font.pixelSize:Theme.bodySize
        text:qsTranslate("SDRX", "过境方位与仰角")+(!plot.compact && plot.forecast.name ? "  ·  "+plot.forecast.name : ""); textFormat:Text.PlainText
    }
    RowLayout {
        Layout.fillWidth:true; visible:plot.samples.length>0
        Rectangle {
            Layout.preferredWidth:(plot.compact ? 142 : 166)*Theme.uiScale; Layout.preferredHeight:(plot.compact ? 142 : 166)*Theme.uiScale; color:Theme.bg; radius:Theme.radius
            Canvas {
                id:polar; anchors.fill:parent
                property color ink:Theme.textMuted; property color grid:Theme.border; property color trace:Theme.accent
                onInkChanged:requestPaint(); onGridChanged:requestPaint(); onTraceChanged:requestPaint()
                Connections { target:plot; function onSamplesChanged(){polar.requestPaint()} }
                onPaint:{
                    const ctx=getContext("2d"); ctx.reset(); ctx.clearRect(0,0,width,height)
                    const cx=width/2,cy=height/2,r=Math.min(cx,cy)-18, unit=Math.PI/180
                    if (r<=0) return
                    function xy(p) {const d=r*(1-p.el/90);return Qt.point(cx+d*Math.sin(p.az*unit),cy-d*Math.cos(p.az*unit))}
                    ctx.strokeStyle=grid; ctx.lineWidth=1
                    for (const f of [1,2/3,1/3]) {ctx.beginPath();ctx.arc(cx,cy,r*f,0,2*Math.PI);ctx.stroke()}
                    ctx.beginPath();ctx.moveTo(cx-r,cy);ctx.lineTo(cx+r,cy);ctx.moveTo(cx,cy-r);ctx.lineTo(cx,cy+r);ctx.stroke()
                    ctx.font="11px sans-serif";ctx.fillStyle=ink;ctx.textAlign="center"
                    ctx.fillText("N",cx,cy-r-3);ctx.fillText("S",cx,cy+r+13);ctx.fillText("W",cx-r-9,cy+4);ctx.fillText("E",cx+r+9,cy+4)
                    ctx.textAlign="left";ctx.fillText("30°",cx+3,cy-r*2/3+9);ctx.fillText("60°",cx+3,cy-r/3+9)
                    const samples=plot.samples; if (!samples.length) return
                    ctx.strokeStyle=trace;ctx.lineWidth=2.2;ctx.beginPath()
                    for(let i=0;i<samples.length;i++){const p=xy(samples[i]);if(i)ctx.lineTo(p.x,p.y);else ctx.moveTo(p.x,p.y)}
                    ctx.stroke()
                    for(const i of [0,samples.length-1]){const p=xy(samples[i]);ctx.beginPath();ctx.arc(p.x,p.y,3.5,0,2*Math.PI);ctx.fillStyle=i===0?"#88d9ac":"#ffbb79";ctx.fill()}
                }
            }
        }
        Text {
            visible:!plot.compact; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.text; font.family:Theme.fontSans; font.pixelSize:Theme.smallSize; lineHeight:1.3
            text:plot.peak && plot.samples.length > 0 ? [new Date(plot.samples[0].time).toISOString().slice(0,10)+" UTC",
                (plot.forecast.passInProgress ? qsTranslate("SDRX", "已在地平线上方") : "AOS")+"  "+plot.utcTime(plot.samples[0]),
                qsTranslate("SDRX", "最高仰角")+"  "+plot.peak.el.toFixed(1)+"°  ·  "+plot.utcTime(plot.peak),
                (plot.forecast.los ? "LOS" : qsTranslate("SDRX", "预报截止"))+"  "+plot.utcTime(plot.samples[plot.samples.length-1])].join("\n") : ""
        }
    }
    Text {
        visible:plot.compact && !!plot.peak; color:Theme.text; font.pixelSize:Theme.smallSize
        text:plot.peak ? qsTranslate("SDRX", "最高仰角")+"  "+plot.peak.el.toFixed(1)+"°" : ""
    }
    Text { visible:plot.samples.length===0; color:Theme.textMuted; text:qsTranslate("SDRX", "未来 24 小时内没有可见过境") }
}
