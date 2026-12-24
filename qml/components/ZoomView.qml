import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "zoomView"
    spacing: 8
    readonly property var f: visible ? app.probeFrame : ({})
    readonly property var detail: f.zoom || ({})
    readonly property bool ready: !!detail.trace
    property string message: ""
    function update() {
        message = ""
        app.configureZoom(offset.value, span.value, Number(rbw.currentText), Number(vbw.currentText), detector.currentIndex, instrument.currentIndex)
    }
    function centerAt(x) {
        const fraction = Math.max(0, Math.min(1, (x-52)/Math.max(1, overview.width-70)))
        const hz = f.firstHz + fraction * (f.lastHz-f.firstHz)
        offset.value = Math.round(Math.max(f.firstHz+span.value/2, Math.min(hz, f.lastHz-span.value/2)))
        update()
    }
    component Caption: Text {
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
        onAccepted: root.message = app.exportInstrument(selectedFile) ? qsTranslate("SDRX","已保存频谱")
            : qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        RowLayout {
            Caption { text: qsTranslate("SDRX","中心偏移 Hz") }
            NumberField {
                id: offset; objectName: "zoomOffset"; from: -20000000; to: 20000000; value: 0
                stepSize: Math.max(1, Math.round(span.value/10))
                implicitWidth: 153 * Theme.uiScale
                onValueModified: root.update()
            }
        }
        RowLayout {
            Caption { text: qsTranslate("SDRX","跨度 Hz") }
            NumberField {
                id: span; objectName: "zoomSpan"; from: 10; to: 20000000; value: 2000
                stepSize: value < 200 ? 10 : (value < 2000 ? 100 : 1000)
                implicitWidth: 144 * Theme.uiScale
                onValueModified: root.update()
            }
        }
        FlatButton { label: qsTranslate("SDRX","居中"); compact: true; onClicked: { offset.value=0; root.update() } }
        FlatButton {
            compact: true; checked: !!root.f.hold; enabled: root.ready
            label: checked ? qsTranslate("SDRX","继续") : qsTranslate("SDRX","冻结")
            onClicked: app.holdInstrument(!root.f.hold)
        }
        FlatButton { compact: true; label: "CSV"; enabled: root.ready; onClicked: { app.holdInstrument(true); save.open() } }
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        RowLayout {
            Caption { text: "RBW · Hz" }
            SelectField {
                id: rbw; objectName: "zoomRbw"
                model: ["0.01","0.05","0.1","0.2","0.5","1","2","5","10","20","50","100","200","500","1000"]
                currentIndex: 7
                onActivated: root.update()
            }
        }
        RowLayout {
            Caption { text: "VBW · Hz" }
            SelectField {
                id: vbw; objectName: "zoomVbw"; model: ["0","0.1","0.2","0.5","1","2","5"]
                enabled: !root.f.hold
                onActivated: root.update()
            }
        }
        RowLayout {
            Caption { text: qsTranslate("SDRX","检波") }
            SelectField {
                id: detector; objectName: "zoomDetector"
                model: [qsTranslate("SDRX","峰值"),qsTranslate("SDRX","采样"),"RMS",qsTranslate("SDRX","平均幅度")]
                onActivated: root.update()
            }
        }
        SelectField {
            id: instrument
            objectName: "zoomMeasurement"
            implicitWidth: Math.max(168*Theme.uiScale,implicitContentWidth+leftPadding+rightPadding+textInsets+2)
            model: [qsTranslate("SDRX","频谱"), qsTranslate("SDRX","频率计与相噪"), qsTranslate("SDRX","双音 IM3"), qsTranslate("SDRX","平均谱密度")]
            onActivated: root.update()
        }
    }
    Caption {
        Layout.fillWidth: true
        text: qsTranslate("SDRX","滤波前中频 · 在概览上点击选取中心，橙色为分析范围")
    }
    ProbePlot {
        id: overview
        Layout.fillWidth: true
        Layout.preferredHeight: (instrument.currentIndex===1 ? 90 : 130) * Theme.uiScale
        frame: root.f
        notches: [{offset:offset.value,width:span.value}]
        floorDb: -140
        MouseArea {
            anchors.fill: parent
            enabled: !!root.f.trace
            cursorShape: Qt.CrossCursor
            onClicked: mouse => root.centerAt(mouse.x)
        }
    }
    Caption {
        Layout.fillWidth: true
        color: root.f.zoomSize === 0 ? Theme.warning : Theme.text
        text: !root.f.trace ? qsTranslate("SDRX","等待连续的中频样本") : !root.f.zoomSize
            ? qsTranslate("SDRX","分析范围超出中频，请减小跨度或调整中心偏移")
            : qsTranslate("SDRX","抽取 ×%1   ·   %2 点 Hann   ·   实际 RBW %3 Hz   ·   窗长 %4 s").arg(root.f.zoomFactor)
                .arg(root.f.zoomSize).arg(root.f.rbw.toFixed(3)).arg(root.f.duration.toFixed(3))
    }
    ProbePlot {
        Layout.fillWidth: true
        Layout.preferredHeight: (instrument.currentIndex===1 ? 130 : 216) * Theme.uiScale
        frame: root.detail
        floorDb: -150
        emptyText: qsTranslate("SDRX","正在积累局部频谱…")
    }
    Caption {
        Layout.fillWidth: true
        visible: root.ready
        color: Theme.accent
        font.family: Theme.fontMono
        text: !root.ready ? "" : qsTranslate("SDRX","峰值 %1 Hz   ·   %2 dBFS   ·   频点间隔 %3 Hz   ·   VBW %4 Hz")
            .arg((root.f.frequency+root.detail.peakHz).toFixed(3)).arg(root.detail.peakDb.toFixed(2))
            .arg(root.detail.binHz.toFixed(4)).arg(root.detail.videoHz.toFixed(3))
    }
    Caption {
        Layout.fillWidth: true
        visible: root.ready && instrument.currentIndex !== 0
        color: Theme.text
        text: {
            const d = root.detail
            if (!root.ready) return ""
            if (instrument.currentIndex === 1) return d.carrierHz === undefined
                ? qsTranslate("SDRX","未找到占主导的稳定载波，请缩小跨度或调整中心。")
                : qsTranslate("SDRX","载波 %1 Hz   ·   %2 dBFS   ·   功率占比 %3%")
                    .arg(d.carrierHz.toFixed(4)).arg(d.carrierDb.toFixed(2)).arg(d.fraction.toFixed(2))
            if (instrument.currentIndex === 2) return d.imd === undefined
                ? qsTranslate("SDRX","请保留两条稳定主线和两侧 IM3，主线间距至少 8 个频点。")
                : qsTranslate("SDRX","双音 %1 / %2 Hz   ·   左右 IM3 %3 / %4 dBc   ·   合计 %5%")
                    .arg(d.tone1.toFixed(2)).arg(d.tone2.toFixed(2)).arg(d.lower.toFixed(1)).arg(d.upper.toFixed(1)).arg(d.imd.toFixed(5))
            if (instrument.currentIndex === 3) return d.noise === undefined ? "—"
                : qsTranslate("SDRX","平均谱密度 %1 dBFS/Hz，含带内信号。测底噪时请接匹配负载。").arg(d.noise.toFixed(2))
            return ""
        }
    }
    ProbePlot {
        visible: !!root.detail.phaseNoise
        Layout.fillWidth: true; Layout.preferredHeight: 155*Theme.uiScale
        frame: root.detail.phaseNoise || ({})
        unit: "dBc/Hz"; floorDb: -175
    }
    Caption {
        visible: root.ready && instrument.currentIndex === 1
        Layout.fillWidth: true
        text: root.detail.phaseNoise ? qsTranslate("SDRX","横轴为距载波的频偏。相噪取单窗小相位估计，含接收机与时钟贡献。频率精度取决于采样时钟。")
            : qsTranslate("SDRX","相噪估计需要稳定的单载波和足够的双侧频偏范围。")
    }
    Caption {
        Layout.fillWidth: true
        text: root.message || qsTranslate("SDRX","RBW 取 Hann 等效噪声带宽，受 128–16384 点限制。VBW 为线性功率低通的 −3 dB 带宽，0 表示关闭。检波方式用于合并同一显示列的频点。")
    }
}
