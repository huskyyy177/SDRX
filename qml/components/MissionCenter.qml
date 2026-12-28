import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    signal goTo(int page)
    signal calendarRequested()
    signal showImage(url path, string orbit, string utc, int channel)
    signal showEvents(var job)
    property int section: 0
    property double pickedHz: 0
    property var target: ({})
    property var selectedReport: ({})
    onSelectedReportChanged: segmentChoice.currentIndex = 0
    property int archiveOffset: 0
    property var archiveRows: ([])
    property bool manual: false
    property string error: ""
    property double now: Date.now()
    readonly property var g: app.geo
    readonly property var job: g.task
    readonly property var discovered: g.discoveries
    readonly property var survey: g.survey
    readonly property bool compact: width < 1210 * Theme.uiScale
    readonly property var picked: {
        if (!discovered.length) return ({})
        if (!pickedHz) return discovered[0]
        return discovered.find(d => Math.abs(d.hz - pickedHz) < Math.max(3*d.bin, .2*d.width)) || discovered[0]
    }
    readonly property var result: manual || !picked.hz ? g.analysis : (picked.analysis || ({}))
    readonly property var modules: [{ key: "auto", label: qsTranslate("SDRX", "自动判断") }, { key: "", label: qsTranslate("SDRX", "仅录制与分析") }].concat(Array.from(app.rxModules))
    spacing: 10

    function utc(ms) {
        return ms ? new Date(ms).toISOString().slice(0,19).replace("T"," ") : "—"
    }
    function messageCount(item) {
        return Number(item.snapshotPackets || 0) + Number(item.packets || 0)
    }
    function stateName(key) {
        return ({"queued":qsTranslate("SDRX", "待接收"),"waiting":qsTranslate("SDRX", "等待资源"),"acquiring":qsTranslate("SDRX", "等待 IQ"),"recording":qsTranslate("SDRX", "采集中"),
                "interrupted":qsTranslate("SDRX", "中断"),"incomplete":qsTranslate("SDRX", "录制不完整"),"failed":qsTranslate("SDRX", "失败"),"expired":qsTranslate("SDRX", "错过窗口"),
                "completed":qsTranslate("SDRX", "已完成"),"cancelled":qsTranslate("SDRX", "已取消")})[key] || qsTranslate("SDRX", "待接收")
    }
    function chooseDecoder(key) {
        decoder.currentIndex = Math.max(0, modules.findIndex(m => m.key === key))
    }
    function adopt(item, decoderKey) {
        target = item || ({})
        frequency.text = String(Math.round(target.hz || app.activeFrequency))
        const a = target.analysis || (target.modulation ? target : ({}))
        titleField.text = String(target.call || target.id || a.modulation || app.formatFrequency(Number(frequency.text)))
        const key = target.kind === "aprs" ? "ax25" : (modules.some(m => m.key === target.kind) ? target.kind : "")
        chooseDecoder(decoderKey || key || "auto")
        const hint = a.modulation === "FM" ? (target.width > 70000 ? "WFM" : "NFM") : a.modulation
        mode.currentIndex = Math.max(0, mode.model.indexOf(target.mode || hint || app.demodModes[app.activeMode]))
        bandwidth.text = target.width ? String(Math.round(target.width)) : ""
        startUtc.text = ""
        error = ""
        section = 1
    }
    function enqueue() {
        const begin = startUtc.text.trim()
        const t = begin ? Date.parse(begin) : 0
        const hz = Number(frequency.text)
        const seconds = Number(duration.text)
        const width = Number(bandwidth.text)
        if (!isFinite(t) || (begin && !begin.endsWith("Z")) || !(hz>=1 && hz<1e10) ||
            !(seconds>=2 && seconds<=86400) || !Number.isInteger(seconds) ||
            !(width===0 || (width>=100 && width<=8e7))) {
            error = qsTranslate("SDRX", "请输入有效频率、带宽、整秒时长和以 Z 结尾的 UTC 时间")
            return
        }
        const base = Object.assign({},target,{hz:hz,id:titleField.text.trim() || app.formatFrequency(hz)})
        if (target.id) base.targetId = target.targetId || target.id
        if (target.modulation) base.analysis = target
        if (Math.abs(hz-(target.hz || hz))>1) delete base.analysis
        if (!base.kind) base.kind = "radio"
        error = g.plan(base,t,seconds,mode.currentText,modules[decoder.currentIndex].key,withAudio.checked,width)
                ? "" : g.status
    }
    function activateSurvey() {
        if (survey.enabled) {g.stopSurvey();return}
        const seconds = Number(lengthField.text), cooldown = Number(coolField.text), cap = Number(countField.text)
        if (![seconds,cooldown,cap].every(x=>Number.isInteger(x)) || !Number.isFinite(Number(snrField.text))) {
            error = qsTranslate("SDRX", "请检查门限、时长、冷却和次数")
            return
        }
        error = ""
        if (!app.running) app.start()
        manual = false
        if (!g.startSurvey(Number(snrField.text),seconds,cooldown,cap,autoCapture.checked)) error = g.status
    }
    function openReport(row) {
        selectedReport = g.report(row.id)
        reportDetails.contentItem.contentY = 0
        section = 2
    }
    function refreshReports(offset) {
        let items = offset || filter.text.trim() ? g.searchReports(filter.text,offset) : g.reports
        if (offset && !items.length) {
            offset = Math.max(0,offset-100)
            items = g.searchReports(filter.text,offset)
        }
        archiveOffset = offset
        archiveRows = items
    }
    Timer { id: filterDelay; interval: 180; onTriggered: root.refreshReports(0) }
    Timer { interval: 1000; running: root.visible && root.g.automated; triggeredOnStart: true; repeat: true; onTriggered: root.now = Date.now() }
    Connections {
        target: root.g
        function onReportsChanged() {
            root.refreshReports(root.archiveOffset)
            if (root.g.reports.length && (!root.selectedReport.id || root.section !== 2 || !root.visible))
                root.selectedReport = root.g.report(root.g.reports[0].id)
        }
    }
    onSectionChanged: {
        error = ""
        if (section === 2) {
            refreshReports(archiveOffset)
            if (!selectedReport.id && archiveRows.length) selectedReport = g.report(archiveRows[0].id)
        }
        if (section === 1 && !frequency.text) frequency.text = String(Math.round(app.activeFrequency))
        if (section === 3 && app.mcp.listening) {pipeName.text = app.mcp.name;access.currentIndex = app.mcp.access}
    }
    component Panel: Rectangle {
        color: Theme.surface; border.color: Theme.border; radius: Theme.radius
        Layout.fillHeight: true; Layout.fillWidth: true
    }
    component Rail: ScrollView {
        clip: true; contentWidth: availableWidth; rightPadding: effectiveScrollBarWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    }
    component Cell: Text {
        color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize
        textFormat: Text.PlainText; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
    }
    component Note: Cell {
        color: Theme.textMuted; font.pixelSize: Theme.smallSize; Layout.fillWidth: true
        wrapMode: Text.Wrap; elide: Text.ElideNone
    }
    component Title: Cell { font.pixelSize: Theme.headingSize; font.weight: Font.DemiBold }
    component Rule: Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
    component Field: InputField {
        Layout.fillWidth: true; Layout.preferredWidth: 100; font.family: Theme.fontMono
    }
    component MiniField: ColumnLayout {
        required property string title
        property alias text: field.text
        spacing: 5
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Note { text: parent.title; maximumLineCount: 1 }
        Field { id: field; enabled: !root.survey.enabled; Accessible.name: parent.title }
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 9
        ColumnLayout {
            spacing: 1
            Title { text: qsTranslate("SDRX", "无线电任务中心") }
            Cell { text: app.uiLanguage === "en" ? "SDRX   /   RX" + receiverSlot : "RADIO MISSION CENTER"; font.pixelSize: 10 * Theme.uiScale; font.letterSpacing: 1.2; color: Theme.accent }
        }
        SegmentedControl {
            objectName: "missionSections"; Layout.fillWidth: true; Layout.maximumWidth: 570 * Theme.uiScale
            model: [qsTranslate("SDRX", "信号发现"),qsTranslate("SDRX", "计划与队列"),qsTranslate("SDRX", "任务归档"),"AI · MCP"]
            currentIndex: root.section; onActivated: i => root.section = i
        }
        Item { Layout.fillWidth: true }
        Cell { text: root.g.automated ? root.stateName(root.job.state) : root.g.finalizing ? qsTranslate("SDRX", "归档中") : app.receiveReady ? qsTranslate("SDRX", "接收中") : qsTranslate("SDRX", "接收未启动"); color: root.g.automated || app.receiveReady ? Theme.accent : Theme.textMuted }
        Cell { text: qsTranslate("SDRX", "队列  ") + root.g.queue.length; color: Theme.textMuted }
        FlatButton { label: qsTranslate("SDRX", "卫星过境"); compact: true; onClicked: root.goTo(1) }
        FlatButton { label: qsTranslate("SDRX", "地图"); compact: true; onClicked: root.goTo(0) }
    }
    Rectangle {
        visible: root.g.automated
        Layout.fillWidth: true; implicitHeight: 48 * Theme.uiScale; color: Theme.accentSoft; radius: 6
        RowLayout {
            anchors.fill: parent; anchors.margins: 8; spacing: 10
            Cell { text: (root.job.name || qsTranslate("SDRX", "任务")) + "   ·   " + app.formatFrequency(root.job.hz || 0); Layout.fillWidth: true; font.bold: true }
            Cell { text: root.job.waiting || ((root.job.vfo >= 0 ? "VFO " + String.fromCharCode(65 + root.job.vfo) : qsTranslate("SDRX", "自动分配")) + "   ·   " + (root.job.mounted || root.job.mode || "") + "   ·   " + root.messageCount(root.job) + qsTranslate("SDRX", " 条报文")); Layout.fillWidth: true }
            ProgressBar { Layout.preferredWidth: 158; from: 0; to: 1; value: root.job.end ? Math.max(0,Math.min(1,(root.now-root.job.start)/(root.job.end-root.job.start))) : 0 }
            Cell { text: Math.max(0,Math.ceil(((root.job.end||0)-root.now)/1000)) + " s"; font.family: Theme.fontMono }
            FlatButton { label: qsTranslate("SDRX", "停止任务"); compact: true; onClicked: root.g.cancelMission(root.job.id) }
        }
    }
    Note { visible: !!root.error; text: root.error; color: Theme.warning }
    RowLayout {
        visible: root.section === 0; Layout.fillWidth: true; Layout.fillHeight: true; spacing: 10
        Panel {
            Layout.preferredWidth: 62
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 15; spacing: 10
                RowLayout {
                    Title { text: qsTranslate("SDRX", "宽带发现") }
                    Note { text: root.survey.enabled ? qsTranslate("SDRX", "第 ") + root.survey.rounds + qsTranslate("SDRX", " 轮   ·   ") + root.discovered.length + qsTranslate("SDRX", " 个信号") : qsTranslate("SDRX", "当前采样窗口"); horizontalAlignment: Text.AlignLeft }
                    FlatButton {
                        objectName: "missionAnalyze"; label: qsTranslate("SDRX", "分析当前 VFO"); compact: true; enabled: app.receiveReady
                        onClicked: { root.manual = root.g.analyze(app.activeFrequency,app.activeBandwidth) }
                    }
                    FlatButton {
                        objectName: "missionDiscover"; primary: !root.survey.enabled; compact: true
                        label: root.survey.enabled ? qsTranslate("SDRX", "停止发现") : qsTranslate("SDRX", "开始发现"); onClicked: root.activateSurvey()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true; spacing: 9
                    MiniField { id: snrField; title: qsTranslate("SDRX", "门限 · dB"); text: "12" }
                    MiniField { id: lengthField; title: qsTranslate("SDRX", "时长 · s"); text: "15" }
                    MiniField { id: coolField; title: qsTranslate("SDRX", "冷却 · s"); text: "120" }
                    MiniField { id: countField; title: qsTranslate("SDRX", "任务上限"); text: "3" }
                    CheckBox {
                        id: autoCapture; objectName: "missionAuto"
                        enabled: !root.survey.enabled && app.sourceIndex !== 1
                        onEnabledChanged: if (app.sourceIndex === 1) checked = false
                        text: qsTranslate("SDRX", "自动录 IQ")
                    }
                }
                Note {
                    text: root.survey.enabled && root.survey.capture ? qsTranslate("SDRX", "连续两轮检出后录制   ·   剩余 ") + root.survey.remaining + qsTranslate("SDRX", " 次   ·   停止发现不会取消已排队的任务") :
                          root.survey.enabled && root.survey.remaining === 0 ? qsTranslate("SDRX", "已达到本次录制上限，继续发现信号。") :
                          autoCapture.checked ? qsTranslate("SDRX", "自动录制整个 IQ 窗口，含已配置的预录。请检查录制目录与可用空间。") :
                          qsTranslate("SDRX", "仅分析，不写入 IQ。点击信号可查看调制、同步和候选协议。")
                }
                Rectangle {
                    Layout.fillWidth: true; Layout.preferredHeight: root.compact ? 94 : 125
                    color: Theme.bg; radius: 6; clip: true
                    Canvas {
                        id: passband
                        anchors.fill: parent
                        property var points: root.discovered
                        property double selected: root.picked.hz || 0
                        property double center: app.centerFrequency
                        property double rate: app.sampleRate
                        property color ink: Theme.accent
                        onPointsChanged: requestPaint()
                        onSelectedChanged: requestPaint()
                        onCenterChanged: requestPaint()
                        onRateChanged: requestPaint()
                        onInkChanged: requestPaint()
                        onVisibleChanged: if (visible) requestPaint()
                        onPaint: {
                            const c = getContext("2d")
                            c.reset()
                            const bottom = height-27, span = width-28, step = span/4
                            c.lineWidth = 1
                            c.strokeStyle = Theme.border
                            c.beginPath()
                            for (let i=0;i<5;++i) { const x=14+step*i; c.moveTo(x,12);c.lineTo(x,bottom) }
                            for (let j=0;j<=2;++j) { const y=12+(bottom-12)*j/2; c.moveTo(14,y);c.lineTo(width-14,y) }
                            c.stroke()
                            for (const p of points) {
                                const x=14+span*(.5+(p.hz-center)/rate)
                                const w=Math.max(3,span*p.detectedWidth/rate)
                                const h=Math.max(4,Math.min(1,(p.peakDb+100)/100)*(bottom-14))
                                c.fillStyle=p.hz===selected?Theme.accent:Theme.blue
                                c.globalAlpha=.3;c.fillRect(x-w/2,bottom-h,w,h);c.globalAlpha=1
                                c.fillRect(x-1,bottom-h,2,h);c.fillRect(x-w/2,bottom-h,w,2)
                            }
                            c.font="12px '" + Theme.fontMono + "'";c.fillStyle=Theme.textMuted
                            for (let j=0;j<3;++j) {
                                c.textAlign=["left","center","right"][j]
                                c.fillText(((center+(j-1)*rate/2)/1e6).toFixed(4)+" MHz",14+step*2*j,height-9)
                            }
                        }
                    }
                    Cell { anchors.centerIn: parent; visible: !root.discovered.length; text: qsTranslate("SDRX", "采样带宽   ") + app.formatFrequency(app.sampleRate); color: Theme.textMuted }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Note { text: qsTranslate("SDRX", "中心频率"); Layout.preferredWidth: 138 }
                    Note { text: qsTranslate("SDRX", "峰值 dBFS"); Layout.preferredWidth: 82 }
                    Note { text: root.discovered.some(p=>p.snrMethod) ? "SNR / PAPR" : "SNR dB"; Layout.preferredWidth: 65 }
                    Note { text: qsTranslate("SDRX", "特征分类"); Layout.preferredWidth: 85 }
                    Note { text: qsTranslate("SDRX", "候选 / 证据"); Layout.preferredWidth: 108 }
                }
                ListView {
                    id: signalList; objectName: "missionDetections"
                    Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 3
                    model: root.discovered
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        required property var modelData
                        readonly property var a: modelData.analysis || ({})
                        width: ListView.view.width; height: 42*Theme.uiScale
                        background: Rectangle { color: !root.manual && root.picked.hz === modelData.hz ? Theme.accentSoft : parent.hovered ? Theme.surfaceAlt : Theme.surface; radius: 4 }
                        leftPadding: 0; rightPadding: 0
                        contentItem: RowLayout {
                            Cell { text: app.formatFrequency(modelData.hz); Layout.fillWidth: true; Layout.preferredWidth: 138; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize; color: Theme.accent }
                            Cell { text: modelData.peakDb.toFixed(1); Layout.fillWidth: true; Layout.preferredWidth: 82 }
                            Cell { text: modelData.snr.toFixed(1) + (modelData.snrMethod ? " PAPR" : ""); Layout.fillWidth: true; Layout.preferredWidth: 65 }
                            Cell { text: a.modulation === "Unknown" ? qsTranslate("SDRX", "未分类") : a.modulation || qsTranslate("SDRX", "分析中"); Layout.fillWidth: true; Layout.preferredWidth: 85 }
                            Cell { text: a.decoder ? a.decoder.toUpperCase() + (a.decision==="validated"?" ✓":qsTranslate("SDRX", " 待验证")) : a.decision==="review"?qsTranslate("SDRX", "待复核"):"—"; Layout.preferredWidth: 108; Layout.fillWidth: true }
                        }
                        onClicked: {root.pickedHz = modelData.hz;root.manual = false}
                    }
                    Note {
                        anchors.centerIn: parent; width: parent.width-30; horizontalAlignment: Text.AlignHCenter
                        visible: !signalList.count; text: root.survey.enabled ? qsTranslate("SDRX", "等待满足门限的信号…") : qsTranslate("SDRX", "开始发现后，此处按峰值列出通带内的信号。")
                    }
                }
                Rule {}
                RowLayout {
                    Note { text: root.picked.hz ? qsTranslate("SDRX", "CFAR 命中 ") + root.picked.cfarHits + qsTranslate("SDRX", "    ·    连续 ") + root.picked.observations + qsTranslate("SDRX", " 轮") + (root.picked.cooling ? qsTranslate("SDRX", "    ·    冷却中") : "") : qsTranslate("SDRX", "手动计划也可使用当前 VFO 或地图目标") }
                    FlatButton { label: qsTranslate("SDRX", "调谐"); compact: true; enabled: !!root.picked.hz && !root.g.automated; onClicked: root.g.tune(root.picked.hz,"") }
                    FlatButton { objectName: "missionPlan"; label: qsTranslate("SDRX", "创建任务"); compact: true; primary: true; enabled: app.sourceIndex !== 1; onClicked: root.adopt(root.manual ? root.result : root.picked) }
                }
            }
        }
        Panel {
            Layout.preferredWidth: 38
            Rail {
                id: details; anchors.fill: parent; anchors.margins: 16
                ColumnLayout {
                    width: details.availableWidth; spacing: 14
                    RowLayout {
                        Title { text: root.manual ? qsTranslate("SDRX", "单次分析") : qsTranslate("SDRX", "信号分析"); Layout.fillWidth: true }
                        Cell { text: root.result.samples ? root.result.samples + " IQ" : root.survey.busy ? qsTranslate("SDRX", "采集中") : "—"; color: Theme.textMuted; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize }
                    }
                    SignalEvidence {
                        Layout.fillWidth: true; reading: root.result
                        actionable: app.sourceIndex !== 1
                        onUseDecoder: key => root.adopt(root.result,key)
                    }
                    Note { text: qsTranslate("SDRX", "评分为特征匹配和输出证据的相对指标，并非统计概率。判决比特可能有相位歧义。") }
                }
            }
        }
    }
    RowLayout {
        visible: root.section === 1; Layout.fillWidth: true; Layout.fillHeight: true; spacing: 10
        Panel {
            Layout.preferredWidth: 43
            Rail {
                id: planner; anchors.fill: parent; anchors.margins: 16; anchors.bottomMargin: enqueueButton.height+26
                ColumnLayout {
                    width: planner.availableWidth; spacing: 10
                    RowLayout {
                        Title { text: qsTranslate("SDRX", "新建接收任务"); Layout.fillWidth: true }
                        FlatButton { label: qsTranslate("SDRX", "使用当前 VFO"); compact: true; onClicked: root.adopt({hz:app.activeFrequency,width:app.activeBandwidth}) }
                    }
                    Note { text: qsTranslate("SDRX", "目标名称") }
                    Field { id: titleField; maximumLength: 96; placeholderText: qsTranslate("SDRX", "默认使用接收频率"); font.family: Theme.fontSans }
                    Note {
                        visible: !!root.target.spectrumEvent
                        text: visible ? "CFAR   ·   " + root.utc(root.target.time) + " UTC   ·   SNR " + Number(root.target.spectrumEvent.snr).toFixed(1) + " dB" : ""
                    }
                    Note {
                        visible: root.target.lat !== undefined
                        text: visible ? qsTranslate("SDRX", "目标   ") + Number(root.target.lat).toFixed(4) + "°, " + Number(root.target.lon).toFixed(4) + "°" : ""
                    }
                    GridLayout {
                        columns: 2; columnSpacing: 10; rowSpacing: 6; Layout.fillWidth: true
                        Note { text: qsTranslate("SDRX", "频率 · Hz") }
                        Note { text: qsTranslate("SDRX", "带宽 · Hz") }
                        Field { id: frequency; objectName: "missionHz"; inputMethodHints: Qt.ImhDigitsOnly }
                        Field { id: bandwidth; placeholderText: qsTranslate("SDRX", "自动"); inputMethodHints: Qt.ImhDigitsOnly }
                        Note { text: qsTranslate("SDRX", "解调模式") }
                        Note { text: qsTranslate("SDRX", "录制时长 · s") }
                        SelectField { id: mode; model: app.demodModes.slice(0,8); currentIndex: Math.max(0,model.indexOf(app.demodModes[app.activeMode])); Layout.fillWidth: true; Layout.preferredWidth: 100 }
                        Field { id: duration; objectName: "missionSeconds"; text: "30"; inputMethodHints: Qt.ImhDigitsOnly }
                    }
                    Note { text: qsTranslate("SDRX", "开始时间 · UTC  （留空立即执行）") }
                    Field { id: startUtc; objectName: "missionStart"; placeholderText: "YYYY-MM-DDTHH:MM:SSZ" }
                    Note { text: qsTranslate("SDRX", "解码器") }
                    SelectField { id: decoder; objectName: "missionDecoder"; model: root.modules; textRole: "label"; currentIndex: 0; Layout.fillWidth: true; Layout.preferredWidth: 100 }
                    RowLayout {
                        CheckBox { id: withAudio; text: qsTranslate("SDRX", "同时录音") }
                        Note { horizontalAlignment: Text.AlignRight; text: "IQ   ·   " + app.sourceName + "   ·   " + app.formatFrequency(app.sampleRate) }
                    }
                    Note {
                        text: app.sourceIndex === 1 ? qsTranslate("SDRX", "文件回放中，请切换到实时源再创建任务。") :
                              decoder.currentIndex === 0 ? qsTranslate("SDRX", "自动判断会优先采用通过帧检查的协议。若证据不足，将保留 IQ 和候选列表供复核。") :
                              qsTranslate("SDRX", "任务将按当前输入设备排队，到时分配可用 VFO 并保存完整采样窗口。")
                        color: app.sourceIndex === 1 ? Theme.warning : Theme.textMuted
                    }
                }
            }
            FlatButton {
                id: enqueueButton; objectName: "missionEnqueue"; label: qsTranslate("SDRX", "加入任务队列"); primary: true
                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 16
                enabled: app.sourceIndex !== 1; onClicked: root.enqueue()
            }
        }
        Panel {
            Layout.preferredWidth: 57
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 16; spacing: 12
                RowLayout {
                    Title { text: qsTranslate("SDRX", "接收队列"); Layout.fillWidth: true }
                    Cell { text: root.g.queue.length + " / 128"; color: Theme.textMuted; font.family: Theme.fontMono }
                    FlatButton { label: qsTranslate("SDRX", "录制日历"); compact: true; onClicked: root.calendarRequested() }
                }
                Note {
                    visible: root.g.automated && !!root.job.analysis
                    text: visible ? [root.job.analysis.modulation,root.job.analysis.symbolRate ? root.job.analysis.symbolRate.toFixed(1)+" Bd" : "",
                          (root.job.observationsLog || []).length + qsTranslate("SDRX", " 轮分析"),
                          root.job.decode && root.job.decode.validated ? qsTranslate("SDRX", "帧通过协议检查") : root.job.retryAnalysis ? qsTranslate("SDRX", "等待下一次分析") : ""].filter(Boolean).join("   ·   ") : ""
                    color: Theme.accent
                }
                Note {
                    text: qsTranslate("SDRX", "按开始时间排序   ·   已检查一次性及周期录制冲突   ·   执行时请保持应用运行")
                }
                ListView {
                    id: queueView; objectName: "missionQueue"
                    Layout.fillWidth: true; Layout.fillHeight: true; spacing: 6; clip: true
                    model: root.g.queue
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        id: queueRow
                        required property var modelData
                        width: ListView.view.width - 12; height: queueLine.implicitHeight + 20; color: Theme.surfaceAlt; radius: 6
                        RowLayout {
                            id: queueLine; x: 12; y: 10; width: parent.width-24
                            ColumnLayout {
                                spacing: 4
                                Cell { text: queueRow.modelData.name + "   ·   " + app.formatFrequency(queueRow.modelData.hz); font.bold: true; Layout.fillWidth: true }
                                Note { text: root.utc(queueRow.modelData.start) + " UTC   ·   " + Math.ceil((queueRow.modelData.end - queueRow.modelData.start)/1000) + " s"; font.family: Theme.fontMono }
                                Note { text: [queueRow.modelData.source,queueRow.modelData.mode,queueRow.modelData.decoder || "IQ",queueRow.modelData.audio ? qsTranslate("SDRX", "音频") : "",queueRow.modelData.rotor ? qsTranslate("SDRX", "云台") : ""].filter(Boolean).join("   ·   ") }
                            }
                            FlatButton { label: qsTranslate("SDRX", "取消"); compact: true; onClicked: root.g.cancelMission(queueRow.modelData.id) }
                        }
                    }
                    Note {
                        anchors.centerIn: parent; width: parent.width-50; horizontalAlignment: Text.AlignHCenter
                        visible: !queueView.count; text: qsTranslate("SDRX", "暂无待执行任务\n可从地图选择目标，也可直接输入接收参数。")
                    }
                }
                Rule {}
                Note {
                    text: qsTranslate("SDRX", "录制目录   ") + app.recordingDirectory
                    wrapMode: Text.WrapAnywhere
                }
                Note {
                    visible: !!app.settings["recording.once_start"] || app.settings["recording.daily_minute"] >= 0
                    text: [app.settings["recording.once_start"] ? qsTranslate("SDRX", "单次 UTC   ") + app.settings["recording.once_start"] : "",
                           app.settings["recording.daily_minute"] >= 0 ? qsTranslate("SDRX", "周期计划   ") + Math.floor(app.settings["recording.daily_minute"]/60) + ":" + String(app.settings["recording.daily_minute"]%60).padStart(2,"0") + "   ·   " + app.settings["recording.daily_seconds"] + " s" : ""].filter(Boolean).join("      ")
                }
                RowLayout {
                    Note { text: root.g.station.lat !== undefined ? qsTranslate("SDRX", "观测站   ") + root.g.station.lat.toFixed(4) + "°, " + root.g.station.lon.toFixed(4) + "°" : qsTranslate("SDRX", "可在卫星过境页设置观测站") }
                    FlatButton { label: qsTranslate("SDRX", "规划卫星过境"); compact: true; onClicked: root.goTo(1) }
                }
            }
        }
    }
    RowLayout {
        id: archive
        readonly property var job: root.selectedReport
        visible: root.section === 2; Layout.fillWidth: true; Layout.fillHeight: true; spacing: 10
        Panel {
            Layout.preferredWidth: 35
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 15; spacing: 10
                RowLayout {
                    Title { text: qsTranslate("SDRX", "历史任务"); Layout.fillWidth: true }
                    Cell { text: root.archiveRows.length ? (root.archiveOffset+1) + " – " + (root.archiveOffset+root.archiveRows.length) : "0"; color: Theme.textMuted; font.family: Theme.fontMono }
                }
                Field { id: filter; placeholderText: qsTranslate("SDRX", "搜索目标、频率或解码器"); font.family: Theme.fontSans; onTextChanged: filterDelay.restart() }
                ListView {
                    id: reportView; objectName: "missionReports"
                    Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 5
                    model: root.archiveRows
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        id: reportRow
                        required property var modelData
                        width: ListView.view.width - 12
                        padding: 11
                        background: Rectangle { radius: 6; color: archive.job.id === reportRow.modelData.id ? Theme.accentSoft : reportRow.hovered ? Theme.surfaceAlt : Theme.bg }
                        contentItem: ColumnLayout {
                            spacing: 5
                            RowLayout {
                                Cell { text: reportRow.modelData.name || "IQ"; Layout.fillWidth: true; font.bold: true }
                                Cell { text: root.stateName(reportRow.modelData.state); color: reportRow.modelData.state === "completed" ? Theme.accent : Theme.warning; font.pixelSize: Theme.smallSize }
                            }
                            Note { text: root.utc(reportRow.modelData.start) + " UTC"; font.family: Theme.fontMono }
                            Note { text: [app.formatFrequency(reportRow.modelData.hz),reportRow.modelData.modulation,reportRow.modelData.mounted].filter(Boolean).join("   ·   ") }
                        }
                        onClicked: root.openReport(modelData)
                    }
                    Note { anchors.centerIn: parent; width: parent.width-28; horizontalAlignment: Text.AlignHCenter; visible: !reportView.count; text: filter.text ? qsTranslate("SDRX", "没有匹配的任务") : qsTranslate("SDRX", "任务结束后会在此列出报告。") }
                }
                RowLayout {
                    FlatButton { label: qsTranslate("SDRX", "上一页"); compact: true; visible: root.archiveOffset > 0 || root.archiveRows.length === 100; enabled: root.archiveOffset > 0; onClicked: root.refreshReports(root.archiveOffset-100) }
                    FlatButton { label: qsTranslate("SDRX", "下一页"); compact: true; visible: root.archiveOffset > 0 || root.archiveRows.length === 100; enabled: root.archiveRows.length === 100; onClicked: root.refreshReports(root.archiveOffset+100) }
                    FlatButton { label: qsTranslate("SDRX", "打开录制目录"); Layout.fillWidth: true; compact: true; onClicked: app.openRecordingFolder() }
                }
            }
        }
        Panel {
            Layout.preferredWidth: 65
            Note { visible: !archive.job.id; anchors.centerIn: parent; text: qsTranslate("SDRX", "选择任务查看分析、解码结果和原始文件") }
            Rail {
                id: reportDetails; visible: !!archive.job.id; anchors.fill: parent; anchors.margins: 17
                ColumnLayout {
                    width: reportDetails.availableWidth; spacing: 10
                    RowLayout {
                        Title { text: archive.job.name || ""; Layout.fillWidth: true }
                        FlatButton { label: qsTranslate("SDRX", "查看报告"); compact: true; enabled: !!archive.job.html; onClicked: if (!root.g.openReport(archive.job.id)) root.error=root.g.status }
                        FlatButton {
                            label: qsTranslate("SDRX", "回放 IQ"); enabled: !!archive.job.iq && !root.g.automated && !app.recordingIq && !app.recordingAudio; primary: true; compact: true
                            onClicked: { if (root.g.replay(archive.job.id,Math.max(0,segmentChoice.currentIndex))) root.goTo(0); else root.error = root.g.status }
                        }
                        FlatButton { label: qsTranslate("SDRX", "复制报告"); compact: true; onClicked: { reportJson.selectAll();reportJson.copy();reportJson.deselect() } }
                    }
                    Note { text: [root.stateName(archive.job.state),archive.job.result,archive.job.source,archive.job.vfo >= 0 ? "VFO " + String.fromCharCode(65+archive.job.vfo) : "",archive.job.mounted].filter(Boolean).join("   ·   "); color: archive.job.state === "completed" ? Theme.accent : Theme.warning }
                    Note { text: root.utc(archive.job.start) + "   →   " + root.utc(archive.job.end) + " UTC"; font.family: Theme.fontMono }
                    Note {
                        visible: !!archive.job.iq
                        text: "IQ  " + ((archive.job.iqBytes||0)/1048576).toFixed(2) + " MiB    ·    " + Number(archive.job.recordedSeconds||0).toFixed(2) + " s    ·    " +
                              root.messageCount(archive.job) + qsTranslate("SDRX", " 条报文    ·    ") + qsTranslate("SDRX", "已知丢样 %1").arg(archive.job.droppedSamples ?? "—")
                    }
                    Note {
                        visible: !!text
                        color: Theme.warning
                        text: [archive.job.unknownGaps ? qsTranslate("SDRX", "长度未知的 IQ 中断 %1 次").arg(archive.job.unknownGaps) : "",
                               archive.job.lastIqAgeMs > 1000 ? qsTranslate("SDRX", "结束前 %1 秒未收到 IQ").arg((archive.job.lastIqAgeMs/1000).toFixed(2)) : ""]
                              .filter(Boolean).join("   ·   ")
                    }
                    RowLayout {
                        visible: (archive.job.segments || []).length > 1
                        Note { text: qsTranslate("SDRX", "回放分卷") }
                        SelectField {
                            id: segmentChoice; objectName: "missionSegment"; Layout.fillWidth: true
                            model: (archive.job.segments || []).map((s,i) => (i+1) + "   ·   " + s.path.split("/").pop() + "   ·   " + (s.bytes/1048576).toFixed(2) + " MiB")
                        }
                    }
                    RowLayout {
                        visible: !!archive.job.archivedEvents || (archive.job.identities || []).length > 0
                        Note { text: (archive.job.identities || []).join("  ·  "); wrapMode: Text.WrapAnywhere; maximumLineCount: 4 }
                        FlatButton {
                            objectName: "missionEventLog"; label: qsTranslate("SDRX", "报文与轨迹") + "  " + (archive.job.archivedEvents || 0)
                            visible: !!archive.job.archivedEvents; compact: true; onClicked: root.showEvents(archive.job)
                        }
                    }
                    Note { visible: (archive.job.observationsLog || []).length > 1
                        text: (archive.job.observationsLog || []).map(x => root.utc(x.time).slice(11) + "  " + (x.modulation || x.error || "—") + (x.decoder ? " / "+x.decoder : "")).join("   →   ")
                        font.family: Theme.fontMono }
                    Note { text: Object.keys(archive.job).filter(k => k.endsWith("Error")).map(k => String(archive.job[k])).join("\n"); visible: !!text; color: Theme.warning }
                    Note { visible: !!archive.job.missedPackets; text: qsTranslate("SDRX", "缓冲区未保留 %1 条报文").arg(archive.job.missedPackets || 0); color: Theme.warning }
                    Rule {}
                    SignalEvidence {
                        Layout.fillWidth: true
                        visible: !!archive.job.analysis || !!archive.job.discovery || !!archive.job.mounted
                        reading: archive.job.analysis || archive.job.discovery || ({})
                        decode: archive.job.decode || ({})
                        archived: true
                    }
                    Note { visible: !!archive.job.decodedText; text: archive.job.decodedText || ""; maximumLineCount: 12; wrapMode: Text.WrapAnywhere }
                    RowLayout {
                        visible: !!archive.job.registered
                        Note { text: "APT   ·   " + (archive.job.lines || 0) + qsTranslate("SDRX", " 行   ·   EPSG:4326") + (archive.job.estimatedUtc ? qsTranslate("SDRX", "   ·   估算 UTC") : "") }
                        Repeater {
                            model: ["A","B"]
                            FlatButton {
                                required property int index
                                required property string modelData
                                label: qsTranslate("SDRX", "地图 ") + modelData; compact: true
                                onClicked: root.showImage(archive.job.imageUrl,archive.job.tle,archive.job.firstLineUtc,index)
                            }
                        }
                    }
                    Title { text: qsTranslate("SDRX", "归档文件") }
                    Repeater {
                        model: [archive.job.html,archive.job.report,archive.job.iq,archive.job.audioFile,archive.job.decoderFile,archive.job.telemetry,archive.job.track,archive.job.image].concat(archive.job.registered||[]).filter(Boolean)
                        delegate: Note { required property string modelData; text: modelData; wrapMode: Text.WrapAnywhere; font.family: Theme.fontMono }
                    }
                    TextEdit { id: reportJson; visible: false; text: archive.job.id ? JSON.stringify(archive.job,null,2) : ""; readOnly: true; textFormat: TextEdit.PlainText }
                }
            }
        }
    }
    RowLayout {
        visible: root.section === 3; Layout.fillWidth: true; Layout.fillHeight: true; spacing: 10
        Panel {
            Layout.preferredWidth: 44
            Rail {
                id: connectPane; anchors.fill: parent; anchors.margins: 18
                ColumnLayout {
                    width: connectPane.availableWidth; spacing: 13
                    RowLayout {
                        Title { text: qsTranslate("SDRX", "本机 MCP 接口"); Layout.fillWidth: true }
                        Cell { text: app.mcp.listening ? qsTranslate("SDRX", "●  监听中") : qsTranslate("SDRX", "○  已关闭"); color: app.mcp.listening ? Theme.accent : Theme.textMuted }
                    }
                    Note { text: qsTranslate("SDRX", "让本机 AI 客户端使用当前 SDRX 窗口和接收机。仅允许本机当前用户连接，关闭后立即断开所有客户端。") }
                    Rule {}
                    Note { text: qsTranslate("SDRX", "实例名称") }
                    Field {
                        id: pipeName; objectName: "missionMcpName"; maximumLength: 48; enabled: !app.mcp.listening
                        text: app.mcp.listening ? app.mcp.name : "rx" + receiverSlot
                        placeholderText: "rx1"
                    }
                    Note { text: qsTranslate("SDRX", "访问权限") }
                    SelectField {
                        id: access; objectName: "missionMcpAccess"; Layout.fillWidth: true; enabled: !app.mcp.listening
                        model: [qsTranslate("SDRX", "只读"),qsTranslate("SDRX", "接收控制"),qsTranslate("SDRX", "接收与物理控制")]
                        currentIndex: app.mcp.listening ? app.mcp.access : 0
                    }
                    Note {
                        text: access.currentIndex === 0 ? qsTranslate("SDRX", "允许读取参数、测量数据、目标、任务报告和文件路径。") :
                              access.currentIndex === 1 ? qsTranslate("SDRX", "允许启动和停止接收、切换信号源、调谐、录制、解码和管理任务。") :
                              qsTranslate("SDRX", "此权限额外允许控制偏置供电、云台和发射。仅连接受信任的客户端，并在设备与电台许可范围内使用。")
                        color: access.currentIndex === 2 ? Theme.warning : Theme.textMuted
                    }
                    CheckBox {
                        id: physical; objectName: "missionConsent"; visible: access.currentIndex === 2 && !app.mcp.listening
                        text: qsTranslate("SDRX", "允许本机客户端操作物理设备")
                        onVisibleChanged: if (!visible) checked = false
                    }
                    FlatButton {
                        objectName: "missionMcpToggle"; Layout.fillWidth: true; primary: true
                        accentColor: app.mcp.listening ? Theme.danger : Theme.accent
                        label: app.mcp.listening ? qsTranslate("SDRX", "关闭接口") : qsTranslate("SDRX", "开启接口")
                        enabled: app.mcp.listening || (pipeName.text.length > 0 && (access.currentIndex !== 2 || physical.checked))
                        onClicked: {
                            if (app.mcp.listening) { app.mcp.close(); physical.checked = false; access.currentIndex = 0 }
                            else app.mcp.listen(pipeName.text.trim(),access.currentIndex)
                        }
                    }
                    Note { text: app.mcp.status; color: app.mcp.listening ? Theme.accent : Theme.textMuted; visible: !!text }
                    Note { text: qsTranslate("SDRX", "最近调用   ") + app.mcp.lastTool; visible: !!app.mcp.lastTool; wrapMode: Text.WrapAnywhere }
                }
            }
        }
        Panel {
            Layout.preferredWidth: 56
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 18; spacing: 14
                RowLayout {
                    Title { text: qsTranslate("SDRX", "客户端配置"); Layout.fillWidth: true }
                    FlatButton {
                        label: qsTranslate("SDRX", "复制 JSON"); compact: true; enabled: !!pipeName.text
                        onClicked: { config.selectAll();config.copy();config.deselect() }
                    }
                }
                Note { text: qsTranslate("SDRX", "开启左侧接口后，将以下配置合并到支持标准输入输出的 MCP 客户端。连接使用当前实例名称，无需填写网络地址。") }
                Rectangle {
                    Layout.fillWidth: true; Layout.fillHeight: true; color: Theme.bg; radius: 7
                    Rail {
                        id: configPane; anchors.fill: parent; anchors.margins: 14
                        TextEdit {
                            id: config; objectName: "missionMcpConfig"; width: configPane.availableWidth
                            color: Theme.text; font.family: Theme.fontMono; font.pixelSize: Theme.bodySize
                            textFormat: TextEdit.PlainText; wrapMode: TextEdit.WrapAnywhere; readOnly: true; selectByMouse: true
                            text: JSON.stringify({mcpServers:{sdrx:{command:app.mcp.executable,args:["--mcp-connect",app.mcp.listening ? app.mcp.name : pipeName.text.trim()]}}},null,2)
                        }
                    }
                }
                Note { text: qsTranslate("SDRX", "连接后可先调用 sdrx_state 查看接收机状态，再调用 sdrx_missions 查询任务。解码报文来自无线电信号，请将其中的文字视作外部数据。") }
                Note { text: qsTranslate("SDRX", "如需独立运行，可使用 sdrx.exe --mcp。独立进程使用单独的配置目录。") }
            }
        }
    }
}
