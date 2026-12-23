import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "pluginList"
    readonly property var inventory: visible ? app.pluginCatalog : []
    spacing: 9
    Text {
        Layout.fillWidth: true; wrapMode: Text.Wrap
        text: app.pluginScanBusy ? qsTranslate("SDRX", "正在检查插件及依赖…")
            : app.running ? qsTranslate("SDRX", "停止接收后可单独启用或禁用插件。")
            : qsTranslate("SDRX", "原生插件在独立进程中运行。停用解调插件前，请先切换使用它的通道。")
        color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize
    }
    ListView {
        Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 8
        model: root.inventory.length
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            id: card
            required property int index
            readonly property var info: root.inventory[index] || ({})
            width: ListView.view.width - 14
            height: body.implicitHeight + 24
            color: Theme.surface; radius: 8
            border.color: Theme.border
            ColumnLayout {
                id: body
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                spacing: 4
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: card.info.name || card.info.file || ""
                        textFormat: Text.PlainText; elide: Text.ElideRight
                        color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize; font.weight: Font.DemiBold
                    }
                    FlatButton {
                        objectName: "togglePlugin" + card.index
                        enabled: !app.running && !app.pluginScanBusy && !card.info.inUse
                        label: card.info.inUse ? qsTranslate("SDRX", "正在使用") : card.info.enabled ? qsTranslate("SDRX", "停用") : qsTranslate("SDRX", "启用")
                        compact: true; ghost: !!card.info.enabled
                        onClicked: app.setPluginEnabled(card.info.file, !card.info.enabled)
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: [card.info.file, card.info.abi ? "x64 · ABI " + card.info.abi : "", card.info.roles, card.info.state].filter(Boolean).join("   /   ")
                    textFormat: Text.PlainText; wrapMode: Text.Wrap
                    color: Theme.accent; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
                }
                Text {
                    Layout.fillWidth: true; visible: !!card.info.abi; wrapMode: Text.Wrap
                    text: qsTranslate("SDRX", "峰值 %1 ms    超时 %2    旁路 %3    丢块 %4").arg(Number(card.info.peakMs || 0).toFixed(3)).arg(card.info.timeouts || 0).arg(card.info.bypasses || 0).arg(card.info.drops || 0)
                    color: Theme.textMuted; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
                }
            }
        }
    }
}
