import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    signal openWavRequested()
    signal settingsRequested(int page)
    property int pageIndex: app.sourceIndex >= 2 ? 2 : 0
    readonly property string sourceSelection: app.sourceId
    onSourceSelectionChanged: pageIndex = app.sourceIndex >= 2 ? 2 : 0
    function connectNetwork() {
        if (app.sourceIndex === 3) return rtlTcpControls.connectSource()
        if (app.sourceIndex>=10) { app.start(); return app.running }
        return networkLoader.item ? networkLoader.item.connectSource() : false
    }
    property bool advancedDsp: false
    property bool advancedDevice: false
    readonly property string currentMode: app.demodModes[app.activeMode] || "NFM"
    spacing: 9
    function rateText(rate) { return rate >= 1000000 ? (rate / 1000000).toFixed(3).replace(/0+$/, '').replace(/\.$/, '') + " MSa/s" : (rate / 1000).toFixed(1) + " kSa/s" }
    component FieldLabel: Text {
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
    }
    component Toggle: CheckBox {
        font.pixelSize: Theme.bodySize
        font.family: Theme.fontSans
        palette.windowText: Theme.text
        padding: 0
    }
    Card {
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "信号源")
        collapsible: false
        compact: true
        ColumnLayout {
            width: parent.width; spacing: 8
            SelectField { objectName: "sourceSelector"; Layout.fillWidth: true; model: app.sourceModes; currentIndex: app.sourceChoiceIndex; onActivated: app.selectSource(index); Accessible.name: qsTranslate("SDRX", "信号源") }
            SelectField { visible: root.pageIndex === 0 && app.sourceIndex === 0; Layout.fillWidth: true; model: app.demoModes; currentIndex: app.demoIndex; onActivated: app.demoIndex = currentIndex }
            FlatButton { visible: app.sourceIndex === 1 && root.pageIndex === 0; Layout.fillWidth: true; label: qsTranslate("SDRX", "打开 IQ 文件"); compact: true; onClicked: root.openWavRequested() }
            RowLayout {
                Layout.fillWidth: true
                FieldLabel {
                    Layout.fillWidth: true; font.pixelSize: Theme.smallSize; elide: Text.ElideMiddle
                    text: app.sourceIndex === 3 ? app.rtlTcpSettings.host + "  ·  " + root.rateText(app.sampleRate)
                        : app.networkSource ? app.frontendOptions.host + (app.receiveReady ? "  ·  " + root.rateText(app.sampleRate) : qsTranslate("SDRX", "  ·  未连接"))
                        : app.sourceIndex === 1 ? app.wavPath.replace(/\\/g, "/").split("/").pop() + "  ·  " + root.rateText(app.sampleRate)
                        : root.rateText(app.sampleRate)
                }
                FlatButton {
                    visible: app.sourceIndex === 0; compact: true; ghost: true
                    label: qsTranslate("SDRX", "主台 ") + app.formatFrequency(app.demoStationHz)
                    hint: qsTranslate("SDRX", "将采样中心和 VFO A 调回本场景的演示台")
                    onClicked: app.recallDemoStation()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                FieldLabel { text: app.sourceId === "audio_iq" ? qsTranslate("SDRX", "中心标定") : qsTranslate("SDRX", "采样中心"); font.pixelSize: Theme.smallSize }
                FrequencyWheelField {
                    objectName: "centerFrequencyInput"; editCenter: true
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    Layout.preferredHeight: 38 * Theme.uiScale
                    font.pixelSize: Theme.bodySize + 2 * Theme.uiScale; opacity: enabled ? 1 : 0.55
                }
            }
            FieldLabel {
                objectName: "deviceReadback"
                Layout.fillWidth: true; wrapMode: Text.Wrap
                visible: app.sourceIndex === 2 && root.pageIndex === 0
                readonly property var r: visible ? app.receiverCheck : ({})
                text: !visible ? "" : (r.loHz === undefined ? r.status :
                    "LO " + app.formatFrequency(r.loHz) + "   Δ " + Math.round(r.offsetHz) + " Hz"
                    + (r.agc ? "   AGC" : r.gainDb === undefined ? "" : "   " + r.gainDb + " dB")
                    + "\n" + app.formatFrequency(r.lowerHz) + " – " + app.formatFrequency(r.upperHz)
                    + "\n" + (r.lastBlockUtc ? r.lastBlockUtc.slice(11,23) + " UTC" : r.status))
                font.pixelSize: Theme.smallSize
            }
        }
    }
    SegmentedControl {
        Layout.fillWidth: true
        model: [qsTranslate("SDRX", "接收"), qsTranslate("SDRX", "显示"), app.networkSource ? qsTranslate("SDRX", "连接") : qsTranslate("SDRX", "设备")]
        currentIndex: root.pageIndex
        onActivated: root.pageIndex = index
    }
    Card {
        visible: root.pageIndex === 0
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "接收通道 · ") + String.fromCharCode(65 + app.activeVfo)
        ColumnLayout {
            width: parent.width
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                FieldLabel { text: qsTranslate("SDRX", "模式") }
                SelectField { objectName: "activeModeInput"; Layout.fillWidth: true; model: app.demodModes; currentIndex: app.activeMode; onActivated: app.activeMode = currentIndex }
                SelectField {
                    Layout.preferredWidth: 104 * Theme.uiScale
                    property var steps: [1, 10, 100, 1000, 5000, 6250, 10000, 12500, 25000]
                    model: ["1 Hz", "10 Hz", "100 Hz", "1 kHz", "5 kHz", "6.25 kHz", "10 kHz", "12.5 kHz", "25 kHz"]
                    currentIndex: steps.indexOf(app.frequencyStep)
                    Accessible.name: qsTranslate("SDRX", "调谐步进"); onActivated: app.frequencyStep = steps[currentIndex]
                }
            }
            RowLayout {
                Layout.fillWidth: true
                FieldLabel { text: qsTranslate("SDRX", "带宽") }
                NumberField {
                    objectName: "bandwidthInput"
                    Layout.fillWidth: true
                    from: Math.max(1, Math.floor(app.minimumBandwidthHz(root.currentMode, app.sampleRate)))
                    to: Math.max(from, Math.floor(app.maxBandwidthHz))
                    stepSize: app.bandwidthStepHz; value: Math.round(app.activeBandwidth)
                    onValueModified: app.activeBandwidth = value
                }
                FieldLabel { text: "Hz" }
            }
            FieldLabel {
                Layout.fillWidth: true
                text: qsTranslate("SDRX", "可用带宽 ≤ ") + app.formatFrequency(app.maxBandwidthHz) + qsTranslate("SDRX", " · 随采样率变化")
                font.pixelSize: Theme.smallSize
                wrapMode: Text.WordWrap
            }
            Toggle { objectName: "squelchEnabledToggle"; text: qsTranslate("SDRX", "静噪"); checked: app.settings['audio.squelch_enabled']; onToggled: app.setSetting('audio.squelch_enabled', checked) }
            LabeledSlider { objectName: "squelchThresholdSlider"; visible: !app.settings["audio.snr_squelch"]; Layout.fillWidth: true; enabled: app.settings['audio.squelch_enabled']; label: qsTranslate("SDRX", "静噪门限"); valueText: app.squelchDb.toFixed(0) + " dBFS"; from: -140; to: 0; stepSize: 1; value: app.squelchDb; onMoved: app.squelchDb = value }
            Toggle { objectName: "snrSquelchMode"; text: qsTranslate("SDRX", "按信噪比静噪"); checked: app.settings["audio.snr_squelch"]; onToggled: app.setSetting("audio.snr_squelch", checked) }
            LabeledSlider {
                visible: app.settings["audio.snr_squelch"]; enabled: app.settings["audio.squelch_enabled"]; Layout.fillWidth: true
                label: qsTranslate("SDRX", "SNR 门限"); from: 0; to: 60; stepSize: 1; value: app.settings["audio.snr_threshold_db"]
                valueText: Math.round(value) + " dB"; onMoved: app.setSetting("audio.snr_threshold_db", value)
            }
            FieldLabel { visible: app.activeMeter.decoded.length > 0; Layout.fillWidth: true; text: app.activeMeter.decoded; wrapMode: Text.WrapAnywhere; color: Theme.accent }
            RowLayout {
                Layout.fillWidth: true
                visible: root.currentMode === "CW"
                FieldLabel { text: qsTranslate("SDRX", "CW 频移") }
                NumberField {
                    objectName: "cwShiftInput"
                    Layout.fillWidth: true
                    enabled: root.currentMode === "CW"
                    from: 100; to: 3000; stepSize: 50
                    value: Math.round(app.settings['demod.cw_shift_hz'])
                    onValueModified: app.setSetting('demod.cw_shift_hz', value)
                    ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "CW 模式的监听音调")
                }
                FieldLabel { text: "Hz" }
            }
            LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "音量"); valueText: app.muted ? qsTranslate("SDRX", "静音") : Math.round(app.volume * 100) + "%"; from: 0; to: 1; value: app.volume; onMoved: app.volume = value }
            RowLayout {
                Layout.fillWidth: true
                Toggle { text: qsTranslate("SDRX", "自由调谐"); enabled: app.sourceIndex === 0; checked: app.freeTuning; onToggled: app.freeTuning = checked; ToolTip.visible: hovered; ToolTip.text: app.sourceIndex === 1 ? qsTranslate("SDRX", "文件只覆盖录制时的频段") : qsTranslate("SDRX", "超出采样窗口时自动移动中心频率") }
                Item { Layout.fillWidth: true }
                FlatButton { label: qsTranslate("SDRX", "归中"); compact: true; onClicked: app.resetTuning() }
            }
            RowLayout {
                Layout.fillWidth: true
                FieldLabel { text: qsTranslate("SDRX", "多路 VFO"); Layout.fillWidth: true }
                FlatButton { label: root.advancedDsp ? qsTranslate("SDRX", "收起 DSP") : qsTranslate("SDRX", "高级 DSP"); compact: true; ghost: true; onClicked: root.advancedDsp = !root.advancedDsp }
            }
            RowLayout {
                Layout.fillWidth: true
                SelectField {
                    Layout.fillWidth: true
                    readonly property var choices: app.vfos.filter(c => c.present)
                    model: choices.map(c => "VFO " + c.name)
                    currentIndex: choices.findIndex(c => c.id === app.activeVfo)
                    onActivated: app.activeVfo = choices[index].id
                }
                FlatButton { objectName: "addVfo"; label: qsTranslate("SDRX", "添加"); enabled: app.vfos.filter(c => c.present).length < 16; compact: true; onClicked: app.addVfo() }
                FlatButton { objectName: "removeVfo"; label: qsTranslate("SDRX", "移除"); compact: true; enabled: app.activeVfo > 0; onClicked: app.removeVfo(app.activeVfo) }
            }
            FlatButton { objectName: "newReceiverWindow"; compact: true; label: qsTranslate("SDRX", "新建独立接收窗口"); onClicked: app.independentReceiverRequested() }
            LabeledSlider { visible: app.vfos.filter(c => c.present).length > 1; Layout.fillWidth: true; label: qsTranslate("SDRX", "混音音量"); from: 0; to: 1; value: app.vfos[app.activeVfo].volume || 0; valueText: Math.round(value * 100) + "%"; onMoved: app.setSetting("vfo.volume", value) }
            LabeledSlider { visible: app.vfos.filter(c => c.present).length > 1; Layout.fillWidth: true; label: qsTranslate("SDRX", "混音声相"); from: -1; to: 1; value: app.vfos[app.activeVfo].pan || 0; valueText: Math.round(value * 100) + "%"; onMoved: app.setSetting("vfo.pan", value) }
            GridLayout {
                Layout.fillWidth: true
                columns: 2; rowSpacing: 7; columnSpacing: 6
                visible: root.advancedDsp || root.currentMode === "AM" || root.currentMode === "WFM"
                Toggle { visible: root.advancedDsp; text: qsTranslate("SDRX", "音频 AGC"); checked: app.agcEnabled; onToggled: app.agcEnabled = checked }
                Toggle { text: qsTranslate("SDRX", "立体声"); visible: root.currentMode === "WFM"; checked: app.settings['audio.wfm_stereo']; onToggled: app.setSetting('audio.wfm_stereo', checked) }
                Toggle { objectName: "antiFadingToggle"; text: qsTranslate("SDRX", "抗衰落"); visible: root.currentMode === "AM"; enabled: root.currentMode === "AM"; checked: app.settings['demod.anti_fading']; onToggled: app.setSetting('demod.anti_fading', checked); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "AM 同步检波，减轻载波衰落造成的失真") }
                Toggle { objectName: "lockCarrierToggle"; text: qsTranslate("SDRX", "锁定载波"); visible: root.currentMode === "AM"; enabled: root.currentMode === "AM"; checked: app.settings['demod.lock_carrier']; onToggled: app.setSetting('demod.lock_carrier', checked); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "AM 模式跟踪载波相位与频率") }
                Toggle { objectName: "stickyLockToggle"; text: qsTranslate("SDRX", "粘滞锁定"); visible: root.currentMode === "AM"; enabled: root.currentMode === "AM" && (app.settings['demod.lock_carrier'] || app.settings['demod.anti_fading']); checked: app.settings['demod.sticky_lock']; onToggled: app.setSetting('demod.sticky_lock', checked); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "AM 载波短暂衰落时保持跟踪频率") }
                Toggle { visible: root.advancedDsp; text: qsTranslate("SDRX", "噪声消隐"); checked: app.settings['audio.noise_blanker']; onToggled: app.setSetting('audio.noise_blanker', checked) }
                Toggle { visible: root.advancedDsp; text: qsTranslate("SDRX", "降噪"); checked: app.settings['audio.noise_reduction']; onToggled: app.setSetting('audio.noise_reduction', checked) }
                Toggle { visible: root.advancedDsp; text: qsTranslate("SDRX", "陷波"); checked: app.settings['audio.notch_enabled']; onToggled: app.setSetting('audio.notch_enabled', checked) }
                FlatButton { visible: root.advancedDsp; label: qsTranslate("SDRX", "DSP 设置"); compact: true; ghost: true; onClicked: root.settingsRequested(2) }
            }
            RowLayout {
                Layout.fillWidth: true
                Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: app.activeMeter.open ? Theme.accent : Theme.textMuted }
                FieldLabel { text: !app.settings['audio.squelch_enabled'] ? qsTranslate("SDRX", "静噪未启用") : app.activeMeter.open ? qsTranslate("SDRX", "有信号") : qsTranslate("SDRX", "静噪中"); font.pixelSize: Theme.smallSize }
                Item { Layout.fillWidth: true }
                FieldLabel { visible: app.activeVfo === 0 && root.currentMode === "WFM"; text: app.settings['audio.wfm_stereo'] && app.stereoLocked ? "STEREO" : "MONO"; color: app.settings['audio.wfm_stereo'] && app.stereoLocked ? Theme.accent : Theme.textMuted; font.pixelSize: Theme.smallSize }
            }
            RowLayout {
                visible: root.currentMode === "NFM"
                FieldLabel { text: "CTCSS / DCS" }
                InputField { Layout.fillWidth: true; placeholderText: "Off / 100.0 / D023N"; text: app.settings["audio.subtone"] || ""; onEditingFinished: if (!app.setSetting("audio.subtone",text)) text=app.settings["audio.subtone"] }
            }
            FieldLabel {
                visible: app.activeVfo === 0 && root.currentMode === "WFM" && app.settings['audio.rds_enabled']
                Layout.fillWidth: true
                text: (app.rdsStation.length > 0 ? app.rdsStation + " · " : "") + app.rdsStatus
                wrapMode: Text.WrapAnywhere
                color: app.rdsSynced ? Theme.accent : Theme.textMuted
                font.pixelSize: Theme.smallSize
                elide: Text.ElideRight
            }
            FieldLabel { visible: app.activeVfo === 0 && root.currentMode === "WFM" && app.settings['audio.rds_enabled'] && app.rdsText.length > 0; Layout.fillWidth: true; text: app.rdsText; wrapMode: Text.WordWrap; font.pixelSize: Theme.smallSize }
        }
    }
    Card {
        visible: root.pageIndex === 1
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "频谱")
        ColumnLayout {
            width: parent.width; spacing: 12
            RowLayout {
                Layout.fillWidth: true
                FieldLabel { text: "FFT" }
                SelectField { objectName: "fftSizeInput"; Layout.fillWidth: true; property var sizes: [1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304]; model: ["1 024", "2 048", "4 096", "8 192", "16 384", "32 768", "65 536", "131 072", "262 144", "524 288", "1 048 576", "2 097 152", "4 194 304"]; currentIndex: sizes.indexOf(app.fftSize); onActivated: app.fftSize = sizes[currentIndex] }
            }
            LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "平滑"); valueText: Math.round(app.smoothing * 100) + "%"; from: 0; to: 0.95; value: app.smoothing; onMoved: app.smoothing = value }
            RowLayout { Layout.fillWidth: true; FieldLabel { text: qsTranslate("SDRX", "下限") } NumberField { Layout.fillWidth: true; from: -200; to: Math.floor(app.dbMax - 10); value: Math.round(app.dbMin); stepSize: 5; onValueModified: app.dbMin = value } FieldLabel { text: "dBFS"; font.pixelSize: Theme.smallSize } }
            RowLayout { Layout.fillWidth: true; FieldLabel { text: qsTranslate("SDRX", "上限") } NumberField { Layout.fillWidth: true; from: Math.ceil(app.dbMin + 10); to: 20; value: Math.round(app.dbMax); stepSize: 5; onValueModified: app.dbMax = value } FieldLabel { text: "dBFS"; font.pixelSize: Theme.smallSize } }
            RowLayout { Layout.fillWidth: true; Toggle { text: qsTranslate("SDRX", "峰值保持"); checked: app.peakHold; onToggled: app.peakHold = checked } Item { Layout.fillWidth: true } FlatButton { label: qsTranslate("SDRX", "清除"); compact: true; enabled: app.peakHold; onClicked: app.resetPeakHold() } }
            Toggle { text: qsTranslate("SDRX", "频段标注"); checked: app.settings['display.show_band_plan']; onToggled: app.setSetting('display.show_band_plan', checked) }
        }
    }
    Card {
        visible: root.pageIndex === 1
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "瀑布")
        ColumnLayout {
            width: parent.width; spacing: 12
            SelectField { Layout.fillWidth: true; model: [qsTranslate("SDRX", "极光"), qsTranslate("SDRX", "余烬"), qsTranslate("SDRX", "冰蓝"), qsTranslate("SDRX", "经典"), qsTranslate("SDRX", "荧光"), qsTranslate("SDRX", "自定义")]; currentIndex: app.colormap; onActivated: app.colormap = currentIndex }
            RefreshRateSlider {
                objectName: "waterfallRefreshControl"
                Layout.fillWidth: true
                label: qsTranslate("SDRX", "瀑布刷新上限"); unit: qsTranslate("SDRX", "行/秒")
                rate: app.waterfallRate
                onRateSelected: function(rate) { app.waterfallRate = rate }
            }
            LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "频谱占比"); valueText: Math.round(app.splitFraction * 100) + "%"; from: app.minSplitFraction; to: app.maxSplitFraction; stepSize: app.splitStep; value: app.splitFraction; onMoved: app.splitFraction = value }
            FlatButton { Layout.fillWidth: true; label: app.waterfallPaused ? qsTranslate("SDRX", "继续瀑布") : qsTranslate("SDRX", "暂停瀑布"); checked: app.waterfallPaused; onClicked: app.waterfallPaused = !app.waterfallPaused }
            FlatButton { Layout.fillWidth: true; label: qsTranslate("SDRX", "显示设置"); ghost: true; onClicked: root.settingsRequested(1) }
        }
    }
    Card {
        visible: root.pageIndex === 2 && app.sourceIndex === 3
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "RTL-TCP 连接")
        collapsible: false
        compact: true
        RtlTcpControls { id: rtlTcpControls; width: parent.width }
    }
    Card {
        visible: root.pageIndex === 2 && networkLoader.active
        Layout.fillWidth: true
        title: app.sourceId === "spyserver" ? qsTranslate("SDRX", "SpyServer 连接") : qsTranslate("SDRX", "RFSPACE 连接")
        collapsible: false; compact: true
        Loader {
            id: networkLoader
            width: parent.width
            active: app.sourceIndex === 4 || app.sourceIndex === 5
            sourceComponent: NetworkIqControls {}
        }
    }
    Card {
        visible: root.pageIndex === 2 && (app.sourceIndex >= 6 && app.sourceIndex <= 9)
        Layout.fillWidth: true
        title: app.sourceModes[app.sourceChoiceIndex] || qsTranslate("SDRX", "设备配置")
        collapsible: false; compact: true
        Loader { width: parent.width; active: (app.sourceIndex >= 6 && app.sourceIndex <= 9); sourceComponent: LocalIqControls {} }
    }
    Card {
        visible: root.pageIndex===2 && app.sourceIndex>=10
        Layout.fillWidth: true; title: app.sourceName; compact: true; collapsible: false
        ColumnLayout {
            width: parent.width
            FieldLabel { text: app.sourceIndex===10 ? qsTranslate("SDRX", "接收机主机") : qsTranslate("SDRX", "本机监听地址") }
            InputField { Layout.fillWidth: true; enabled: !app.running; text: app.frontendOptions.host || ""; onEditingFinished: if (app.sourceIndex>=10 && text!==app.frontendOptions.host) app.setFrontendOption("host",text) }
            FieldLabel { text: qsTranslate("SDRX", "端口") }
            NumberField { Layout.fillWidth: true; enabled: !app.running; from: 1; to: 65535; value: app.frontendOptions.port || 7355; onValueModified: app.setFrontendOption("port",value) }
            FieldLabel { visible: app.sourceIndex===11; text: qsTranslate("SDRX", "原始 CF32 采样率 (Sa/s)") }
            NumberField { visible: app.sourceIndex===11; enabled: !app.running; Layout.fillWidth: true; from: 24000; to: 8000000; value: app.frontendOptions.rate || 240000; onValueModified: app.setFrontendOption("rate",value) }
            FlatButton { Layout.fillWidth: true; label: app.running ? qsTranslate("SDRX", "停止网络接收") : qsTranslate("SDRX", "启动网络接收"); onClicked: app.toggleRunning() }
        }
    }
    SoapyControls {
        visible: root.pageIndex === 2 && app.sourceIndex === 2
        Layout.fillWidth: true
    }
    Card {
        visible: root.pageIndex === 0 || root.pageIndex === 2
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "IQ 输入处理")
        ColumnLayout {
            width: parent.width; spacing: 8
            Toggle { text: qsTranslate("SDRX", "基带去直流"); enabled: !app.recordingIq; checked: app.settings["source.remove_dc"]; onToggled: app.setSetting("source.remove_dc", checked) }
            Toggle { objectName: "iqCorrectionToggle"; text: qsTranslate("SDRX", "IQ 校正"); enabled: !app.recordingIq; checked: app.settings['source.iq_correction']; onToggled: app.setSetting('source.iq_correction', checked); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "在频谱和解调前去除基带直流，再校正 I/Q 增益与相位不平衡") }
            Toggle { objectName: "invertSpectrumToggle"; text: qsTranslate("SDRX", "反转频谱"); enabled: !app.recordingIq; checked: app.settings['source.invert_spectrum']; onToggled: app.setSetting('source.invert_spectrum', checked); ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "共轭 I/Q，交换中心频率两侧的信号") }
            FieldLabel {
                Layout.fillWidth: true
                text: app.sourceIndex === 1 ? qsTranslate("SDRX", "默认按文件原样回放。这里的开关只作用于本次回放。")
                                           : qsTranslate("SDRX", "作用于频谱、解调和 IQ 录制；IQ 录制期间锁定。")
                font.pixelSize: Theme.smallSize; wrapMode: Text.WordWrap
            }
        }
    }
    Card {
        visible: root.pageIndex === 2 && app.sourceId === "soapy"
        Layout.fillWidth: true
        title: "SoapyRemote"
        ColumnLayout {
            width: parent.width; spacing: 9
            InputField { id: remoteInput; objectName: "remoteAddressInput"; Layout.fillWidth: true; enabled: app.sourceIndex !== 2 || !app.running; placeholderText: qsTranslate("SDRX", "主机地址:55132"); text: app.remoteAddress; onAccepted: if (app.applyRemoteAddress(text.trim())) app.refreshDevices() }
            RowLayout {
                Layout.fillWidth: true
                FlatButton { Layout.fillWidth: true; label: qsTranslate("SDRX", "搜索"); enabled: remoteInput.enabled && remoteInput.text.trim().length > 0; onClicked: { if (app.applyRemoteAddress(remoteInput.text.trim())) app.refreshDevices() } }
                FlatButton { Layout.fillWidth: true; label: qsTranslate("SDRX", "本机"); enabled: remoteInput.enabled; onClicked: { remoteInput.text = ""; if (app.applyRemoteAddress("")) app.refreshDevices() } }
            }
            FlatButton { label: root.advancedDevice ? qsTranslate("SDRX", "收起参数") : qsTranslate("SDRX", "连接参数"); Layout.fillWidth: true; ghost: true; compact: true; onClicked: root.advancedDevice = !root.advancedDevice }
            InputField { id: argsInput; visible: root.advancedDevice; Layout.fillWidth: true; enabled: remoteInput.enabled; placeholderText: "driver=rtlsdr,serial=…"; text: app.deviceArguments; onAccepted: app.applyDeviceArguments(text.trim()) }
            FlatButton { visible: root.advancedDevice; Layout.fillWidth: true; label: qsTranslate("SDRX", "应用"); enabled: argsInput.enabled; onClicked: app.applyDeviceArguments(argsInput.text.trim()) }
        }
    }
    Item { Layout.preferredHeight: 1 }
}



