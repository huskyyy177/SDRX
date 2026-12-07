import QtQuick
import QtQuick.Controls
import SDRX 1.0

TextField {
    id: field
    property bool editCenter: false
    property color readoutColor: Theme.text
    readonly property real frequencyHz: editCenter ? app.centerFrequency : app.activeFrequency
    readonly property string digits: Math.round(frequencyHz).toString().padStart(10, "0").replace(/\B(?=(\d{3})+(?!\d))/g, ".")
    readonly property string readout: digits + " Hz"
    // Give all ten decades identical columns, even with a proportional user font.
    readonly property real unitWidth: Math.max(0, Math.min(1.5 * font.pixelSize, (width - leftPadding - rightPadding) / 13.6))
    leftPadding: 5; rightPadding: 5; topPadding: 0; bottomPadding: 0
    selectByMouse: true
    font.family: Theme.fontMono
    renderType: TextInput.NativeRendering
    color: activeFocus ? readoutColor : "transparent"
    selectionColor: Theme.accentSoft
    Accessible.name: editCenter ? qsTranslate("SDRX", "采样中心频率") : qsTranslate("SDRX", "活动通道接收频率")
    Accessible.description: qsTranslate("SDRX", "数位上半格加、下半格减，滚轮逐位调谐。点 Hz 或按 Tab 输入完整频率。")
    ToolTip.visible: hover.hovered && !activeFocus
    ToolTip.delay: 800
    ToolTip.text: qsTranslate("SDRX", "上半格加、下半格减。点 Hz 或右键输入完整频率。")
    HoverHandler { id: hover }
    background: Rectangle {
        color: Theme.bg; radius: 6; border.width: 1
        border.color: field.activeFocus ? Theme.accent : Theme.border
    }
    Binding { target: field; property: "text"; value: field.readout; when: !field.activeFocus; restoreMode: Binding.RestoreNone }
    onActiveFocusChanged: if (activeFocus) {
        text = (frequencyHz / 1e6).toFixed(6) + " MHz"
        selectAll()
    }
    onAccepted: if (editCenter ? app.applyCenterFrequency(text) : app.applyTunedFrequency(text)) focus = false
    Keys.onEscapePressed: focus = false

    function adjustDigit(index, ticks) {
        const places = digits.slice(index + 1).replace(/\./g, "").length
        const hz = Math.max(1, Math.min(9999999999, Math.round(frequencyHz) + ticks * Math.pow(10, places)))
        if (editCenter) app.centerFrequency = hz
        else app.activeFrequency = hz
    }
    Row {
        anchors.centerIn: parent
        height: parent.height
        visible: !field.activeFocus
        Repeater {
            model: field.digits.length + 1
            delegate: Item {
                id: cell
                required property int index
                readonly property bool suffix: index === field.digits.length
                readonly property bool numeric: !suffix && field.digits[index] !== "."
                objectName: field.objectName + "Cell" + index
                width: field.unitWidth * (suffix ? 1.62 : numeric ? 1.06 : 0.46)
                height: parent.height
                Rectangle {
                    anchors.fill: parent; anchors.margins: 1; anchors.topMargin: 3; anchors.bottomMargin: 3; radius: 3
                    visible: cell.numeric; color: Theme.surface
                }
                Rectangle {
                    visible: cell.numeric && hit.containsMouse
                    x: 1; width: cell.width - 2; height: cell.height / 2 - 1
                    y: hit.mouseY < cell.height / 2 ? 1 : cell.height / 2
                    color: Theme.accentSoft; radius: 2
                }
                Text {
                    anchors.fill: parent; text: cell.suffix ? "Hz" : field.digits[cell.index]
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                    font.family: field.font.family; font.weight: field.font.weight
                    font.pixelSize: Math.min(field.font.pixelSize, field.unitWidth * (cell.numeric ? 1.15 : cell.suffix ? 0.82 : 1.0))
                    color: cell.numeric ? field.readoutColor : Theme.textMuted
                    renderType: Text.NativeRendering
                }
                MouseArea {
                    id: hit; anchors.fill: parent; hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: cell.numeric ? Qt.PointingHandCursor : cell.suffix ? Qt.IBeamCursor : Qt.ArrowCursor
                    property real remainder: 0
                    onExited: remainder = 0
                    onPressed: mouse => {
                        if (mouse.button === Qt.RightButton || cell.suffix) field.forceActiveFocus(Qt.MouseFocusReason)
                        else if (cell.numeric) field.adjustDigit(cell.index, mouse.y < height / 2 ? 1 : -1)
                    }
                    onWheel: wheel => {
                        const amount = wheel.angleDelta.y ? wheel.angleDelta.y / 120 : wheel.pixelDelta.y / 32
                        wheel.accepted = cell.numeric && amount !== 0
                        if (!wheel.accepted) return
                        remainder += amount
                        const ticks = Math.trunc(remainder)
                        remainder -= ticks
                        if (ticks) field.adjustDigit(cell.index, ticks)
                    }
                }
            }
        }
    }
}
