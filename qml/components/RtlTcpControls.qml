import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "rtlTcpControls"
    spacing: 8
    property string validationMessage: ""

    function resetForm() {
        const config = app.rtlTcpSettings
        hostInput.text = config.host
        portInput.text = String(config.port)
        rateInput.text = String(config.rate)
        gainInput.text = Number(config.gain).toFixed(1)
        ppmInput.text = String(config.ppm)
        tunerAgc.checked = config.tunerAgc
        validationMessage = ""
    }
    function connectSource() {
        if (app.sourceIndex !== 3 || app.running) return false
        validationMessage = ""
        if (!portInput.acceptableInput || !ppmInput.acceptableInput || (!tunerAgc.checked && !gainInput.acceptableInput)) {
            validationMessage = qsTranslate("SDRX", "请检查端口、增益和 PPM。增益小数使用小数点。")
            return false
        }
        const gain = gainInput.acceptableInput ? Number(gainInput.text) : app.rtlTcpSettings.gain
        if (app.configureRtlTcp(hostInput.text, Number(portInput.text), rateInput.text,
                               gain, Number(ppmInput.text), tunerAgc.checked)) {
            resetForm()
            app.start()
            return true
        }
        return false
    }
    Component.onCompleted: resetForm()
    Connections {
        target: app
        function onSourceChanged() {
            if (app.sourceIndex === 3) root.resetForm()
        }
    }

    component Label: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.smallSize
        textFormat: Text.PlainText
        Layout.fillWidth: true
    }
    Label { text: qsTranslate("SDRX", "主机 / 端口") }
    RowLayout {
        Layout.fillWidth: true
        enabled: !app.running
        spacing: 6
        InputField {
            id: hostInput; objectName: "rtlTcpHostInput"
            Layout.fillWidth: true; Layout.minimumWidth: 72
            placeholderText: "localhost"; maximumLength: 255
            Accessible.name: qsTranslate("SDRX", "RTL-TCP 主机")
            onAccepted: root.connectSource()
        }
        InputField {
            id: portInput; objectName: "rtlTcpPortInput"
            Layout.preferredWidth: 68 * Theme.uiScale
            placeholderText: "1234"; font.family: Theme.fontMono
            validator: IntValidator { bottom: 1; top: 65535; locale: "C" }
            Accessible.name: qsTranslate("SDRX", "RTL-TCP 端口")
            onAccepted: root.connectSource()
        }
    }
    Label { text: qsTranslate("SDRX", "采样率 · Sa/s") }
    RowLayout {
        Layout.fillWidth: true
        enabled: !app.running
        spacing: 6
        InputField {
            id: rateInput; objectName: "rtlTcpRateInput"
            Layout.fillWidth: true; Layout.minimumWidth: 98 * Theme.uiScale
            placeholderText: "2400000"; font.family: Theme.fontMono
            Accessible.name: qsTranslate("SDRX", "RTL-TCP 采样率")
            onAccepted: root.connectSource()
        }
        FlatButton {
            id: rateButton
            label: qsTranslate("SDRX", "常用"); compact: true; hint: qsTranslate("SDRX", "选择常用采样率")
            onClicked: ratePresets.open()
            Menu {
                id: ratePresets
                y: rateButton.height
                Repeater {
                    model: [250000, 1024000, 1800000, 2048000, 2400000, 2560000, 3200000]
                    delegate: MenuItem {
                        required property int modelData
                        text: modelData < 1000000 ? modelData / 1000 + " kSa/s" : modelData / 1000000 + " MSa/s"
                        onTriggered: rateInput.text = String(modelData)
                    }
                }
            }
        }
    }
    CheckBox {
        id: tunerAgc
        text: qsTranslate("SDRX", "调谐器自动增益"); enabled: !app.running
        font.pixelSize: Theme.smallSize; padding: 0
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        ColumnLayout {
            enabled: !app.running
            Layout.fillWidth: true; spacing: 4
            Label { text: qsTranslate("SDRX", "增益 · dB") }
            InputField {
                id: gainInput; objectName: "rtlTcpGainInput"
                enabled: !tunerAgc.checked; opacity: enabled ? 1 : 0.5
                Layout.fillWidth: true; Layout.minimumWidth: 72
                font.family: Theme.fontMono
                validator: DoubleValidator { bottom: -20; top: 60; decimals: 1; notation: DoubleValidator.StandardNotation; locale: "C" }
                Accessible.name: qsTranslate("SDRX", "RTL-TCP 手动增益")
                onAccepted: root.connectSource()
            }
        }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 4
            Label { text: qsTranslate("SDRX", "频率校正 · ppm") }
            InputField {
                id: ppmInput
                Layout.fillWidth: true; Layout.minimumWidth: 72
                font.family: Theme.fontMono
                validator: IntValidator { bottom: -200; top: 200; locale: "C" }
                Accessible.name: qsTranslate("SDRX", "RTL-TCP 频率校正")
                onAccepted: { if (!app.running) root.connectSource() }
                onEditingFinished: if (app.running && acceptableInput) app.devicePpm = Number(text)
            }
        }
    }
    FlatButton {
        objectName: "rtlTcpConnectButton"
        Layout.fillWidth: true
        label: app.running ? (app.receiveReady ? qsTranslate("SDRX", "断开连接") : qsTranslate("SDRX", "取消连接")) : qsTranslate("SDRX", "连接服务器")
        primary: !app.running
        onClicked: { if (app.running) app.stop(); else root.connectSource() }
    }
    Label {
        text: root.validationMessage || app.rtlTcpStatus
        color: root.validationMessage ? Theme.danger : app.receiveReady ? Theme.accent : app.running ? Theme.warning : Theme.textMuted
        wrapMode: Text.Wrap
    }
    Label {
        visible: app.running
        text: app.frontendStatus.tuneState === "estimated"
            ? qsTranslate("SDRX","调谐边界为估算值 · 等待 %1 ms").arg(Math.round(app.frontendStatus.settleMs))
            : qsTranslate("SDRX","调谐待定")
        wrapMode: Text.WordWrap
    }
    Label { text: qsTranslate("SDRX", "连接标准 rtl_tcp 服务。网络流未加密，建议仅在可信网络内使用。"); wrapMode: Text.WordWrap }
}
