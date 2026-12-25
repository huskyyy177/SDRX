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
    readonly property var formats: [qsTranslate("SDRX","自动"),"BPSK","QPSK","8PSK","16QAM","64QAM","256QAM","1024QAM","16APSK","OQPSK","2FSK","4FSK","GMSK"]
    readonly property bool fm: mode.currentIndex>=10
    readonly property var reasons: [qsTranslate("SDRX","信号过弱或样本无效"),qsTranslate("SDRX","未检出稳定时钟，请输入符号率"),
        qsTranslate("SDRX","至少需要 69 个符号，每符号至少 2 个采样点"),qsTranslate("SDRX","星座未锁定，请检查调制、频偏与通带"),
        "",qsTranslate("SDRX","未找到具有静默间隔的有效突发"),qsTranslate("SDRX","请为 OQPSK、FSK 或 GMSK 输入符号率")]
    property string message: ""
    function tryClock(rate) {
        baud.value = Math.round(rate)
        update()
    }
    function update() {
        message = ""
        app.configureVector(mode.currentIndex,baud.value,!fm && equalizer.checked,{
            filter: fm ? 0 : filter.currentIndex, rolloff: Number(alpha.currentText), bt: Number(gaussian.currentText),
            timing: mode.currentIndex<9 && timing.checked, phase: !fm && phase.checked, burst: burst.checked
        })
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
            Info { text: mode.currentIndex>=9 ? qsTranslate("SDRX","符号率 Bd") : qsTranslate("SDRX","符号率 Bd · 0 自动") }
            NumberField {
                id: baud; objectName: "vectorBaud"; from: 0; to: 10000000; value: 0
                implicitWidth: 150*Theme.uiScale; onValueModified: root.update()
            }
        }
        CheckBox { id: equalizer; visible: !root.fm; text: qsTranslate("SDRX","自适应均衡"); onToggled: root.update() }
        FlatButton {
            label: checked ? qsTranslate("SDRX","继续") : qsTranslate("SDRX","冻结")
            checked: !!root.f.hold; compact: true; enabled: checked || root.f.state!==undefined
            onClicked: app.holdInstrument(!root.f.hold)
        }
        FlatButton { compact: true; label: "CSV"; enabled: root.locked; onClicked: { app.holdInstrument(true); save.open() } }
    }
    Flow {
        Layout.fillWidth: true
        spacing: 9
        RowLayout {
            visible: !root.fm
            Info { text: qsTranslate("SDRX","参考滤波") }
            SelectField {
                id: filter; objectName: "vectorFilter"
                model: [qsTranslate("SDRX","关闭"),"RRC","RC"]
                onActivated: root.update()
            }
            Info { visible: filter.currentIndex>0; text: "α" }
            SelectField {
                id: alpha; visible: filter.currentIndex>0
                model: ["0.10","0.15","0.20","0.22","0.25","0.35","0.40","0.50","1.00"]; currentIndex: 5
                onActivated: root.update()
            }
        }
        RowLayout {
            visible: mode.currentIndex===12
            Info { text: "BT" }
            SelectField { id: gaussian; model: ["0.30","0.40","0.50"]; onActivated: root.update() }
        }
        CheckBox { id: timing; visible: mode.currentIndex<9; text: qsTranslate("SDRX","定时跟踪"); onToggled: root.update() }
        CheckBox { id: phase; visible: !root.fm; text: qsTranslate("SDRX","相位跟踪"); onToggled: root.update() }
        CheckBox { id: burst; text: qsTranslate("SDRX","突发同步"); onToggled: root.update() }
    }
    Info {
        objectName: "vectorState"
        Layout.fillWidth: true
        color: root.locked ? Theme.accent : Theme.warning
        text: root.locked ? qsTranslate("SDRX","%1  ·  %2 Bd  ·  频偏 %3 Hz  ·  %4 个符号")
            .arg(root.formats[root.f.mode]).arg(root.f.baud.toFixed(2)).arg(root.f.offset.toFixed(2)).arg(root.f.count)
            : root.fm && root.f.state===2 ? qsTranslate("SDRX","鉴频分析每符号至少需要 4 点，整窗至少 69 个符号") :
              root.reasons[root.f.state] || qsTranslate("SDRX","等待 16384 个连续的滤波后 IQ 样本")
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
                    c.font=Math.max(12,Theme.smallSize)+"px '"+Theme.fontMono+"'"
                    c.fillStyle=Theme.textMuted.toString(); c.fillText("Q",w+6,12); c.fillText("I",width-10,h-5)
                    if (!root.locked) return
                    const a=root.f.points, r=root.f.reference, arm=r.length>512 ? 1.4 : r.length>128 ? 2.3 : 4.5
                    c.strokeStyle="#e2933c"; c.globalAlpha=.62
                    c.beginPath()
                    for (let i=0; i<a.length; i+=4) {
                        c.moveTo(w+scale*a[i+2],h-scale*a[i+3]); c.lineTo(w+scale*a[i],h-scale*a[i+1])
                    }
                    c.stroke()
                    c.fillStyle=Theme.accent.toString(); c.globalAlpha=.82
                    for (let i=0; i<a.length; i+=4) c.fillRect(w+scale*a[i]-1.3,h-scale*a[i+1]-1.3,2.6,2.6)
                    c.globalAlpha=r.length>512 ? .60 : .86; c.lineWidth=r.length>128 ? 1 : 1.5; c.strokeStyle="#539be9"
                    c.beginPath()
                    for (let i=0; i<r.length; i+=2) {
                        const x=w+scale*r[i], y=h-scale*r[i+1]
                        c.moveTo(x-arm,y); c.lineTo(x+arm,y); c.moveTo(x,y-arm); c.lineTo(x,y+arm)
                    }
                    c.stroke()
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: root.fm ? [
                    [qsTranslate("SDRX","外侧频偏"),root.f.deviation,"Hz"],
                    [qsTranslate("SDRX","鉴频残差 RMS"),root.f.frequencyError,"Hz"]
                ] : [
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
    Flow {
        Layout.fillWidth: true
        spacing: 12
        visible: root.locked
        Info {
            visible: root.f.iqGain!==undefined
            text: visible ? qsTranslate("SDRX","I/Q 增益差 %1 dB   ·   正交误差 %2°")
                .arg(Number(root.f.iqGain).toFixed(3)).arg(Number(root.f.iqSkew).toFixed(3)) : ""
        }
        Info {
            visible: timing.checked && timing.visible && root.locked
            text: qsTranslate("SDRX","时钟修正 %1 ppm").arg(Number(root.f.clockPpm||0).toFixed(1))
        }
        Info {
            visible: !!root.f.burstCount
            text: qsTranslate("SDRX","%1 个突发   ·   最长段 [%2, %3) 点")
                .arg(root.f.burstCount||0).arg(root.f.begin||0).arg(root.f.end||0)
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Info { text: qsTranslate("SDRX","符号轨迹"); color: Theme.text; Layout.fillWidth: true }
        SelectField {
            id: metric; objectName: "vectorMetric"
            model: root.fm ? [qsTranslate("SDRX","鉴频残差")] :
                ["EVM",qsTranslate("SDRX","幅度误差"),qsTranslate("SDRX","相位误差"),
                 qsTranslate("SDRX","跟踪相位"),qsTranslate("SDRX","定时偏移"),qsTranslate("SDRX","眼图")]
        }
        SelectField {
            id: horizontal; visible: metric.currentIndex!==5
            model: [qsTranslate("SDRX","时间"),qsTranslate("SDRX","符号序号")]
        }
        SelectField { id: axis; visible: metric.currentIndex===5; model: ["I","Q"]; onActivated: eye.requestPaint() }
    }
    MeasurementTrace {
        visible: metric.currentIndex!==5
        Layout.fillWidth: true
        Layout.preferredHeight: 148*Theme.uiScale
        xUnit: horizontal.currentIndex===0 ? "ms" : "#"
        yUnit: root.fm ? "Hz" : ["%","%","°","°","Sa"][Math.max(0,Math.min(4,metric.currentIndex))]
        positive: !root.fm && metric.currentIndex===0
        samples: {
            const d=root.f.trend, a=[]
            if (!d || !visible || metric.currentIndex<0) return a
            for (let i=0;i<d.length;i+=7)
                a.push(d[i+(horizontal.currentIndex===0 ? 1 : 0)],root.fm ? d[i+3] : d[i+2+metric.currentIndex])
            return a
        }
    }
    Rectangle {
        visible: metric.currentIndex===5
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
        text: root.message || (root.fm ? qsTranslate("SDRX","横轴为归一化频偏，误差以 Hz 表示。GMSK 使用 h = 0.5 和选定 BT 的高斯脉冲。") :
            metric.currentIndex===5 ? qsTranslate("SDRX","眼图 · 均衡前两个符号周期") :
            qsTranslate("SDRX","按最近点估计 EVM。曲线按段保留最大误差，CSV 保存所有符号。自适应均衡先训练半窗，再逐符号跟踪。"))
    }
    ColumnLayout {
        visible: !!root.f.hold && root.locked
        Layout.fillWidth: true
        Info { Layout.fillWidth: true; text: root.fm ? qsTranslate("SDRX","按频率从低到高排列的 Gray 判决比特") : qsTranslate("SDRX","Gray 判决比特 · 载波可能有旋转歧义，请先对齐参考序列") }
        TextArea {
            Layout.fillWidth: true; Layout.maximumHeight: 74; readOnly: true; selectByMouse: true; clip: true
            wrapMode: TextEdit.WrapAnywhere; font.family: Theme.fontMono
            text: visible ? root.f.bits || "" : ""
        }
        BitComparison { objectName: "vectorCompare"; vectorMode: !root.fm; Layout.fillWidth: true; received: root.f.hold ? root.f.bits || "" : "" }
    }
}
