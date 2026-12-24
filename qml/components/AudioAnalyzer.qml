import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

Rectangle {
    id: root
    objectName: "audioAnalyzerWorkspace"
    required property int windowMode
    signal modeRequested(int mode)
    signal receiveRequested()
    color: Theme.bg
    clip: true
    readonly property var analyzer: app.audioAnalyzer
    readonly property var m: analyzer.values
    readonly property var inputInfo: analyzer.input
    readonly property bool external: inputInfo.kind !== 0
    readonly property bool fixture: inputInfo.kind === 5
    readonly property bool split: inputInfo.pair === 1
    readonly property bool receiverControls: !external && !generating
    readonly property string referenceName: external ? (split ? "L" : qsTranslate("SDRX", "原始输入")) : tapNames[reference]
    readonly property int maxHz: Math.floor(analyzer.sampleRate/2)-1
    property bool autoAlign: false
    onMaxHzChanged: if (initialized) {
        filterHigh = Math.min(maxHz, filterHigh)
        filterLow = Math.min(filterLow, filterMode === 3 ? filterHigh-1 : maxHz)
        filterNotch = Math.min(maxHz, filterNotch)
        filterWidth = Math.min(maxHz, filterWidth)
        testHz = Math.min(maxHz,testHz)
        clipRate = analyzer.sampleRate
    }
    readonly property var capture: analyzer.capture
    readonly property string captureLabel: (capture.tap === 4 ? "" : "VFO " + capture.vfo + "   ") + tapNames[capture.tap]
    readonly property real scaleFactor: Math.min(Theme.uiScale, Math.max(1, width / 940))
    readonly property bool compact: width < 1000 * scaleFactor
    readonly property bool narrow: width < 840 * scaleFactor
    readonly property var channels: app.vfos.filter(v => v.present)
    readonly property var channel: channels.find(v => v.id === vfo) || ({})
    readonly property var tapNames: [qsTranslate("SDRX", "不对比"), qsTranslate("SDRX", "A · 解调"),
        qsTranslate("SDRX", "B · 滤波"), qsTranslate("SDRX", "C · 增益"), qsTranslate("SDRX", "D · 监听")]
    readonly property var stages: [1,2,3,4].filter(i => i !== tap)
    readonly property var fftSizes: [512,1024,2048,4096,8192,16384]
    readonly property var averages: [1,2,4,8,16,32]
    readonly property var timeBases: [0.5,1,2,5,10,20,50,100]
    readonly property var ranges: [40,60,80,100,120,140,160]
    readonly property var amplitudes: [0.02,0.05,0.1,0.25,0.5,1,2]
    readonly property var durations: [2,4,8,15,30,45]
    readonly property var pages: [qsTranslate("SDRX", "总览"), qsTranslate("SDRX", "频谱"),
        qsTranslate("SDRX", "示波器"), qsTranslate("SDRX", "立体声"), qsTranslate("SDRX", "失真测试"),
        qsTranslate("SDRX", "相关分析"), qsTranslate("SDRX", "频响")]
    readonly property var windows: [qsTranslate("SDRX", "矩形"), "Hann", "Hamming", "Blackman-Harris",
                                    "Blackman", "Flat top", "Nuttall"]
    readonly property var components: ["L","R","Mid","Side"]
    readonly property bool compare: external ? (fixture || inputInfo.pair > 0) : reference > 0 && !generating
    readonly property bool reviewing: analyzer.reviewing
    readonly property bool locked: !!m.ready && m.toneState === 6
    readonly property bool live: !!m.ready && !analyzer.frozen && !inputInfo.ended
    readonly property string units: density ? "dBFS/Hz" : "dBFS"
    readonly property string monitorName: m.monitor || app.settings["audio.monitor_route"] || "mix"
    readonly property string signalName: external ? inputInfo.label : generating ? qsTranslate("SDRX", "内部参考") : tap === 4 ? (monitorName === "mix" ?
        qsTranslate("SDRX", "混音") : "VFO " + monitorName) : "VFO " + (channel.name || "—")
    readonly property string unavailable: {
        if (m.error) return m.error
        if (m.ready) return ""
        if (inputInfo.ended) return qsTranslate("SDRX", "文件已结束，可减小 FFT 或从头读取")
        if (!app.running && receiverControls) return qsTranslate("SDRX", "开始接收后显示音频")
        if (m.stale) return qsTranslate("SDRX", "音频流已中断")
        if (m.boundary === 6) return qsTranslate("SDRX", "所选通道未启用或输出为 RAW I/Q")
        if (m.boundary === 7) return qsTranslate("SDRX", "两路无法对齐，请将监听路由切到所选 VFO")
        return qsTranslate("SDRX", "等待完整采样窗…")
    }
    property int page: 0
    property int tap: 3
    property int reference: 0
    property int vfo: 0
    property int componentIndex: 0
    property int fft: 4096
    property int windowIndex: 1
    property int average: 8
    property bool density: false
    property bool peakHold: false
    property int dbTop: 0
    property int dbRange: 120
    property int filterMode: 0
    property int filterLow: 180
    property int filterHigh: 3300
    property int filterNotch: 1000
    property int filterWidth: 100
    readonly property var filters: [qsTranslate("SDRX", "关闭"), qsTranslate("SDRX", "低通"),
        qsTranslate("SDRX", "高通"), qsTranslate("SDRX", "带通"), qsTranslate("SDRX", "陷波")]
    readonly property bool filtering: filterMode !== 0 && !toneEnabled && !(fixture && (inputInfo.wave === 0 || inputInfo.wave === 2))
    readonly property string filterDescription: {
        if (!filtering) return ""
        const parameters = ["",filterHigh,filterLow,filterLow+"–"+filterHigh,filterNotch+" / "+filterWidth]
        return filters[filterMode] + " " + parameters[filterMode] + " Hz"
    }
    property real timeBase: 10
    property real fullScale: 1
    property int edge: 1
    property int triggerSource: 0
    property real triggerLevel: 0
    property int seconds: 4
    property bool toneEnabled: false
    property bool internalSource: false
    readonly property bool generating: !external && page === 4 && internalSource && toneEnabled
    property int generatorDb: -12
    property int noiseDb: -80
    property real harmonicPercent: 1
    readonly property var harmonics: [0,0.01,0.1,0.5,1,2,5]
    property bool clipEnabled: false
    property int clipLength: 10
    property int clipRate: 48000
    property bool lossless: false
    property bool continuous: false
    property string captureReport: ""
    readonly property var clipRates: [analyzer.sampleRate].concat(
        [192000,176400,96000,88200,48000,44100,32000,24000,16000,12000,8000].filter(rate => rate < analyzer.sampleRate))
    readonly property var clipLengths: [1,2,5,10,15,30,45]
    property int testHz: 1000
    property bool twoTone: false
    property int imdFirst: 1300
    property int imdSecond: 1800
    readonly property bool imdMode: fixture ? inputInfo.wave === 2 : twoTone
    readonly property bool imdArmed: imdMode && page === 4 && toneEnabled && !fixture
    property bool cepstrum: false
    property int response: 0
    readonly property var responses: [qsTranslate("SDRX", "增益"),qsTranslate("SDRX", "相位"),qsTranslate("SDRX", "相干性"),
        qsTranslate("SDRX", "群延迟"),qsTranslate("SDRX", "脉冲响应")]
    property bool initialized: false
    property string notice: ""
    readonly property var engineOptions: ({ signal: tap, reference: reference, vfo: vfo, component: componentIndex,
        fft: fft, window: windowIndex, averages: average, density: density, testHz: toneEnabled && page === 4 && !imdMode ? testHz : 0,
        imdFirst: imdArmed ? imdFirst : 0, imdSecond: imdArmed ? imdSecond : 0,
        autoAlign: autoAlign, trace: page === 6 ? 3 : (page === 5 ? (cepstrum ? 2 : 1) : 0), retainAudio: clipEnabled,
        generator: generating, generatorDb: generatorDb, noiseDb: noiseDb, harmonicPercent: harmonicPercent,
        filter: filtering ? filterMode : 0, filterLow: filterLow, filterHigh: filterHigh,
        filterNotch: filterNotch, filterWidth: filterWidth })
    readonly property var plotOptions: ({ top: dbTop, range: dbRange, hold: peakHold, seconds: seconds,
        scopeMs: timeBase, fullScale: fullScale, edge: edge, trigger: triggerSource, level: triggerLevel,
        palette: app.settings["display.colormap"] || 0, response: response,
        paletteLow: app.settings["display.waterfall_low"], paletteHigh: app.settings["display.waterfall_high"] })
    onEngineOptionsChanged: if (initialized) Qt.callLater(applyOptions)
    function applyOptions() { analyzer.configure(engineOptions) }
    onTapChanged: if (reference === tap) reference = 0
    onWindowModeChanged: if (!windowMode) {
        analyzer.stopCapture()
        inputs.close()
        if (external) analyzer.selectInput({kind: 0})
        toneEnabled = false
        clipEnabled = false
        internalSource = false
    }
    onPageChanged: {
        if (page === 6 && !external && !compare) reference = tap === 1 ? 2 : 1
        if (page !== 4) { toneEnabled = false; internalSource = false }
        if (reviewing && page !== 0 && page !== 1) analyzer.leaveReview()
    }
    onChannelsChanged: if (initialized && !channels.some(v => v.id === vfo)) vfo = 0
    Component.onCompleted: {
        vfo = app.activeVfo
        initialized = true
        applyOptions()
    }
    function num(value, places, suffix) {
        return value === undefined || !isFinite(value) || value <= -250 ? "—" : Number(value).toFixed(places) + (suffix || "")
    }
    function pct(value) {
        return !locked ? "—" : (value < 0.0001 ? "<0.0001 %" : num(value,4," %"))
    }
    function notify(text) { notice = text; noticeTimer.restart() }
    function elapsed(seconds) {
        return Math.floor(seconds/60) + ":" + String(Math.floor(seconds%60)).padStart(2,"0")
    }
    Timer { id: noticeTimer; interval: 2600; onTriggered: root.notice = "" }
    Connections {
        target: app
        function onLanguageChanged() { root.notice = "" }
    }
    Connections {
        target: root.analyzer
        function onClipFinished(error) {
            if (error.length) {
                clipError.text = error
                clips.open()
            } else root.notify(qsTranslate("SDRX", "音频片段已保存"))
        }
        function onCaptureFinished(path,error,boundary,clipped) {
            const details = []
            if (error) details.push(qsTranslate("SDRX", "录音失败 · %1").arg(error))
            if (boundary) details.push(boundary === 3 ? qsTranslate("SDRX", "处理条件改变，录音已结束") :
                qsTranslate("SDRX", "采样中断，录音已结束"))
            if (clipped > 0) details.push(qsTranslate("SDRX", "%1 帧达到满刻度").arg(clipped))
            if (path) details.push(qsTranslate("SDRX", "录音文件 · %1").arg(path))
            root.captureReport = details.join("\n")
            if (root.windowMode && (error || boundary || clipped > 0)) clips.open()
            else if (path) root.notify(qsTranslate("SDRX", "录音已保存"))
        }
    }

    component Caption: Text {
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Math.round(12*root.scaleFactor)
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }
    component Readout: Caption {
        font.family: Theme.fontMono
        color: Theme.text
    }
    component Key: FlatButton {
        id: key
        compact: true
        implicitHeight: Math.round(29*root.scaleFactor)
        implicitWidth: Math.max(29, keyLabel.implicitWidth + 18)
        contentItem: Caption {
            id: keyLabel
            text: key.label
            color: key.checked ? Theme.accent : Theme.text
            font.weight: Font.DemiBold
            horizontalAlignment: Text.AlignHCenter
        }
    }
    component Choice: SelectField {
        // ComboBox resets its index when a translated list is replaced.
        // Keep the receiver's selection independent of the displayed text.
        required property int selected
        function syncIndex() { if (selected >= 0 && selected < count) currentIndex = selected }
        onSelectedChanged: syncIndex()
        onModelChanged: Qt.callLater(syncIndex)
        Component.onCompleted: syncIndex()
        implicitHeight: Math.round(30*root.scaleFactor)
        font.pixelSize: Math.round(12*root.scaleFactor)
        leftPadding: 8; rightPadding: 22
    }
    component GroupTitle: Caption {
        color: Theme.text
        font.weight: Font.DemiBold
        font.pixelSize: Math.round(13*root.scaleFactor)
        Layout.fillWidth: true
    }
    component Metric: RowLayout {
        property string label
        property string value
        property color ink: Theme.text
        Layout.fillWidth: true
        spacing: 6
        Caption { text: parent.label; Layout.fillWidth: true }
        Readout { text: parent.value; color: parent.ink; font.weight: Font.DemiBold }
    }
    component Rule: Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: 3; Layout.bottomMargin: 3
        implicitHeight: 1
        color: Theme.border
    }
    component LevelRow: ColumnLayout {
        id: meter
        property string channel
        property color ink
        property real rms
        property real peak
        Layout.fillWidth: true
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            Readout { text: meter.channel; font.bold: true; color: meter.ink; Layout.fillWidth: true }
            Readout { text: root.num(meter.rms,1); Layout.preferredWidth: 62*root.scaleFactor; horizontalAlignment: Text.AlignRight }
            Readout { text: root.num(meter.peak,1); Layout.preferredWidth: 62*root.scaleFactor; horizontalAlignment: Text.AlignRight
                      color: meter.peak >= 0 ? Theme.danger : Theme.text }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.round(6*root.scaleFactor)
            color: Theme.bg; radius: 2; clip: true
            Rectangle {
                height: parent.height; radius: 2
                width: parent.width*Math.max(0,Math.min(1,(meter.rms+60)/60))
                color: meter.ink
            }
            Repeater {
                model: 9
                Rectangle { required property int index; width: 1; height: parent.height; x: (index+1)*parent.width/10; color: Theme.surface }
            }
            Rectangle {
                visible: meter.peak > -60
                height: parent.height; width: 2
                x: Math.max(0,Math.min(parent.width-2,parent.width*(meter.peak+60)/60))
                color: meter.peak >= 0 ? Theme.danger : Theme.warning
            }
        }
    }
    component PlotCard: Rectangle {
        id: box
        required property int kind
        required property string heading
        property string summary: ""
        property Component tools
        property alias chart: plot
        Layout.fillHeight: true; Layout.fillWidth: true
        Layout.minimumHeight: 0
        radius: Theme.radius; color: Theme.surface
        border.color: Theme.border
        clip: true
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 1
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 11; Layout.rightMargin: 6
                Layout.preferredHeight: Math.round(36*root.scaleFactor)
                spacing: 8
                Caption {
                    text: box.heading; color: Theme.text; font.weight: Font.DemiBold
                    font.pixelSize: Math.round(13*root.scaleFactor)
                }
                Readout {
                    text: box.summary
                    color: Theme.textMuted; Layout.fillWidth: true; Layout.minimumWidth: 0
                }
                Loader { sourceComponent: box.tools }
            }
            AudioPlot {
                id: plot
                objectName: "audioChart" + box.kind
                Layout.fillWidth: true; Layout.fillHeight: true
                Layout.minimumHeight: 0
                analyzer: root.analyzer
                mode: box.kind
                theme: Theme
                options: root.plotOptions
                MouseArea {
                    anchors.fill: parent; hoverEnabled: true
                    cursorShape: Qt.CrossCursor
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPositionChanged: mouse => plot.track(mouse.x,mouse.y)
                    onExited: plot.track(-1,-1)
                    onClicked: mouse => {
                        if (mouse.button === Qt.RightButton) root.analyzer.clearMarkers()
                        else plot.select(mouse.x,mouse.y)
                    }
                    onWheel: wheel => plot.zoomAt(wheel.x, wheel.angleDelta.y > 0 ? 0.7 : 1/0.7)
                }
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.windowMode >= 2 ? 10 : 0
        spacing: 6
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: topBar.implicitHeight + 14
            color: Theme.surface; border.color: Theme.border; radius: Theme.radius
            ColumnLayout {
                id: topBar
                anchors.fill: parent; anchors.margins: 7
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 5
                    Rectangle {
                        implicitWidth: 7; implicitHeight: 7; radius: 4
                        Layout.leftMargin: 5
                        color: root.live ? Theme.accent : root.analyzer.frozen ? Theme.warning : Theme.textMuted
                    }
                    GroupTitle {
                        visible: !root.compact
                        text: qsTranslate("SDRX", "音频分析")
                        Layout.fillWidth: false
                        Layout.rightMargin: 5
                        font.pixelSize: Math.round(15*root.scaleFactor)
                    }
                    Key {
                        objectName: "audioInput"
                        label: qsTranslate("SDRX", "输入")
                        hint: qsTranslate("SDRX", "分析输入")
                        enabled: !root.capture.busy
                        checked: inputs.opened || root.external
                        onClicked: inputs.open()
                    }
                    Caption {
                        visible: root.external
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        text: root.signalName
                        color: Theme.text
                    }
                    Choice {
                        objectName: "audioVfoSelect"
                        visible: root.receiverControls && (root.tap !== 4 || root.compare)
                        Layout.preferredWidth: (root.narrow ? 56 : 84)*root.scaleFactor
                        model: root.channels.map(v => (root.narrow ? "" : "VFO ") + v.name)
                        selected: root.channels.findIndex(v => v.id === root.vfo)
                        onActivated: index => root.vfo = root.channels[index].id
                    }
                    Choice {
                        objectName: "audioTapSelect"
                        visible: root.receiverControls
                        Layout.preferredWidth: (root.compact ? 100 : 126)*root.scaleFactor
                        model: root.tapNames.slice(1)
                        selected: root.tap-1
                        onActivated: index => root.tap = index+1
                    }
                    Choice {
                        objectName: "audioComponent"
                        visible: !root.generating && !root.fixture && !root.split
                        Layout.preferredWidth: (root.narrow ? 62 : 75)*root.scaleFactor
                        model: root.components
                        selected: root.componentIndex
                        onActivated: index => root.componentIndex = index
                    }
                    Readout {
                        visible: root.generating
                        text: qsTranslate("SDRX", "内部参考") + "   " + root.testHz + " Hz   ·   " + root.generatorDb + " dBFS"
                        color: Theme.warning
                    }
                    Caption { visible: !root.narrow && root.receiverControls; text: qsTranslate("SDRX", "参考"); Layout.leftMargin: 4 }
                    Choice {
                        objectName: "audioReference"
                        visible: !root.narrow && root.receiverControls
                        Layout.preferredWidth: (root.compact ? 110 : 130)*root.scaleFactor
                        model: [root.tapNames[0]].concat(root.stages.map(i => root.tapNames[i]))
                        selected: root.stages.indexOf(root.reference)+1
                        onActivated: index => root.reference = index === 0 ? 0 : root.stages[index-1]
                    }
                    Item { visible: !root.external; Layout.fillWidth: true }
                    Key {
                        objectName: "audioFreeze"
                        label: root.analyzer.frozen ? qsTranslate("SDRX", "继续") : qsTranslate("SDRX", "冻结")
                        checked: root.analyzer.frozen; enabled: !!root.m.ready
                        onClicked: root.analyzer.frozen = !root.analyzer.frozen
                    }
                    Key {
                        objectName: "audioSetup"
                        label: qsTranslate("SDRX", "参数")
                        checked: setup.visible || root.filtering
                        hint: root.filtering ? root.filterDescription : qsTranslate("SDRX", "分析参数")
                        onClicked: setup.open()
                    }
                    Key {
                        objectName: "audioFloat"
                        label: root.windowMode === 1 ? qsTranslate("SDRX", "浮动") : qsTranslate("SDRX", "停靠")
                        onClicked: root.modeRequested(root.windowMode === 1 ? 2 : 1)
                    }
                    Key {
                        objectName: "audioFullscreen"
                        label: root.windowMode === 3 ? qsTranslate("SDRX", "还原") : qsTranslate("SDRX", "全屏")
                        onClicked: root.modeRequested(root.windowMode === 3 ? -1 : 3)
                    }
                    Key {
                        objectName: "audioClose"
                        label: "×"; hint: qsTranslate("SDRX", "关闭音频分析")
                        Accessible.name: hint
                        onClicked: root.modeRequested(0)
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    SegmentedControl {
                        id: tabs
                        objectName: "audioPage"
                        visible: !root.narrow
                        Layout.fillWidth: true; Layout.preferredHeight: 32*root.scaleFactor
                        model: root.pages
                        currentIndex: root.page
                        onActivated: index => root.page = index
                    }
                    Choice {
                        visible: root.narrow
                        Layout.preferredWidth: 139*root.scaleFactor
                        model: root.pages; selected: root.page
                        onActivated: index => root.page = index
                    }
                    Choice {
                        visible: root.narrow && root.receiverControls
                        Layout.preferredWidth: 130*root.scaleFactor
                        model: [root.tapNames[0]].concat(root.stages.map(i => root.tapNames[i]))
                        selected: root.stages.indexOf(root.reference)+1
                        onActivated: index => root.reference = index === 0 ? 0 : root.stages[index-1]
                    }
                    Item { visible: root.narrow; Layout.fillWidth: true }
                    Choice {
                        objectName: "audioFftSize"
                        visible: !root.compact || root.narrow
                        Layout.preferredWidth: 113*root.scaleFactor
                        model: root.fftSizes.map(size => "FFT  " + size)
                        selected: root.fftSizes.indexOf(root.fft)
                        onActivated: index => root.fft = root.fftSizes[index]
                    }
                    Key {
                        objectName: "audioPsd"
                        label: "PSD"; checked: root.density
                        hint: qsTranslate("SDRX", "切换单边功率谱密度与幅度谱")
                        onClicked: root.density = !root.density
                    }
                    Key {
                        objectName: "audioClip"
                        enabled: root.capture.recording || (!root.generating && !root.fixture && !root.capture.busy)
                        label: root.capture.recording ? qsTranslate("SDRX", "停止录音") :
                               root.capture.busy ? qsTranslate("SDRX", "正在保存…") : qsTranslate("SDRX", "录音")
                        checked: root.capture.recording || (root.clipEnabled && !root.generating)
                        hint: root.capture.busy ? root.captureLabel : qsTranslate("SDRX", "保存所选采样点的 WAV 或 FLAC")
                        onClicked: {
                            if (root.capture.recording) root.analyzer.stopCapture()
                            else { clipError.text = ""; clips.open() }
                        }
                    }
                    Key {
                        objectName: "audioCsv"
                        readonly property bool impulse: root.page === 6 && root.response === 4
                        label: impulse ? "IR CSV" : "CSV"
                        enabled: !!root.m.ready && !root.m.emptySlice && (!impulse || !!root.m.hasImpulse)
                        hint: impulse ? qsTranslate("SDRX", "导出脉冲响应") : qsTranslate("SDRX", "导出当前频谱")
                        onClicked: { root.analyzer.frozen = true; if (impulse) impulseDialog.open(); else exportDialog.open() }
                    }
                }
                RowLayout {
                    visible: root.inputInfo.kind === 1
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Readout { text: root.elapsed(position.pressed ? position.value : root.inputInfo.position) }
                    Slider {
                        id: position
                        objectName: "audioFilePosition"
                        Layout.fillWidth: true
                        from: 0; to: Math.max(.001,root.inputInfo.duration)
                        Connections {
                            target: root.analyzer
                            function onInputChanged() {
                                if (!position.pressed) position.value = root.analyzer.input.position
                            }
                        }
                        live: true
                        onMoved: if (!pressed) root.analyzer.seekInput(value)
                        onPressedChanged: if (!pressed && visible) root.analyzer.seekInput(value)
                    }
                    Readout { text: root.elapsed(root.inputInfo.duration) }
                    Key { label: qsTranslate("SDRX", "从头读取"); onClicked: root.analyzer.seekInput(0) }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
            spacing: 6
            Item {
                id: charts
                Layout.fillHeight: true; Layout.fillWidth: true
                Layout.minimumWidth: 0; Layout.minimumHeight: 0
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 6
                    PlotCard {
                        visible: root.page === 5 || root.page === 6
                        Layout.preferredHeight: 240
                        kind: AudioPlot.Auxiliary
                        heading: root.page === 6 ? qsTranslate("SDRX", "传递函数") + "  ·  H1" :
                                 root.cepstrum ? qsTranslate("SDRX", "实倒谱") : qsTranslate("SDRX", "自相关")
                        summary: root.page === 6 ? ["dB   /   Hz     γ² ≥ 0.60","°   /   Hz     γ² ≥ 0.60","γ²   /   Hz","ms   /   Hz     γ² ≥ 0.60","h(t)   /   ms"][root.response] :
                                 root.cepstrum ? qsTranslate("SDRX", "倒频率 · ms") : qsTranslate("SDRX", "延迟 · ms")
                        tools: Component {
                            Row {
                                spacing: 4
                                Choice {
                                    objectName: "audioResponseType"
                                    visible: root.page === 6
                                    width: 124*root.scaleFactor
                                    model: root.responses
                                    selected: root.response
                                    onActivated: index => root.response = index
                                }
                                Key { visible: root.page === 5; label: "ACF"; checked: !root.cepstrum; onClicked: root.cepstrum = false }
                                Key { visible: root.page === 5; label: qsTranslate("SDRX", "倒谱"); checked: root.cepstrum; onClicked: root.cepstrum = true }
                            }
                        }
                    }
                    PlotCard {
                        visible: root.page === 3
                        Layout.preferredHeight: 235
                        kind: AudioPlot.Vector
                        heading: qsTranslate("SDRX", "矢量示波器")
                        summary: "L / R     ·    M / S"
                        tools: Component { ScaleChoice {} }
                    }
                    PlotCard {
                        visible: root.page <= 1 || root.page === 4 || root.page === 6
                        Layout.preferredHeight: root.page === 6 ? 150 : 220
                        kind: AudioPlot.Spectrum
                        heading: (root.reviewing ? qsTranslate("SDRX", "历史切片") :
                                 root.density ? "Welch PSD" : qsTranslate("SDRX", "幅度频谱")) + "  ·  " + root.units
                        summary: root.reviewing ? "−" + root.num(root.analyzer.historyAge,3," s") :
                            (root.filtering ? root.filterDescription+"    " : "") +
                            (root.compare ? root.referenceName + "    " : "") + root.windows[root.windowIndex] +
                            "  ·  " + (root.m.averages || 0) + "/" + root.average
                        tools: Component {
                            Row {
                                spacing: 3
                                Key {
                                    visible: root.analyzer.lowHz > 0 || root.analyzer.highHz < root.analyzer.sampleRate/2
                                    label: "1∶1"; hint: qsTranslate("SDRX", "恢复全部频率")
                                    onClicked: root.analyzer.zoom(0,0)
                                }
                                Key {
                                    objectName: "audioPeakHold"; label: qsTranslate("SDRX", "峰值保持")
                                    checked: root.peakHold; enabled: !root.reviewing
                                    onClicked: { root.peakHold = !root.peakHold; if (root.peakHold) root.analyzer.clearHold() }
                                }
                                Key {
                                    visible: root.peakHold; label: "↺"
                                    hint: qsTranslate("SDRX", "清除峰值保持")
                                    onClicked: root.analyzer.clearHold()
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: root.analyzer.markers.length > 0 && (root.page < 2 || root.page === 4 || root.page === 6)
                        Layout.fillWidth: true; Layout.preferredHeight: 30*root.scaleFactor
                        radius: 5; color: Theme.surface
                        RowLayout {
                            anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 4
                            Repeater {
                                model: root.analyzer.markers
                                Readout {
                                    required property int index
                                    required property var modelData
                                    Layout.fillWidth: true
                                    color: index ? Theme.blue : Theme.warning
                                    text: "M"+(index+1)+"  "+root.num(modelData.hz,1," Hz")+"   "+root.num(modelData.db,1," "+root.units)
                                        + (root.compare && !root.compact ? "    Δ "+root.num(modelData.delta,1," dB") : "")
                                }
                            }
                            Readout {
                                readonly property var points: root.analyzer.markers
                                visible: points.length === 2
                                text: visible ? "Δ "+root.num(Math.abs(points[1].hz-points[0].hz),1," Hz") : ""
                            }
                            Key { label: "×"; hint: qsTranslate("SDRX", "清除标记"); onClicked: root.analyzer.clearMarkers() }
                        }
                    }
                    PlotCard {
                        id: waterfall
                        visible: root.page < 2
                        Layout.preferredHeight: 183
                        kind: AudioPlot.Waterfall
                        heading: qsTranslate("SDRX", "瀑布图") + "  ·  s"
                        summary: root.narrow ? "STFT" : "STFT  ·  " + (root.dbTop-root.dbRange) + " … " + root.dbTop + " dB"
                        tools: Component {
                            Row {
                                spacing: 4
                                Choice {
                                    objectName: "audioRange"
                                    width: 90*root.scaleFactor
                                    model: root.ranges.map(v => v+" dB")
                                    selected: root.ranges.indexOf(root.dbRange)
                                    onActivated: index => root.dbRange = root.ranges[index]
                                }
                                Choice {
                                    width: 70*root.scaleFactor
                                    model: root.durations.map(v => v+" s")
                                    selected: root.durations.indexOf(root.seconds)
                                    onActivated: index => root.seconds = root.durations[index]
                                }
                            }
                        }
                    }
                    RowLayout {
                        visible: waterfall.visible && root.analyzer.frozen
                        Layout.fillWidth: true
                        Caption { text: qsTranslate("SDRX", "瀑布回看") }
                        Slider {
                            objectName: "audioReview"
                            Layout.fillWidth: true; from: 0; to: Math.max(1,root.analyzer.historyCount-1)
                            stepSize: 1; snapMode: Slider.SnapAlways
                            value: root.analyzer.historyIndex
                            onMoved: root.analyzer.historyIndex = Math.round(value)
                        }
                        Readout { text: "−" + root.num(root.analyzer.historyAge,3," s") }
                        Key { label: qsTranslate("SDRX", "最新"); onClicked: root.analyzer.leaveReview() }
                    }
                    PlotCard {
                        visible: root.page === 2 || root.page === 3 || root.page === 4 || root.page === 5 ||
                                 (root.page === 0 && charts.height > 425*root.scaleFactor)
                        Layout.preferredHeight: 152
                        kind: AudioPlot.Scope
                        heading: qsTranslate("SDRX", "示波器") + "  ·  ms"
                        summary: "L / R     ±" + root.fullScale + " FS"
                        tools: Component {
                            Row {
                                spacing: 4
                                ScaleChoice { visible: !root.narrow && root.page !== 3 }
                                Choice {
                                    objectName: "audioTimeBase"
                                    width: 98*root.scaleFactor
                                    model: root.timeBases.map(v => v+" ms")
                                    selected: root.timeBases.indexOf(root.timeBase)
                                    onActivated: index => root.timeBase = root.timeBases[index]
                                }
                            }
                        }
                    }
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.min(parent.width-24, missingInfo.implicitWidth + 32)
                    height: missingInfo.implicitHeight + 24
                    color: Theme.surface; border.color: Theme.border; radius: 8
                    visible: root.unavailable.length > 0 || (root.page === 6 && (!root.compare || root.average === 1)) || !!root.m.emptySlice
                    Column {
                        id: missingInfo
                        anchors.centerIn: parent; spacing: 10
                        Caption {
                            color: Theme.text
                            text: root.unavailable || (root.m.emptySlice ? qsTranslate("SDRX", "此处为采样缺口") :
                                qsTranslate("SDRX", "请选择参考点并至少平均两帧"))
                        }
                        Key {
                            anchors.horizontalCenter: parent.horizontalCenter
                            visible: !app.running && root.receiverControls
                            label: qsTranslate("SDRX", "开始接收")
                            onClicked: root.receiveRequested()
                        }
                    }
                }
            }
            Rectangle {
                Layout.preferredWidth: (root.narrow ? 203 : (root.compact ? 222 : 252))*root.scaleFactor
                Layout.fillHeight: true; Layout.minimumHeight: 0
                color: Theme.surface; radius: Theme.radius; border.color: Theme.border
                ScrollView {
                    id: scroll
                    anchors.fill: parent; anchors.margins: 10
                    clip: true
                    contentWidth: Math.max(0, width - 10)
                    contentHeight: metrics.implicitHeight
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical.width: 8
                    ColumnLayout {
                        id: metrics
                        width: scroll.contentWidth
                        spacing: 6
                        RowLayout {
                            Layout.fillWidth: true
                            GroupTitle {
                                text: root.analyzer.frozen ? qsTranslate("SDRX", "冻结读数") : qsTranslate("SDRX", "电平") + "  ·  dBFS"
                            }
                            Caption {
                                font.bold: true
                                color: root.m.clip || root.m.overload ? Theme.danger : Theme.textMuted
                                text: root.m.overload ? "ADC CLIP" : root.m.clip ? "CLIP" : "RMS    /    Peak"
                            }
                        }
                        LevelRow {
                            channel: "L"; ink: Theme.accent
                            rms: root.m.ready ? root.m.rmsL : -300; peak: root.m.ready ? root.m.peakL : -300
                        }
                        LevelRow {
                            channel: "R"; ink: Theme.blue
                            rms: root.m.ready ? root.m.rmsR : -300; peak: root.m.ready ? root.m.peakR : -300
                        }
                        Caption {
                            Layout.fillWidth: true
                            visible: root.filtering
                            color: Theme.warning
                            text: qsTranslate("SDRX", "分析滤波") + "   " + root.filterDescription
                        }
                        Rule {}
                        Choice {
                            objectName: "distortionMode"
                            visible: root.page === 4 && !root.fixture
                            Layout.fillWidth: true
                            model: [qsTranslate("SDRX","单音测试"),qsTranslate("SDRX","双音 IM3")]
                            selected: root.twoTone ? 1 : 0
                            onActivated: index => {
                                root.internalSource = false
                                root.toneEnabled = false
                                root.twoTone = index === 1
                            }
                        }
                        ColumnLayout {
                            visible: root.page === 4 && root.imdMode
                            Layout.fillWidth: true
                            spacing: 7
                            GroupTitle { text: qsTranslate("SDRX","三阶互调 · 估算") }
                            NumberField {
                                visible: !root.fixture; Layout.fillWidth: true
                                from: 20; to: root.maxHz; value: root.imdFirst
                                textFromValue: value => "f1  " + value + " Hz"
                                valueFromText: text => parseInt(text.replace("f1",""))
                                onValueModified: root.imdFirst = value
                            }
                            NumberField {
                                visible: !root.fixture; Layout.fillWidth: true
                                from: 20; to: root.maxHz; value: root.imdSecond
                                textFromValue: value => "f2  " + value + " Hz"
                                valueFromText: text => parseInt(text.replace("f2",""))
                                onValueModified: root.imdSecond = value
                            }
                            Key {
                                objectName: "audioImdArm"
                                visible: !root.fixture; Layout.fillWidth: true
                                label: root.imdArmed ? qsTranslate("SDRX","停止测试") : qsTranslate("SDRX","启用双音测试")
                                checked: root.imdArmed
                                onClicked: {
                                    if (!root.imdArmed && root.fft < 4096) root.fft = 4096
                                    root.toneEnabled = !root.toneEnabled
                                }
                            }
                            Caption {
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                color: root.m.imdState === 4 ? Theme.accent : Theme.warning
                                text: [qsTranslate("SDRX","指定两个稳定测试音，f1 低于 f2。"),
                                    qsTranslate("SDRX","频率重叠或超出量程，请调整频率或增加 FFT 点数。"),
                                    qsTranslate("SDRX","检测到削波，读数无效。"),
                                    qsTranslate("SDRX","未找到两条稳定主线"),
                                    qsTranslate("SDRX","双音已锁定")][root.m.imdState || 0]
                            }
                            Metric { label: "f1"; value: root.num(root.m.imdFirst,2," Hz") }
                            Metric { label: "f2"; value: root.num(root.m.imdSecond,2," Hz") }
                            Metric { label: "2f1 − f2"; value: root.num(root.m.imdLower,2," dBc") }
                            Metric { label: "2f2 − f1"; value: root.num(root.m.imdUpper,2," dBc") }
                            Metric { label: "IMD3"; value: root.num(root.m.imdPercent,5," %"); ink: Theme.accent }
                            Caption {
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                text: qsTranslate("SDRX","每侧以对应主音为参考。合计为两侧三阶产物与两主音的总功率比开方，含同频噪声和杂散。")
                            }
                            Rule {}
                        }
                        ColumnLayout {
                            visible: root.page === 4 && !root.imdMode
                            Layout.fillWidth: true
                            spacing: 6
                            GroupTitle { text: qsTranslate("SDRX", "指定单音 · 估算") }
                            CheckBox {
                                objectName: "audioInternalSource"
                                visible: !root.external
                                enabled: !root.capture.busy
                                text: qsTranslate("SDRX", "内部信号源")
                                checked: root.internalSource
                                font.pixelSize: Math.round(12*root.scaleFactor)
                                onClicked: {
                                    root.internalSource = checked
                                    if (checked && root.fft < 4096) root.fft = 4096
                                    root.toneEnabled = checked
                                }
                            }
                            NumberField {
                                objectName: "audioTestHz"
                                Layout.fillWidth: true
                                visible: !root.fixture
                                from: 20; to: Math.min(9900,root.maxHz)
                                value: root.testHz
                                textFromValue: value => value + " Hz"
                                valueFromText: text => parseInt(text)
                                onValueModified: root.testHz = value
                            }
                            Key {
                                objectName: "audioToneArm"
                                visible: !root.fixture
                                Layout.fillWidth: true
                                checked: root.toneEnabled
                                label: root.toneEnabled ? qsTranslate("SDRX", "停止测试") : qsTranslate("SDRX", "启用单音测试")
                                onClicked: {
                                    if (!root.toneEnabled && root.fft < 4096) root.fft = 4096
                                    root.toneEnabled = !root.toneEnabled
                                }
                            }
                            Caption {
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                color: root.locked ? Theme.accent : Theme.warning
                                text: [qsTranslate("SDRX", "仅适用于已知、稳定的单一正弦信号。"),
                                    qsTranslate("SDRX", "分辨率不足，请增加 FFT 点数。"),
                                    qsTranslate("SDRX", "检测到削波，读数无效。"),
                                    qsTranslate("SDRX", "未找到指定测试音"),
                                    qsTranslate("SDRX", "等待连续三窗稳定"),
                                    qsTranslate("SDRX", "杂散过强，未锁定"),
                                    qsTranslate("SDRX", "单音已锁定")][root.m.toneState || 0]
                            }
                            Metric { label: qsTranslate("SDRX", "基波"); value: root.num(root.m.toneHz,2," Hz") }
                            Metric { label: "SNR"; value: root.num(root.m.snr,2," dB") }
                            Metric { label: "SINAD"; value: root.num(root.m.sinad,2," dB") }
                            Metric { label: "THD"; value: root.pct(root.m.thd) }
                            Metric { label: "THD+N"; value: root.pct(root.m.thdn) }
                            Repeater {
                                model: root.m.harmonics || []
                                Metric {
                                    required property int index
                                    required property real modelData
                                    label: "H" + (index + 2)
                                    value: root.num(modelData,2," dBc")
                                }
                            }
                            Caption {
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                text: qsTranslate("SDRX", "20 Hz 至 20 kHz，不超过奈奎斯特频率。测量带内第 2 至 10 次谐波。锁定容差 ±1%，THD+N 不超过 10%。")
                            }
                            GridLayout {
                                visible: root.internalSource
                                Layout.fillWidth: true
                                columns: 2
                                Caption { text: qsTranslate("SDRX", "峰值") }
                                NumberField {
                                    Layout.fillWidth: true; Layout.minimumWidth: 104
                                    from: -60; to: -3; value: root.generatorDb
                                    onValueModified: root.generatorDb = value
                                }
                                Caption { text: qsTranslate("SDRX", "噪声") }
                                NumberField {
                                    Layout.fillWidth: true; Layout.minimumWidth: 104
                                    from: -120; to: -40; value: root.noiseDb
                                    onValueModified: root.noiseDb = value
                                }
                                Caption { text: qsTranslate("SDRX", "二次谐波") }
                                Choice {
                                    Layout.fillWidth: true; Layout.minimumWidth: 104
                                    model: root.harmonics.map(v => v + " %")
                                    selected: root.harmonics.indexOf(root.harmonicPercent)
                                    onActivated: index => root.harmonicPercent = root.harmonics[index]
                                }
                            }
                            Caption {
                                visible: root.internalSource
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                text: qsTranslate("SDRX", "内部参考只供分析。峰值和宽带白噪声 RMS 均以 dBFS 设置，不送入播放、录制或网络。")
                            }
                            Rule {}
                        }
                        ColumnLayout {
                            visible: root.page === 2
                            Layout.fillWidth: true
                            GroupTitle { text: qsTranslate("SDRX", "边沿触发") }
                            Choice {
                                objectName: "audioTrigger"
                                Layout.fillWidth: true
                                model: [qsTranslate("SDRX", "自由运行"), qsTranslate("SDRX", "上升沿"), qsTranslate("SDRX", "下降沿")]
                                selected: root.edge; onActivated: index => root.edge = index
                            }
                            Choice {
                                Layout.fillWidth: true
                                enabled: root.edge > 0
                                model: root.components.map(c => qsTranslate("SDRX", "触发源") + "   " + c)
                                selected: root.triggerSource; onActivated: index => root.triggerSource = index
                            }
                            Metric { label: qsTranslate("SDRX", "阈值"); value: root.num(root.triggerLevel,2," FS") }
                            Slider {
                                Layout.fillWidth: true; enabled: root.edge > 0
                                from: -1; to: 1; stepSize: 0.01; value: root.triggerLevel
                                onMoved: root.triggerLevel = value
                            }
                            ScaleChoice { Layout.fillWidth: true }
                            Metric { label: "L   P–P"; value: root.num(root.m.ppL,4," FS") }
                            Metric { label: "R   P–P"; value: root.num(root.m.ppR,4," FS") }
                            Rule {}
                        }
                        ColumnLayout {
                            visible: root.compare || root.page === 6
                            Layout.fillWidth: true
                            GroupTitle { text: qsTranslate("SDRX", "同步对比") }
                            Caption {
                                visible: root.compare
                                text: (root.external ? (root.split ? "R" : qsTranslate("SDRX", "分析输出")) : root.tapNames[root.tap]) + "  /  " + root.referenceName
                                color: Theme.blue; Layout.fillWidth: true
                            }
                            CheckBox {
                                objectName: "audioAutoAlign"
                                visible: root.compare
                                checked: root.autoAlign
                                text: qsTranslate("SDRX", "自动延迟补偿")
                                font.pixelSize: Math.round(12*root.scaleFactor)
                                onClicked: root.autoAlign = checked
                            }
                            Metric { label: "Δ RMS"; value: root.num(root.m.relativeDb,2," dB"); ink: Theme.accent }
                            Metric { label: qsTranslate("SDRX", "延迟补偿"); value: isFinite(root.m.delay) ? (root.m.delay*1000/root.analyzer.sampleRate).toFixed(4)+" ms" : "—" }
                            Caption {
                                visible: root.autoAlign && root.compare && !!root.m.ready
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                color: root.m.autoAligned ? Theme.accent : Theme.warning
                                text: root.m.autoAligned ? qsTranslate("SDRX", "相关峰 %1 · %2 帧").arg(root.num(root.m.delayConfidence,3)).arg(Number(root.m.delay).toFixed(3)) :
                                    qsTranslate("SDRX", "相关峰不明确，沿用已知延迟")
                            }
                            Caption {
                                visible: root.page === 6 && root.response === 4 && !!root.m.ready && !root.m.hasImpulse
                                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warning
                                text: qsTranslate("SDRX", "有效频点不足，请检查宽带参考信号和平均次数。")
                            }
                            Caption {
                                visible: root.page === 6; Layout.fillWidth: true; wrapMode: Text.Wrap
                                text: qsTranslate("SDRX", "H1 为当前点相对参考点的频响。增益和相位仅显示参考能量充足且相干性 ≥ 0.60 的频点。请使用宽带激励。")
                            }
                            Rule {}
                        }
                        ColumnLayout {
                            visible: root.page !== 3 && root.page !== 2
                            Layout.fillWidth: true
                            spacing: 4
                            Caption { text: qsTranslate("SDRX", "主峰频率") + "  ·  " + (root.split ? "R" : root.generating || root.fixture ? "L" : root.components[root.componentIndex]) }
                            Readout {
                                objectName: "audioPeakReadout"
                                Layout.fillWidth: true
                                text: root.num(root.m.peakHz,2," Hz")
                                font.pixelSize: Math.round((root.narrow ? 19 : 23)*root.scaleFactor)
                                font.weight: Font.DemiBold
                                color: Theme.accent
                            }
                            Metric { label: qsTranslate("SDRX", "主峰"); value: root.num(root.m.peakDb,1," "+root.units) }
                            Metric { label: qsTranslate("SDRX", "底噪"); value: root.num(root.m.floor,1," dBFS/Hz") }
                            Metric { label: "ENBW"; value: root.num(root.m.enbw,2," Hz") }
                            Rule {}
                        }
                        GroupTitle { text: qsTranslate("SDRX", "立体声") }
                        AudioPlot {
                            visible: root.page !== 3 && root.page !== 4 && root.page !== 2
                            objectName: "audioPhase"
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.max(108,Math.min(186,scroll.height - (root.compare ? 515 : 410)))
                            analyzer: root.analyzer; theme: Theme; mode: AudioPlot.Vector; options: root.plotOptions
                        }
                        Metric {
                            label: qsTranslate("SDRX", "相位相关")
                            value: root.num(root.m.correlation,3)
                            ink: root.m.correlation < 0 ? Theme.warning : Theme.text
                        }
                        Rectangle {
                            Layout.fillWidth: true; implicitHeight: 5; radius: 2; color: Theme.bg
                            Rectangle { anchors.centerIn: parent; width: 1; height: parent.height; color: Theme.textMuted }
                            Rectangle {
                                visible: isFinite(root.m.correlation)
                                x: visible ? (parent.width-width)*(1+root.m.correlation)/2 : 0
                                width: 5; height: 9; radius: 2; y: -2
                                color: root.m.correlation < 0 ? Theme.warning : Theme.accent
                            }
                        }
                        Metric { label: qsTranslate("SDRX", "平衡") + "  R − L"; value: root.num(root.m.balance,2," dB") }
                        Rule {}
                        GroupTitle { text: qsTranslate("SDRX", "响度") + "  ·  LUFS" }
                        Metric { label: "M    400 ms"; value: root.num(root.m.momentary,1) }
                        Metric { label: "S    3 s"; value: root.num(root.m.shortTerm,1) }
                        Metric { label: qsTranslate("SDRX", "积分响度"); value: root.num(root.m.integrated,1) }
                        Metric { label: "LRA"; value: root.num(root.m.lra,1," LU") }
                        Metric { label: qsTranslate("SDRX", "真峰值估计"); value: root.num(root.m.truePeak,2," dBTP") }
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: !root.external && (app.networkSource || !!app.settings["decoder.udp_port"])
                            Rule {}
                            GroupTitle { text: qsTranslate("SDRX", "传输监测") }
                            Metric {
                                visible: app.networkSource
                                label: qsTranslate("SDRX", "IQ 序号缺失率")
                                value: app.frontendStatus.packetLossPercent >= 0 ?
                                    root.num(app.frontendStatus.packetLossPercent,3," %") : "—"
                            }
                            Metric {
                                visible: app.networkSource
                                label: qsTranslate("SDRX", "调谐往返")
                                value: app.frontendStatus.roundTripMs >= 0 ? root.num(app.frontendStatus.roundTripMs,1," ms") : "—"
                            }
                            Metric {
                                visible: !!app.settings["decoder.udp_port"]
                                label: qsTranslate("SDRX", "UDP 本机排队")
                                value: app.recordingProgress.udpQueueMs >= 0 ? root.num(app.recordingProgress.udpQueueMs,2," ms") : "—"
                            }
                            Metric {
                                visible: !!app.settings["decoder.udp_port"]
                                label: qsTranslate("SDRX", "UDP 发送 / 出错")
                                value: app.recordingProgress.udpPackets + " / " + app.recordingProgress.udpErrors
                            }
                            Metric {
                                visible: !!app.settings["decoder.udp_port"]
                                label: qsTranslate("SDRX", "跳过音频块")
                                value: String(app.recordingProgress.udpSkipped)
                            }
                            Metric { label: qsTranslate("SDRX", "播放缓冲"); value: root.num(app.audioBufferMs,1," ms") }
                        }
                        Rule {}
                        Caption {
                            Layout.fillWidth: true; wrapMode: Text.Wrap
                            text: qsTranslate("SDRX", "滚轮缩放频轴，单击添加标记，右击清除。单击瀑布图冻结并查看历史切片。")
                        }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 6; Layout.rightMargin: 6
            spacing: 12
            Caption {
                color: root.analyzer.frozen ? Theme.warning : Theme.accent
                font.weight: Font.DemiBold
                text: root.analyzer.frozen ? qsTranslate("SDRX", "已冻结") : root.inputInfo.ended ? qsTranslate("SDRX", "已结束") : root.live ? qsTranslate("SDRX", "实时") : qsTranslate("SDRX", "等待")
            }
            Readout { text: (root.external ? "" : root.signalName + "   ·   ") + (root.analyzer.sampleRate/1000) + " kHz   ·   Δf " + root.num(root.analyzer.sampleRate/root.fft,2," Hz") }
            Readout {
                visible: root.capture.busy
                color: Theme.danger
                font.bold: true
                text: "REC   " + root.captureLabel + "   " + root.elapsed(root.capture.seconds)
            }
            Caption {
                Layout.fillWidth: true
                color: root.m.gaps || root.m.dropped || root.m.skipped ? Theme.warning : Theme.textMuted
                text: root.notice || (qsTranslate("SDRX", "缺口 %1  ·  分析丢帧 %2  ·  跳过显示 %3")
                    .arg(root.m.gaps || 0).arg(root.m.dropped || 0).arg(root.m.skipped || 0))
            }
            Caption {
                visible: !root.compact && !root.capture.busy
                text: root.analyzer.frozen ? qsTranslate("SDRX", "回看仅改变频谱切片") :
                      "STFT 50%    ·    " + root.windows[root.windowIndex] + "    ·    " + root.average + "×"
            }
        }
    }

    component ScaleChoice: Choice {
        width: 102*root.scaleFactor
        model: root.amplitudes.map(v => "±" + v + " FS")
        selected: root.amplitudes.indexOf(root.fullScale)
        onActivated: index => root.fullScale = root.amplitudes[index]
    }
    Popup {
        id: setup
        objectName: "audioSetupPanel"
        anchors.centerIn: Overlay.overlay
        width: Math.min(484*root.scaleFactor, root.width-22)
        height: Math.min(settingsContent.implicitHeight+34, root.height-14)
        modal: true; focus: true; padding: 14
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
        contentItem: ScrollView {
            id: settingsScroll
            clip: true; contentWidth: Math.max(0, width - 12)
            contentHeight: settingsContent.implicitHeight
            rightPadding: 12
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: settingsContent
                width: settingsScroll.contentWidth
                spacing: 9
                RowLayout {
                    Layout.fillWidth: true
                    GroupTitle { text: qsTranslate("SDRX", "分析参数") }
                    Key { label: qsTranslate("SDRX", "关闭"); onClicked: setup.close() }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2; columnSpacing: 12; rowSpacing: 6
                    Caption { text: qsTranslate("SDRX", "FFT 点数") }
                    Caption { text: qsTranslate("SDRX", "窗函数") }
                    Choice {
                        Layout.fillWidth: true; Layout.preferredWidth: 180
                        model: root.fftSizes; selected: root.fftSizes.indexOf(root.fft)
                        onActivated: index => root.fft = root.fftSizes[index]
                    }
                    Choice {
                        objectName: "audioWindowFunction"
                        Layout.fillWidth: true; Layout.preferredWidth: 180
                        model: root.windows; selected: root.windowIndex
                        onActivated: index => root.windowIndex = index
                    }
                    Caption { text: qsTranslate("SDRX", "功率平均 · 帧") }
                    Caption { text: qsTranslate("SDRX", "显示范围") }
                    Choice {
                        Layout.fillWidth: true
                        model: root.averages; selected: root.averages.indexOf(root.average)
                        onActivated: index => root.average = root.averages[index]
                    }
                    Choice {
                        Layout.fillWidth: true
                        model: root.ranges.map(v => v + " dB"); selected: root.ranges.indexOf(root.dbRange)
                        onActivated: index => root.dbRange = root.ranges[index]
                    }
                }
                Metric {
                    label: qsTranslate("SDRX", "频谱与瀑布图上限")
                    value: root.dbTop + " " + root.units
                }
                Slider {
                    Layout.fillWidth: true; from: -100; to: 20; stepSize: 1
                    value: root.dbTop; onMoved: root.dbTop = Math.round(value)
                }
                Caption {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: qsTranslate("SDRX", "频谱按线性功率滑动平均，窗重叠 50%。底噪为单边 PSD 的中位数。瀑布图使用未平均的短时频谱。")
                }
                Rule {}
                RowLayout {
                    Layout.fillWidth: true
                    GroupTitle { text: qsTranslate("SDRX", "分析滤波") }
                    Choice {
                        objectName: "audioAnalysisFilter"
                        Layout.preferredWidth: 167*root.scaleFactor
                        model: root.filters
                        selected: root.filterMode
                        enabled: !root.toneEnabled
                        onActivated: index => {
                            if (index === 3 && root.filterLow >= root.filterHigh) {
                                root.filterLow = 180
                                root.filterHigh = 3300
                            }
                            root.filterMode = index
                        }
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    visible: root.filtering
                    columns: 2; columnSpacing: 12; rowSpacing: 5
                    Caption { visible: highpass.visible; text: qsTranslate("SDRX", "高通截止 · Hz") }
                    NumberField {
                        id: highpass
                        visible: root.filterMode === 2 || root.filterMode === 3
                        Layout.fillWidth: true
                        from: 20; to: root.filterMode === 3 ? root.filterHigh-1 : root.maxHz
                        value: root.filterLow
                        onValueModified: root.filterLow = value
                    }
                    Caption { visible: lowpass.visible; text: qsTranslate("SDRX", "低通截止 · Hz") }
                    NumberField {
                        id: lowpass
                        objectName: "audioLowPassHz"
                        visible: root.filterMode === 1 || root.filterMode === 3
                        Layout.fillWidth: true
                        from: root.filterMode === 3 ? root.filterLow+1 : 20; to: root.maxHz
                        value: root.filterHigh
                        onValueModified: root.filterHigh = value
                    }
                    Caption { visible: root.filterMode === 4; text: qsTranslate("SDRX", "陷波中心 · Hz") }
                    NumberField {
                        visible: root.filterMode === 4; Layout.fillWidth: true
                        from: 20; to: root.maxHz; value: root.filterNotch
                        onValueModified: root.filterNotch = value
                    }
                    Caption { visible: root.filterMode === 4; text: qsTranslate("SDRX", "带宽 · Hz") }
                    NumberField {
                        visible: root.filterMode === 4; Layout.fillWidth: true
                        from: 5; to: Math.min(4000,root.maxHz); value: root.filterWidth
                        onValueModified: root.filterWidth = value
                    }
                }
                Caption {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: root.toneEnabled ? qsTranslate("SDRX", "失真测试期间自动旁路分析滤波，保留带内谐波和噪声。") :
                        qsTranslate("SDRX", "只处理分析主路和回看片段。参考路、监听、网络及连续录音保持原始采样点的信号。")
                }
                Rule {}
                GroupTitle { text: qsTranslate("SDRX", "采样位置") }
                Caption {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: qsTranslate("SDRX", "A  解调后、去加重和静噪前的 48 kHz 音频\nB  滤波和降噪后，AGC 前\nC  AGC 后，声道效果和混音前\nD  监听音量与平衡后，送入播放队列前")
                }
                Caption {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: qsTranslate("SDRX", "D 跟随监听路由和静音。与 D 对比时请单独监听所选 VFO。更改测量条件会重置历史和响度积分。")
                }
                RowLayout {
                    Layout.fillWidth: true
                    Key { label: qsTranslate("SDRX", "重置测量"); onClicked: { root.analyzer.reset(); setup.close() } }
                    Key { label: qsTranslate("SDRX", "清除标记"); onClicked: root.analyzer.clearMarkers() }
                    Item { Layout.fillWidth: true }
                    Key { label: qsTranslate("SDRX", "恢复频轴"); onClicked: root.analyzer.zoom(0,0) }
                }
            }
        }
    }
    Popup {
        id: clips
        objectName: "audioClipPanel"
        anchors.centerIn: Overlay.overlay
        width: Math.min(465*root.scaleFactor, root.width-22)
        height: Math.min(clipControls.implicitHeight+34, root.height-14)
        modal: true; focus: true; padding: 14
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
        contentItem: ScrollView {
            id: clipScroll
            clip: true
            contentWidth: Math.max(0,width-10)
            contentHeight: clipControls.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: clipControls
                width: clipScroll.contentWidth
                spacing: 10
                RowLayout {
                    Layout.fillWidth: true
                    GroupTitle { text: root.signalName + (root.external ? "" : "   ·   " + root.tapNames[root.tap]) }
                    Key { label: qsTranslate("SDRX", "关闭"); onClicked: clips.close() }
                }
                SegmentedControl {
                    visible: !root.external
                    Layout.fillWidth: true
                    Layout.preferredHeight: 32*root.scaleFactor
                    model: [qsTranslate("SDRX", "音频片段"),qsTranslate("SDRX", "连续录音")]
                    currentIndex: root.continuous ? 1 : 0
                    onActivated: index => root.continuous = index === 1
                }
                Caption {
                    visible: root.filtering
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warning
                    text: root.continuous ? qsTranslate("SDRX", "连续录音将旁路分析滤波") :
                        qsTranslate("SDRX", "片段将包含分析滤波") + "   ·   "+root.filterDescription
                }
                CheckBox {
                    objectName: "audioClipEnabled"
                    visible: !root.continuous
                    text: qsTranslate("SDRX", "缓存所选采样点的双声道音频")
                    checked: root.clipEnabled
                    onClicked: root.clipEnabled = checked
                }
                Caption {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: root.continuous ?
                        qsTranslate("SDRX", "连续录制所选采样点，48 kHz 双声道 PCM16。切换分析视图或冻结读数不影响录音。停收、关闭工作区、处理条件改变或采样中断时结束。请选择新文件名。") :
                        qsTranslate("SDRX", "仅在工作区打开时缓存，最长 45 秒。以当前帧或选中的瀑布行为终点，遇到缺口会缩短片段。保存为双声道 PCM16，超过满刻度的样本会限幅。")
                }
                Metric {
                    visible: !root.continuous
                    label: qsTranslate("SDRX", "连续可用")
                    value: root.num(root.analyzer.clipSeconds,2," s"); ink: Theme.accent
                }
                RowLayout {
                    Layout.fillWidth: true
                    Choice {
                        Layout.fillWidth: true
                        model: ["WAV", "FLAC"]
                        selected: root.lossless ? 1 : 0
                        onActivated: index => root.lossless = index === 1
                    }
                    Choice {
                        visible: !root.continuous
                        Layout.fillWidth: true
                        model: root.clipRates.map(v => v + " Hz")
                        selected: root.clipRates.indexOf(root.clipRate)
                        onActivated: index => root.clipRate = root.clipRates[index]
                    }
                    Choice {
                        visible: !root.continuous
                        Layout.fillWidth: true
                        model: root.clipLengths.map(v => v + " s")
                        selected: root.clipLengths.indexOf(root.clipLength)
                        onActivated: index => root.clipLength = root.clipLengths[index]
                    }
                }
                Caption {
                    visible: root.continuous && root.lossless
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: qsTranslate("SDRX", "先写同目录临时 WAV，停止后由 Windows 转为 FLAC。请留出两份文件的空间。转换失败时保留 WAV。")
                }
                Caption {
                    visible: root.continuous && !root.live
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warning
                    text: qsTranslate("SDRX", "请在实时接收且未冻结时开始录音")
                }
                Caption {
                    visible: root.captureReport.length > 0
                    Layout.fillWidth: true; wrapMode: Text.WrapAnywhere
                    text: root.captureReport
                }
                Caption {
                    id: clipError
                    visible: text.length > 0
                    color: Theme.danger; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                Key {
                    visible: !root.continuous
                    Layout.fillWidth: true
                    label: root.analyzer.saving ? qsTranslate("SDRX", "正在保存…") :
                        qsTranslate("SDRX", "保存片段") + "   ·   " + root.num(Math.min(root.analyzer.clipSeconds,root.clipLength),2," s")
                    enabled: !root.analyzer.saving && root.analyzer.clipSeconds > 0
                    onClicked: {
                        root.analyzer.frozen = true
                        clips.close()
                        clipDialog.open()
                    }
                }
                Key {
                    visible: root.continuous
                    objectName: "audioCaptureStart"
                    Layout.fillWidth: true
                    enabled: root.live && !root.generating && !root.capture.busy
                    label: qsTranslate("SDRX", "开始连续录音")
                    onClicked: { clips.close(); captureDialog.open() }
                }
            }
        }
    }
    FileDialog {
        id: captureDialog
        title: qsTranslate("SDRX", "开始连续录音")
        fileMode: FileDialog.SaveFile
        nameFilters: root.lossless ? ["FLAC (*.flac)"] : ["WAV (*.wav)"]
        defaultSuffix: root.lossless ? "flac" : "wav"
        onAccepted: {
            root.captureReport = ""
            if (!root.analyzer.startCapture(selectedFile))
                root.notify(qsTranslate("SDRX", "无法开始录音，请检查采样点和文件格式"))
        }
    }
    FileDialog {
        id: clipDialog
        title: qsTranslate("SDRX", "保存片段")
        fileMode: FileDialog.SaveFile
        nameFilters: root.lossless ? ["FLAC (*.flac)"] : ["WAV (*.wav)"]
        defaultSuffix: root.lossless ? "flac" : "wav"
        onAccepted: if (!root.analyzer.exportClip(selectedFile,root.clipLength,root.clipRate))
            root.notify(qsTranslate("SDRX", "没有可保存的音频或文件格式无效"))
    }
    AudioInputPanel {
        id: inputs
        analyzer: root.analyzer
        onApplied: {
            root.internalSource = false
            root.toneEnabled = false
            root.clipEnabled = false
            root.continuous = false
            if (!root.external && root.page === 6 && !root.compare) root.reference = root.tap === 1 ? 2 : 1
        }
    }
    FileDialog {
        id: impulseDialog
        fileMode: FileDialog.SaveFile
        title: qsTranslate("SDRX", "导出脉冲响应")
        nameFilters: ["CSV (*.csv)"]; defaultSuffix: "csv"
        onAccepted: root.notify(root.analyzer.exportImpulse(selectedFile) ?
            qsTranslate("SDRX", "已导出脉冲响应") : qsTranslate("SDRX", "未能导出脉冲响应"))
    }
    FileDialog {
        id: exportDialog
        fileMode: FileDialog.SaveFile
        title: qsTranslate("SDRX", "导出当前频谱")
        nameFilters: ["CSV (*.csv)"]; defaultSuffix: "csv"
        onAccepted: root.notify(root.analyzer.exportSpectrum(selectedFile) ?
            qsTranslate("SDRX", "已导出频谱") : qsTranslate("SDRX", "未能导出频谱"))
    }
}
