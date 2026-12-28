import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0
import "components"

ApplicationWindow {
    id: root
    visible: true
    width: 1440; height: 900
    minimumWidth: 1080; minimumHeight: 720
    color: Theme.bg
    title: "SDRX  ·  RX" + receiverSlot + "  ·  " + app.sourceName
    font.family: Theme.fontSans
    font.pixelSize: Theme.bodySize
    // One workspace moves between the main panel and its own window.
    property int audioMode: 0 // 0 closed, 1 docked, 2 floating, 3 fullscreen
    property int beforeFullScreen: 2
    function openAnalyzer() { showAnalyzer(audioMode === 3 ? 3 : 2) }
    function showAnalyzer(mode) {
        if (mode === 3 && audioMode !== 3) beforeFullScreen = audioMode || 2
        // Make the destination visible first so moving a frozen analyzer
        // doesn't briefly deactivate its worker and discard the selection.
        if (mode >= 2) analyzerWindow.present(mode === 3)
        audioMode = mode
        if (mode > 0) analyzerLoader.active = true
        if (mode < 2) analyzerWindow.hide()
    }
    onClosing: {
        if (audioMode !== 0) showAnalyzer(0)
        if (signalToolsLoader.item) signalToolsLoader.item.close()
        if (settingsDialog.visible) settingsDialog.close()
    }
    Binding {
        target: app.audioAnalyzer
        property: "active"
        value: root.audioMode === 1 ? root.visibility !== Window.Minimized && root.visible
                                    : root.audioMode >= 2 && analyzerWindow.visibility !== Window.Minimized && analyzerWindow.visible
    }
    function toggleReceive() {
        if (app.networkSource && !app.running && !app.reconnectPending) {
            // The main action and F5 submit the same visible or collapsed form.
            if (!controlDeck.connectNetwork()) {
                if (!sidebarVisible) app.setSetting("display.show_sidebar", true)
                controlDeck.pageIndex = 2
            }
        } else app.toggleRunning()
    }
    function activateShortcut(action) {
        switch (action) {
        case "settings": settingsDialog.open(); break
        case "open": wavDialog.open(); break
        case "bookmarks": stationManager.open(); break
        case "frequency": frequencyDialog.editCenter = false; frequencyDialog.open(); break
        case "receive": root.toggleReceive(); break
        case "tools": signalToolsLoader.openTools(); break
        case "audioAnalyzer": root.openAnalyzer(); break
        case "up": app.nudgeTuning(app.frequencyStep); break
        case "down": app.nudgeTuning(-app.frequencyStep); break
        case "mark": app.addBookmark(""); break
        case "wide": app.activeBandwidth = Math.min(app.maxBandwidthHz, Math.round(app.activeBandwidth * 1.25)); break
        case "narrow": app.activeBandwidth = Math.round(app.activeBandwidth / 1.25); break
        default: app.activeMode = app.demodModes.indexOf(action)
        }
    }
    Instantiator {
        model: app.shortcuts
        delegate: Shortcut {
            required property var modelData
            sequence: modelData.key
            enabled: modelData.key.length > 0 && !(root.activeFocusItem && root.activeFocusItem.cursorPosition !== undefined
                && !/Ctrl|Alt|Meta|^F[0-9]/i.test(modelData.key))
            onActivated: root.activateShortcut(modelData.action)
        }
    }
    readonly property bool sidebarVisible: Boolean(app.settings["display.show_sidebar"])
    palette.window: Theme.surface
    palette.windowText: Theme.text
    palette.base: Theme.bg
    palette.alternateBase: Theme.surfaceAlt
    palette.text: Theme.text
    palette.placeholderText: Theme.textMuted
    palette.button: Theme.surfaceAlt
    palette.buttonText: Theme.text
    palette.highlight: Theme.accentSoft
    palette.highlightedText: Theme.accent
    palette.mid: Theme.border
    palette.dark: Theme.bg
    palette.light: Theme.border
    header: TopBar {
        width: root.width
        sidebarVisible: root.sidebarVisible
        onReceiveToggleRequested: root.toggleReceive()
        onSidebarToggleRequested: app.setSetting("display.show_sidebar", !root.sidebarVisible)
        onOpenWavRequested: wavDialog.open()
        onSignalToolsRequested: signalToolsLoader.openTools()
        onAudioAnalyzerRequested: root.openAnalyzer()
        onMissionRequested: mcpPage => {
            mapDock.pinned = false
            if (root.audioMode === 1) root.showAnalyzer(0)
            geo.visible = true
            if (mcpPage) geo.openMcp()
            else geo.page = 5
        }
        featuresOpen:geo.visible
        onFeaturesRequested: {
            if (!geo.visible) { mapDock.pinned=false; if(root.audioMode===1) root.showAnalyzer(0) }
            geo.visible=!geo.visible
        }
        mapDocked: mapDock.pinned
        onMapToggleRequested: { geo.visible=false; mapDock.pinned = !mapDock.pinned }
        onDiagnosticsRequested: diagnosticsDrawer.open()
        onSettingsRequested: settingsDialog.open()
    }
    footer: StatusBar { width: root.width }
    Connections {
        target: app.mcp
        function onViewRequested(page) {
            if (page >= 0) {
                mapDock.pinned = false
                if (root.audioMode === 1) root.showAnalyzer(0)
                geo.page = page
            }
            geo.visible = page >= 0
        }
    }
    GeoWorkspace {
        id:geo; objectName:"geoWorkspace"; visible:false
        anchors.left:parent.left; anchors.right:parent.right; anchors.top:parent.top
        height:parent.height-(page===0 && spectrum ? Math.max(176,Math.round(parent.height*.265)) : 0)
        mapHost:mapDock
        onDockRequested:{visible=false;mapDock.pinned=true}
        onCloseRequested:visible=false
        onOpenIq:wavDialog.open()
        onCalendarRequested: { settingsDialog.pageIndex = 3; settingsDialog.open() }
    }
    RowLayout {
        visible:!geo.visible || (geo.page===0 && geo.spectrum)
        anchors.fill: parent
        anchors.topMargin:geo.visible ? geo.height : 0
        layoutDirection: app.settings["display.sidebar_right"] ? Qt.RightToLeft : Qt.LeftToRight
        spacing: 0
        Rectangle {
            visible: !geo.visible && root.sidebarVisible
            Layout.preferredWidth: Math.min(root.width * 0.34, (app.settings["display.sidebar_width"] || (root.width < 1200 ? 290 : 318)) * Math.min(1.23, Theme.uiScale))
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            Layout.fillHeight: true
            color: Theme.bg
            ScrollView {
                id: sidebarScroll
                objectName: "sidebarScroll"
                anchors.fill: parent
                anchors.margins: 9
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ControlDeck {
                    id: controlDeck
                    objectName: "controlDeck"
                    width: sidebarScroll.availableWidth
                    onOpenWavRequested: wavDialog.open()
                    onSettingsRequested: (page) => { settingsDialog.pageIndex = page; settingsDialog.open() }
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.rightMargin: 9
            Layout.topMargin: 9
            Layout.leftMargin: root.sidebarVisible ? 0 : 9
            Layout.bottomMargin: 9
            spacing: 6
            RowLayout {
                Layout.fillWidth:true; Layout.fillHeight:true; spacing:6
                Item {
                    id: audioDock
                    objectName: "audioDock"
                    visible: root.audioMode === 1
                    Layout.fillWidth: true; Layout.fillHeight: true
                }
                PanadapterCard {
                    visible:root.audioMode !== 1 && (!mapDock.pinned || !mapDock.expanded)
                    Layout.fillWidth:true; Layout.fillHeight:true
                    Layout.minimumHeight: geo.visible ? 0 : Math.min(330, root.height * 0.3)
                }
                Rectangle {
                    visible:root.audioMode !== 1 && mapDock.pinned; Layout.fillHeight:true
                    Layout.fillWidth:mapDock.expanded; Layout.preferredWidth:Math.min(root.width*.39,565*Theme.uiScale); color:Theme.surface; radius:Theme.radius
                    ColumnLayout {
                        anchors.fill:parent; anchors.margins:8
                        RowLayout {
                            Layout.fillWidth:true
                            Text { text:qsTranslate("SDRX", "目标地图"); color:Theme.text; font.pixelSize:Theme.headingSize; font.bold:true; Layout.fillWidth:true }
                            FlatButton { objectName:"mapExpand"; label:mapDock.expanded ? qsTranslate("SDRX", "并排") : qsTranslate("SDRX", "展开"); compact:true; onClicked:mapDock.expanded=!mapDock.expanded }
                            FlatButton { label:qsTranslate("SDRX", "收起"); compact:true; onClicked:mapDock.pinned=false }
                        }
                        ScrollView {
                            id: dockScroll
                            objectName: "mapDockScroll"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 0
                            clip: true
                            contentWidth: availableWidth
                            contentHeight: mapDock.implicitHeight
                            rightPadding: effectiveScrollBarWidth
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                            ScrollBar.vertical.policy: dockScroll.contentHeight > dockScroll.availableHeight ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                            ScrollBar.vertical.interactive: true
                            ColumnLayout {
                                id: mapDock
                                objectName: "mainMapDock"
                                width: dockScroll.availableWidth
                                height: implicitHeight
                                readonly property alias viewport: dockScroll.contentItem
                                property bool pinned: false
                                property bool expanded: false
                                onPinnedChanged: if (!pinned) expanded = false
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                visible: !geo.visible
                Layout.preferredHeight: dockContent.implicitHeight + 10
                color: Theme.surface
                radius: Theme.radius
                border.color: Theme.border
                ColumnLayout {
                    id: dockContent
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 5
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        FlatButton {
                            objectName: "stationManagerButton"
                            label: qsTranslate("SDRX", "频率 ") + app.bookmarks.length
                            compact: true; ghost: true
                            hint: qsTranslate("SDRX", "查找、调谐、导入或导出收藏 · Ctrl+B")
                            onClicked: stationManager.open()
                        }
                        FlatButton { label: "+"; compact: true; ghost: true; hint: qsTranslate("SDRX", "收藏活动通道"); onClicked: bookmarkDialog.editEntry(-1) }
                        FlatButton {
                            label: app.scanning ? qsTranslate("SDRX", "停止扫描") : qsTranslate("SDRX", "扫描")
                            compact: true; ghost: !app.scanning; checked: app.scanning; enabled: !app.recordingIq && (!app.networkSource || app.receiveReady)
                            hint: qsTranslate("SDRX", "收藏或频段扫描")
                            onClicked: { if (app.scanning) app.scanning = false; else scanDialog.open() }
                        }
                        FlatButton {
                            objectName: "audioAnalyzerButton"
                            label: root.audioMode === 1 ? qsTranslate("SDRX", "浮动") : qsTranslate("SDRX", "音频分析")
                            compact: true; checked: root.audioMode > 0
                            onClicked: root.openAnalyzer()
                        }
                        Item { Layout.fillWidth: true }
                        FlatButton {
                            label: app.recordingIq ? "■ IQ" : "● IQ"
                            compact: true; primary: app.recordingIq; accentColor: Theme.danger
                            hint: qsTranslate("SDRX", "录制 I/Q，中心或 PPM 改变时自动分卷")
                            enabled: app.receiveReady || app.recordingIq
                            onClicked: app.toggleIqRecording()
                        }
                        FlatButton {
                            label: app.recordingAudio && app.settings["recording.on_squelch"] ? (app.recordingProgress.gateOpen ? qsTranslate("SDRX", "■ 正在录音") : qsTranslate("SDRX", "■ 等待信号")) : (app.recordingAudio ? "■ " : "● ") + qsTranslate("SDRX", "音频")
                            compact: true; primary: app.recordingAudio; accentColor: Theme.danger
                            enabled: app.receiveReady || app.recordingAudio
                            hint: qsTranslate("SDRX", "录制 ") + (app.settings["recording.audio_route"] === "mix" ? qsTranslate("SDRX", "混音") : "VFO " + app.settings["recording.audio_route"])
                                  + qsTranslate("SDRX", " · 独立于监听音量与静音")
                            onClicked: app.toggleAudioRecording()
                        }
                        FlatButton {
                            id: recordingMenuButton
                            label: "⋯"; compact: true; ghost: true; hint: qsTranslate("SDRX", "录制选项")
                            onClicked: recordingMenu.open()
                            Menu {
                                id: recordingMenu
                                y: -implicitHeight
                                MenuItem { text: qsTranslate("SDRX", "录制设置…"); onTriggered: { settingsDialog.pageIndex = 3; settingsDialog.open() } }
                                MenuItem { text: qsTranslate("SDRX", "打开录制目录"); onTriggered: app.openRecordingFolder() }
                            }
                        }
                    }
                    RowLayout {
                        visible: app.scanning || app.recordingAudio || app.recordingIq
                        Layout.fillWidth: true
                        Layout.leftMargin: 7; Layout.rightMargin: 7
                        Rectangle {
                            implicitWidth: 6; implicitHeight: 6; radius: 3
                            color: app.scanning ? Theme.accent : Theme.danger
                        }
                        Text {
                            Layout.fillWidth: true
                            text: app.scanning ? app.scanStatus : app.recordingStatus
                            color: app.scanning ? Theme.accent : Theme.danger
                            elide: Text.ElideMiddle; font.pixelSize: Theme.smallSize
                        }
                        FlatButton { visible: app.scanning; label: qsTranslate("SDRX", "跳过"); compact: true; onClicked: app.skipScan() }
                    }
                    Label {
                        objectName: "sourceWarning"
                        visible: text.length > 0
                        Layout.fillWidth: true
                        text: [app.configWarning, app.sourceWarning].filter(v => v.length > 0).join("\n")
                        textFormat: Text.PlainText
                        wrapMode: Text.WordWrap
                        color: Theme.warning
                        font.pixelSize: Theme.smallSize
                    }
                    RowLayout {
                        visible: app.sourceIndex === 1
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34 * Theme.uiScale
                        spacing: 8
                        Text { text: qsTranslate("SDRX", "回放"); color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize }
                        Label {
                            objectName: "playbackIqStatus"
                            visible: text.length > 0
                            text: app.playbackIqStatus
                            Layout.maximumWidth: Math.round(295 * Theme.uiScale)
                            color: Theme.textMuted
                            font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
                            elide: Text.ElideRight
                            HoverHandler { id: formatHover }
                            ToolTip.visible: formatHover.hovered
                            ToolTip.text: text + qsTranslate("SDRX", "。按文件中已保存的样本回放，不自动重复处理。")
                        }
                        FlatButton {
                            objectName: "fileLoopButton"; label: qsTranslate("SDRX", "循环"); compact: true
                            checked: app.settings["source.file_loop"]; hint: checked ? qsTranslate("SDRX", "循环回放") : qsTranslate("SDRX", "播完本次后停止")
                            onClicked: app.setSetting("source.file_loop", !checked)
                        }
                        FlatButton { label: qsTranslate("SDRX", "回到开头"); compact: true; enabled: !app.recordingAudio && !app.recordingIq; onClicked: app.seekPlayback(0) }
                        Image {
                            id: minimap; visible: app.overview.length>0; source: app.overview; fillMode: Image.Stretch
                            Layout.fillWidth: true; Layout.preferredHeight: 32*Theme.uiScale; clip:true; cache:false
                            Rectangle { x: minimap.width*app.playbackPosition/Math.max(.001,app.playbackDuration); width:2; height: parent.height; color: "white" }
                            MouseArea { anchors.fill: parent; enabled: !app.recordingAudio && !app.recordingIq; onClicked: mouse => app.seekPlayback(mouse.x/width*app.playbackDuration) }
                            HoverHandler {id: mapHover} ToolTip.visible: mapHover.hovered; ToolTip.text: qsTranslate("SDRX", "整段采样频谱 · 点击跳转")
                        }
                        Slider { visible: !minimap.visible; Layout.fillWidth: true; enabled: !app.recordingAudio && !app.recordingIq; from: 0; to: Math.max(1, app.playbackDuration); value: app.playbackPosition; onMoved: app.seekPlayback(value) }
                        Text {
                            text: root.timeText(app.playbackPosition) + " / " + root.timeText(app.playbackDuration)
                            color: Theme.text; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize
                        }
                    }
                }
            }
        }
    }
    function timeText(seconds) {
        var total = Math.max(0, Math.floor(seconds))
        return Math.floor(total / 60) + ":" + ("0" + (total % 60)).slice(-2)
    }
    FileDialog {
        id: wavDialog
        title: qsTranslate("SDRX", "打开 IQ 文件")
        nameFilters: [qsTranslate("SDRX", "IQ 文件 (*.wav *.rf64 *.sdriq *.sigmf-meta *.sigmf-data *.raw *.iq *.bin)"), "WAV / RF64 (*.wav *.rf64)", "SDRangel I/Q (*.sdriq)", "SigMF (*.sigmf-meta *.sigmf-data)", "RAW IQ (*.raw *.iq *.bin)", qsTranslate("SDRX", "所有文件 (*)")]
        onAccepted: {
            var name = selectedFile.toString().toLowerCase()
            if (name.endsWith('.sdriq')) app.loadWavFile(selectedFile)
            else if (/\.(wav|rf64|sigmf-meta|sigmf-data)$/.test(name)) {
                const info = app.inspectIqFile(selectedFile)
                if (info.channels > 1 || (info.captures || []).length > 1 || ['audio', 'unknown'].includes(info.hint)) {
                    iqImport.sourceUrl = selectedFile
                    iqImport.info = info
                    fileChannel.currentIndex = fileCapture.currentIndex = 0
                    iqImport.open()
                } else app.loadWavFile(selectedFile)
            } else { rawFileDialog.sourceUrl = selectedFile; rawFileDialog.open() }
        }
    }
    FileDialog {
        id: importBookmarksDialog; title: qsTranslate("SDRX", "导入收藏频率")
        nameFilters: [qsTranslate("SDRX", "频率收藏 (*.json *.csv)")]; onAccepted: app.importBookmarks(selectedFile)
    }
    FileDialog {
        id: exportBookmarksDialog; title: qsTranslate("SDRX", "导出收藏频率"); fileMode: FileDialog.SaveFile
        nameFilters: [qsTranslate("SDRX", "JSON 文件 (*.json)"), qsTranslate("SDRX", "CSV 文件 (*.csv)")]
        defaultSuffix: selectedNameFilter.index === 1 ? "csv" : "json"
        onAccepted: app.exportBookmarks(selectedFile)
    }
    StationManager {
        id: stationManager
        onImportRequested: importBookmarksDialog.open()
        onExportRequested: exportBookmarksDialog.open()
        onEditRequested: index => bookmarkDialog.editEntry(index)
    }
    FrequencyDialog { id: frequencyDialog }
    SettingsDialog {
        id: settingsDialog
        receiverWindow: root
        workspaceLayout: ({ width: root.width, height: root.height, map: mapDock.pinned,
                            expanded: mapDock.expanded, deck: controlDeck.pageIndex })
    }
    Connections {
        target: app
        function onWorkspaceRestored(layout) {
            if (layout.width > 0 && layout.height > 0) {
                root.width = Math.max(root.minimumWidth, Math.min(Screen.desktopAvailableWidth, layout.width))
                root.height = Math.max(root.minimumHeight, Math.min(Screen.desktopAvailableHeight, layout.height))
            }
            mapDock.pinned = !!layout.map; mapDock.expanded = !!layout.expanded
            controlDeck.pageIndex = layout.deck || 0
        }
    }
    Dialog {
        id: iqImport
        objectName: "iqImportOptions"
        property url sourceUrl
        property var info: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(500 * Theme.uiScale, Overlay.overlay.width - 36)
        title: qsTranslate("SDRX", "IQ 文件识别")
        modal: true
        contentItem: ColumnLayout {
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; visible: !!iqImport.info.hint
                text: iqImport.info.hint === "audio" ? qsTranslate("SDRX", "左右声道特征更接近立体声音频。确认是基带录音时可按 IQ 打开。") : iqImport.info.hint === "unknown" ? qsTranslate("SDRX", "文件没有 IQ 标记，样本特征不足以确定类型。") : qsTranslate("SDRX", "I/Q 声道对") }
            Text { color: Theme.text; text: qsTranslate("SDRX", "I/Q 声道对"); visible: iqImport.info.channels > 1 }
            SelectField { id: fileChannel; visible: iqImport.info.channels > 1; Layout.fillWidth: true
                model: Array.from({length:iqImport.info.channels || 1}, (_,i) => String(i+1)) }
            Text { color: Theme.text; text: qsTranslate("SDRX", "采集段 · 起始样本 / 中心频率"); visible: fileCapture.visible }
            SelectField { id: fileCapture; visible: (iqImport.info.captures || []).length > 1; Layout.fillWidth: true
                model: (iqImport.info.continuous ? [qsTranslate("SDRX", "连续回放全部采集段")] : []).concat(iqImport.info.captures || []) }
            RowLayout {
                Item { Layout.fillWidth: true }
                FlatButton { label: qsTranslate("SDRX", "取消"); onClicked: iqImport.close() }
                FlatButton { label: qsTranslate("SDRX", "按 IQ 打开"); onClicked: { app.loadWavFile(iqImport.sourceUrl, Math.max(0,fileChannel.currentIndex), fileCapture.visible ? fileCapture.currentIndex - (iqImport.info.continuous ? 1 : 0) : -1); iqImport.close() } }
            }
        }
    }
    RawFileDialog { id: rawFileDialog }
    BookmarkEditor { id: bookmarkDialog }
    Dialog {
        id: scanDialog
        objectName: "scanDialog"
        property string validationMessage: ""
        anchors.centerIn: Overlay.overlay
        modal: true; focus: true; width: Math.min(440 * Theme.uiScale, root.width - 48); padding: 24
        background: Rectangle { color: Theme.surface; radius: Theme.radius; border.width: 1; border.color: Theme.border }
        contentItem: ScrollView {
            id: scanScroll
            implicitHeight: Math.min(scanForm.implicitHeight, root.height - 100 * Theme.uiScale)
            contentWidth: availableWidth; clip: true
            ColumnLayout {
            id: scanForm; width: scanScroll.availableWidth; spacing: 8
            Text { text: qsTranslate("SDRX", "扫描频率"); color: Theme.text; font.pixelSize: Theme.headingSize + 3; font.weight: Font.DemiBold }
            SegmentedControl { id: scanTabs; Layout.fillWidth: true; model: [qsTranslate("SDRX", "收藏列表"), qsTranslate("SDRX", "指定频段")]; onActivated: currentIndex = index }
            Text { visible: scanTabs.currentIndex === 0; Layout.fillWidth: true; text: app.bookmarks.length + qsTranslate("SDRX", " 个收藏"); color: Theme.textMuted; wrapMode: Text.WordWrap; font.pixelSize: Theme.bodySize }
            GridLayout {
                visible: scanTabs.currentIndex === 1
                Layout.fillWidth: true
                columns: 2; rowSpacing: 10; columnSpacing: 12
                Text { text: qsTranslate("SDRX", "起始频率"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
                InputField { id: scanStart; objectName: "scanStart"; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "例如 99.9 MHz") }
                Text { text: qsTranslate("SDRX", "结束频率"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
                InputField { id: scanEnd; objectName: "scanEnd"; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "例如 100.1 MHz") }
                Text { text: qsTranslate("SDRX", "步进（默认 Hz）"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
                InputField { id: scanStep; objectName: "scanStep"; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "例如 12.5 kHz") }
                Text {
                    Layout.columnSpan: 2; Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: [app.frequencyPreview(scanStart.text,false), app.frequencyPreview(scanEnd.text,false),
                           app.frequencyPreview(scanStep.text,true)].map(v => v || "—").join("  /  ")
                    font.pixelSize: Theme.smallSize; color: Theme.textMuted
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTranslate("SDRX", "最长保持"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
                Item { Layout.fillWidth: true }
                NumberField { id: scanHold; Layout.preferredWidth: 110 * Theme.uiScale; from: 1; to: 120; value: Math.round(app.scanHoldSeconds) }
                Text { text: qsTranslate("SDRX", "秒"); color: Theme.textMuted; font.pixelSize: Theme.bodySize }
            }
            GridLayout {
                columns: 2; Layout.fillWidth: true
                Text { text: qsTranslate("SDRX", "每点停留 (ms)"); color: Theme.textMuted }
                NumberField { id: scanDwell; from: 20; to: 10000; Layout.fillWidth: true }
                Text { text: qsTranslate("SDRX", "信号消失后等待 (ms)"); color: Theme.textMuted }
                NumberField { id: scanHang; from: 0; to: 30000; Layout.fillWidth: true }
                Text { text: qsTranslate("SDRX", "排除频率"); color: Theme.textMuted }
                InputField { id: scanExclusions; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "Hz，逗号分隔") }
            }
            CheckBox { id: scanPeak; visible: scanTabs.currentIndex === 1; text: qsTranslate("SDRX", "按实时频谱跳过空闲频点"); palette.windowText: Theme.text }
            CheckBox { id: scanAuto; visible: scanTabs.currentIndex === 1; text: qsTranslate("SDRX", "命中时按识别结果切换 AM / FM / CW"); palette.windowText: Theme.text }
            CheckBox { id: scanCapture; text: qsTranslate("SDRX", "发现信号时停止扫描并录制 I/Q"); palette.windowText: Theme.text }

            Text { Layout.fillWidth: true; text: app.sourceIndex === 1 ? qsTranslate("SDRX", "扫描范围不能超出录音频段。") : qsTranslate("SDRX", "先将静噪门限调高于底噪。"); color: Theme.textMuted; wrapMode: Text.WordWrap; font.pixelSize: Theme.smallSize }
            Text { Layout.fillWidth: true; visible: text.length > 0; text: scanDialog.validationMessage; color: Theme.danger; wrapMode: Text.WordWrap; font.pixelSize: Theme.bodySize }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                FlatButton { label: qsTranslate("SDRX", "取消"); onClicked: scanDialog.close() }
                FlatButton {
                    label: qsTranslate("SDRX", "开始扫描"); primary: true
                    enabled: !app.recordingIq && (scanTabs.currentIndex === 1 || app.bookmarks.length > 0)
                    onClicked: {
                        scanDialog.validationMessage = ""
                        if (scanTabs.currentIndex === 1 && !app.configureScanRange(scanStart.text, scanEnd.text, scanStep.text)) return
                        if (!app.configureScanOptions(scanDwell.value, scanHang.value, scanPeak.checked, scanAuto.checked, scanExclusions.text)) return
                        app.scanMode = scanTabs.currentIndex
                        app.scanRecordOnHit = scanCapture.checked
                        app.scanHoldSeconds = scanHold.value
                        app.scanning = true
                        if (app.scanning) scanDialog.close()
                    }
                }
            }
        }
        }
        onOpened: {
            validationMessage = ""
            scanTabs.currentIndex = app.scanMode
            scanStart.text = app.formatFrequency(app.scanStartHz)
            scanEnd.text = app.formatFrequency(app.scanEndHz)
            scanStep.text = app.formatFrequency(app.scanStepHz)
            scanDwell.value = app.scanOptions.dwellMs
            scanHang.value = app.scanOptions.hangMs
            scanPeak.checked = app.scanOptions.peakSkip
            scanAuto.checked = app.scanOptions.autoMode
            scanExclusions.text = app.scanOptions.exclusions
            scanCapture.checked = app.scanRecordOnHit
            scanHold.value = Math.round(app.scanHoldSeconds)
        }
    }
    Loader {
        id: signalToolsLoader
        active: false
        sourceComponent: Component {
            SignalTools {
                receiverWindow: root
                onPlanRequested: target => {
                    mapDock.pinned = false
                    if (root.audioMode === 1) root.showAnalyzer(0)
                    geo.visible = true
                    geo.openPlan(target)
                }
            }
        }
        function openTools() {
            active = true
            if (item) item.open()
        }
    }
    WorkspaceWindow {
        id: analyzerWindow
        objectName: "audioAnalyzerWindow"
        receiverWindow: root
        width: 1080; height: 720
        minimumWidth: 740; minimumHeight: 540
        title: qsTranslate("SDRX", "音频分析") + "  ·  SDRX  ·  RX" + receiverSlot
        onClosing: root.audioMode = 0
        Shortcut {
            sequence: "Escape"; enabled: root.audioMode === 3
            onActivated: root.showAnalyzer(root.beforeFullScreen)
        }
    }
    Loader {
        id: analyzerLoader
        active: false
        visible: root.audioMode !== 0
        parent: root.audioMode >= 2 ? analyzerWindow.contentItem : audioDock
        anchors.fill: parent
        sourceComponent: AudioAnalyzer {
            windowMode: root.audioMode
            onModeRequested: mode => root.showAnalyzer(mode === -1 ? root.beforeFullScreen : mode)
            onReceiveRequested: root.toggleReceive()
        }
    }
    Drawer {
        id: diagnosticsDrawer
        objectName: "diagnosticsDrawer"
        edge: Qt.RightEdge
        width: Math.min(800, root.width * 0.7)
        height: root.height
        modal: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: app.setDiagnosticsActive(true)
        onClosed: app.setDiagnosticsActive(false)
        DiagnosticsDrawer { anchors.fill: parent; onCloseRequested: diagnosticsDrawer.close() }
    }
    Rectangle {
        id: toast
        property string message: ""
        property string messageSource: ""
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
        width: Math.min(root.width - 48, Math.max(320, toastText.implicitWidth + 40))
        height: Math.max(44, toastText.implicitHeight + 24)
        radius: 4
        color: Theme.surfaceAlt
        border.width: 1
        border.color: Theme.danger
        visible: toastTimer.running && toast.messageSource === app.sourceId
        z: 300
        Text { id: toastText; anchors.centerIn: parent; width: Math.min(implicitWidth, parent.width - 32); text: toast.message; textFormat: Text.PlainText; wrapMode: Text.WordWrap; color: Theme.text; font.pixelSize: Theme.bodySize }
        Timer { id: toastTimer; interval: 5500 }
        function show(message) { toast.messageSource = app.sourceId; toast.message = message; toastTimer.restart() }
    }
    Connections { target: app; function onErrorOccurred(message) { if (scanDialog.visible) scanDialog.validationMessage = message; else if (!settingsDialog.visible && !rawFileDialog.visible) toast.show(message) } }
    Component.onCompleted: { if (app.sourceIndex < 3) app.start() }
}





