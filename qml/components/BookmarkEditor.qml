import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Dialog {
    id: root
    objectName: "bookmarkDialog"
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    width: Math.min(500 * Theme.uiScale, parent.width - 36)
    padding: 18
    property int editingIndex: -1

    function editEntry(index) {
        editingIndex = index
        const item = index >= 0 ? app.bookmarks[index] : null
        caption.text = item ? item.name : app.formatFrequency(app.activeFrequency)
        groupName.text = item ? item.group : ""
        frequency.text = String(item ? item.frequency : app.activeFrequency) + " Hz"
        offset.text = String(item ? item.offsetHz : 0)
        bandwidth.text = String(item ? item.bandwidth : app.activeBandwidth)
        mode.currentIndex = item ? app.demodModes.indexOf(item.mode) : app.activeMode
        favorite.checked = item ? item.favorite : true
        spectrum.checked = item ? item.showOnSpectrum : true
        open()
    }
    function save() {
        if (app.saveBookmark(editingIndex, caption.text, groupName.text, frequency.text, offset.text,
                             mode.currentText, bandwidth.text, favorite.checked, spectrum.checked)) close()
    }
    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.color: Theme.border }
    onOpened: { caption.forceActiveFocus(); caption.selectAll() }
    contentItem: ColumnLayout {
        spacing: 10
        Text {
            text: root.editingIndex < 0 ? qsTranslate("SDRX", "新增频率") : qsTranslate("SDRX", "编辑频率")
            color: Theme.text; font.pixelSize: Theme.headingSize + 2; font.weight: Font.DemiBold
        }
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 14; rowSpacing: 7
            FieldLabel { text: qsTranslate("SDRX", "名称") }
            InputField { id: caption; objectName: "bookmarkName"; Layout.fillWidth: true; maximumLength: 120; Accessible.name: qsTranslate("SDRX", "名称"); onAccepted: root.save() }
            FieldLabel { text: qsTranslate("SDRX", "分组") }
            InputField { id: groupName; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "留空为未分组"); maximumLength: 80; Accessible.name: qsTranslate("SDRX", "分组") }
            FieldLabel { text: qsTranslate("SDRX", "频率") }
            InputField { id: frequency; Layout.fillWidth: true; font.family: Theme.fontMono; Accessible.name: qsTranslate("SDRX", "频率") }
            FieldLabel { text: qsTranslate("SDRX", "调谐偏移 (Hz)") }
            InputField { id: offset; Layout.fillWidth: true; font.family: Theme.fontMono; Accessible.name: qsTranslate("SDRX", "调谐偏移 (Hz)"); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "调用时，调谐到频率与偏移之和。") }
            FieldLabel { text: qsTranslate("SDRX", "带宽 (Hz)") }
            InputField { id: bandwidth; Layout.fillWidth: true; font.family: Theme.fontMono; Accessible.name: qsTranslate("SDRX", "带宽 (Hz)") }
            FieldLabel { text: qsTranslate("SDRX", "模式") }
            SelectField { id: mode; Layout.fillWidth: true; model: app.demodModes; Accessible.name: qsTranslate("SDRX", "解调模式") }
        }
        RowLayout {
            Layout.fillWidth: true
            CheckBox { id: favorite; text: qsTranslate("SDRX", "收藏") }
            CheckBox { id: spectrum; text: qsTranslate("SDRX", "在频谱上显示") }
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            FlatButton { label: qsTranslate("SDRX", "取消"); onClicked: root.close() }
            FlatButton { objectName: "saveBookmarkButton"; label: qsTranslate("SDRX", "保存"); primary: true; onClicked: root.save() }
        }
    }
    component FieldLabel: Text { color: Theme.textMuted; font.pixelSize: Theme.bodySize }
}
