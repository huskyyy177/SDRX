// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "ofdmView"
    spacing: 9
    readonly property var f: visible && app.probeFrame.ofdm ? app.probeFrame : ({})
    readonly property bool locked: !!f.useful
    readonly property var sizes: [0,32,64,128,256,512,1024,2048,4096]
    readonly property var divisors: [0,4,8,16,32]
    readonly property bool valid: !n.currentIndex || !cp.currentIndex || sizes[n.currentIndex] >= 4*divisors[cp.currentIndex]
    property string status: ""
    function update() {
        status = ""
        app.configureOfdm(sizes[n.currentIndex],divisors[cp.currentIndex],follow.checked ? -1 : lag.value)
    }
    component Note: Text {
        font.family: Theme.fontSans; font.pixelSize: Theme.bodySize; color: Theme.textMuted; wrapMode: Text.Wrap
    }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        nameFilters: ["CSV (*.csv)"]; defaultSuffix: "csv"
        onAccepted: root.status = app.exportInstrument(selectedFile) ? qsTranslate("SDRX","已导出分析结果") :
            qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    Flow {
        Layout.fillWidth: true; spacing: 10
        RowLayout {
            Note { text: "FFT" }
            SelectField {
                id: n; implicitWidth: 110*Theme.uiScale
                model: root.sizes.map(v => v ? "" + v : qsTranslate("SDRX","自动"))
                onActivated: root.update()
            }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","循环前缀") }
            SelectField {
                id: cp; implicitWidth: 110*Theme.uiScale
                model: root.divisors.map(v => v ? "1/" + v : qsTranslate("SDRX","自动"))
                onActivated: root.update()
            }
        }
        FlatButton {
            compact: true; enabled: root.valid && !!root.f.rate; checked: !!root.f.hold
            label: checked ? qsTranslate("SDRX","继续") : qsTranslate("SDRX","冻结")
            onClicked: app.holdInstrument(!root.f.hold)
        }
        FlatButton {
            compact: true; enabled: root.valid && !!root.f.rate; label: "CSV"
            onClicked: { app.holdInstrument(true); save.open() }
        }
    }
    Note {
        Layout.fillWidth: true
        color: root.locked && root.valid ? Theme.accent : Theme.warning
        text: !root.valid ? qsTranslate("SDRX","循环前缀至少需要 4 个样本") :
            !root.f.rate ? qsTranslate("SDRX","等待 32768 个连续的滤波后中频样本") :
            !root.locked ? qsTranslate("SDRX","未发现稳定的循环前缀，可在下方检查循环相关谱。") :
            qsTranslate("SDRX","FFT %1   ·   CP %2   ·   %3 个完整符号   ·   相关系数 %4")
                .arg(root.f.useful).arg(root.f.prefix).arg(root.f.symbols).arg(root.f.correlation.toFixed(4))
    }
    Note {
        visible: root.locked && root.valid
        Layout.fillWidth: true; color: Theme.text
        text: visible ? qsTranslate("SDRX","子载波间隔 %1 Hz   ·   符号率 %2 Bd   ·   分数频偏 %3 Hz   ·   PAPR %4 dB")
            .arg(root.f.spacing.toFixed(3)).arg(root.f.symbolRate.toFixed(3)).arg(root.f.offset.toFixed(3)).arg(root.f.papr.toFixed(1)) : ""
    }
    ProbePlot {
        visible: root.locked && root.valid
        Layout.fillWidth: true; Layout.preferredHeight: 195*Theme.uiScale
        frame: root.f.carriers || ({})
        floorDb: -135
    }
    Note {
        visible: root.locked && root.valid
        Layout.fillWidth: true
        text: qsTranslate("SDRX","已校正分数频偏，显示每个子载波的平均功率。频偏以子载波间隔为模，未估计整数偏移或导频信道响应。")
    }
    Flow {
        Layout.fillWidth: true; spacing: 12
        CheckBox {
            id: follow; checked: true
            text: qsTranslate("SDRX","时延跟随 FFT 长度")
            onClicked: root.update()
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","时延 · 样本") }
            NumberField {
                id: lag; from: 0; to: 4096; enabled: !follow.checked; implicitWidth: 125*Theme.uiScale
                value: follow.checked ? root.f.lag || 0 : 0
                onValueModified: root.update()
            }
        }
    }
    Note {
        Layout.fillWidth: true; color: Theme.text
        text: qsTranslate("SDRX","归一化循环相关谱") + (root.valid && root.f.cycleHz > 0 && root.f.cycleDb > -150 ?
            "    ·    " + root.f.cycleHz.toFixed(2) + " Hz    ·    " + root.f.cycleDb.toFixed(1) + " dB" : "")
    }
    ProbePlot {
        Layout.fillWidth: true; Layout.preferredHeight: 180*Theme.uiScale
        frame: root.valid ? root.f.cyclic || ({}) : ({})
        floorDb: -95; unit: "dB"
    }
    Note {
        Layout.fillWidth: true
        text: root.status || qsTranslate("SDRX","对延迟共轭乘积去均值并加 Hann 窗，取正负循环频率中较强的一侧。时延为 0 时分析功率周期。单个峰不能确定调制方式。")
    }
}
