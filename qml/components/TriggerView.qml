import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "triggerView"
    property var frame: ({})
    property real cursor: 2/7
    property bool rejected: false
    readonly property bool locked: !!frame.armed || !!frame.busy
    readonly property var names: [qsTranslate("SDRX","幅度 dBFS"),qsTranslate("SDRX","相位 °"),qsTranslate("SDRX","瞬时频率 Hz")]
    function update() {
        frame = app.triggerView(cursor, Number(zoom.currentText) || 1)
        chart.requestPaint()
    }
    Timer { interval: 220; running: root.visible; repeat: true; onTriggered: root.update() }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        defaultSuffix: "sigmf-data"
        nameFilters: ["SigMF (*.sigmf-data)"]
        onAccepted: { root.rejected = !app.exportTrigger(selectedFile); root.update() }
    }
    component Description: Text {
        font.family: Theme.fontSans; font.pixelSize: Theme.bodySize
        color: Theme.textMuted; wrapMode: Text.Wrap
    }
    Description {
        Layout.fillWidth: true
        text: qsTranslate("SDRX","宽带 IQ · 触发前 200 ms，触发后 500 ms。橙线标出触发点，点击波形查看同一采样的三项读数。")
    }
    Flow {
        Layout.fillWidth: true; spacing: 8; enabled: !root.locked
        SelectField { id: track; width: 152*Theme.uiScale; model: root.names; onActivated: threshold.value=currentIndex===0?-20:0 }
        SelectField { id: edge; width: 123*Theme.uiScale; model: [qsTranslate("SDRX","上升沿"),qsTranslate("SDRX","下降沿"),qsTranslate("SDRX","高于门限")] }
        RowLayout {
            Description { text: qsTranslate("SDRX","门限") }
            NumberField {
                id: threshold; value: -20
                from: track.currentIndex===2 ? -Math.floor(app.sampleRate/2) : -180
                to: track.currentIndex===0 ? 20 : track.currentIndex===1 ? 180 : Math.floor(app.sampleRate/2)
            }
        }
        RowLayout {
            Description { text: qsTranslate("SDRX","最小脉宽 μs") }
            NumberField { id: pulse; from: 0; to: 500000; value: 50 }
        }
        RowLayout {
            Description { text: qsTranslate("SDRX","保持 ms") }
            NumberField { id: hold; from: 0; to: 60000; value: 1000; enabled: !single.checked }
        }
        CheckBox { id: single; text: qsTranslate("SDRX","单次"); checked: true }
    }
    Flow {
        Layout.fillWidth: true; spacing: 8
        FlatButton {
            objectName: "armIqTrigger"; primary: true; compact: true
            enabled: !!root.frame.armed || (app.receiveReady && !root.frame.busy)
            label: root.frame.armed ? qsTranslate("SDRX","停止") : qsTranslate("SDRX","布防")
            onClicked: {
                if (root.frame.armed) app.stopTrigger()
                else root.rejected = !app.armTrigger(track.currentIndex,edge.currentIndex,threshold.value,pulse.value,hold.value,single.checked)
                root.update()
            }
        }
        FlatButton {
            compact: true; enabled: !!root.frame.number
            label: root.frame.busy ? qsTranslate("SDRX","取消导出") : qsTranslate("SDRX","导出 SigMF")
            onClicked: root.frame.busy ? app.cancelTriggerExport() : save.open()
        }
        RowLayout {
            Description { text: qsTranslate("SDRX","放大倍数") }
            SelectField { id: zoom; width: 105*Theme.uiScale; model: ["1","10","100","1000","10000"]; onActivated: {root.update(); root.cursor=root.frame.markerX || 0.25; root.update()} }
        }
    }
    Description {
        Layout.fillWidth: true
        text: (root.frame.armed ? qsTranslate("SDRX","正在等待触发") : qsTranslate("SDRX","已停止")) + "  ·  "
            + qsTranslate("SDRX","捕获 %1 · 重置 %2 · 缓冲不足 %3").arg(root.frame.number||0).arg(root.frame.resets||0).arg(root.frame.missed||0)
            + (root.frame.number ? "  ·  "+app.formatFrequency(root.frame.center)+"  ·  "+root.frame.spanMs.toFixed(3)+" ms" : "")
    }
    Canvas {
        id: chart
        Layout.fillWidth: true; Layout.preferredHeight: 236*Theme.uiScale
        onPaint: {
            const c=getContext("2d")
            c.fillStyle="#0a1421"; c.fillRect(0,0,width,height)
            const p=root.frame.points
            const shades=["#67dcca","#abacee","#6cbaf3"]
            for (let lane=0;lane<3;++lane) {
                c.fillStyle=shades[lane]; c.font="12px sans-serif"
                c.fillText(root.names[lane],8,height*lane/3+15)
                if (!p) continue
                c.strokeStyle=shades[lane]; c.lineWidth=1; c.beginPath()
                for (let i=0;i<512;++i) {
                    const x=width*i/511, y=height*(lane+1)/3-5-(height/3-26)*p[i*3+lane]
                    if (i===0) c.moveTo(x,y); else c.lineTo(x,y)
                }
                c.stroke()
            }
            if (!p) return
            c.fillStyle="#ffac48"; c.fillRect(root.frame.markerX*width,0,2,height)
            c.fillStyle="#ddf7ff"; c.fillRect(root.cursor*width,0,1,height)
        }
        MouseArea {
            anchors.fill: parent
            function select(x) { root.cursor=Math.max(0,Math.min(1,x/width)); root.update() }
            onPressed: mouse=>select(mouse.x)
            onPositionChanged: mouse=>{ if (pressed) select(mouse.x) }
        }
    }
    Description {
        Layout.fillWidth: true
        text: !root.frame.number ? "" : qsTranslate("SDRX","触发样本 %1 · 游标 %2 · 相对时间 %3 ms").arg(root.frame.marker).arg(root.frame.sample).arg(root.frame.timeMs.toFixed(5))
            + (root.frame.exact ? "" : "  ·  "+qsTranslate("SDRX","样本位置为估算值"))
            + "\n"+root.frame.db.toFixed(2)+" dBFS    "+root.frame.degrees.toFixed(2)+"°    "+(root.frame.hz===undefined?"—":root.frame.hz.toFixed(2))+" Hz"
    }
    Description {
        Layout.fillWidth: true
        text: root.rejected ? qsTranslate("SDRX","无法执行，请检查当前接收状态及参数") : root.frame.result || ""
    }
}
