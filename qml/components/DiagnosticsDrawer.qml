import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

Rectangle {
    id: root
    objectName: "diagnosticContent"

    signal closeRequested()
    property int page: 0
    property string feedback: ""
    FileDialog {
        id: checkFile
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["JSON (*.json)"]
        onAccepted: root.feedback = app.saveReceiverCheck(selectedFile)
            ? qsTranslate("SDRX", "已导出自检摘要")
            : qsTranslate("SDRX", "保存失败，请选择新的文件名")
    }

    color: Theme.bg

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ColumnLayout {
                spacing: 1

                Text {
                    text: qsTranslate("SDRX", "诊断与指标")
                    color: Theme.text
                    font.family: Theme.fontSans
                    font.pixelSize: Theme.headingSize + 3
                    font.weight: Font.DemiBold
                }

                Text {
                    text: qsTranslate("SDRX", "运行状态、指标、插件与最近的日志")
                    color: Theme.textMuted
                    font.family: Theme.fontSans
                    font.pixelSize: Theme.bodySize
                }
            }

            Item { Layout.fillWidth: true }

            FlatButton {
                label: root.page === 1 ? qsTranslate("SDRX", "复制自检") : qsTranslate("SDRX", "复制")
                ghost: true; compact: true
                onClicked: root.page === 1 ? app.copyReceiverCheck() : app.copyDiagnostics()
            }
            FlatButton { label: qsTranslate("SDRX", "配置目录"); ghost: true; compact: true; onClicked: app.openConfigFolder() }
            FlatButton { label: qsTranslate("SDRX", "日志目录"); ghost: true; compact: true; onClicked: app.openLogFolder() }
            FlatButton { label: qsTranslate("SDRX", "关闭"); compact: true; onClicked: root.closeRequested() }
        }

        RowLayout {
            Layout.fillWidth: true
            SegmentedControl {
                objectName: "diagnosticTab"
                Layout.preferredWidth: Math.min(420 * Theme.uiScale, root.width * 0.52)
                model: [qsTranslate("SDRX", "运行指标"), qsTranslate("SDRX", "设备自检"), qsTranslate("SDRX", "插件")]
                currentIndex: root.page
                onActivated: i => { root.page = i; root.feedback = "" }
            }
            Item { Layout.fillWidth: true }
            FlatButton {
                visible: root.page === 1
                label: qsTranslate("SDRX", "导出 JSON")
                compact: true; primary: true
                onClicked: checkFile.open()
            }
        }
        ReceiverCheck {
            Layout.fillWidth: true; Layout.fillHeight: true
            visible: root.page === 1
            feedback: root.feedback
        }
        PluginList {
            Layout.fillWidth: true; Layout.fillHeight: true
            visible: root.page === 2
        }
        RowLayout {
            visible: root.page === 0
            Layout.fillWidth: true
            Text {
                text: qsTranslate("SDRX", "运行状态与指标")
                color: Theme.textMuted
                font.family: Theme.fontSans
                font.pixelSize: Theme.bodySize
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Text {
                text: app.configPath
                color: Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: Theme.smallSize
                elide: Text.ElideLeft
                Layout.maximumWidth: 460
            }
        }

        ScrollView {
            visible: root.page === 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(220, root.height * 0.38)
            clip: true

            TextArea {
                id: diagnosticsArea
                width: parent.width
                text: app.diagnosticsText
                readOnly: true
                selectByMouse: true
                wrapMode: TextArea.Wrap
                color: Theme.textMuted
                selectionColor: Theme.accentSoft
                selectedTextColor: Theme.text
                font.family: Theme.fontMono
                font.pixelSize: Theme.bodySize
                padding: 12
                background: Rectangle {
                    color: Theme.surface
                    radius: 10
                    border.width: 1
                    border.color: Theme.border
                }
            }
        }

        RowLayout {
            visible: root.page === 0
            Layout.fillWidth: true
            Text {
                text: qsTranslate("SDRX", "最近日志")
                color: Theme.textMuted
                font.family: Theme.fontSans
                font.pixelSize: Theme.bodySize
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Text {
                text: app.logPath
                color: Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: Theme.smallSize
                elide: Text.ElideLeft
                Layout.maximumWidth: 520
            }
        }

        ScrollView {
            visible: root.page === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            TextArea {
                width: parent.width
                text: app.logText
                readOnly: true
                selectByMouse: true
                wrapMode: TextArea.Wrap
                color: Theme.textMuted
                selectionColor: Theme.accentSoft
                selectedTextColor: Theme.text
                font.family: Theme.fontMono
                font.pixelSize: Theme.smallSize
                padding: 12
                background: Rectangle {
                    color: Theme.surface
                    radius: 10
                    border.width: 1
                    border.color: Theme.border
                }
            }
        }
    }
}


