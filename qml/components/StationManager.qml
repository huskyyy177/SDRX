import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Dialog {
    id: root
    objectName: "stationManager"
    title: qsTranslate("SDRX", "频率管理器")
    modal: true
    anchors.centerIn: parent
    width: Math.min(810 * Theme.uiScale, parent.width - 40)
    height: Math.min(468 * Theme.uiScale, parent.height - 52)
    padding: 15
    signal importRequested()
    signal exportRequested()
    signal editRequested(int index)
    readonly property var groups: {
        const names = []
        for (const item of app.bookmarks)
            if (item.group && !names.includes(item.group)) names.push(item.group)
        return [qsTranslate("SDRX", "全部分组"), qsTranslate("SDRX", "收藏"), qsTranslate("SDRX", "未分组")].concat(names.sort())
    }

    readonly property var stations: {
        const query = search.text.trim().toLowerCase()
        return app.bookmarks.map((station, i) => ({ station: station, sourceIndex: i })).filter(entry => {
            const station = entry.station
            const group = groupFilter.currentIndex
            if ((group === 1 && !station.favorite) || (group === 2 && station.group !== "")
                || (group > 2 && station.group !== groupFilter.currentText)) return false
            const tuned = station.frequency + station.offsetHz
            return !query || station.name.toLowerCase().includes(query) || station.group.toLowerCase().includes(query)
                || app.formatFrequency(tuned).toLowerCase().includes(query)
                || String(tuned).includes(query) || station.mode.toLowerCase().includes(query)
        })
    }
    onOpened: {
        search.clear()
        search.forceActiveFocus()
    }
    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.color: Theme.border }
    header: Label {
        padding: 15
        text: root.title
        color: Theme.text; font.pixelSize: Theme.headingSize; font.weight: Font.DemiBold
    }
    contentItem: ColumnLayout {
        spacing: 9
        RowLayout {
            Layout.fillWidth: true
            SelectField {
                id: groupFilter
                objectName: "stationGroupFilter"
                Layout.preferredWidth: 144 * Theme.uiScale
                model: root.groups
                Accessible.name: qsTranslate("SDRX", "分组筛选")
            }
            InputField {
                id: search
                objectName: "stationSearchInput"
                Layout.fillWidth: true
                placeholderText: qsTranslate("SDRX", "搜索名称、分组、频率或模式")
                Accessible.name: placeholderText
                onAccepted: {
                    if (root.stations.length === 1) app.recallBookmark(root.stations[0].sourceIndex)
                }
            }
            FlatButton { compact: true; label: qsTranslate("SDRX", "导入…"); onClicked: root.importRequested() }
            FlatButton { compact: true; label: qsTranslate("SDRX", "导出…"); enabled: app.bookmarks.length > 0; onClicked: root.exportRequested() }
        }
        Rectangle {
            Layout.fillWidth: true; Layout.fillHeight: true
            color: Theme.bg; border.color: Theme.border; radius: 6
            ListView {
                id: stationList
                objectName: "stationList"
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: root.stations
                delegate: RowLayout {
                    required property var modelData
                    width: stationList.width - 15
                    height: 42 * Theme.uiScale
                    spacing: 3
                    FlatButton {
                        Layout.leftMargin: 4; compact: true; ghost: true
                        label: modelData.station.favorite ? "★" : "☆"
                        hint: modelData.station.favorite ? qsTranslate("SDRX", "取消收藏") : qsTranslate("SDRX", "收藏")
                        onClicked: app.setBookmarkFavorite(modelData.sourceIndex, !modelData.station.favorite)
                    }
                    FlatButton {
                        Layout.fillWidth: true
                        compact: true; ghost: true
                        label: modelData.station.name
                        hint: qsTranslate("SDRX", "用活动通道调谐 ") + app.formatFrequency(modelData.station.frequency + modelData.station.offsetHz)
                        onClicked: app.recallBookmark(modelData.sourceIndex)
                    }
                    Text {
                        Layout.preferredWidth: 75 * Theme.uiScale
                        visible: root.width >= 630 * Theme.uiScale
                        text: modelData.station.group || qsTranslate("SDRX", "未分组")
                        color: Theme.textMuted; font.pixelSize: Theme.smallSize; elide: Text.ElideRight
                    }
                    Text {
                        Layout.preferredWidth: 162 * Theme.uiScale
                        text: app.formatFrequency(modelData.station.frequency + modelData.station.offsetHz) + "  " + modelData.station.mode
                        color: Theme.textMuted; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
                        horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                    }
                    FlatButton {
                        label: qsTranslate("SDRX", "编辑"); compact: true; ghost: true
                        onClicked: root.editRequested(modelData.sourceIndex)
                    }
                    FlatButton {
                        label: "×"; compact: true; ghost: true; hint: qsTranslate("SDRX", "移除此收藏")
                        onClicked: app.removeBookmark(modelData.sourceIndex)
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: stationList.count === 0
                text: app.bookmarks.length === 0 ? qsTranslate("SDRX", "暂无频率条目") : qsTranslate("SDRX", "没有匹配的频率")
                color: Theme.textMuted; font.pixelSize: Theme.bodySize
            }
        }
        RowLayout {
            Layout.fillWidth: true
            CheckBox {
                text: qsTranslate("SDRX", "在频谱上显示台标")
                checked: Boolean(app.settings["display.show_bookmarks"])
                onToggled: app.setSetting("display.show_bookmarks", checked)
            }
            Item { Layout.fillWidth: true }
            FlatButton { compact: true; label: qsTranslate("SDRX", "关闭"); onClicked: root.close() }
            FlatButton { compact: true; primary: true; label: qsTranslate("SDRX", "新增频率"); onClicked: root.editRequested(-1) }
        }
    }
}
