import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Dialog {
    id: control
    objectName: "frequencyDialog"
    property bool editCenter: false
    property string validationMessage: ""
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    width: Math.min(480 * Theme.uiScale, Overlay.overlay.width - 48)
    padding: 20
    anchors.centerIn: Overlay.overlay
    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.width: 1; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 12
        Text { text: control.editCenter ? qsTranslate("SDRX", "采样中心") : qsTranslate("SDRX", "接收频率"); color: Theme.text; font.pixelSize: Theme.headingSize + 2; font.weight: Font.DemiBold }
        Text {
            Layout.fillWidth: true
            text: (control.editCenter && (app.sourceIndex === 1 || app.sourceId === "audio_iq") ? qsTranslate("SDRX", "这个操作只改变频率标定。") + " " : "")
                  + qsTranslate("SDRX", "支持 Hz / kHz / MHz / GHz。无单位时，小于 10000 按 MHz，其余按 Hz。小数请用点。")
            color: Theme.textMuted; font.pixelSize: Theme.bodySize; wrapMode: Text.WordWrap
        }
        InputField {
            id: input
            objectName: "frequencyInput"
            Layout.fillWidth: true
            Layout.preferredHeight: 48 * Theme.uiScale
            color: Theme.accent
            font.family: Theme.fontMono; font.pixelSize: 24 * Theme.uiScale
            selectByMouse: true
            selectionColor: Theme.accentSoft
            onAccepted: control.applyInput()
            onTextEdited: control.validationMessage = ""
        }
        Text {
            objectName: "frequencyPreview"
            Layout.fillWidth: true
            readonly property string parsed: app.frequencyPreview(input.text, false)
            text: parsed || qsTranslate("SDRX", "请检查数值、分组和单位")
            color: parsed ? Theme.accent : Theme.warning
            font.pixelSize: Theme.bodySize
        }
        Text { Layout.fillWidth: true; text: qsTranslate("SDRX", "中心 ") + app.formatFrequency(app.centerFrequency) + qsTranslate("SDRX", "  ·  偏移 ") + app.formatFrequency(app.tunedOffset); color: Theme.textMuted; font.pixelSize: Theme.smallSize; wrapMode: Text.WordWrap }
        Text { Layout.fillWidth: true; text: control.validationMessage; color: Theme.danger; font.pixelSize: Theme.bodySize; wrapMode: Text.WordWrap; visible: text.length > 0 }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            FlatButton { label: qsTranslate("SDRX", "取消"); onClicked: control.close() }
            FlatButton { label: qsTranslate("SDRX", "应用频率"); primary: true; onClicked: control.applyInput() }
        }
    }
    function applyInput() {
        var ok = control.editCenter ? app.applyCenterFrequency(input.text) : app.applyTunedFrequency(input.text)
        if (ok) control.close()
        else control.validationMessage = qsTranslate("SDRX", "频率无效或超出当前信号源可调范围，请检查单位和输入。")
    }
    onOpened: {
        control.validationMessage = ""
        input.text = ((control.editCenter ? app.centerFrequency : app.activeFrequency) / 1000000).toFixed(6) + " MHz"
        input.forceActiveFocus()
        input.selectAll()
    }
}


