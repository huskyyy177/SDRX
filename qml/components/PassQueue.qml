import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ScrollView {
    id:root
    required property var prediction
    required property bool siteValid
    readonly property string mode:modePick.currentText
    readonly property var passes:prediction.passes||[]
    readonly property var selected:passes[passList.currentIndex]||({})
    signal forecastRequested(int days)
    clip:true;contentWidth:availableWidth;rightPadding:effectiveScrollBarWidth
    ScrollBar.horizontal.policy:ScrollBar.AlwaysOff
    function restoreMode(mode) {const i=modePick.model.indexOf(mode);if(i>=0) modePick.currentIndex=i}
    function utc(ms) {return ms?new Date(ms).toISOString().slice(5,19).replace("T"," "):"—"}
    component LabelText:Text {color:Theme.text;font.pixelSize:Theme.bodySize;textFormat:Text.PlainText;elide:Text.ElideRight}
    ColumnLayout {
        width:root.availableWidth;spacing:9
        RowLayout {
            LabelText {Layout.fillWidth:true;text:qsTranslate("SDRX", "过境窗口  /  UTC");font.bold:true}
            FlatButton {label:qsTranslate("SDRX", "24 小时");compact:true;enabled:root.siteValid && !app.geo.computing;onClicked:root.forecastRequested(1)}
            FlatButton {objectName:"weekForecast";label:qsTranslate("SDRX", "7 天");compact:true;enabled:root.siteValid && !app.geo.computing;onClicked:root.forecastRequested(7)}
        }
        LabelText {text:qsTranslate("SDRX", "AOS                                   LOS                                   最大仰角");color:Theme.textMuted;font.pixelSize:Theme.smallSize}
        ListView {
            id:passList;objectName:"passWindows";Layout.fillWidth:true;Layout.preferredHeight:155*Theme.uiScale;clip:true
            model:root.passes
            onCountChanged:currentIndex=count?0:-1
            ScrollBar.vertical:ScrollBar {}
            delegate:ItemDelegate {
                required property int index
                required property var modelData
                width:ListView.view.width;height:31*Theme.uiScale
                background:Rectangle {color:passList.currentIndex===index?Theme.accentSoft:index%2?Theme.surfaceAlt:Theme.surface;radius:4}
                contentItem:LabelText {font.family:Theme.fontMono;text:(modelData.passInProgress?qsTranslate("SDRX", "过境中  "):root.utc(modelData.start))+"     "+root.utc(modelData.end)+"     "+(modelData.peak?modelData.peak.el.toFixed(1)+"°":"—")}
                onClicked:passList.currentIndex=index
            }
            LabelText {anchors.centerIn:parent;visible:!passList.count;color:Theme.textMuted;text:app.geo.computing?qsTranslate("SDRX", "正在计算 SGP4…"):qsTranslate("SDRX", "选择星历和时间范围，查看过境窗口")}
        }
        RowLayout {
            LabelText {text:qsTranslate("SDRX", "模式")}
            SelectField {id:modePick;Layout.fillWidth:true;model:["NFM","WFM","AM","USB","LSB","RAW"]}
            SelectField {id:decode;Layout.fillWidth:true;model:[qsTranslate("SDRX", "自动判断"),qsTranslate("SDRX", "仅解调"),qsTranslate("SDRX", "APT 气象图"),qsTranslate("SDRX", "AX.25 遥测"),"RTTY","BPSK31","FT8"]}
            FlatButton {label:qsTranslate("SDRX", "加入队列");enabled:!!root.selected.end && root.prediction.forecastId === app.geo.prediction.forecastId;onClicked:app.geo.schedule(passList.currentIndex,root.mode,["auto","","apt","ax25","rtty","psk31","ft8"][decode.currentIndex],audio.checked,rotate.enabled && rotate.checked,root.prediction.forecastId)}
        }
        RowLayout {
            CheckBox {id:audio;text:qsTranslate("SDRX", "同时录制音频")}
            CheckBox {id:rotate;text:qsTranslate("SDRX", "跟踪转台");enabled:app.rotator.ready;onEnabledChanged:if(!enabled)checked=false}
            LabelText {text:qsTranslate("SDRX", "始终录制 IQ");color:Theme.textMuted}
        }
        LabelText {text:qsTranslate("SDRX", "任务队列   ")+app.geo.queue.length;font.bold:true}
        RowLayout {
            visible:app.geo.automated
            LabelText {text:(app.geo.task.name||"")+"   "+root.utc(app.geo.task.end)+" UTC";color:Theme.accent;Layout.fillWidth:true}
            FlatButton {label:qsTranslate("SDRX", "结束任务");onClicked:app.geo.cancel(-1)}
        }
        Repeater {
            model:app.geo.queue
            RowLayout {
                required property int index
                required property var modelData
                LabelText {Layout.fillWidth:true;text:root.utc(modelData.start)+"   "+modelData.name+"   "+app.formatFrequency(modelData.hz)+"   "+(modelData.decoder||modelData.mode)}
                FlatButton {label:qsTranslate("SDRX", "移除");compact:true;onClicked:app.geo.cancel(index)}
            }
        }
        PassPlot {Layout.fillWidth:true;forecast:root.selected}
        LabelText {visible:!!root.selected.passPath;text:qsTranslate("SDRX", "下行多普勒  /  Hz");font.bold:true}
        Canvas {
            id:plot;visible:!!root.selected.passPath;Layout.fillWidth:true;Layout.preferredHeight:122
            property var samples:root.selected.passPath||[]
            onSamplesChanged:requestPaint()
            onPaint:{
                const c=getContext("2d");c.reset();c.clearRect(0,0,width,height)
                if(samples.length<2) return
                const peak=Math.max(1,...samples.map(v=>Math.abs(v.doppler)))
                const t0=samples[0].time,dt=samples[samples.length-1].time-t0
                c.strokeStyle=Theme.border;c.beginPath();c.moveTo(64,height/2);c.lineTo(width,height/2);c.stroke()
                c.fillStyle=Theme.textMuted;c.font="12px sans-serif";c.fillText("+"+peak.toFixed(0),0,14);c.fillText("−"+peak.toFixed(0),0,height-4)
                c.strokeStyle=Theme.accent;c.lineWidth=2;c.beginPath()
                for(let i=0;i<samples.length;i++) {
                    const v=samples[i],x=64+(width-66)*(v.time-t0)/Math.max(1,dt),y=height/2-v.doppler/peak*(height/2-8)
                    if(i)c.lineTo(x,y);else c.moveTo(x,y)
                }
                c.stroke()
            }
        }
    }
}
