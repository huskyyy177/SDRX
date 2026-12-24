import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "spectrumDensityView"
    spacing: 9 * Theme.uiScale
    property var frame: ({})
    readonly property bool ready: !!frame.windows
    function update(reset) {
        frame = app.densityMeasurement(visible, threshold.value, mask.value, lifetime.value, reset, separation.value, adjacent.value)
    }
    function db(value) { return value === undefined ? "—" : value.toFixed(1) }
    onVisibleChanged: if (!visible) app.densityMeasurement(false, 0, 0, 1, false)
    Component.onDestruction: if (typeof app !== "undefined" && app) app.densityMeasurement(false, 0, 0, 1, false)
    Timer { interval: 250; repeat: true; running: root.visible; onTriggered: root.update(false) }

    component LabelText: Text {
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        RowLayout {
            LabelText { text: qsTranslate("SDRX","门限 dBFS") }
            NumberField { id: threshold; from: -180; to: 20; value: -50 }
        }
        RowLayout {
            LabelText { text: qsTranslate("SDRX","掩模 dBFS/Hz") }
            NumberField { id: mask; from: -180; to: 20; value: -80 }
        }
        RowLayout {
            LabelText { text: qsTranslate("SDRX","余辉 (秒)") }
            NumberField { id: lifetime; from: 1; to: 120; value: 3 }
        }
        FlatButton { label: qsTranslate("SDRX","重置"); compact: true; onClicked: root.update(true) }
        RowLayout {
            LabelText { text: qsTranslate("SDRX","邻道间距 Hz") }
            NumberField { id: separation; from: 0; to: 50000000; stepSize: 1000; value: 0; implicitWidth: 145*Theme.uiScale }
        }
        RowLayout {
            LabelText { text: qsTranslate("SDRX","邻道带宽 Hz") }
            NumberField { id: adjacent; from: 0; to: 50000000; stepSize: 1000; value: 0; implicitWidth: 145*Theme.uiScale }
        }
    }
    LabelText {
        Layout.fillWidth: true; wrapMode: Text.Wrap
        text: root.ready ? qsTranslate("SDRX","通带 %1 · 宽度 %2 Hz · ENBW %3 Hz").arg(app.formatFrequency(root.frame.bandCenter)).arg(root.frame.width.toFixed(0)).arg(root.frame.enbw.toFixed(2))
            : qsTranslate("SDRX","等待未合并的频谱窗。通带需在接收范围内且至少覆盖一个频点。")
    }
    RowLayout {
        Layout.fillWidth: true; Layout.preferredHeight: 220 * Theme.uiScale
        ColumnLayout {
            Layout.fillHeight: true
            LabelText { text: "+20" }
            Item { Layout.fillHeight: true }
            LabelText { text: "−80" }
            Item { Layout.fillHeight: true }
            LabelText { text: "−180" }
        }
        Rectangle {
            color: "#0a1421"; clip: true
            Layout.fillWidth: true; Layout.fillHeight: true
            Image { anchors.fill: parent; source: root.frame.image || ""; cache: false; smooth: false }
            Item {
                visible: root.ready
                anchors.top: parent.top; anchors.bottom: parent.bottom
                x: root.ready ? parent.width * (0.5+(root.frame.bandCenter-root.frame.center-root.frame.width/2)/root.frame.rate) : 0
                width: root.ready ? Math.max(1,parent.width*root.frame.width/root.frame.rate) : 0
                Rectangle { height: parent.height; width: 1; color: Theme.accent }
                Rectangle { height: parent.height; width: 1; anchors.right: parent.right; color: Theme.accent }
                Rectangle { width: parent.width; height: 2; y: parent.height*(20-mask.value)/200; color: "#ffb45a" }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        LabelText { text: "dBFS/Hz" }
        LabelText { text: root.ready ? app.formatFrequency(root.frame.center-root.frame.rate/2) : "" }
        Item { Layout.fillWidth: true }
        LabelText { text: root.ready ? app.formatFrequency(root.frame.center+root.frame.rate/2) : "" }
    }
    GridLayout {
        visible: root.ready
        Layout.fillWidth: true
        columns: width > 640*Theme.uiScale ? 3 : 2
        rowSpacing: 8; columnSpacing: 10
        Repeater {
            model: !root.ready ? [] : [
                [qsTranslate("SDRX","占用率"), root.db(root.frame.occupancy) + " %"],
                [qsTranslate("SDRX","有效覆盖"), root.db(root.frame.coverage) + " %"],
                [qsTranslate("SDRX","超出掩模"), root.db(root.frame.exceeded) + " %"],
                [qsTranslate("SDRX","通带功率"), root.db(root.frame.power) + " dBFS"],
                ["P50 / P95", root.frame.p50 + " / " + root.frame.p95 + " dBFS"],
                [qsTranslate("SDRX","峰值密度"), root.db(root.frame.peak) + " dBFS/Hz"],
                [qsTranslate("SDRX","下邻道"), root.db(root.frame.lower) + " dBFS"],
                [qsTranslate("SDRX","上邻道"), root.db(root.frame.upper) + " dBFS"],
                ["ACPR ↓ / ↑", root.db(root.frame.lowerRatio)+" / "+root.db(root.frame.upperRatio)+" dBc"],
                ["ACLR ↓ / ↑", (root.frame.lowerRatio===undefined ? "—" : root.db(-root.frame.lowerRatio))+" / "+
                    (root.frame.upperRatio===undefined ? "—" : root.db(-root.frame.upperRatio))+" dB"],
                [qsTranslate("SDRX","有效时长 / 窗数"), root.frame.time.toFixed(2) + " s / " + root.frame.windows]
            ]
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true; spacing: 2
                LabelText { text: modelData[0] }
                LabelText { text: modelData[1]; color: Theme.text; font.family: Theme.fontMono }
            }
        }
    }
    LabelText {
        Layout.fillWidth: true; wrapMode: Text.Wrap
        text: qsTranslate("SDRX","邻道参数为 0 时采用主通带宽度。ACPR 按邻道与主通带的平均功率比计算，ACLR 取反。重叠、越界或不足一个频点时不报告。")
    }
    LabelText {
        Layout.fillWidth: true; wrapMode: Text.Wrap
        text: qsTranslate("SDRX","亮度表示各频率列峰值密度的出现频度。占用率按通带功率计算，橙线标出通带内的密度上限。重叠样本只计一次。")
    }
}
