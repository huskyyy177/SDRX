import QtQuick
import QtQuick.Controls
import SDRX 1.0

ComboBox {
    id: control
    implicitContentWidthPolicy: ComboBox.WidestText
    // The Basic style also pads its inner TextField. TextMetrics updates when
    // either the selected text or the font changes, including live UI scaling.
    readonly property real textInsets: contentItem ? (contentItem.leftPadding || 0) + (contentItem.rightPadding || 0) : 0
    TextMetrics { id: selectedText; font: control.font; text: control.displayText }
    ToolTip.visible: hovered && !popup.visible && contentItem && selectedText.advanceWidth > contentItem.width - textInsets
    ToolTip.text: displayText
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            leftPadding + rightPadding + textInsets + Math.ceil(Math.max(implicitContentWidth, selectedText.advanceWidth)) + 2)
    readonly property int optionHeight: Math.max(Math.round(32 * Theme.uiScale), Math.ceil(selectedText.height) + 8)
    implicitHeight: Math.max(Math.round(36 * Theme.uiScale), optionHeight)
    font.family: Theme.fontSans
    font.pixelSize: Theme.bodySize
    leftPadding: 10
    rightPadding: 28
    palette.text: Theme.text
    palette.buttonText: Theme.text
    palette.highlight: Theme.accentSoft
    palette.highlightedText: Theme.accent
    background: Rectangle {
        radius: 6
        color: control.hovered || control.activeFocus ? Theme.surfaceAlt : Theme.bg
        border.width: 1
        border.color: control.activeFocus ? Theme.accent : Theme.border
    }
    delegate: ItemDelegate {
        required property int index
        width: ListView.view.width - (choiceBar.visible ? choiceBar.width : 0)
        height: control.optionHeight
        text: control.textAt(index)
        font: control.font
        highlighted: control.highlightedIndex === index
        hoverEnabled: true
        contentItem: Text {
            text: parent.text
            font: control.font
            color: parent.highlighted ? Theme.accent : Theme.text
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            textFormat: Text.PlainText
        }
        background: Rectangle { color: parent.highlighted || parent.hovered ? Theme.accentSoft : Theme.surface }
    }
    popup: Popup {
        id: choices
        property bool above: false
        property real room: 0
        readonly property real listHeight: Math.min(control.count, 8) * control.optionHeight + 2 * padding
        width: control.width
        height: Math.min(listHeight, room)
        y: above ? -height : control.height
        margins: 4
        padding: 1
        modal: true
        dim: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onAboutToShow: {
            const overlay = control.Overlay.overlay
            const top = control.mapToItem(overlay, 0, 0).y
            const before = Math.max(0, top - margins)
            const after = Math.max(0, overlay.height - top - control.height - margins)
            above = listHeight > after && before > after
            room = above ? before : after
        }
        onOpened: options.positionViewAtIndex(control.currentIndex, ListView.Contain)
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: 4 }
        contentItem: ListView {
            id: options
            clip: true
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar {
                id: choiceBar
                objectName: control.objectName + "ScrollBar"
                parent: options
                anchors.right: options.right
                anchors.top: options.top
                anchors.bottom: options.bottom
                policy: options.contentHeight > options.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                interactive: true
                width: Math.round(16 * Theme.uiScale)
            }
        }
    }
    indicator: Canvas {
        width: Math.round(12 * Theme.uiScale); height: Math.round(8 * Theme.uiScale)
        x: control.width - width - 9; y: (control.height - height) / 2
        property color ink: control.enabled ? Theme.textMuted : Theme.border
        onInkChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.strokeStyle = ink; ctx.lineWidth = 1.6 * Theme.uiScale; ctx.lineJoin = "round"
            ctx.beginPath(); ctx.moveTo(1, 1); ctx.lineTo(width / 2, height - 2); ctx.lineTo(width - 1, 1); ctx.stroke()
        }
    }
}
