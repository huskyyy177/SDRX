import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "networkIqControls"
    readonly property bool spy: app.sourceId === "spyserver"
    readonly property var options: app.frontendOptions
    readonly property var status: app.frontendStatus
    property string formError: ""
    spacing: 8

    function resetForm() {
        formError = ""
        host.text = options.host ?? ""
        port.text = String(options.port ?? 0)
        rate.text = String(options.rate ?? 0)
    }
    function connectSource() {
        formError = ""
        if (!port.acceptableInput || (!spy && !rate.acceptableInput)) {
            formError = qsTranslate("SDRX", "请检查端口和采样率。")
            return false
        }
        if (!app.setFrontendOption("host", host.text) || !app.setFrontendOption("port", Number(port.text))
                || (!spy && !app.setFrontendOption("rate", Number(rate.text)))) {
            formError = qsTranslate("SDRX", "请检查服务器配置。")
            return false
        }
        app.start()
        return true
    }
    onSpyChanged: Qt.callLater(resetForm)
    Component.onCompleted: resetForm()

    component Caption: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
    }
    Caption { text: qsTranslate("SDRX", "主机 / 端口") }
    RowLayout {
        Layout.fillWidth: true
        enabled: !app.running
        InputField {
            id: host
            objectName: "networkHostInput"
            Layout.fillWidth: true; Layout.minimumWidth: 90
            maximumLength: 255
            Accessible.name: qsTranslate("SDRX", "服务器地址")
            onAccepted: root.connectSource()
        }
        InputField {
            id: port
            objectName: "networkPortInput"
            Layout.preferredWidth: 68 * Theme.uiScale
            font.family: Theme.fontMono
            validator: IntValidator { bottom: 1; top: 65535; locale: "C" }
            Accessible.name: qsTranslate("SDRX", "服务器端口")
            onAccepted: root.connectSource()
        }
    }
    ColumnLayout {
        visible: root.spy
        enabled: !app.running
        Layout.fillWidth: true
        Caption { text: qsTranslate("SDRX", "IQ 编码") }
        SelectField {
            objectName: "spyFormatInput"
            Layout.fillWidth: true
            model: [qsTranslate("SDRX", "8 位无符号"), qsTranslate("SDRX", "16 位整数"), qsTranslate("SDRX", "24 位整数"), qsTranslate("SDRX", "32 位浮点")]
            currentIndex: (root.options.format ?? 2) - 1
            onActivated: app.setFrontendOption("format", index + 1)
        }
        Caption { text: qsTranslate("SDRX", "抽取级别（−1 随服务器）") }
        NumberField {
            objectName: "spyDecimationInput"
            Layout.fillWidth: true; from: -1; to: 16
            value: root.options.decimation ?? -1
            onValueModified: app.setFrontendOption("decimation", value)
        }
        Caption { text: qsTranslate("SDRX", "远端增益档（−1 保持设备值）") }
        NumberField {
            objectName: "spyGainInput"
            Layout.fillWidth: true; from: -1; to: 65535
            value: root.options.gain ?? -1
            onValueModified: app.setFrontendOption("gain", value)
        }
    }
    ColumnLayout {
        visible: !root.spy
        enabled: !app.running
        Layout.fillWidth: true
        Caption { text: qsTranslate("SDRX", "采样率 · Sa/s") }
        RowLayout {
            Layout.fillWidth: true
            InputField {
                id: rate
                objectName: "rfspaceRateInput"
                Layout.fillWidth: true; Layout.minimumWidth: 85
                font.family: Theme.fontMono
                validator: IntValidator { bottom: root.options.minRate ?? 32000; top: root.options.maxRate ?? 2000000; locale: "C" }
                Accessible.name: qsTranslate("SDRX", "RFSPACE 采样率")
                onAccepted: root.connectSource()
            }
            FlatButton {
                id: presets
                label: qsTranslate("SDRX", "常用"); compact: true
                onClicked: ratesMenu.open()
                Menu {
                    id: ratesMenu
                    y: presets.height
                    Repeater {
                        model: [32000, 50000, 100000, 153600, 200000, 245760, 307200, 500000, 614400, 1228800, 1500000, 2000000]
                        delegate: MenuItem {
                            required property int modelData
                            text: (modelData / 1000).toFixed(2).replace(/\.?0+$/, "") + " kSa/s"
                            onTriggered: rate.text = String(modelData)
                        }
                    }
                }
            }
        }
        Caption { text: qsTranslate("SDRX", "IQ 采样位深") }
        SelectField {
            objectName: "rfspaceBitsInput"
            Layout.fillWidth: true
            model: [qsTranslate("SDRX", "16 位"), qsTranslate("SDRX", "24 位")]
            readonly property bool highRate: Number(rate.text) > (root.options.maxRate24 ?? 1333333)
            enabled: !highRate
            currentIndex: highRate || root.options.bits === 16 ? 0 : 1
            onActivated: app.setFrontendOption("bits", index === 0 ? 16 : 24)
        }
        Caption { visible: Number(rate.text) > (root.options.maxRate24 ?? 1333333); text: qsTranslate("SDRX", "高于 1.333 MSa/s 时使用 16 位") }
        Caption { text: qsTranslate("SDRX", "射频衰减") }
        SelectField {
            objectName: "rfspaceAttenuationInput"
            Layout.fillWidth: true
            model: ["0 dB", "−10 dB", "−20 dB", "−30 dB"]
            currentIndex: -(root.options.attenuation ?? 0) / 10
            onActivated: app.setFrontendOption("attenuation", -10 * index)
        }
        Caption { text: qsTranslate("SDRX", "变频器偏移 · Hz（0 关闭）") }
        NumberField {
            objectName: "rfspaceFrequencyShiftInput"
            Layout.fillWidth: true; from: -2000000000; to: 2000000000; stepSize: 1000
            value: root.options.frequencyShiftHz ?? 0
            Accessible.name: qsTranslate("SDRX", "RFSPACE 变频器偏移（Hz）")
            onValueModified: if (!app.setFrontendOption("frequencyShiftHz", value))
                                 value = Qt.binding(() => root.options.frequencyShiftHz ?? 0)
        }
    }
    FlatButton {
        objectName: "networkConnectButton"
        Layout.fillWidth: true
        label: app.running ? (app.receiveReady ? qsTranslate("SDRX", "断开") : qsTranslate("SDRX", "取消连接")) : qsTranslate("SDRX", "连接服务器")
        primary: !app.running
        onClicked: app.running ? app.stop() : root.connectSource()
    }
    Caption {
        color: app.receiveReady ? Theme.accent : Theme.textMuted
        text: app.receiveReady ? [(root.status.model || qsTranslate("SDRX", "服务器")), (root.status.rate / 1000).toFixed(2) + " kSa/s",
               root.spy ? (root.status.canTune ? qsTranslate("SDRX", "允许调谐") : qsTranslate("SDRX", "共享中心频率")) : qsTranslate("SDRX", "丢包 ") + root.status.lostPackets].join(" · ")
             : app.running ? qsTranslate("SDRX", "正在等待服务器 IQ 数据…") : qsTranslate("SDRX", "未连接")
    }
    Caption {
        visible: app.running
        text: root.status.tuneState === "pending" ? qsTranslate("SDRX","调谐待定")
            : (Number(root.status.roundTripMs) >= 0
                ? qsTranslate("SDRX","调谐回读 %1 ms").arg(Number(root.status.roundTripMs).toFixed(1))
                : qsTranslate("SDRX","服务器已报告中心频率"))
                + (root.status.unknownPackets > 0 ? qsTranslate("SDRX"," · %1 个丢包的样本数未知").arg(root.status.unknownPackets) : "")
    }
    Caption {
        visible: root.spy && app.receiveReady
        text: qsTranslate("SDRX", "抽取级 ") + root.status.decimation + qsTranslate("SDRX", "（可选 ") + root.status.minDecimation + "–" + root.status.maxDecimation
              + qsTranslate("SDRX", "） · 增益档上限 ") + root.status.maxGain + " · "
              + (["", qsTranslate("SDRX", "8 位"), qsTranslate("SDRX", "16 位"), qsTranslate("SDRX", "24 位"), qsTranslate("SDRX", "32 位浮点")][root.status.actualFormat] || "")
    }
    Caption {
        visible: text.length > 0
        color: Theme.danger
        text: root.formError || root.status.error || ""
    }
    Caption { visible: !root.spy && !app.running; text: qsTranslate("SDRX", "UDP IQ 使用与服务器端口相同的本机端口。") }
}
