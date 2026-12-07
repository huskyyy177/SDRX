import QtQuick
import QtQuick.Controls
import SDRX 1.0

SpinBox {
    id: control
    implicitHeight: Math.round(36 * Theme.uiScale)
    font.family: Theme.fontMono
    font.pixelSize: Theme.bodySize
    editable: true
    opacity: enabled ? 1 : 0.45
    palette.text: Theme.text
    palette.buttonText: Theme.textMuted
    Binding { target: control.contentItem; property: "renderType"; value: TextInput.NativeRendering }
    background: Rectangle {
        color: Theme.bg
        radius: 6
        border.width: 1
        border.color: control.activeFocus ? Theme.accent : Theme.border
    }
    up.indicator: Rectangle {
        x: control.width - width
        width: 27 * Theme.uiScale; height: control.height
        color: control.up.pressed ? Theme.accentSoft : "transparent"
        Text { anchors.centerIn: parent; text: "+"; color: control.enabled && control.value < control.to ? Theme.textMuted : Theme.border; font.pixelSize: 17 }
    }
    down.indicator: Rectangle {
        width: 27 * Theme.uiScale; height: control.height
        color: control.down.pressed ? Theme.accentSoft : "transparent"
        Text { anchors.centerIn: parent; text: "−"; color: control.enabled && control.value > control.from ? Theme.textMuted : Theme.border; font.pixelSize: 17 }
    }
}
