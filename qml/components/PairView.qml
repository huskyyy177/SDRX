// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "pairView"
    spacing: 9
    property url recording
    property url splitter
    property string message: ""
    property int index: -1
    readonly property var series: analysis.result
    readonly property bool ready: !!series.primary
    readonly property bool steerable: !!series.sum
    readonly property var point: ready && index>=0 && series.windows ? analysis.at(index) : ({})
    readonly property var choices: ["RX A","RX B",qsTranslate("SDRX","交叉谱幅度")].concat(
        steerable ? [qsTranslate("SDRX","和波束"),qsTranslate("SDRX","差波束")] : [])
    function refresh() {
        message = ""
        index = -1
        trace.currentIndex = 2
        if (recording.toString()) analysis.load(recording,splitter)
    }
    function steer() {
        analysis.steer(spacingMm.value,angle.value)
        if (trace.currentIndex < 0 || trace.currentIndex>=choices.length) trace.currentIndex = 2
    }
    function fileName(url) { return decodeURIComponent(url.toString().split("/").pop()) }
    function pick(plot,x) {
        if (!ready) return
        const part=Math.min(1,Math.max(0,(x-52)/Math.max(1,plot.width-70)))
        index=Math.round((series.primary.length-1)*part)
    }
    component Note: Text {
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }
    PairAnalyzer {
        id: analysis
        objectName: "pairAnalysis"
        onChanged: if (result.primary && root.index<0) root.index=result.peak
    }
    FileDialog {
        id: openFile
        property bool calibration: false
        fileMode: FileDialog.OpenFile
        nameFilters: ["SigMF (*.sigmf-meta)"]
        onAccepted: {
            if (calibration) root.splitter=selectedFile
            else root.recording=selectedFile
            root.refresh()
        }
    }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        nameFilters: ["CSV (*.csv)"]
        defaultSuffix: "csv"
        onAccepted: root.message=analysis.exportCsv(selectedFile) ?
            qsTranslate("SDRX","已导出分析结果") : qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    RowLayout {
        Layout.fillWidth: true
        enabled: !analysis.busy
        FlatButton {
            primary: true
            label: qsTranslate("SDRX","打开双 RX 录制")
            onClicked: { openFile.calibration=false; openFile.open() }
        }
        Note {
            Layout.fillWidth: true
            wrapMode: Text.NoWrap; elide: Text.ElideMiddle
            text: root.recording.toString() ? root.fileName(root.recording) : "SigMF · CF32 LE · 2 × 65536"
        }
        FlatButton { label: "CSV"; enabled: root.ready; onClicked: save.open() }
    }
    RowLayout {
        Layout.fillWidth: true
        enabled: !analysis.busy
        FlatButton {
            label: qsTranslate("SDRX","选择分路标定")
            onClicked: { openFile.calibration=true; openFile.open() }
        }
        Note {
            Layout.fillWidth: true
            wrapMode: Text.NoWrap; elide: Text.ElideMiddle
            text: root.splitter.toString() ? root.fileName(root.splitter) : qsTranslate("SDRX","未标定 · 仅显示原始双路与交叉谱")
        }
        FlatButton {
            visible: !!root.splitter.toString()
            label: qsTranslate("SDRX","移除标定")
            onClicked: { root.splitter=""; root.refresh() }
        }
    }
    Note {
        Layout.fillWidth: true
        visible: !!text
        color: analysis.error ? Theme.danger : Theme.accent
        text: analysis.busy ? qsTranslate("SDRX","正在计算双路交叉谱…") : analysis.error || root.message
    }
    Note {
        Layout.fillWidth: true
        text: qsTranslate("SDRX","使用同一时钟的双通道采集。用宽带分路信号另录一次标定，保持硬件、通道顺序、时钟、增益和中心频率不变。重新调谐或重启硬件后请重新标定。")
    }
    Note {
        Layout.fillWidth: true
        visible: root.ready
        color: Theme.text
        text: !root.ready ? "" : qsTranslate("SDRX","RX %1 / %2 · 中心 %3 Hz · 采样率 %4 Hz · %5 个 Hann 窗")
            .arg(root.series.first).arg(root.series.second).arg(root.series.center.toFixed(1)).arg(root.series.rate.toFixed(1)).arg(root.series.windows)
    }
    Note {
        Layout.fillWidth: true
        visible: !!root.series.calibrated
        color: Theme.accent
        text: !visible ? "" : qsTranslate("SDRX","标定 B / A · 延迟 %1 样本 · 增益差 %2 dB · 相位差 %3° · 相关度 %4 · 最大相位偏差 %5°")
            .arg(root.series.lag).arg(root.series.gain.toFixed(2)).arg(root.series.phase.toFixed(2))
            .arg(root.series.correlation.toFixed(4)).arg(root.series.spread.toFixed(2))
    }
    Flow {
        Layout.fillWidth: true
        visible: root.ready
        spacing: 10
        SelectField {
            id: trace; objectName: "pairTrace"
            model: root.choices; currentIndex: 2
        }
        RowLayout {
            visible: !!root.series.calibrated
            Note { text: qsTranslate("SDRX","天线间距 mm") }
            NumberField {
                id: spacingMm; objectName: "pairSpacing"
                from: 1; to: 100000; value: 500; stepSize: 10
                implicitWidth: 145*Theme.uiScale
                onValueModified: root.steer()
            }
        }
        RowLayout {
            visible: root.steerable
            Note { text: qsTranslate("SDRX","指向角 °") }
            NumberField {
                id: angle; objectName: "pairAngle"
                from: -90; to: 90; value: 0
                implicitWidth: 108*Theme.uiScale
                onValueModified: root.steer()
            }
        }
        FlatButton { label: qsTranslate("SDRX","主峰"); compact: true; onClicked: root.index = root.series.peak }
    }
    Note {
        Layout.fillWidth: true
        visible: !!root.series.calibrated
        color: root.steerable ? Theme.textMuted : Theme.warning
        text: !root.steerable ? qsTranslate("SDRX","频段含零频或间距达到半波长，无法唯一确定方向，已停用波束合成。") :
            (root.series.direction === undefined ? qsTranslate("SDRX","主峰方向不可用") :
                qsTranslate("SDRX","主峰候选角 %1°").arg(root.series.direction.toFixed(2))) + "   ·   " +
            qsTranslate("SDRX","以阵列法线为 0°，B 较晚收到为正。仅适用于单一远场来波，双阵元有前后歧义。")
    }
    ProbePlot {
        id: powerPlot
        Layout.fillWidth: true
        Layout.preferredHeight: 196*Theme.uiScale
        floorDb: -145
        frame: root.ready ? {firstHz:root.series.firstHz,lastHz:root.series.lastHz,
            trace:[root.series.primary,root.series.secondary,root.series.cross,root.series.sum,root.series.difference][trace.currentIndex]} : ({})
        emptyText: qsTranslate("SDRX","打开 SDRX 同步采集的双通道 .sigmf-meta 文件")
        cursorHz: root.point.frequency===undefined ? NaN : root.point.frequency-root.series.center
        MouseArea {
            anchors.fill: parent; enabled: root.ready; cursorShape: Qt.CrossCursor
            onClicked: mouse => root.pick(powerPlot,mouse.x)
        }
    }
    Note {
        Layout.fillWidth: true
        color: Theme.accent
        font.family: Theme.fontMono
        visible: root.ready
        text: root.point.frequency===undefined ? "" : root.point.frequency.toFixed(1)+" Hz    A "+root.point.a.toFixed(2)+
            " dBFS    B "+root.point.b.toFixed(2)+" dBFS    |Sba| "+root.point.cross.toFixed(2)+" dBFS"
    }
    Note {
        Layout.fillWidth: true
        color: Theme.text
        visible: root.ready
        text: root.point.msc===undefined ? "" : "MSC "+root.point.msc.toFixed(4)+"    ∠ B − A  "+
            (root.point.phase===undefined ? "—" : root.point.phase.toFixed(2)+"°") +
            (root.point.sum!==undefined ? "    Σ "+root.point.sum.toFixed(2)+" dBFS    Δ "+root.point.difference.toFixed(2)+" dBFS" : "")
    }
    ProbePlot {
        id: mscPlot
        Layout.fillWidth: true; Layout.preferredHeight: 144*Theme.uiScale
        visible: root.ready; floorDb: 0; ceilingDb: 100; unit: "MSC %"
        frame: root.ready ? {firstHz:root.series.firstHz,lastHz:root.series.lastHz,trace:root.series.coherence} : ({})
        cursorHz: powerPlot.cursorHz
        MouseArea {
            anchors.fill: parent; cursorShape: Qt.CrossCursor
            onClicked: mouse => root.pick(mscPlot,mouse.x)
        }
    }
    Note {
        Layout.fillWidth: true
        visible: root.ready
        text: qsTranslate("SDRX","点击曲线查看频点。横轴为相对中心频偏，MSC 小于 0.60 时隐藏相位。和、差波束为按频点移相后的平均功率，不改变接收或录制。")
    }
}
