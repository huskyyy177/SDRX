import QtQuick
import QtQuick.Controls
import SDRX 1.0

TextField {
    id: control
    implicitHeight: Math.round(36 * Theme.uiScale)
    leftPadding: 10
    rightPadding: 10
    color: Theme.text
    placeholderTextColor: Theme.textMuted
    selectionColor: Theme.accentSoft
    selectedTextColor: Theme.text
    font.family: Theme.fontSans
    font.pixelSize: Theme.bodySize
    renderType: font.family === Theme.fontMono ? TextInput.NativeRendering : TextInput.QtRendering
    selectByMouse: true
    background: Rectangle {
        color: Theme.bg
        radius: 6
        border.width: 1
        border.color: control.activeFocus ? Theme.accent : Theme.border
    }
}
