import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Item {
    id: root
    property var model: []
    property int currentIndex: 0
    signal activated(int index)
    implicitHeight: 38 * Theme.uiScale
    implicitWidth: row.implicitWidth
    RowLayout {
        id: row
        anchors.fill: parent
        spacing: 4
        Repeater {
            model: root.model
            delegate: AbstractButton {
                id: segment
                required property int index
                required property var modelData
                objectName: root.objectName ? root.objectName + index : ""
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: segmentText.implicitWidth + 18
                hoverEnabled: true
                onClicked: root.activated(index)
                background: Rectangle {
                    radius: 6
                    color: segment.index === root.currentIndex ? Theme.accentSoft : (segment.hovered ? Theme.surfaceAlt : Theme.bg)
                    border.width: segment.activeFocus ? 1 : 0
                    border.color: Theme.accent
                }
                contentItem: Text {
                    id: segmentText
                    text: segment.modelData
                    color: segment.index === root.currentIndex ? Theme.accent : Theme.textMuted
                    font.family: Theme.fontSans
                    font.pixelSize: Theme.bodySize
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}

