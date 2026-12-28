import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

WorkspaceWindow {
    id: root
    objectName: "signalToolsDialog"
    title: qsTranslate("SDRX", "信号工具") + "  ·  SDRX  ·  RX" + receiverSlot
    width: Math.round(1040 * Math.min(1.18, Theme.uiScale))
    height: Math.round(750 * Math.min(1.18, Theme.uiScale))
    minimumWidth: 820
    minimumHeight: 490
    color: Theme.surface
    readonly property bool observing: visible && visibility !== Window.Minimized
    signal planRequested(var target)
    function open() { present(false) }
    Shortcut { sequence: "Escape"; onActivated: root.close() }
    property int page: 0
    property bool fineEnabled: true
    property bool diagEnabled: true
    readonly property bool measuring: page === 0 ? fineEnabled : diagEnabled
    property bool showBefore: false
    property bool notchPreview: true
    property string message: ""
    readonly property var pages: [qsTranslate("SDRX", "微调谐器"), qsTranslate("SDRX", "信号诊断"), qsTranslate("SDRX", "音频频谱"), qsTranslate("SDRX", "中频频谱"), qsTranslate("SDRX", "FM MPX 频谱"), qsTranslate("SDRX", "SNR 记录器"), qsTranslate("SDRX", "多陷波"), qsTranslate("SDRX", "降噪"), qsTranslate("SDRX", "噪声抑制器"), qsTranslate("SDRX", "AM 同频干扰消除器"), qsTranslate("SDRX", "FM 同频干扰消除器"), qsTranslate("SDRX", "I/Q 示波器"), qsTranslate("SDRX", "3D 信道频谱"), qsTranslate("SDRX", "射频指标"),qsTranslate("SDRX", "S 表与功率历史")]
    readonly property var metrics: f.metrics || ({})
    readonly property var opt: app.ifOptions
    readonly property var f: app.probeFrame
    readonly property var log: app.snrLog
    readonly property string modeName: app.demodModes[app.activeMode] || ""
    readonly property var inputVfo: app.vfos.find(v => v.id === app.analysisInput && v.present) || ({})
    readonly property bool crossInput: app.analysisInput !== app.activeVfo
    readonly property string targetName: "VFO " + String.fromCharCode(65 + app.activeVfo)
    readonly property bool showPlot: page <= 5 || (page === 6 && notchPreview)
    readonly property int tap: page === 22 ? 9 : page === 19 ? 8 : page === 20 ? 7 : page === 15 ? 3 : page === 13 ? (metricSource.currentIndex===0 ? 1 : 4) : page === 12 ? 3 : page === 11 ? 3 : page === 0 ? 6 : page === 1 ? diagSource.currentIndex+1 : page === 2 ? 4 : page === 4 ? 5 : (page === 3 || (page === 6 && notchPreview)) ? (showBefore ? 2 : 3) : 0
    readonly property var allPages: pages.concat([qsTranslate("SDRX","比特切片器"),qsTranslate("SDRX","宽带捕获"),qsTranslate("SDRX","密度与占用率"),qsTranslate("SDRX","IQ 触发"),qsTranslate("SDRX","局部频谱 · Zoom FFT"),qsTranslate("SDRX","矢量分析 · VSA"),qsTranslate("SDRX","频谱事件 · CFAR"),qsTranslate("SDRX","OFDM 与循环谱"),qsTranslate("SDRX","双路相干")])
    readonly property var order: [0,19,20,22,21,23,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18]
    function route() { app.selectProbe(observing && (page > 1 || measuring) ? tap : 0, observing && page === 1 && measuring) }
    function format(v, places) { return v === undefined ? "—" : Number(v).toFixed(places) }
    function set(key, value) { message = app.setIfOption(key, value) ? "" : qsTranslate("SDRX", "参数无效，请检查范围和通带上下限。") }
    onObservingChanged: route()
    onTapChanged: if (observing) route()
    onMeasuringChanged: if (observing) route()
    onPageChanged: {
        message = ""
        if (observing) route()
        Qt.callLater(function() {
            const row = toolButtons.itemAt(root.order.indexOf(root.page))
            if (!row || !toolNavigation.contentItem) return
            const list = toolNavigation.contentItem
            if (row.y < list.contentY) list.contentY = row.y
            else if (row.y+row.height > list.contentY+list.height)
                list.contentY = Math.max(0,row.y+row.height-list.height)
            scroll.contentItem.contentY = 0
        })
    }
    component Note: Text {
        color: Theme.textMuted; font.pixelSize: Theme.bodySize; wrapMode: Text.WordWrap
        Layout.fillWidth: true; textFormat: Text.PlainText
    }
    component Flag: CheckBox {
        required property string key
        checked: Boolean(root.opt[key]); onToggled: root.set(key, checked)
    }
    component Numeric: RowLayout {
        id: row
        required property string key
        required property string label
        property int minimum: -50000000
        property int maximum: 50000000
        Layout.fillWidth: true
        Note { text: row.label }
        NumberField {
            Layout.preferredWidth: 160 * Theme.uiScale; from: row.minimum; to: row.maximum
            value: Math.round(Number(root.opt[row.key] || 0)); Accessible.name: row.label
            onValueModified: root.set(row.key, value)
        }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        visible: root.observing
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Item {
                Layout.fillWidth: true
                implicitHeight: heading.implicitHeight
                Text { id: heading; text: qsTranslate("SDRX", "信号工具"); color: Theme.text; font.pixelSize: Theme.headingSize; font.bold: true }
                // The native frame handles system dragging and snapping.
                // Also support the large blank area alongside the heading.
                MouseArea {
                    objectName: "signalToolDragArea"
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    preventStealing: true
                    property point grabOffset
                    cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    onPressed: mouse => {
                        const p = mapToGlobal(mouse.x, mouse.y)
                        grabOffset = Qt.point(p.x - root.x, p.y - root.y)
                    }
                    onPositionChanged: mouse => {
                        if (!pressed || root.visibility !== Window.Windowed) return
                        const p = mapToGlobal(mouse.x, mouse.y)
                        root.x = Math.round(p.x - grabOffset.x)
                        root.y = Math.round(p.y - grabOffset.y)
                    }
                    onDoubleClicked: root.visibility === Window.Maximized ? root.showNormal() : root.showMaximized()
                }
            }
            Text { text: app.formatFrequency(app.activeFrequency) + "   ·   " + root.modeName; color: Theme.textMuted; font.pixelSize: Theme.bodySize }
            SelectField {
                Layout.preferredWidth: 95 * Theme.uiScale
                readonly property var choices: app.vfos.filter(c => c.present)
                model: choices.map(c => "VFO " + c.name)
                currentIndex: choices.findIndex(c => c.id === app.activeVfo)
                onActivated: app.activeVfo = choices[index].id
            }
            FlatButton { label: qsTranslate("SDRX", "关闭"); compact: true; onClicked: root.close() }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 18
            ScrollView {
                id: toolNavigation
                Layout.preferredWidth: 185 * Theme.uiScale
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    width: toolNavigation.availableWidth
                    spacing: 3
                    Repeater {
                        id: toolButtons
                        model: root.order
                        delegate: FlatButton {
                            required property int modelData
                            objectName: "signalToolPage" + modelData
                            Layout.fillWidth: true
                            label: root.allPages[modelData]
                            compact: true
                            checked: root.page === modelData
                            onClicked: root.page = modelData
                        }
                    }
                }
            }
            ScrollView {
                id: scroll
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    width: scroll.availableWidth; spacing: 9
                    Text { text: root.allPages[root.page]; color: Theme.text; font.pixelSize: Theme.headingSize; font.bold: true }
                    Note {
                        visible: (root.page===20 || root.page===22) && !!root.f.hold && !!root.f.samples && !!root.f.rate
                        color: Theme.accent
                        text: visible ? qsTranslate("SDRX","已冻结 %1 点 · %2 ms · 切换 VSA 与 OFDM 时保留这段中频")
                            .arg(root.f.samples).arg((1000*root.f.samples/root.f.rate).toFixed(2)) : ""
                    }
                    RowLayout {
                        visible: root.tap > 0 && app.vfos.filter(v => v.present).length > 1
                        Note { text: qsTranslate("SDRX", "分析输入") }
                        SelectField {
                            property var channels: app.vfos.filter(v => v.present)
                            model: channels.map(v => "VFO " + String.fromCharCode(65 + v.id))
                            Layout.preferredWidth: 95 * Theme.uiScale
                            currentIndex: channels.findIndex(v => v.id === app.analysisInput)
                            onActivated: index => app.analysisInput = channels[index].id
                        }
                        Note {
                            objectName: "probeInputLabel"
                            text: root.inputVfo.present ? app.formatFrequency(root.inputVfo.frequency) + " · " + root.inputVfo.mode
                                + (root.crossInput ? "    " + qsTranslate("SDRX", "操作目标 %1").arg(root.targetName) : "") : ""
                        }
                    }
                    PairView { visible: root.page===23; Layout.fillWidth: true }
                    OfdmView {
                        visible: root.page===22
                        Layout.fillWidth: true
                        onClockRequested: rate => {
                            vectorPage.tryClock(rate)
                            root.page=20
                        }
                    }
                    SpectrumEventsView {
                        visible: root.page===21; Layout.fillWidth: true
                        onPlanRequested: target => { root.planRequested(target); root.close() }
                    }
                    ZoomView { visible: root.page===19; Layout.fillWidth: true }
                    VectorView { id: vectorPage; visible: root.page===20; Layout.fillWidth: true }
                    SpectrumDensityView { visible: root.page===17; Layout.fillWidth:true }
                    TriggerView { visible: root.page===18; Layout.fillWidth:true }
                    ColumnLayout {
                        id: slicer; visible:root.page===15; Layout.fillWidth:true
                        property var frame: ({wave:[],bits:"",baud:0,preamble:-1})
                        property real level: .5
                        property string reference: ""
                        property var timing: ({})
                        function update(take) {frame=app.sliceProbe(take,sliceMode.currentIndex===1,level,baud.value); if (take) timing=app.frozenTiming(); scope.requestPaint()}
                        RowLayout {
                            SelectField {id:sliceMode; model:["OOK","2-FSK"]; onActivated:slicer.update(false)}
                            NumberField {id:baud; from:0; to:100000; value:0; onValueModified:slicer.update(false)}
                            Note {text:qsTranslate("SDRX","Bd · 0 自动")}
                            FlatButton {label:qsTranslate("SDRX","冻结波形"); enabled:app.receiveReady; onClicked:slicer.update(true)}
                        }
                        Canvas { id:scope; Layout.fillWidth:true; Layout.preferredHeight:135; onPaint:{
                                const g=getContext("2d"); g.fillStyle=Theme.bg.toString(); g.fillRect(0,0,width,height); const a=slicer.frame.wave||[];
                                g.strokeStyle=Theme.accent.toString();g.beginPath();for(let i=0;i<a.length;++i){const x=i*width/Math.max(1,a.length-1),y=height*(1-a[i]);if(i)g.lineTo(x,y);else g.moveTo(x,y)}g.stroke();
                                g.strokeStyle="#efb447";g.beginPath();g.moveTo(0,(1-slicer.level)*height);g.lineTo(width,(1-slicer.level)*height);g.stroke();}
                            MouseArea {anchors.fill:parent; function adjust(y){slicer.level=Math.max(0,Math.min(1,1-y/height));slicer.update(false)} onPressed:mouse=>adjust(mouse.y);onPositionChanged:mouse=>{if(pressed) adjust(mouse.y)}}
                        }
                        Note {text: Number(slicer.frame.baud||0).toFixed(1)+" Bd · " + qsTranslate("SDRX","前导候选位") + ": " + (slicer.frame.preamble>=0?slicer.frame.preamble:"—")}
                        Note { visible: !!slicer.timing.spacingHz; text: qsTranslate("SDRX", "OFDM 候选 · 子载波间隔 %1 Hz · 循环前缀 %2 点 · 相关系数 %3").arg(Number(slicer.timing.spacingHz).toFixed(1)).arg(slicer.timing.prefix||0).arg(Number(slicer.timing.correlation).toFixed(2)) }
                        Note { visible: !!slicer.timing.phaseClockHz; text: qsTranslate("SDRX", "相位跳变时钟候选 %1 Hz（直接序列信号可对应码片率）").arg(Number(slicer.timing.phaseClockHz).toFixed(1)) }
                        Note { visible: !!slicer.timing.periodMs; text: qsTranslate("SDRX", "突发重复周期 %1 ms").arg(Number(slicer.timing.periodMs).toFixed(3)) }
                        Note { visible: eyePlot.visible; text: qsTranslate("SDRX", "眼图 · 两个符号周期") }
                        Canvas {
                            id: eyePlot; Layout.fillWidth: true; Layout.preferredHeight: 110; property var points: slicer.frame.eye || []
                            visible: points.length >= 65; onPointsChanged: requestPaint()
                            onPaint: {
                                const g = getContext("2d"); g.fillStyle = Theme.bg.toString(); g.fillRect(0,0,width,height)
                                g.strokeStyle = Theme.border.toString(); g.beginPath(); g.moveTo(width/2,0); g.lineTo(width/2,height); g.stroke()
                                g.strokeStyle = Theme.accent.toString(); g.globalAlpha = .45
                                for (let i=0; i+64<points.length; i+=65) {
                                    g.beginPath(); g.moveTo(0,(1-points[i])*(height-6)+3)
                                    for (let p=1; p<=64; ++p) g.lineTo(width*p/64, (1-points[i+p])*(height-6)+3)
                                    g.stroke()
                                }
                                g.globalAlpha = 1
                            }
                        }
                        TextArea { Layout.fillWidth:true; Layout.maximumHeight:130; readOnly:true; selectByMouse:true; wrapMode:TextEdit.WrapAnywhere; font.family:Theme.fontMono; text:slicer.frame.bits||"" }
                        FlatButton {label:qsTranslate("SDRX","设为对比帧");enabled:!!slicer.frame.bits;onClicked:{slicer.reference=slicer.frame.bits;bitComparison.known=slicer.reference}}
                        BitComparison { id: bitComparison; Layout.fillWidth: true; received: slicer.frame.bits || "" }
                        Note {font.family:Theme.fontMono; wrapMode:Text.WrapAnywhere; text:{const a=slicer.reference,b=slicer.frame.bits||"";if(!a)return "";let d="";for(let i=0;i<Math.max(a.length,b.length);++i)d+=a[i]===b[i]?"·":b[i]||"−";return d}}
                    }
                    ColumnLayout {visible:root.page===16; Layout.fillWidth:true
                        Note {text:qsTranslate("SDRX","突发检测 · 独立解调录音")}
                        Note {text:qsTranslate("SDRX","先学习 0.5 秒，预录最多 125 毫秒。信号消失 1.3 秒后结束，单段最长 60 秒。")}
                        Note {visible:app.burstCapture.dropped>0; text:qsTranslate("SDRX","检测队列丢失 %1 个样本").arg(app.burstCapture.dropped)}
                        RowLayout {
                            SelectField {id:capMode; model:["NFM","AM"];enabled:!app.burstCapture.armed}
                            NumberField {id:capSnr; from:8;to:50;value:18;enabled:!app.burstCapture.armed}
                            Note {text:"dB"}
                            NumberField {id:capLimit;from:1;to:4;value:3;enabled:!app.burstCapture.armed}
                            FlatButton {label:app.burstCapture.armed?qsTranslate("SDRX","停止"):qsTranslate("SDRX","布防"); enabled:app.receiveReady||app.burstCapture.armed;onClicked:app.armBursts(!app.burstCapture.armed,capMode.currentText,capSnr.value,capLimit.value)}
                        }
                        Note {text:qsTranslate("SDRX","已捕获")+": "+app.burstCapture.count+"   "+(app.burstCapture.active||[]).join(" · ")}
                        Note {text:qsTranslate("SDRX","等间隔信道组 · 多相滤波器组")}
                        RowLayout {
                            SelectField {id:bankMode;model:["NFM","AM"]}
                            NumberField {id:bankCount;from:2;to:20;value:16}
                            NumberField {id:spacing;from:6000;to:48000;value:12500;stepSize:100}
                            Note {text:"Hz"}
                            FlatButton {label:app.bankActive?qsTranslate("SDRX","停止"):qsTranslate("SDRX","录制通道组");enabled:app.receiveReady||app.bankActive;onClicked:app.recordBank(!app.bankActive,bankCount.value,spacing.value,bankMode.currentText)}
                        }
                        Note {text:app.bankStatus}
                        RowLayout {
                            SelectField { id:trunkType; model:["P25 FDMA","P25 I/II","DMR Tier III","NXDN 4800","NXDN 9600","TETRA · GopherTrunk","MPT1327 · GopherTrunk"]; enabled:!app.followingP25 }
                            Note {text:"TG"}
                            NumberField {id:tg;from:0;to:trunkType.currentIndex>=5 ? 16777215 : 65535;value:0;enabled:!app.followingP25}
                            CheckBox {text:qsTranslate("SDRX","跟踪组呼");enabled:app.receiveReady||app.followingP25;checked:app.followingP25;onClicked:{ if (!checked || trunkType.currentIndex===0) app.followP25(checked,tg.value,secondRadio.text,secondRate.value)
                                else if (trunkType.currentIndex>=5) app.followExternalTrunk(trunkType.currentIndex===5 ? "tetra" : "mpt1327",externalSystem.text.trim(),eventPort.value,tg.value)
                                else app.followTrunkSystem(["","P25","DMR","NXDN48","NXDN96"][trunkType.currentIndex],tg.value,trunkMap.file); checked=Qt.binding(()=>app.followingP25) }}
                        }
                        RowLayout { visible:trunkType.currentIndex===0; Layout.fillWidth:true
                            InputField { id:secondRadio; placeholderText:qsTranslate("SDRX", "可选第二台 Soapy 设备参数（含序列号）"); Layout.fillWidth:true; enabled:!app.followingP25 }
                            NumberField { id:secondRate; from:48000; to:10000000; value:1024000; enabled:!app.followingP25; Accessible.name:"Sa/s" }
                        }
                        RowLayout { visible:trunkType.currentIndex>=5; Layout.fillWidth:true
                            Note {text:"127.0.0.1"}
                            NumberField {id:eventPort;from:1;to:65535;value:8080;enabled:!app.followingP25}
                            InputField {id:externalSystem;Layout.fillWidth:true;placeholderText:qsTranslate("SDRX","系统名（可选）");enabled:!app.followingP25}
                        }
                        RowLayout { visible:trunkType.currentIndex>0 && trunkType.currentIndex<5
                            FlatButton { id:trunkMap; property url file; label:file.toString().length ? String(file).split("/").pop() : qsTranslate("SDRX", "载入信道映射 CSV"); onClicked:channelMapFile.open() }
                            FlatButton { visible:trunkMap.file.toString().length>0; label:qsTranslate("SDRX", "清除"); onClicked:trunkMap.file="" }
                            FileDialog { id:channelMapFile; nameFilters:["CSV (*.csv)"]; onAccepted:trunkMap.file=selectedFile }
                        }
                        Note {text:app.trunkStatus}
                    }
                    RowLayout {
                        visible: root.page < 2
                        CheckBox { text: qsTranslate("SDRX", "启用测量"); checked: root.measuring; onToggled: { if (root.page===0) root.fineEnabled=checked; else root.diagEnabled=checked } }
                        SelectField { id: diagSource; objectName: "diagnosticTap"; visible: root.page===1; Layout.preferredWidth: 190*Theme.uiScale; model: [qsTranslate("SDRX", "通道滤波前中频"), qsTranslate("SDRX", "IF 处理前"), qsTranslate("SDRX", "IF 处理后"), qsTranslate("SDRX", "解调音频"), qsTranslate("SDRX", "WFM 复合基带")]; currentIndex: 2 }
                    }
                    RowLayout {
                        visible: root.page===3 || root.page===6
                        CheckBox { visible: root.page===6; text: qsTranslate("SDRX", "中频频谱"); checked: root.notchPreview; onToggled: root.notchPreview=checked }
                        FlatButton { label: qsTranslate("SDRX", "处理前"); compact: true; checked: root.showBefore; onClicked: root.showBefore=true }
                        FlatButton { label: qsTranslate("SDRX", "处理后"); compact: true; checked: !root.showBefore; onClicked: root.showBefore=false }
                    }
                    RowLayout {
                        visible: root.page===5; Layout.fillWidth: true
                        FlatButton { objectName: "toggleSnrLog"; label: root.log.enabled ? qsTranslate("SDRX", "停止记录") : qsTranslate("SDRX", "开始记录"); checked: !!root.log.enabled; enabled: app.receiveReady || !!root.log.enabled; onClicked: app.toggleSnrLog() }
                        Note { text: qsTranslate("SDRX", "记录间隔（秒）") }
                        SelectField {
                            model: [0.1,0.25,0.5,1,2,5,10,30,60]; currentIndex: model.indexOf(Number(root.log.interval)); Layout.preferredWidth: 90
                            onActivated: app.setSnrInterval(model[index])
                        }
                    }
                    SegmentedControl {
                        id:scopeMode; visible:root.page===11; Layout.fillWidth:true; model:[qsTranslate("SDRX", "I/Q 时域"),qsTranslate("SDRX", "I/Q 星座")]
                        property int mode:0; currentIndex:mode; onActivated:index=>mode=index
                    }
                    ChannelPlot {
                        visible:root.page===12 || (root.page===11 && scopeMode.mode===1); Layout.fillWidth:true
                        Layout.preferredHeight:300*Theme.uiScale; constellation:root.page===11; frame:root.f
                    }
                    ColumnLayout {
                        visible: root.page===14; Layout.fillWidth:true
                        readonly property bool curve: !!app.settings["display.device_curve"]
                        readonly property bool calibrated: !!app.settings["display.calibrated_power"] && (!curve || app.powerCalibration.matched)
                        readonly property real s9: app.settings["display.s9_auto"] ? (app.activeFrequency<30e6 ? -73 : -93) : Number(app.settings["display.s9_dbm"])
                        readonly property real dbm: curve ? app.activeMeter.referenceDb+app.powerCalibration.offset : app.activeMeter.power+Number(app.settings["display.power_offset_db"])
                        readonly property real delta: dbm-s9
                        id: meterView
                        Note { text: meterView.calibrated && app.activeMeter.receiving ? (meterView.delta>0 ? "S9+"+Math.round(meterView.delta) : "S"+Math.max(0,9+Math.floor(meterView.delta/6))) + "   " + meterView.dbm.toFixed(1)+" dBm*" : qsTranslate("SDRX", "启用匹配的功率参考后显示 S 刻度读数") }
                        RowLayout {
                            Layout.fillWidth:true; spacing:2
                            Repeater { model:["0","1","2","3","4","5","6","7","8","S9","+10","+20","+30","+40","+50","+60"]
                                delegate: ColumnLayout { required property string modelData; required property int index; Layout.fillWidth:true
                                    Rectangle { Layout.fillWidth:true; implicitHeight:12; color: app.activeMeter.receiving && meterView.calibrated && meterView.delta >= (index>9 ? (index-9)*10 : (index-9)*6) ? (index>9 ? Theme.warning : Theme.accent) : Theme.border }
                                    Text { text:modelData; color:Theme.textMuted; font.pixelSize:Theme.smallSize }
                                }
                            }
                        }
                        Note { text: qsTranslate("SDRX", "通道功率 (dBFS) · 最近 60 秒") }
                        Canvas {
                            id: timeline; Layout.fillWidth:true; Layout.preferredHeight:210*Theme.uiScale
                            property var points: visible ? app.powerHistory : []
                            onPointsChanged: requestPaint()
                            onPaint: {
                                const ctx=getContext("2d"); ctx.reset(); ctx.fillStyle=Theme.bg; ctx.fillRect(0,0,width,height)
                                const left=38, top=10, h=height-30, w=width-left-8
                                ctx.font="11px sans-serif"; ctx.fillStyle=Theme.textMuted; ctx.strokeStyle=Theme.border
                                for(let db=0;db>=-120;db-=30){ const y=top-db*h/120; ctx.fillText(db,2,y+4);ctx.beginPath();ctx.moveTo(left,y);ctx.lineTo(left+w,y);ctx.stroke() }
                                ctx.fillText("−60 s",left,height-3);ctx.fillText("0 s",width-28,height-3)
                                if(!points.length) return
                                const now=points[points.length-1].ms; ctx.strokeStyle=Theme.accent;ctx.lineWidth=2;ctx.beginPath()
                                for(let i=0;i<points.length;++i){const p=points[i],x=left+w*(1+(p.ms-now)/60000),y=top-h*Math.max(-120,Math.min(0,p.db))/120
                                    if(!i || p.ms-points[i-1].ms>1000) ctx.moveTo(x,y); else ctx.lineTo(x,y)} ctx.stroke()
                            }
                        }
                    }
                    ColumnLayout {
                        visible:root.page===13; Layout.fillWidth:true
                        Note { text: app.signalSuggestion }
                        Note {
                            visible: text.length > 0
                            text: {
                                const revision = app.bandRevision
                                return app.describeBand(root.inputVfo.frequency || app.activeFrequency)
                            }
                        }
                        SelectField { id:metricSource; objectName: "rfMetricSource"; Layout.fillWidth: true; model:[qsTranslate("SDRX", "滤波前中频 · 通带测量"), qsTranslate("SDRX", "解调音频 · 单音测试")] }
                        Note { visible:metricSource.currentIndex===0; text:qsTranslate("SDRX", "通道功率  ") + root.format(root.metrics.channel,2) + qsTranslate("SDRX", " dBFS    ·    99% 占用带宽  ") + root.format(root.metrics.occupied,1) + " Hz    ·    SNR  " + root.format(root.metrics.snr,2) + " dB" }
                        Note { visible:metricSource.currentIndex===1; text:"THD  " + root.format(root.metrics.thd,2) + " dBc    ·    THD+N  " + root.format(root.metrics.thdn,2) + " dBc    ·    SINAD  " + root.format(root.metrics.sinad,2) + " dB    ·    SFDR  " + root.format(root.metrics.sfdr,2) + " dBc" }
                        Note { visible:metricSource.currentIndex===1; text:qsTranslate("SDRX", "输入稳定的单音。THD 统计带内第 2–10 次谐波；THD+N 和 SINAD 使用音频有效频带。") }
                        Text { text:qsTranslate("SDRX", "噪声系数 · Y 因子法"); color:Theme.text; font.bold:true }
                        Note { text:qsTranslate("SDRX", "冷端 290 K。在同一频率、增益和测量带宽下读取接入校准噪声源时的冷热功率。") }
                        RowLayout {
                            Note { text:qsTranslate("SDRX", "冷 dBFS") } InputField { id:cold; Layout.preferredWidth:82; placeholderText:"−90.0" }
                            Note { text:qsTranslate("SDRX", "热 dBFS") } InputField { id:hot; Layout.preferredWidth:82; placeholderText:"−80.0" }
                            Note { text:"ENR dB" } InputField { id:enr; Layout.preferredWidth:82; placeholderText:"15.0" }
                        }
                        RowLayout {
                            FlatButton { compact:true; label:qsTranslate("SDRX", "取当前冷值"); enabled:root.metrics.channel!==undefined; onClicked:cold.text=root.metrics.channel.toFixed(3) }
                            FlatButton { compact:true; label:qsTranslate("SDRX", "取当前热值"); enabled:root.metrics.channel!==undefined; onClicked:hot.text=root.metrics.channel.toFixed(3) }
                            Note {
                                readonly property real db:Number(hot.text)-Number(cold.text)
                                text:"NF  " + (hot.text.trim() && cold.text.trim() && enr.text.trim() && isFinite(Number(enr.text)) && isFinite(db) && db>0 ? (Number(enr.text)-10*Math.log10(Math.pow(10,db/10)-1)).toFixed(2)+" dB" : "—")
                            }
                        }
                    }
                    Canvas {
                        id: scopePlot; objectName: "iqScope"; visible: root.page === 11 && scopeMode.mode===0; Layout.fillWidth: true
                        Layout.preferredHeight: 275 * Theme.uiScale
                        property var samples: root.f
                        onSamplesChanged: if (visible && available) requestPaint()
                        onVisibleChanged: if (visible && available) requestPaint()
                        onPaint: {
                            const ctx = getContext("2d"), pad = 15
                            ctx.fillStyle = Theme.bg.toString(); ctx.fillRect(0, 0, width, height)
                            ctx.strokeStyle = Theme.border.toString(); ctx.beginPath()
                            for (let n=1; n<8; n++) { ctx.moveTo(width*n/8, pad); ctx.lineTo(width*n/8,height-pad) }
                            for (let n=1; n<4; n++) { ctx.moveTo(pad,height*n/4); ctx.lineTo(width-pad,height*n/4) }
                            ctx.stroke()
                            const i = samples.scopeI || [], q = samples.scopeQ || []
                            if (i.length < 2) return
                            const scale = Math.max(.00001, ...i.map(Math.abs), ...q.map(Math.abs))
                            function trace(v, color) {
                                ctx.strokeStyle = color.toString(); ctx.beginPath()
                                for (let n=0; n<v.length; n++) {
                                    const x = pad + n*(width-2*pad)/(v.length-1), y = height/2 - v[n]*(height/2-pad)/scale
                                    if (n) ctx.lineTo(x,y); else ctx.moveTo(x,y)
                                }
                                ctx.stroke()
                            }
                            trace(i,Theme.accent); trace(q,Theme.blue)
                        }
                    }
                    Note {
                        visible: root.page === 11 && scopeMode.mode===0
                        text: root.f.scopeI ? qsTranslate("SDRX", "I 绿色   Q 蓝色   ·   ") + ((root.f.scopeI.length-1)*1000/root.f.rate).toFixed(3) + qsTranslate("SDRX", " ms / 屏   ·   自动幅度") : qsTranslate("SDRX", "等待接收中频样本…")
                    }
                    ProbePlot {
                        objectName: "signalToolPlot"; visible: root.showPlot; Layout.fillWidth: true
                        Layout.preferredHeight: (root.page === 6 ? 145 : root.page === 3 ? 240 : 300) * Theme.uiScale
                        floorDb: root.page === 3 || root.page === 6 ? -160 : -120
                        frame: root.page === 5 ? ({}) : root.f; history: root.log.history || []; timeline: root.page === 5; multiplex: root.tap === 5
                        notches: !root.crossInput && (root.page===3 || root.page===6) && root.opt.notch_enabled ? root.opt.markers : []
                        emptyText: root.page===5 ? qsTranslate("SDRX", "开始记录后显示 SNR 曲线") : !app.running ? qsTranslate("SDRX", "等待开始接收") : root.tap===5 && root.inputVfo.mode!=="WFM" ? qsTranslate("SDRX", "请选择 WFM 解调以查看 MPX") : root.tap===4 && root.inputVfo.mode==="RAW" ? qsTranslate("SDRX", "RAW 输出为 I/Q，请选择中频频谱") : root.page<2 && !root.measuring ? qsTranslate("SDRX", "测量已暂停") : qsTranslate("SDRX", "等待完整采样窗…")
                    }
                    Note {
                        visible: root.showPlot && root.page!==5 && root.f.binHz !== undefined
                        text: qsTranslate("SDRX", "采样率  ") + root.format(root.f.rate / 1000, 3) + qsTranslate("SDRX", " kSa/s     频点间隔  ") + root.format(root.f.binHz,2) + " Hz"
                    }
                    RowLayout {
                        visible: root.page===0; Layout.fillWidth: true
                        Note { text: qsTranslate("SDRX", "载波偏移   ") + root.format(root.f.peakHz,3) + " Hz" }
                        FlatButton {
                            objectName: "tuneProbePeak"
                            label: root.crossInput && root.f.peakHz !== undefined
                                ? qsTranslate("SDRX", "将 %1 调至 %2").arg(root.targetName).arg(app.formatFrequency(root.f.frequency + root.f.peakHz))
                                : qsTranslate("SDRX", "调至峰值")
                            enabled: root.measuring && root.f.vfo === app.analysisInput && root.f.peakDb > -150
                            onClicked: app.tuneToProbePeak()
                        }
                    }
                    Note {
                        visible: root.page===0
                        text: root.crossInput ? qsTranslate("SDRX", "测量来自另一通道。调峰只改变操作目标的接收频率。")
                                              : qsTranslate("SDRX", "观测调谐点两侧各 30 Hz。调至峰值会按测得的有符号频偏微调当前 VFO。")
                    }
                    ColumnLayout {
                        visible: root.page===1; Layout.fillWidth: true
                        RowLayout {
                            Note { text: qsTranslate("SDRX", "积分时间（秒）") }
                            NumberField { from: 1; to: 120; value: Math.max(1,Math.round(app.integrationSeconds)); Layout.preferredWidth: 120; onValueModified: app.setIntegrationSeconds(value) }
                            FlatButton { objectName: "captureProbeReference"; label: qsTranslate("SDRX", "获取参考"); enabled: root.f.powerDb !== undefined; onClicked: app.captureReference() }
                            FlatButton { label: qsTranslate("SDRX", "重置"); onClicked: app.resetProbe() }
                        }
                        Note { text: qsTranslate("SDRX", "平均功率   ") + root.format(root.f.powerDb,2) + qsTranslate("SDRX", " dBFS     已积分   ") + root.format(root.f.seconds,1) + " s" }
                        Note { text: qsTranslate("SDRX", "参考   ") + root.format(root.f.referenceDb,2) + qsTranslate("SDRX", " dBFS     差值   ") + root.format(root.f.referenceDb === undefined ? undefined : root.f.powerDb-root.f.referenceDb,2) + " dB" }
                    }
                    Note { visible: root.page===2; text: qsTranslate("SDRX", "48 kHz 解调音频，取立体声中置 (L+R)/2，位于 VFO 音频处理后、混音和主音量前。") }
                    ColumnLayout {
                        visible: root.page===3; Layout.fillWidth: true
                        Flag { text: qsTranslate("SDRX", "非对称中频通带"); key: "passband_enabled" }
                        Numeric { label: qsTranslate("SDRX", "通带下限（Hz，相对 VFO）"); key: "low_hz" }
                        Numeric { label: qsTranslate("SDRX", "通带上限（Hz，相对 VFO）"); key: "high_hz" }
                        Note { text: qsTranslate("SDRX", "附加通带作用于当前解调带宽以内。") }
                    }
                    Note { visible: root.page===4; text: qsTranslate("SDRX", "WFM 鉴频后的复合基带。19 kHz 为立体声导频，38 kHz 为立体声差分副载波，57 kHz 为 RDS 副载波。") }
                    ColumnLayout {
                        visible: root.page===5; Layout.fillWidth: true
                        Note { text: "VFO " + root.log.vfo + "   ·   " + root.log.count + qsTranslate("SDRX", " 条   ·   最近 SNR   ") + (root.log.history.length && root.log.history[root.log.history.length-1].valid ? root.log.history[root.log.history.length-1].db.toFixed(1) + " dB" : "—") }
                        Note { text: root.log.path || app.recordingDirectory; wrapMode: Text.WrapAnywhere }
                        Note { text: qsTranslate("SDRX", "以通带两侧的噪声估算带内 SNR。没有足够参考频点时，CSV 保留空值。关闭工具窗口后继续记录，停止接收时保存。") }
                    }
                    ColumnLayout {
                        id: bank; visible: root.page===6; Layout.fillWidth: true
                        property int selected: -1
                        property string selectionToken: ""
                        readonly property string token: root.opt.editToken || ""
                        readonly property bool canEdit: selected >= 0 && selected < root.opt.notches.length
                                                        && selectionToken !== "" && selectionToken === token
                        onTokenChanged: {
                            selected = -1
                            selectionToken = ""
                            if (freq && widthField && depth) {
                                freq.value = 1000
                                widthField.value = 300
                                depth.value = 60
                            }
                        }
                        function edit(i) {
                            const n = root.opt.notches[i]
                            if (!n) return
                            selected = i
                            selectionToken = token
                            freq.value = Math.round(n.offset)
                            widthField.value = Math.round(n.width)
                            depth.value = Math.round(n.depth)
                        }
                        function updateRow() {
                            if (!canEdit) return
                            const i = selected
                            if (app.editIfNotch(i, freq.value, widthField.value, depth.value, selectionToken)) edit(i)
                        }
                        RowLayout { Flag { text: qsTranslate("SDRX", "启用多陷波"); key: "notch_enabled" } Flag { text: qsTranslate("SDRX", "跟随 VFO"); key: "track" } Flag { text: qsTranslate("SDRX", "非对称陷波"); key: "asymmetric" } }
                        Flag { text: qsTranslate("SDRX", "在主频谱显示陷波位置"); key: "show_notches" }
                        Repeater {
                            model: root.opt.notches
                            FlatButton { required property var modelData; required property int index; Layout.fillWidth: true; compact: true; checked: bank.selected===index; label: (index+1)+"     "+modelData.offset.toFixed(1)+qsTranslate("SDRX", " Hz     宽 ")+modelData.width+qsTranslate("SDRX", " Hz     深 ")+modelData.depth+" dB"; onClicked: bank.edit(index) }
                        }
                        GridLayout {
                            columns: 3; Layout.fillWidth: true
                            Note { text: qsTranslate("SDRX", "偏移（Hz）") } Note { text: qsTranslate("SDRX", "宽度（Hz）") } Note { text: qsTranslate("SDRX", "深度（dB）") }
                            NumberField { id: freq; objectName: "ifNotchHz"; Layout.fillWidth: true; from:-50000000; to:50000000; value:1000 }
                            NumberField { id: widthField; Layout.fillWidth: true; from:1; to:2000000; value:300 }
                            NumberField { id: depth; Layout.fillWidth: true; from:0; to:160; value:60 }
                        }
                        RowLayout {
                            FlatButton { objectName: "addIfNotch"; label: qsTranslate("SDRX", "添加"); compact: true; enabled: root.opt.notches.length<8; onClicked: { if(app.editIfNotch(-1,freq.value,widthField.value,depth.value,bank.token)) bank.edit(root.opt.notches.length-1) } }
                            FlatButton { objectName: "updateIfNotch"; label: qsTranslate("SDRX", "更新"); compact: true; enabled: bank.canEdit; onClicked: bank.updateRow() }
                            FlatButton { objectName: "removeIfNotch"; label: qsTranslate("SDRX", "移除"); compact: true; enabled: bank.canEdit; onClicked: if (bank.canEdit) app.removeIfNotch(bank.selected,bank.selectionToken) }
                            FlatButton { label: qsTranslate("SDRX", "清空"); compact: true; enabled: root.opt.notches.length>0; onClicked: { app.clearIfNotches(); bank.selected=-1 } }
                        }
                    }
                    ColumnLayout {
                        visible: root.page===7; Layout.fillWidth: true
                        Flag { text: qsTranslate("SDRX", "启用中频降噪"); key: "nr_enabled" }
                        SelectField {
                            Layout.fillWidth: true; model: [qsTranslate("SDRX", "中波高保真"), qsTranslate("SDRX", "中波远程"), qsTranslate("SDRX", "窄带语音"), qsTranslate("SDRX", "宽带语音"), qsTranslate("SDRX", "数据"), qsTranslate("SDRX", "自定义")]
                            readonly property var thresholds: [-80,-65,-57,-51,-90]
                            currentIndex: thresholds.indexOf(root.opt.nr_threshold_db)<0 ? 5 : thresholds.indexOf(root.opt.nr_threshold_db)
                            onActivated: if(index<5) root.set("nr_threshold_db",thresholds[index])
                        }
                        Numeric { label: qsTranslate("SDRX", "频点门限（dBFS）"); key: "nr_threshold_db"; minimum: -140; maximum: 0 }
                        Note { text: qsTranslate("SDRX", "提高门限会增强对低电平频点的衰减。中频谱门增加 512 个中频样本的延迟。") }
                    }
                    ColumnLayout {
                        visible: root.page===8; Layout.fillWidth: true
                        Flag { text: qsTranslate("SDRX", "启用中频脉冲消隐"); key: "blanker_enabled" }
                        Numeric { label: qsTranslate("SDRX", "相对平均功率门限（dB）"); key: "blanker_db"; minimum:1; maximum:30 }
                        Numeric { label: qsTranslate("SDRX", "最大脉冲宽度（µs）"); key: "pulse_us"; minimum:1; maximum:500 }
                        Numeric { label: qsTranslate("SDRX", "检测窗口（ms）"); key: "window_ms"; minimum:1; maximum:250 }
                    }
                    ColumnLayout {
                        visible: root.page===9 || root.page===10; Layout.fillWidth: true
                        readonly property bool am: root.page===9
                        id: cochannel
                        Flag { text: cochannel.am ? qsTranslate("SDRX", "启用 AM 消除（AM / DSB）") : qsTranslate("SDRX", "启用 FM 消除（NFM / WFM）"); key: cochannel.am ? "am_enabled" : "fm_enabled" }
                        RowLayout { visible: cochannel.am; Flag { text: qsTranslate("SDRX", "去除载波"); key: "remove_carrier" } Flag { text: qsTranslate("SDRX", "自动跟踪载波"); key: "am_auto" } }
                        Numeric { label: qsTranslate("SDRX", "干扰载波偏移（Hz）"); key: cochannel.am ? "am_carrier_hz" : "fm_carrier_hz" }
                        Numeric { label: qsTranslate("SDRX", "干扰估计带宽（Hz）"); key: cochannel.am ? "am_bandwidth_hz" : "fm_bandwidth_hz"; minimum:20; maximum:2000000 }
                        Numeric { label: qsTranslate("SDRX", "中频参考偏移（Hz）"); key: cochannel.am ? "am_if_hz" : "fm_if_hz" }
                        Numeric { label: cochannel.am ? qsTranslate("SDRX", "相位校正（°）") : qsTranslate("SDRX", "消除强度（%）"); key: cochannel.am ? "am_correction_deg" : "fm_sensitivity"; minimum:cochannel.am ? -90 : 0; maximum:cochannel.am ? 90 : 100 }
                        Note { text: qsTranslate("SDRX", "估计中心为 VFO 加上中频参考偏移和干扰载波偏移。先把中心对准较强的干扰台，再逐步收窄带宽。两个信号完全重合时也可能削弱目标台。") }
                    }
                    Note { visible: root.message.length>0; color: Theme.danger; text: root.message }
                }
            }
        }
    }
    Connections { target: app; function onErrorOccurred(text) { if (root.visible) root.message = text } }
}
