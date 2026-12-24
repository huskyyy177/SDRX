import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "networkCheckPanel"
    spacing: 12
    readonly property bool busy: checks.pending > 0
    readonly property bool complete: !busy && checks.checkedAt.length > 0 && !checks.cancelled
    readonly property var features: ({
        "EiBi": qsTranslate("SDRX", "短波时刻表"),
        "SkyWave": qsTranslate("SDRX", "时刻表镜像"),
        "OurAirports": qsTranslate("SDRX", "机场频率"),
        "Hearham": qsTranslate("SDRX", "中继台目录"),
        "OpenStreetMap": qsTranslate("SDRX", "在线街道图"),
        "SatNOGS": qsTranslate("SDRX", "卫星下行频率"),
        "SatChecker": qsTranslate("SDRX", "历史星历"),
        "adsbdb": qsTranslate("SDRX", "飞机资料"),
        "Digitraffic": qsTranslate("SDRX", "船舶资料")
    })
    onVisibleChanged: if (!visible && busy) checks.cancel()
    NetworkCheck { id: checks; objectName: "networkCheckModel" }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Label {
                objectName: "networkCheckSummary"
                Layout.fillWidth: true
                font.pixelSize: Theme.bodySize
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                color: !root.complete ? Theme.text : checks.reachable === checks.total ? Theme.accent : Theme.warning
                text: root.busy ? qsTranslate("SDRX", "正在检测 · 已完成 %1 / %2").arg(checks.total - checks.pending).arg(checks.total)
                    : checks.cancelled ? qsTranslate("SDRX", "已取消")
                    : !root.complete ? qsTranslate("SDRX", "尚未检测")
                    : checks.reachable === 0 ? qsTranslate("SDRX", "未能连接在线服务，请检查网络或代理")
                    : qsTranslate("SDRX", "%1 / %2 个服务连接成功").arg(checks.reachable).arg(checks.total)
            }
            Label {
                Layout.fillWidth: true
                font.pixelSize: Theme.smallSize
                color: Theme.textMuted
                wrapMode: Text.Wrap
                text: (checks.checkedAt ? checks.checkedAt + "   ·   " : "")
                      + qsTranslate("SDRX", "本机接收、音频分析和录制可离线使用。")
            }
        }
        FlatButton {
            objectName: "networkCheckAction"
            primary: true
            accentColor: root.busy ? Theme.warning : Theme.accent
            label: root.busy ? qsTranslate("SDRX", "取消检测")
                  : checks.checkedAt ? qsTranslate("SDRX", "重新检测") : qsTranslate("SDRX", "开始检测")
            onClicked: root.busy ? checks.cancel() : checks.start()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: rows.implicitHeight + 2
        color: Theme.bg
        border.color: Theme.border
        radius: Theme.radius
        ColumnLayout {
            id: rows
            anchors.fill: parent
            anchors.margins: 1
            spacing: 0
            Repeater {
                model: checks
                delegate: Item {
                    id: row
                    required property int index
                    required property string provider
                    required property string host
                    required property int status
                    required property int elapsedMs
                    required property string detail
                    objectName: "networkService" + index
                    Layout.fillWidth: true
                    implicitHeight: Math.max(50, info.implicitHeight + 16)
                    readonly property bool neutral: status === NetworkCheck.Idle || status === NetworkCheck.Cancelled
                    readonly property color ink: neutral ? Theme.textMuted : status === NetworkCheck.Connecting ? Theme.blue
                        : status === NetworkCheck.Reachable ? Theme.accent : Theme.warning
                    Rectangle { width: parent.width; height: 1; visible: row.index > 0; color: Theme.border }
                    RowLayout {
                        id: info
                        anchors.fill: parent
                        anchors.leftMargin: 14; anchors.rightMargin: 14
                        spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                text: root.features[row.provider] + "   ·   " + row.provider
                                font.pixelSize: Theme.bodySize
                                color: Theme.text
                                wrapMode: Text.Wrap
                            }
                            Label {
                                Layout.fillWidth: true
                                text: row.host
                                font.pixelSize: Theme.smallSize
                                font.family: Theme.fontMono
                                color: Theme.textMuted
                                elide: Text.ElideRight
                            }
                        }
                        Label {
                            text: row.elapsedMs >= 0 ? row.elapsedMs + " ms" : ""
                            font.pixelSize: Theme.smallSize
                            font.family: Theme.fontMono
                            color: Theme.textMuted
                        }
                        Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: row.ink }
                        Label {
                            Layout.minimumWidth: Math.round(92 * Theme.uiScale)
                            color: row.ink
                            font.pixelSize: Theme.bodySize
                            text: {
                                switch (row.status) {
                                case NetworkCheck.Connecting: return qsTranslate("SDRX", "检测中")
                                case NetworkCheck.Reachable: return qsTranslate("SDRX", "连接成功")
                                case NetworkCheck.DnsError: return qsTranslate("SDRX", "域名解析失败")
                                case NetworkCheck.TlsError: return qsTranslate("SDRX", "TLS 连接失败")
                                case NetworkCheck.Refused: return qsTranslate("SDRX", "连接被拒绝")
                                case NetworkCheck.ProxyError: return qsTranslate("SDRX", "代理异常")
                                case NetworkCheck.TimedOut: return qsTranslate("SDRX", "连接超时")
                                case NetworkCheck.Failed: return qsTranslate("SDRX", "连接失败")
                                case NetworkCheck.Cancelled: return qsTranslate("SDRX", "已取消")
                                default: return qsTranslate("SDRX", "未检测")
                                }
                            }
                            Accessible.description: row.detail
                            HoverHandler { id: hover }
                            ToolTip.visible: hover.hovered && row.detail.length > 0
                            ToolTip.text: row.detail
                        }
                    }
                }
            }
        }
    }
    Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        font.pixelSize: Theme.smallSize
        color: Theme.textMuted
        text: qsTranslate("SDRX", "仅在点击后检查以上服务的 DNS 和 TLS 连接，最长等待 8 秒。耗时包含域名解析和握手，不发送位置、频点或设备标识。连接成功不保证接口返回有效数据。")
    }
}
