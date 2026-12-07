import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    property string label: ""
    property string valueText: ""
    property real from: 0
    property real to: 100
    property real value: 0
    property real stepSize: 0
    property bool commitOnRelease: false
    signal moved(real value)
    opacity: enabled ? 1 : 0.45
    spacing: 4
    RowLayout {
        Layout.fillWidth: true
        Text { text: root.label; textFormat: Text.PlainText; color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize }
        Item { Layout.fillWidth: true }
        Text { text: root.valueText; color: Theme.text; font.family: /[\u3400-\u9fff]/.test(text) ? Theme.fontSans : Theme.fontMono; renderType: font.family === Theme.fontMono ? Text.NativeRendering : Text.QtRendering; font.pixelSize: Theme.bodySize }
    }
    Slider {
        id: slider
        objectName: root.objectName ? root.objectName + "Slider" : ""
        function boundedValue() { return Math.max(from, Math.min(to, root.value)) }
        Layout.fillWidth: true
        Layout.preferredHeight: 26 * Theme.uiScale
        from: root.from; to: root.to; value: boundedValue(); stepSize: root.stepSize
        onMoved: if (!root.commitOnRelease || !pressed) root.moved(value)
        onPressedChanged: {
            if (root.commitOnRelease && !pressed && Math.abs(value - root.value) > 0.000001) {
                root.moved(value)
                value = Qt.binding(boundedValue)
            }
        }
        background: Rectangle {
            x: slider.leftPadding
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: slider.availableWidth; height: 4; radius: 2
            color: Theme.border
            Rectangle { width: slider.visualPosition * parent.width; height: parent.height; radius: 2; color: Theme.accent }
        }
        handle: Rectangle {
            x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: 13; height: 13; radius: 7
            color: slider.pressed ? Theme.text : Theme.accent
            border.width: slider.activeFocus ? 1 : 0
            border.color: Theme.text
        }
    }
}


