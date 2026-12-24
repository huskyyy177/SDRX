import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "vectorView"
    spacing: 9
    readonly property var f: visible ? app.probeFrame : ({})
    readonly property bool locked: f.state === 4
    readonly property var formats: [qsTranslate("SDRX","自动"),"BPSK","QPSK","8PSK","16QAM","64QAM"]
    readonly property var reasons: [qsTranslate("SDRX","信号过弱或样本无效"),qsTranslate("SDRX","未检出稳定时钟，请输入符号率"),
        qsTranslate("SDRX","至少需要 69 个符号，每符号至少 2 个采样点"),qsTranslate("SDRX","星座未锁定，请检查调制、频偏与通带")]
    property string message: ""
    function update() {
        message = ""
        app.configureVector(mode.currentIndex, baud.value, equalizer.checked)
    }
    onFChanged: if (visible) { constellation.requestPaint(); eye.requestPaint() }
    component Info: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.bodySize
        font.family: Theme.fontSans
        wrapMode: Text.Wrap
    }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        defaultSuffix: "csv"
        nameFilters: ["CSV (*.csv)"]
        onAccepted: root.message = app.exportInstrument(selectedFile) ? qsTranslate("SDRX","已保存符号")
            : qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        SelectField { id: mode; objectName: "vectorMode"; model: root.formats; onActivated: root.update() }
        RowLayout {
            Info { text: qsTranslate("SDRX","符号率 Bd · 0 自动") }
            NumberField {
                id: baud; objectName: "vectorBaud"; from: 0; to: 10000000; value: 0
                implicitWidth: 150*Theme.uiScale; onValueModified: root.update()
            }
        }
        CheckBox { id: equalizer; text: qsTranslate("SDRX","五抽头均衡"); onToggled: root.update() }
        FlatButton {
            label: checked ? qsTranslate("SDRX","继续") : qsTranslate("SDRX","冻结")
            checked: !!root.f.hold; compact: true; enabled: root.locked
            onClicked: app.holdInstrument(!root.f.hold)
        }
        FlatButton { compact: true; label: "CSV"; enabled: root.locked; onClicked: { app.holdInstrument(true); save.open() } }
    }
    Info {
        Layout.fillWidth: true
        color: root.locked ? Theme.accent : Theme.warning
        text: root.locked ? qsTranslate("SDRX","%1  ·  %2 Bd  ·  频偏 %3 Hz  ·  %4 个符号")
            .arg(root.formats[root.f.mode]).arg(root.f.baud.toFixed(2)).arg(root.f.offset.toFixed(2)).arg(root.f.count)
            : root.reasons[root.f.state] || qsTranslate("SDRX","等待 16384 个连续的滤波后 IQ 样本")
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredWidth: 315*Theme.uiScale
            Layout.preferredHeight: 306*Theme.uiScale
            color: Theme.bg; border.color: Theme.border; radius: 6
            Canvas {
                id: constellation
                anchors.fill: parent
                anchors.margins: 5
                onPaint: {
                    const c=getContext("2d"), w=width/2, h=height/2, scale=Math.min(w,h)/1.65
                    c.clearRect(0,0,width,height)
                    c.globalAlpha=1
                    c.lineWidth=1
                    c.strokeStyle=Theme.border.toString()
                    c.beginPath()
                    for (let i=-2; i<=2; ++i) {
                        c.moveTo(w+scale*i/2,0); c.lineTo(w+scale*i/2,height)
                        c.moveTo(0,h+scale*i/2); c.lineTo(width,h+scale*i/2)
                    }
                    c.stroke()
                    c.fillStyle=Theme.textMuted.toString(); c.fillText("Q",w+6,12); c.fillText("I",width-10,h-5)
                    if (!root.locked) return
                    const a=root.f.points, r=root.f.reference
                    c.strokeStyle="#e2933c"; c.globalAlpha=.62
                    c.beginPath()
                    for (let i=0; i<a.length; i+=4) {
                        c.moveTo(w+scale*a[i+2],h-scale*a[i+3]); c.lineTo(w+scale*a[i],h-scale*a[i+1])
                    }
                    c.stroke()
                    c.fillStyle=Theme.accent.toString(); c.globalAlpha=.82
                    for (let i=0; i<a.length; i+=4) c.fillRect(w+scale*a[i]-1.3,h-scale*a[i+1]-1.3,2.6,2.6)
                    c.globalAlpha=1; c.lineWidth=1.8; c.strokeStyle="#539be9"
                    c.beginPath()
                    for (let i=0; i<r.length; i+=2) {
                        const x=w+scale*r[i], y=h-scale*r[i+1]
                        c.moveTo(x-5,y); c.lineTo(x+5,y); c.moveTo(x,y-5); c.lineTo(x,y+5)
                    }
                    c.stroke()
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: [
                    ["EVM · RMS",root.f.evm,"%"],["MER",root.f.mer,"dB"],
                    [qsTranslate("SDRX","峰值 EVM"),root.f.peak,"%"],
                    [qsTranslate("SDRX","相位误差 RMS"),root.f.phase,"°"],
                    [qsTranslate("SDRX","幅度误差 RMS"),root.f.gainError,"%"],
                    [qsTranslate("SDRX","均衡前 EVM"),root.f.raw,"%"]]
                delegate: RowLayout {
                    required property var modelData
                    required property int index
                    visible: index!==5 || !!root.f.equalized
                    Layout.fillWidth: true
                    Info { text: modelData[0]; Layout.fillWidth: true }
                    Info {
                        text: modelData[1]===undefined ? "—" : Number(modelData[1]).toFixed(2)+" "+modelData[2]
                        color: index<2 ? Theme.accent : Theme.text
                        font.family: Theme.fontMono
                        font.pixelSize: index<2 ? Theme.headingSize : Theme.bodySize
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border }
            Info { text: qsTranslate("SDRX","＋  理想符号"); color: "#539be9" }
            Info { text: qsTranslate("SDRX","●  接收符号"); color: Theme.accent }
            Info { text: qsTranslate("SDRX","─  误差矢量"); color: "#e2933c" }
        }
    }
    RowLayout {
        Info { text: qsTranslate("SDRX","眼图 · 均衡前两个符号周期"); Layout.fillWidth: true }
        SelectField { id: axis; model: ["I","Q"]; onActivated: eye.requestPaint() }
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 134*Theme.uiScale
        color: Theme.bg; border.color: Theme.border; radius: 6
        Canvas {
            id: eye
            anchors.fill: parent
            anchors.margins: 4
            onPaint: {
                const c=getContext("2d"), h=height/2
                c.clearRect(0,0,width,height)
                c.globalAlpha=1; c.lineWidth=1; c.strokeStyle=Theme.border.toString(); c.beginPath()
                c.moveTo(width/2,0); c.lineTo(width/2,height); c.moveTo(0,h); c.lineTo(width,h); c.stroke()
                if (!root.locked) return
                const p=root.f.eye
                c.globalAlpha=.28; c.strokeStyle=Theme.accent.toString()
                for (let i=axis.currentIndex; i+128<p.length; i+=130) {
                    c.beginPath()
                    c.moveTo(0,h-h*p[i]/1.7)
                    for (let k=1;k<=64;++k) c.lineTo(width*k/64,h-h*p[i+2*k]/1.7)
                    c.stroke()
                }
                c.globalAlpha=1
            }
        }
    }
    Info {
        Layout.fillWidth: true
        text: root.message || qsTranslate("SDRX","按最近理想符号计算 EVM 和 MER，不能代替已知序列对比。均衡需至少 160 个符号，只统计未参与训练的后段。")
    }
    ColumnLayout {
        visible: !!root.f.hold
        Layout.fillWidth: true
        Info { Layout.fillWidth: true; text: qsTranslate("SDRX","Gray 判决比特 · 载波可能有旋转歧义，请先对齐参考序列") }
        TextArea {
            Layout.fillWidth: true; Layout.maximumHeight: 74; readOnly: true; selectByMouse: true; clip: true
            wrapMode: TextEdit.WrapAnywhere; font.family: Theme.fontMono
            text: visible ? root.f.bits || "" : ""
        }
        BitComparison { objectName: "vectorCompare"; vectorMode: true; Layout.fillWidth: true; received: root.f.hold ? root.f.bits || "" : "" }
    }
}
