import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Dialog {
    id: control
    objectName: "rawFileDialog"
    property url sourceUrl
    property string validationMessage: ""
    anchors.centerIn: Overlay.overlay
    width: Math.min(560 * Theme.uiScale, Overlay.overlay.width - 48)
    modal: true
    focus: true
    padding: 24
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.color: Theme.border }
    contentItem: ColumnLayout {
        spacing: 15
        Text { text: qsTranslate("SDRX", "RAW IQ 参数"); color: Theme.text; font.pixelSize: Theme.headingSize; font.weight: Font.DemiBold }
        Text { Layout.fillWidth: true; text: control.sourceUrl.toString().split('/').pop(); color: Theme.textMuted; font.pixelSize: Theme.smallSize; elide: Text.ElideMiddle }
        GridLayout {
            columns: 2
            Layout.fillWidth: true
            columnSpacing: 16; rowSpacing: 12
            Text { text: qsTranslate("SDRX", "采样率"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
            InputField { id: sampleRate; objectName: "rawSampleRateInput"; Layout.fillWidth: true; placeholderText: "2.4 MSa/s" }
            Text { text: qsTranslate("SDRX", "中心频率"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
            InputField { id: center; objectName: "rawCenterInput"; Layout.fillWidth: true; placeholderText: "100 MHz" }
            Text { text: qsTranslate("SDRX", "样本格式"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
            SelectField {
                id: format
                objectName: "rawFormatInput"
                Layout.fillWidth: true
                property var formats: app.rawFormats
                model: formats
            }
        }
        Text { Layout.fillWidth: true; text: qsTranslate("SDRX", "交错 I/Q · 无文件头"); color: Theme.textMuted; font.pixelSize: Theme.smallSize }
        Text { Layout.fillWidth: true; visible: text.length > 0; text: control.validationMessage; color: Theme.danger; font.pixelSize: Theme.bodySize; wrapMode: Text.WordWrap }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            FlatButton { label: qsTranslate("SDRX", "取消"); onClicked: control.close() }
            FlatButton { label: qsTranslate("SDRX", "打开"); primary: true; onClicked: control.applyInput() }
        }
    }
    function applyInput() {
        validationMessage = ""
        if (app.loadRawFileText(sourceUrl, sampleRate.text, center.text, format.formats[format.currentIndex])) close()
    }
    Connections { target: app; function onErrorOccurred(message) { if (control.visible) control.validationMessage = message } }
    onOpened: {
        validationMessage = ""
        sampleRate.text = (app.settings['source.raw_sample_rate'] || app.requestedSampleRate).toFixed(0) + " Hz"
        center.text = app.formatFrequency(app.settings['source.raw_center_frequency'] || app.centerFrequency)
        format.currentIndex = Math.max(0, format.formats.indexOf(app.settings['source.raw_format'] || 'cf32_le'))
    }
}
