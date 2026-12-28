import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Rectangle {
    id: root
    signal openWavRequested()
    signal signalToolsRequested()
    signal audioAnalyzerRequested()
    signal diagnosticsRequested()
    signal settingsRequested()
    signal mapToggleRequested()
    signal featuresRequested()
    signal missionRequested(bool mcpPage)
    property bool featuresOpen:false
    property bool mapDocked: false
    signal sidebarToggleRequested()
    signal receiveToggleRequested()
    property bool sidebarVisible: true
    readonly property bool secondaryEnabled: Boolean(app.settings["secondary.enabled"])
    readonly property bool compactLayout: width < 1320 * Theme.uiScale
    readonly property bool useCurve: Boolean(app.settings["display.device_curve"])
    readonly property bool calibrated: Boolean(app.settings["display.calibrated_power"]) && (!useCurve || app.powerCalibration.matched)
    readonly property real channelPower: calibrated && useCurve ? app.activeMeter.referenceDb : app.activeMeter.power
    readonly property real shownPower: channelPower + (calibrated ? (useCurve ? app.powerCalibration.offset : Number(app.settings["display.power_offset_db"] || 0)) : 0)
    readonly property real s9: app.settings["display.s9_auto"] ? (app.activeFrequency < 30e6 ? -73 : -93) : Number(app.settings["display.s9_dbm"])
    readonly property real sAbove: shownPower - s9
    readonly property string sReading: sAbove > 0 ? "S9+" + Math.round(sAbove) : "S" + Math.max(0,9+Math.floor(sAbove/6))
    implicitHeight: 60 * Math.min(Theme.uiScale, 1.3)
    color: Theme.surface
    component PowerMeter: ColumnLayout {
        spacing: 5
        ToolTip.visible: meterHover.hovered && root.calibrated
        ToolTip.text: root.useCurve ? qsTranslate("SDRX", "信道功率使用当前设备与增益的参考曲线。") : qsTranslate("SDRX", "dBm* 使用设置中的外部校准偏移；更换设备、增益或频段后需重新校准。")
        ToolTip.delay: 500
        HoverHandler { id: meterHover }
        Text {
            Layout.alignment: Qt.AlignRight
            text: app.receiveReady && app.activeMeter.receiving ? (root.calibrated ? root.sReading + "  " : "") + root.shownPower.toFixed(1) + (root.calibrated ? " dBm*" : " dBFS") : "— dBFS"
            color: root.channelPower > -6 ? Theme.warning : Theme.text
            font.family: Theme.fontMono
            renderType: Text.NativeRendering
            font.pixelSize: Theme.bodySize
        }
        Rectangle {
            Layout.fillWidth: true; Layout.preferredHeight: 7; radius: 3; color: Theme.bg
            Rectangle {
                width: app.receiveReady ? parent.width * Math.max(0, Math.min(1, (root.channelPower + 120) / 120)) : 0
                height: parent.height; radius: 3
                color: root.channelPower > -6 ? Theme.warning : Theme.accent
            }
            Rectangle {
                visible: !app.settings["audio.snr_squelch"] && app.settings["audio.squelch_enabled"]
                x: parent.width * Math.max(0, Math.min(1, (app.squelchDb + 120) / 120))
                y: -2; width: 1; height: 11; color: Theme.text
            }
        }
    }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
    RowLayout {
        anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14; spacing: 8
        FlatButton { label: "☰"; compact: true; checked: root.sidebarVisible; hint: qsTranslate("SDRX", "控制面板"); onClicked: root.sidebarToggleRequested() }
        Image {
            source: "qrc:/brand/crest.svg"
            Layout.preferredHeight: Math.round(32 * Theme.uiScale)
            Layout.preferredWidth: Math.round(25 * Theme.uiScale)
            fillMode: Image.PreserveAspectFit
            sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
        }
        Text { visible: !root.compactLayout; text: "SDRX"; color: Theme.text; font.family: Theme.fontMono; font.pixelSize: Theme.headingSize + 3; font.weight: Font.Bold; font.letterSpacing: 1.2 }
        FlatButton {
            objectName: "receiveButton"
            label: app.reconnectPending ? qsTranslate("SDRX", "取消自动重连") : app.networkSource ? (app.running ? (app.receiveReady ? qsTranslate("SDRX", "■ 断开") : qsTranslate("SDRX", "取消连接")) : qsTranslate("SDRX", "▶ 连接"))
                                         : (app.running ? qsTranslate("SDRX", "■ 停止") : qsTranslate("SDRX", "▶ 接收"))
            compact: true; primary: !app.running; checked: app.running
            hint: qsTranslate("SDRX", "启停接收 · F5"); onClicked: root.receiveToggleRequested()
        }
        Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 28; color: Theme.border; Layout.leftMargin: 4; Layout.rightMargin: 4 }
        RowLayout {
            spacing: 2
            FlatButton { objectName: "selectVfoA"; visible: app.vfos.length <= 2; label: "A"; compact: true; checked: app.activeVfo === 0; hint: qsTranslate("SDRX", "操作 VFO A"); onClicked: app.activeVfo = 0 }
            FlatButton {
                objectName: "selectVfoB"; label: "B"; compact: true; accentColor: Theme.blue
                visible: root.secondaryEnabled && app.vfos.length <= 2; checked: app.activeVfo === 1
                hint: qsTranslate("SDRX", "操作 VFO B"); onClicked: app.activeVfo = 1
            }
            SelectField {
                visible: app.vfos.length > 2
                Layout.preferredWidth: 82 * Theme.uiScale
                readonly property var choices: app.vfos.filter(c => c.present)
                model: choices.map(c => "VFO " + c.name)
                currentIndex: choices.findIndex(c => c.id === app.activeVfo)
                onActivated: app.activeVfo = choices[index].id
            }
        }
        FrequencyWheelField {
            objectName: "topFrequencyInput"
            Layout.fillWidth: true
            Layout.minimumWidth: 246 * Math.min(1.2, Theme.uiScale)
            Layout.maximumWidth: 358 * Theme.uiScale
            Layout.preferredHeight: 46 * Math.min(Theme.uiScale, 1.2)
            font.pixelSize: 26 * Math.min(Theme.uiScale, 1.2)
            font.weight: Font.DemiBold
            readoutColor: app.activeVfo === 0 ? Theme.accent : Theme.blue
        }
        PowerMeter {
            Layout.fillWidth: false
            visible:root.width>990*Theme.uiScale
            Layout.preferredWidth: (root.compactLayout ? 96 : 150) * Theme.uiScale
            Layout.leftMargin: 6
        }
        Text {
            visible: !root.compactLayout
            Layout.fillWidth: true
            text: app.sourceName
            color: Theme.textMuted; font.pixelSize: Theme.smallSize; elide: Text.ElideRight
        }
        Item { visible: root.compactLayout; Layout.fillWidth: true }
        FlatButton { label: app.muted ? qsTranslate("SDRX", "取消静音") : qsTranslate("SDRX", "静音"); compact: true; checked: app.muted; hint: qsTranslate("SDRX", "切换监听静音"); onClicked: app.muted = !app.muted }
        FlatButton { visible: !root.compactLayout; label: qsTranslate("SDRX", "打开 IQ"); compact: true; ghost: true; onClicked: root.openWavRequested() }
        FlatButton {
            objectName:"featuresButton"; label:qsTranslate("SDRX","特色功能") + (app.mcp.listening ? " · MCP" : "")
            compact:true; checked:root.featuresOpen || app.mcp.listening
            accentColor: app.mcp.access === 2 ? Theme.warning : Theme.accent
            hint: app.mcp.listening ? app.mcp.status + " · " + app.mcp.name : qsTranslate("SDRX","无线电任务中心")
            onClicked:root.featuresRequested()
        }
        FlatButton { label: qsTranslate("SDRX", "设置"); compact: true; onClicked: root.settingsRequested() }
        FlatButton { objectName: "moreButton"; label: qsTranslate("SDRX", "更多"); compact: true; ghost: true; onClicked: commands.open()
            Menu { id: commands; y: parent.height
                MenuItem { objectName: "openMission"; text: qsTranslate("SDRX", "无线电任务中心"); onTriggered: root.missionRequested(false) }
                MenuItem { text: "AI · MCP" + (app.mcp.listening ? "  ●" : ""); onTriggered: root.missionRequested(true) }
                MenuItem { text: qsTranslate("SDRX", "打开 IQ 文件…"); onTriggered: root.openWavRequested() }
                MenuItem { objectName: "openSignalTools"; text: qsTranslate("SDRX", "信号工具"); onTriggered: root.signalToolsRequested() }
                MenuItem { objectName: "openAudioAnalyzer"; text: qsTranslate("SDRX", "音频分析"); onTriggered: root.audioAnalyzerRequested() }
                MenuItem { objectName: "toggleTargetMap"; text: root.mapDocked ? qsTranslate("SDRX", "收起目标地图") : qsTranslate("SDRX", "显示目标地图"); onTriggered:root.mapToggleRequested() }
                MenuItem { text: qsTranslate("SDRX", "诊断…"); onTriggered: root.diagnosticsRequested() }
            }
        }
    }
}
