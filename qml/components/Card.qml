import QtQuick
import QtQuick.Controls
import SDRX 1.0

Item {
    id: card
    property string title: ""
    property string subtitle: ""
    property bool collapsible: true
    property bool expanded: true
    property bool compact: false
    default property alias contentData: content.data
    readonly property int inset: compact ? 10 : 12
    readonly property int headerHeight: Math.round((compact ? 32 : 36) * Theme.uiScale)
    implicitHeight: expanded ? content.childrenRect.height + content.y + inset : headerHeight

    Rectangle { anchors.fill: parent; color: Theme.surface; radius: Theme.radius; border.width: 1; border.color: Theme.border }
    AbstractButton {
        id: heading
        width: parent.width; height: card.headerHeight
        text: card.title
        enabled: card.collapsible
        hoverEnabled: true
        focusPolicy: card.collapsible ? Qt.StrongFocus : Qt.NoFocus
        Accessible.name: card.title
        Accessible.description: card.collapsible ? (card.expanded ? qsTranslate("SDRX", "展开，按空格折叠") : qsTranslate("SDRX", "折叠，按空格展开")) : ""
        padding: 0
        onClicked: card.expanded = !card.expanded
        background: Rectangle {
            anchors.fill: parent; anchors.margins: 1
            radius: Theme.radius - 1
            color: heading.hovered && card.collapsible ? Theme.surfaceAlt : "transparent"
            border.width: heading.activeFocus ? 1 : 0
            border.color: Theme.accent
        }
        contentItem: Item {
            Text {
                anchors.left: parent.left; anchors.leftMargin: card.inset
                anchors.right: indicator.left; anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                text: card.title; color: Theme.text; elide: Text.ElideRight
                font.family: Theme.fontSans
                font.pixelSize: card.compact ? Theme.bodySize : Theme.headingSize
                font.weight: Font.DemiBold
            }
            Text {
                id: indicator
                anchors.right: parent.right; anchors.rightMargin: card.inset
                anchors.verticalCenter: parent.verticalCenter
                text: card.collapsible ? (card.expanded ? "−" : "+") : ""
                color: Theme.textMuted; font.pixelSize: Theme.bodySize
            }
        }
    }
    Text {
        id: subtitleText
        x: card.inset; y: card.headerHeight
        width: parent.width - 2 * card.inset
        text: card.subtitle
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        wrapMode: Text.WordWrap
        visible: card.expanded && text.length > 0
    }
    Item {
        id: content
        x: card.inset
        y: subtitleText.visible ? subtitleText.y + subtitleText.height + 7 : card.headerHeight
        width: card.width - 2 * card.inset
        height: childrenRect.height
        visible: card.expanded
    }
}
