import QtQuick
import QtQuick.Controls
import SDRX 1.0

AbstractButton {
    id: root
    property string label: ""
    property bool primary: false
    property bool ghost: false
    property bool compact: false
    property color accentColor: Theme.accent
    property string hint: ""
    text: label
    implicitHeight: Math.round((compact ? 32 : 38) * Theme.uiScale)
    implicitWidth: labelItem.implicitWidth + (compact ? 22 : 28)
    opacity: enabled ? 1.0 : 0.4
    hoverEnabled: true
    padding: 0
    ToolTip.visible: hovered && hint.length > 0
    ToolTip.text: hint
    ToolTip.delay: 650
    background: Rectangle {
        radius: 6
        color: root.primary ? (root.down ? Qt.darker(root.accentColor, 1.18) : root.accentColor)
                            : (root.checked ? Qt.tint(Theme.surface, Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.18)) : (root.hovered ? Theme.surfaceAlt : (root.ghost ? "transparent" : Theme.surface)))
        border.width: root.primary || (root.ghost && !root.hovered && !root.activeFocus) ? 0 : 1
        border.color: root.activeFocus || root.checked ? root.accentColor : Theme.border
        Behavior on color { ColorAnimation { duration: 100 } }
    }
    contentItem: Text {
        id: labelItem
        text: root.label
        color: root.primary ? Theme.textOn(root.accentColor) : (root.checked ? root.accentColor : Theme.text)
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        elide: Text.ElideRight
        font.weight: root.primary || root.checked ? Font.DemiBold : Font.Normal
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
}

