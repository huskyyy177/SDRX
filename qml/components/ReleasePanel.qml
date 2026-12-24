// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: panel
    objectName: "releasePanel"
    spacing: 14
    readonly property bool busy: ReleaseCheck.state === ReleaseCheck.Checking
    readonly property bool available: ReleaseCheck.state === ReleaseCheck.Available
    readonly property bool failed: ReleaseCheck.state >= ReleaseCheck.NoRelease
    readonly property string summary: {
        switch (ReleaseCheck.state) {
        case ReleaseCheck.Checking: return qsTranslate("SDRX", "正在查询 GitHub 最新正式版…")
        case ReleaseCheck.Available: return qsTranslate("SDRX", "发现新版本 %1").arg(ReleaseCheck.latest)
        case ReleaseCheck.Current: return qsTranslate("SDRX", "已是最新正式版")
        case ReleaseCheck.Ahead: return qsTranslate("SDRX", "当前版本高于 GitHub 最新正式版")
        case ReleaseCheck.Cancelled: return qsTranslate("SDRX", "已取消")
        case ReleaseCheck.NoRelease: return qsTranslate("SDRX", "未找到公开的正式版")
        case ReleaseCheck.RateLimited: return qsTranslate("SDRX", "GitHub 请求受限，请稍后再试")
        case ReleaseCheck.Offline: return qsTranslate("SDRX", "无法连接 GitHub，请检查网络或代理")
        case ReleaseCheck.Timeout: return qsTranslate("SDRX", "检查更新超时，请稍后再试")
        case ReleaseCheck.TlsError: return qsTranslate("SDRX", "与 GitHub 的安全连接失败，请检查系统时间和网络设置")
        case ReleaseCheck.InvalidResponse: return qsTranslate("SDRX", "无法识别 GitHub 返回的正式版信息")
        default: return qsTranslate("SDRX", "尚未检查更新")
        }
    }
    property bool browserFailed: false
    function browse(link) { browserFailed = !Qt.openUrlExternally(link) }
    component Detail: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        wrapMode: Text.Wrap
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: header.implicitHeight + 34
        color: Theme.bg
        border.color: Theme.border
        radius: Theme.radius
        RowLayout {
            id: header
            anchors.fill: parent; anchors.margins: 17
            spacing: 14
            Image {
                source: "qrc:/brand/crest.svg"
                Layout.preferredHeight: 52 * Theme.uiScale
                Layout.preferredWidth: 52 * Theme.uiScale
                fillMode: Image.PreserveAspectFit
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Detail {
                    objectName: "releaseVersion"
                    text: "SDRX  " + ReleaseCheck.currentVersion
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.headingSize + 4
                    color: Theme.text
                }
                Detail { text: qsTranslate("SDRX", "当前版本") + "   ·   Windows x64" }
            }
            FlatButton {
                objectName: "checkForUpdates"
                primary: true
                label: panel.busy ? qsTranslate("SDRX", "取消检查") : qsTranslate("SDRX", "检查更新")
                accentColor: panel.busy ? Theme.warning : Theme.accent
                onClicked: {
                    panel.browserFailed = false
                    if (panel.busy) ReleaseCheck.cancel()
                    else ReleaseCheck.check()
                }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 9
        Rectangle {
            implicitWidth: 8; implicitHeight: 8; radius: 4
            color: summaryText.color
        }
        Detail {
            id: summaryText
            objectName: "releaseSummary"
            text: panel.summary
            font.pixelSize: Theme.headingSize
            font.weight: Font.DemiBold
            color: panel.failed ? Theme.warning : panel.busy ? Theme.blue : ReleaseCheck.latest ? Theme.accent : Theme.text
        }
    }
    Detail {
        visible: !!ReleaseCheck.latest
        text: qsTranslate("SDRX", "最新正式版 %1").arg(ReleaseCheck.latest)
            + (ReleaseCheck.published ? "   ·   " + ReleaseCheck.published : "")
        color: Theme.text
    }
    Detail {
        visible: !!ReleaseCheck.checkedAt
        text: qsTranslate("SDRX", "上次检查 %1").arg(ReleaseCheck.checkedAt)
        font.pixelSize: Theme.smallSize
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        FlatButton {
            objectName: "openPortableDownload"
            visible: panel.available && ReleaseCheck.portableMiB > 0
            primary: true
            label: qsTranslate("SDRX", "下载 x64 便携版") + "   ·   " + ReleaseCheck.portableMiB.toFixed(1) + " MiB"
            onClicked: panel.browse(ReleaseCheck.portableUrl)
        }
        FlatButton {
            objectName: "openReleasePage"
            label: qsTranslate("SDRX", "打开 GitHub 发布页")
            onClicked: panel.browse(ReleaseCheck.releaseUrl)
        }
    }
    Detail {
        visible: panel.browserFailed
        color: Theme.warning
        text: qsTranslate("SDRX", "无法启动默认浏览器，请手动打开 %1").arg(ReleaseCheck.releaseUrl)
    }
    Detail {
        text: qsTranslate("SDRX", "仅在点击检查时访问 huskyyy177/SDRX 的公开发布信息。跳过预发布版，下载由浏览器处理，程序不会自动安装。")
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; visible: !!ReleaseCheck.notes; color: Theme.border }
    Detail {
        visible: !!ReleaseCheck.notes
        text: qsTranslate("SDRX", "发布说明")
        color: Theme.text
        font.pixelSize: Theme.headingSize
        font.weight: Font.DemiBold
    }
    Detail { visible: !!text; text: ReleaseCheck.notes; lineHeight: 1.28; color: Theme.text }
}
