import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "localIqControls"
    readonly property int kind: app.sourceIndex
    readonly property bool aor: kind === 7
    readonly property bool plus: kind === 9
    readonly property bool dongle: kind === 8 || kind === 9
    readonly property var options: app.frontendOptions
    readonly property var deviceInputs: options.inputs || []
    readonly property bool stopped: !app.running
    spacing: 8

    function ratesLabel(rate) { return (rate / 1000).toFixed(3).replace(/\.?0+$/, "") + " kSa/s" }
    component Caption: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
    }
    component Flag: CheckBox {
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        palette.windowText: Theme.text
        padding: 0
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: !root.aor
        Caption { text: root.dongle ? qsTranslate("SDRX", "FUNcube 双声道端点") : qsTranslate("SDRX", "立体声输入设备") }
        RowLayout {
            Layout.fillWidth: true; enabled: root.stopped
            SelectField {
                objectName: "audioIqInputSelector"
                Layout.fillWidth: true; Layout.minimumWidth: 80
                property int selected: root.options.inputId ? root.deviceInputs.findIndex(item => item.id === root.options.inputId) + 1 : 0
                model: [root.dongle ? qsTranslate("SDRX", "自动匹配") : qsTranslate("SDRX", "系统默认")].concat(root.deviceInputs.map(item => item.label))
                currentIndex: selected
                displayText: selected === 0 && root.options.inputId ? qsTranslate("SDRX", "保存的输入已断开") : currentText
                onActivated: app.setFrontendOption("inputId", index === 0 ? "" : root.deviceInputs[index - 1].id)
            }
            FlatButton { label: qsTranslate("SDRX", "刷新"); compact: true; onClicked: app.refreshFrontend() }
        }
        Caption { text: qsTranslate("SDRX", "I/Q 采样率") }
        SelectField {
            objectName: "audioIqRateInput"
            Layout.fillWidth: true
            readonly property var rates: root.dongle ? [root.plus ? 192000 : 96000] : [44100, 48000, 88200, 96000, 176400, 192000]
            model: rates.map(rate => root.ratesLabel(rate))
            currentIndex: rates.indexOf(root.options.rate ?? rates[0])
            enabled: root.stopped && !root.dongle
            onActivated: app.setFrontendOption("rate", rates[index])
        }
        Flag {
            objectName: "audioIqSwapInput"
            text: qsTranslate("SDRX", "交换 I / Q 声道"); enabled: root.stopped
            checked: root.options.swap ?? false
            onToggled: app.setFrontendOption("swap", checked)
        }
        Caption { visible: !root.dongle; text: qsTranslate("SDRX", "左声道 I、右声道 Q。系统录音设备需使用双声道，并匹配所选采样率。") }
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.dongle
            enabled: root.stopped
            Caption { text: qsTranslate("SDRX", "射频前端 · USB HID") }
            SelectField {
                objectName: "funcubeProGainInput"
                Layout.fillWidth: true
                visible: !root.plus
                readonly property var codes: [0, 1, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14]
                model: ["−5", "−2.5", "0", "2.5", "5", "7.5", "10", "12.5", "15", "17.5", "20", "25", "30"].map(db => "LNA  " + db + " dB")
                currentIndex: codes.indexOf(root.options.lna ?? 8)
                onActivated: app.setFrontendOption("lna", codes[index])
            }
            Flag {
                objectName: "funcubePlusLnaInput"
                visible: root.plus; text: qsTranslate("SDRX", "启用 LNA"); checked: root.options.lna === 1
                onToggled: app.setFrontendOption("lna", checked ? 1 : 0)
            }
            Flag { text: qsTranslate("SDRX", "混频器增益"); checked: root.options.mixer ?? false; onToggled: app.setFrontendOption("mixer", checked) }
            LabeledSlider {
                objectName: "funcubePlusIfGainInput"
                Layout.fillWidth: true; visible: root.plus
                from: 0; to: 59; stepSize: 1; label: qsTranslate("SDRX", "中频增益"); value: root.options.ifGain ?? 0
                valueText: value + " dB"; commitOnRelease: true
                onMoved: app.setFrontendOption("ifGain", value)
            }
            Flag {
                text: qsTranslate("SDRX", "Bias-T 天线供电"); visible: root.plus; checked: root.options.biasTee ?? false
                onToggled: app.setFrontendOption("biasTee", checked)
            }
            RowLayout {
                Layout.fillWidth: true
                Caption { text: qsTranslate("SDRX", "校正 (ppm)") }
                NumberField { Layout.preferredWidth: 98 * Theme.uiScale; from: -200; to: 200; value: root.options.ppm ?? 0; onValueModified: app.setFrontendOption("ppm", value) }
            }
        }
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.aor
        enabled: root.stopped
        Caption { text: qsTranslate("SDRX", "控制串口（0 为自动检测）") }
        RowLayout {
            Layout.fillWidth: true
            NumberField {
                objectName: "aorSerialPortInput"
                Layout.fillWidth: true; from: 0; to: 256
                value: root.options.serialPort ?? 0
                onValueModified: app.setFrontendOption("serialPort", value)
            }
            FlatButton { objectName: "aorProbeButton"; label: qsTranslate("SDRX", "检测设备"); compact: true; onClicked: app.refreshFrontend() }
        }
        Caption {
            color: root.options.model ? Theme.accent : Theme.textMuted
            text: root.options.model || qsTranslate("SDRX", "检测后列出接收机支持的采样率、天线与衰减。")
        }
        Caption { text: qsTranslate("SDRX", "采样率") }
        SelectField {
            objectName: "aorRateInput"
            Layout.fillWidth: true
            property var rates: [0].concat(root.options.rates || [])
            model: rates.map(rate => rate === 0 ? qsTranslate("SDRX", "设备默认") : root.ratesLabel(rate))
            currentIndex: rates.indexOf(root.options.rate ?? 0)
            enabled: rates.length > 1
            onActivated: app.setFrontendOption("rate", rates[index])
        }
        Caption {
            readonly property real span: app.receiveReady ? app.sampleRate : (root.options.rate || (root.options.rates || [])[0] || 0)
            visible: span > 0
            text: qsTranslate("SDRX", "IQ 采样跨度 ") + root.ratesLabel(span)
        }
        Caption { text: qsTranslate("SDRX", "天线") }
        SelectField {
            objectName: "aorAntennaInput"
            Layout.fillWidth: true
            property var antennas: [-1].concat(root.options.antennas || [])
            model: antennas.map(a => a < 0 ? qsTranslate("SDRX", "设备默认") : a === 0 ? qsTranslate("SDRX", "自动") : qsTranslate("SDRX", "天线 ") + a)
            currentIndex: antennas.indexOf(root.options.antenna ?? -1); enabled: antennas.length > 1
            onActivated: app.setFrontendOption("antenna", antennas[index])
        }
        Caption { text: qsTranslate("SDRX", "前置放大 / 衰减") }
        SelectField {
            objectName: "aorAttenuationInput"
            Layout.fillWidth: true
            property var modes: [-1].concat(root.options.attenuators || [])
            property var labels: [qsTranslate("SDRX", "前置放大"), "0 dB", "−10 dB", "−20 dB", qsTranslate("SDRX", "自动")]
            model: modes.map(mode => mode < 0 ? qsTranslate("SDRX", "设备默认") : labels[mode])
            currentIndex: modes.indexOf(root.options.attenuator ?? -1); enabled: modes.length > 1
            onActivated: app.setFrontendOption("attenuator", modes[index])
        }
        Caption { text: qsTranslate("SDRX", "变频器偏移 · Hz（0 关闭）") }
        NumberField {
            objectName: "aorFrequencyShiftInput"
            Layout.fillWidth: true; from: -2000000000; to: 2000000000; stepSize: 1000
            value: root.options.frequencyShiftHz ?? 0
            Accessible.name: qsTranslate("SDRX", "AOR 变频器偏移（Hz）")
            onValueModified: if (!app.setFrontendOption("frequencyShiftHz", value))
                                 value = Qt.binding(() => root.options.frequencyShiftHz ?? 0)
        }
    }
    Caption { visible: text.length > 0; text: root.options.detail || app.frontendStatus.error || "" }
}
