import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Rectangle {
    id: root

    signal closeRequested()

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

            FlatButton { label: qsTranslate("SDRX", "复制"); ghost: true; compact: true; onClicked: app.copyDiagnostics() }
            FlatButton { label: qsTranslate("SDRX", "配置目录"); ghost: true; compact: true; onClicked: app.openConfigFolder() }
            FlatButton { label: qsTranslate("SDRX", "日志目录"); ghost: true; compact: true; onClicked: app.openLogFolder() }
            FlatButton { label: qsTranslate("SDRX", "关闭"); compact: true; onClicked: root.closeRequested() }
        }

        RowLayout {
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


