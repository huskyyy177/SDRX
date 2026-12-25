import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    readonly property var panel: app.devicePanel
    readonly property bool airspy: app.sourceId === "airspy"
    readonly property bool airspyPreset: airspy && panel.airspyGainMode !== 0
    readonly property bool spyVerter: airspy && panel.spyVerter
    readonly property bool frontendReady: panel.isOpen
    readonly property bool stopped: app.sourceIndex === 2 && !app.running
    readonly property bool tunerActive: Number(app.settings["source.direct_sampling"]) === 0
    readonly property bool canEditGain: frontendReady && tunerActive && !app.hardwareAgc
    readonly property bool hasReceiverOptions: app.directSamplingSupported
        || app.rtlAgcSupported || app.offsetTuningSupported || app.biasTeeSupported || app.devicePpmSupported
    spacing: 9

    function scaledValue(hz) {
        if (hz >= 1000000) return (hz / 1000000).toFixed(6).replace(/0+$/, '').replace(/\.$/, '') + " M"
        return (hz / 1000).toFixed(3).replace(/0+$/, '').replace(/\.$/, '') + " k"
    }
    function rateText(rate) { return scaledValue(rate) + "Sa/s" }
    function widthText(hz) { return hz === 0 ? qsTranslate("SDRX", "自动") : scaledValue(hz) + "Hz" }
    function samplingText(mode) {
        return [qsTranslate("SDRX", "调谐器 / 驱动自动"), qsTranslate("SDRX", "直接采样 · I 支路"), qsTranslate("SDRX", "直接采样 · Q 支路")][mode]
    }
    component FieldLabel: Text {
        Layout.fillWidth: true
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }
    component Toggle: CheckBox {
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        palette.windowText: Theme.text
        padding: 0
    }

    Card {
        Layout.fillWidth: true
        title: app.sourceIndex === 2 ? app.sourceModes[app.sourceChoiceIndex] : qsTranslate("SDRX", "SDR 设备")
        collapsible: false
        ColumnLayout {
            width: parent.width
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                SelectField {
                    objectName: "hardwareDeviceSelector"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    enabled: app.deviceNames.length > 0 && (app.sourceIndex !== 2 || root.stopped)
                    model: app.deviceNames
                    currentIndex: app.deviceIndex
                    displayText: currentIndex >= 0 ? currentText
                        : root.frontendReady ? root.panel.hardware || qsTranslate("SDRX", "手动连接")
                        : count === 0 ? qsTranslate("SDRX", "未发现设备") : qsTranslate("SDRX", "选择设备")
                    Accessible.name: qsTranslate("SDRX", "SDR 设备")
                    onActivated: app.deviceIndex = index
                }
                FlatButton {
                    label: qsTranslate("SDRX", "刷新")
                    compact: true
                    enabled: app.sourceIndex !== 2 || root.stopped
                    onClicked: app.refreshDevices()
                }
            }
            FieldLabel {
                objectName: "hardwareIdentity"
                visible: root.panel.known
                text: [root.panel.driver, root.panel.hardware].filter(part => part.length).join("  ·  ")
                color: Theme.accent
            }
            FieldLabel { visible: !root.frontendReady; text: app.deviceStatus }
            FieldLabel { text: root.airspy ? qsTranslate("SDRX", "硬件采样率") : qsTranslate("SDRX", "采样率") }
            SelectField {
                id: rateInput
                objectName: "sampleRateInput"
                Layout.fillWidth: true
                readonly property var rates: root.panel.known ? app.deviceSampleRates
                    : [240000, 960000, 2400000, 3200000, 6000000, 10000000, 30720000]
                model: rates.map(rate => root.rateText(rate))
                editable: root.panel.customRate
                enabled: root.stopped && (root.panel.known || app.sourceId === "soapy") && (editable || rates.length > 1)
                currentIndex: rates.indexOf(app.requestedSampleRate)
                displayText: root.rateText(app.requestedSampleRate)
                Accessible.name: qsTranslate("SDRX", "设备采样率")
                onActivated: {
                    rateError.text = app.applySampleRate(String(rates[index])) ? "" : qsTranslate("SDRX", "采样率无效或设备不支持")
                    currentIndex = Qt.binding(() => rates.indexOf(app.requestedSampleRate))
                }
                onAccepted: {
                    rateError.text = app.applySampleRate(editText) ? "" : qsTranslate("SDRX", "采样率无效或设备不支持")
                }
                ToolTip.visible: hovered && editable && enabled
                ToolTip.text: qsTranslate("SDRX", "可输入 30.72 MSa/s 或 30720000 Hz")
            }
            ColumnLayout {
                Layout.fillWidth: true
                visible: root.airspy
                FieldLabel { text: qsTranslate("SDRX", "软件抽取") }
                SelectField {
                    objectName: "airspyDecimationInput"
                    Layout.fillWidth: true
                    readonly property var factors: [1, 2, 4, 8, 16, 32].filter(n => app.requestedSampleRate / n >= 24000)
                    model: factors.map(n => n === 1 ? qsTranslate("SDRX", "1× · 不抽取") : n + "× · " + root.rateText(app.requestedSampleRate / n))
                    currentIndex: factors.indexOf(root.panel.decimation ?? 1)
                    enabled: root.stopped && root.frontendReady
                    onActivated: app.setFrontendOption("decimation", factors[index])
                }
                Toggle {
                    objectName: "airspyBitpackInput"
                    text: qsTranslate("SDRX", "USB 样本打包")
                    visible: root.panel.bitpackSupported
                    enabled: root.stopped && root.frontendReady
                    checked: root.panel.bitpack
                    onToggled: app.setFrontendOption("bitpack", checked)
                }
            }
            FieldLabel {
                id: rateError
                visible: text.length > 0
                color: Theme.danger
            }
            FieldLabel {
                visible: root.frontendReady
                text: app.running ? qsTranslate("SDRX", "停止接收后可切换设备或采样率。")
                    : root.airspy && root.panel.decimation > 1 ? qsTranslate("SDRX", "有效 IQ 采样率  ") + root.rateText(app.sampleRate)
                    : Math.abs(app.sampleRate - app.requestedSampleRate) > 0.5 ? qsTranslate("SDRX", "驱动读回  ") + root.rateText(app.sampleRate)
                    : rateInput.rates.length === 1 && !rateInput.editable ? qsTranslate("SDRX", "设备使用固定采样率。") : ""
            }
        }
    }

    Card {
        id: rxBuffer
        objectName: "rxBufferCard"
        readonly property var b: root.panel.buffers
        readonly property bool canEdit: root.stopped && !app.deviceRefreshBusy
        readonly property bool manual: b.mode === 2
        function sizeText(n) {
            if (!n) return qsTranslate("SDRX", "驱动默认")
            return b.bytes ? (n % 512 === 0 ? (n / 1024) + " KiB" : n + " B") : n + " Sa"
        }
        Layout.fillWidth: true
        visible: b.available
        title: qsTranslate("SDRX", "USB 接收缓冲")
        ColumnLayout {
            width: parent.width
            spacing: 7
            SelectField {
                objectName: "rxBufferMode"
                Layout.fillWidth: true
                readonly property var modes: rxBuffer.b.autoSupported ? [0, 1, 2] : [0, 2]
                readonly property var names: [qsTranslate("SDRX", "驱动默认"), qsTranslate("SDRX", "自动低延迟 · 8 ms"), qsTranslate("SDRX", "手动设置")]
                model: modes.map(n => names[n])
                currentIndex: modes.indexOf(rxBuffer.b.mode)
                enabled: rxBuffer.canEdit
                Accessible.name: qsTranslate("SDRX", "缓冲模式")
                onActivated: {
                    app.setRxBuffer("mode", modes[index])
                    currentIndex = Qt.binding(() => modes.indexOf(rxBuffer.b.mode))
                }
            }
            FieldLabel {
                visible: sizeInput.visible
                text: qsTranslate("SDRX", "单块大小")
            }
            SelectField {
                id: sizeInput
                objectName: "rxBufferSize"
                Layout.fillWidth: true
                visible: rxBuffer.manual && rxBuffer.b.sizes.length > 0
                enabled: rxBuffer.canEdit
                model: rxBuffer.b.sizes.map(n => rxBuffer.sizeText(n))
                currentIndex: rxBuffer.b.sizes.indexOf(rxBuffer.b.manualSize)
                Accessible.name: qsTranslate("SDRX", "单块大小")
                onActivated: {
                    app.setRxBuffer("size", rxBuffer.b.sizes[index])
                    currentIndex = Qt.binding(() => rxBuffer.b.sizes.indexOf(rxBuffer.b.manualSize))
                }
            }
            FieldLabel {
                visible: countInput.visible
                text: qsTranslate("SDRX", "缓冲数量")
            }
            SelectField {
                id: countInput
                objectName: "rxBufferCount"
                Layout.fillWidth: true
                visible: rxBuffer.manual && rxBuffer.b.counts.length > 0
                enabled: rxBuffer.canEdit
                model: rxBuffer.b.counts.map(n => n ? String(n) : qsTranslate("SDRX", "驱动默认"))
                currentIndex: rxBuffer.b.counts.indexOf(rxBuffer.b.manualCount)
                Accessible.name: qsTranslate("SDRX", "缓冲数量")
                onActivated: {
                    app.setRxBuffer("count", rxBuffer.b.counts[index])
                    currentIndex = Qt.binding(() => rxBuffer.b.counts.indexOf(rxBuffer.b.manualCount))
                }
            }
            FieldLabel {
                color: Theme.accent
                visible: root.frontendReady && text.length > 0
                text: [rxBuffer.b.size ? rxBuffer.sizeText(rxBuffer.b.size) : "",
                       rxBuffer.b.count ? qsTranslate("SDRX", "%1 块").arg(rxBuffer.b.count) : ""].filter(Boolean).join("  ×  ")
            }
            FieldLabel {
                objectName: "rxBufferEstimate"
                visible: root.frontendReady && rxBuffer.b.intervalMs > 0
                text: visible ? qsTranslate("SDRX", "预计 %1 ms / 批 · %2 批/秒")
                    .arg(rxBuffer.b.intervalMs.toFixed(2)).arg((1000 / rxBuffer.b.intervalMs).toFixed(1)) : ""
            }
            FieldLabel {
                visible: rxBuffer.b.fallback || app.running || rxBuffer.manual
                color: rxBuffer.b.fallback ? Theme.warning : Theme.textMuted
                text: rxBuffer.b.fallback ? qsTranslate("SDRX", "已保存的参数不兼容，使用驱动默认值。")
                    : app.running ? qsTranslate("SDRX", "停止接收后可修改缓冲设置。")
                    : qsTranslate("SDRX", "若出现溢出或丢样，请增大缓冲或恢复驱动默认值。")
            }
        }
    }

    Card {
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "Airspy 增益")
        visible: root.airspy
        ColumnLayout {
            width: parent.width
            SelectField {
                objectName: "airspyGainModeInput"
                Layout.fillWidth: true
                model: [qsTranslate("SDRX", "手动分级"), qsTranslate("SDRX", "线性优先"), qsTranslate("SDRX", "灵敏度优先")]
                enabled: root.stopped && root.frontendReady && root.panel.airspyGainPresets
                currentIndex: root.panel.airspyGainMode
                onActivated: {
                    app.setFrontendOption("gainMode", index)
                    currentIndex = Qt.binding(() => root.panel.airspyGainMode)
                }
            }
            LabeledSlider {
                objectName: "airspyGainIndexInput"
                Layout.fillWidth: true
                visible: root.airspyPreset
                enabled: root.stopped && root.frontendReady
                from: 0; to: 21; stepSize: 1
                label: qsTranslate("SDRX", "预设档位"); value: root.panel.airspyGainIndex
                valueText: value + " / 21"; commitOnRelease: true
                onMoved: app.setFrontendOption("gainIndex", value)
            }
            FieldLabel {
                visible: !root.panel.airspyGainPresets || !root.stopped
                text: root.frontendReady && !root.panel.airspyGainPresets ? qsTranslate("SDRX", "驱动需提供 LNA、MIX 和 VGA。")
                    : root.stopped ? qsTranslate("SDRX", "连接设备后可选增益模式。") : qsTranslate("SDRX", "停止接收后可切换增益模式。")
            }
        }
    }

    Card {
        Layout.fillWidth: true
        visible: root.airspy
        title: "SpyVerter"
        ColumnLayout {
            width: parent.width
            Toggle {
                objectName: "spyVerterEnableInput"
                text: qsTranslate("SDRX", "HF 上变频 · 1 kHz 至 60 MHz")
                enabled: root.stopped
                checked: root.spyVerter
                onToggled: {
                    app.setFrontendOption("spyVerter", checked)
                    checked = Qt.binding(() => root.spyVerter)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: root.spyVerter
                FieldLabel { text: qsTranslate("SDRX", "本振校准 (ppm)") }
                InputField {
                    objectName: "spyVerterPpmInput"
                    Layout.preferredWidth: 92 * Theme.uiScale
                    enabled: root.stopped
                    text: Number(root.panel.spyVerterPpm).toFixed(2)
                    validator: DoubleValidator { bottom: -200; top: 200; decimals: 2; notation: DoubleValidator.StandardNotation; locale: "C" }
                    onAccepted: {
                        if (acceptableInput) app.setFrontendOption("spyVerterPpm", Number(text))
                        text = Qt.binding(() => Number(root.panel.spyVerterPpm).toFixed(2))
                    }
                }
            }
            FieldLabel { visible: root.spyVerter; text: qsTranslate("SDRX", "基准本振 120 MHz；天线供电在接收机选项中单独设置。") }
        }
    }
    Card {
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "射频前端")
        visible: root.frontendReady
        ColumnLayout {
            width: parent.width
            spacing: 9
            FieldLabel { visible: root.panel.rxChannels > 1; text: qsTranslate("SDRX", "硬件 RX 通道（从 0 开始）") }
            RowLayout { visible:root.panel.rxChannels>1; Layout.fillWidth:true
                FieldLabel {text:qsTranslate("SDRX","相干消干扰参考 RX")}
                SelectField {enabled:root.stopped; readonly property var choices:[-1].concat(Array.from({length:root.panel.rxChannels||0},(_,i)=>i).filter(i=>i!==root.panel.rxChannel));model:choices.map(i=>i<0?qsTranslate("SDRX","关闭"):String(i)); currentIndex:choices.indexOf(root.panel.referenceChannel);onActivated:app.setHardwareInput("referenceChannel",choices[index])}
            }
            ColumnLayout {
                visible: root.panel.rxChannels>1 && root.panel.referenceChannel>=0
                Layout.fillWidth: true
                FileDialog {
                    id: dualFile
                    fileMode: FileDialog.SaveFile; defaultSuffix: "sigmf-data"
                    nameFilters: ["SigMF (*.sigmf-data)"]
                    onAccepted: app.captureDual(selectedFile)
                }
                FlatButton {
                    compact: true
                    label: app.dualStatus.active ? qsTranslate("SDRX","取消采集") : qsTranslate("SDRX","同步采集并标定两路 RX")
                    enabled: app.dualStatus.active || (app.receiveReady && !app.dualStatus.saving)
                    onClicked: app.dualStatus.active ? app.cancelDual() : dualFile.open()
                }
                FieldLabel {
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: app.dualStatus.message || qsTranslate("SDRX","使用共用时钟的宽带分路信号，保存抵消前的 65,536 对双通道 IQ。")
                }
            }
            RowLayout {visible:!!root.panel.ppsEpoch; Layout.fillWidth:true
                InputField {id:ppsEpoch;Layout.fillWidth:true;placeholderText:qsTranslate("SDRX","下一 PPS 沿纪元 (ns)");enabled:root.stopped}
                FlatButton {label:qsTranslate("SDRX","设时");enabled:root.stopped && /^-?\d{1,19}$/.test(ppsEpoch.text);onClicked:app.setHardwareInput("ppsEpoch",ppsEpoch.text)}
            }
            SelectField { visible: root.panel.rxChannels > 1; enabled: root.stopped; model: root.panel.rxChannels; currentIndex: root.panel.rxChannel; onActivated: app.setHardwareInput("channel",index) }
            FieldLabel { visible: root.panel.clocks.length > 0; text: qsTranslate("SDRX", "参考时钟") }
            SelectField { visible: root.panel.clocks.length > 0; enabled: root.stopped; model: root.panel.clocks; currentIndex: find(root.panel.clock); onActivated: app.setHardwareInput("clock",currentText) }
            FieldLabel { visible: root.panel.times.length > 0; text: qsTranslate("SDRX", "时间源 / PPS") }
            SelectField { visible: root.panel.times.length > 0; enabled: root.stopped; model: root.panel.times; currentIndex: find(root.panel.time); onActivated: app.setHardwareInput("time",currentText) }
            Toggle { visible: root.panel.trackingSupported; enabled: root.stopped; text: qsTranslate("SDRX", "跟踪滤波器"); checked: root.panel.tracking; onClicked: app.setHardwareInput("tracking_filter",checked) }
            Toggle { visible: root.panel.hdrSupported; enabled: root.stopped; text: "HDR"; checked: root.panel.hdr; onClicked: app.setHardwareInput("hdr",checked) }
            FieldLabel { visible: root.panel.antennas.length > 0; text: qsTranslate("SDRX", "接收天线") }
            SelectField {
                id: antennaField
                objectName: "hardwareAntennaSelector"
                Layout.fillWidth: true
                visible: root.panel.antennas.length > 0
                enabled: count > 1 && !app.recordingIq
                model: root.panel.antennas
                currentIndex: find(root.panel.antenna)
                displayText: root.panel.antenna || qsTranslate("SDRX", "驱动默认")
                Accessible.name: qsTranslate("SDRX", "接收天线")
                onActivated: {
                    app.applyDeviceAntenna(textAt(index))
                    currentIndex = Qt.binding(() => find(root.panel.antenna))
                }
            }
            FieldLabel {
                visible: root.panel.bandwidths.length > 0
                text: qsTranslate("SDRX", "硬件滤波带宽")
            }
            SelectField {
                id: bandwidthField
                objectName: "hardwareBandwidthSelector"
                readonly property real requested: root.panel.requestedBandwidth < 0
                    ? root.panel.bandwidth : root.panel.requestedBandwidth
                readonly property string actualText: root.panel.bandwidth < 0 ? qsTranslate("SDRX", "驱动默认") : root.widthText(root.panel.bandwidth)
                Layout.fillWidth: true
                visible: root.panel.bandwidths.length > 0
                editable: root.panel.customBandwidth
                enabled: !app.recordingIq && (count > 1 || editable)
                model: root.panel.bandwidths.map(hz => root.widthText(hz))
                currentIndex: root.panel.bandwidths.indexOf(requested)
                displayText: actualText
                Binding {
                    target: bandwidthField
                    property: "editText"
                    when: bandwidthField.editable && !bandwidthField.activeFocus
                    value: bandwidthField.requested < 0 ? "" : root.widthText(bandwidthField.requested)
                }
                Accessible.name: qsTranslate("SDRX", "硬件滤波带宽")
                onActivated: {
                    app.applyDeviceBandwidth(String(root.panel.bandwidths[index]))
                    currentIndex = Qt.binding(() => root.panel.bandwidths.indexOf(requested))
                }
                onAccepted: {
                    if (!editText.trim().length) return
                    app.applyDeviceBandwidth(editText === qsTranslate("SDRX", "自动") ? "0" : editText)
                    editText = requested < 0 ? "" : root.widthText(requested)
                }
                ToolTip.visible: hovered && editable && enabled
                ToolTip.text: qsTranslate("SDRX", "可输入 200 kHz 或 200000 Hz")
            }
            FieldLabel {
                visible: bandwidthField.visible && bandwidthField.editable && root.panel.bandwidth >= 0
                text: qsTranslate("SDRX", "驱动读回  ") + bandwidthField.actualText
            }
            Toggle {
                objectName: "hardwareAgcToggle"
                visible: app.hardwareAgcSupported && !root.airspyPreset
                enabled: root.frontendReady && root.tunerActive
                text: qsTranslate("SDRX", "硬件 AGC")
                checked: app.hardwareAgc
                onToggled: {
                    app.hardwareAgc = checked
                    checked = Qt.binding(() => app.hardwareAgc)
                }
            }
            LabeledSlider {
                objectName: "hardwareOverallGain"
                Layout.fillWidth: true
                visible: app.deviceGainSupported && !root.airspy
                label: qsTranslate("SDRX", "总增益")
                valueText: app.deviceGain.toFixed(1) + " dB"
                enabled: root.canEditGain
                from: app.deviceGainMin
                to: Math.max(from + 0.1, app.deviceGainMax)
                stepSize: app.deviceGainStep
                value: app.deviceGain
                commitOnRelease: true
                onMoved: app.deviceGain = value
            }
            FieldLabel { visible: !root.tunerActive; text: qsTranslate("SDRX", "直接采样已绕过调谐器。") }
            FieldLabel {
                visible: !app.deviceGainSupported && root.panel.antennas.length === 0 && root.panel.bandwidths.length === 0
                text: qsTranslate("SDRX", "驱动未提供可调的射频前端控件。")
            }
        }
    }

    Card {
        objectName: "hardwareStageCard"
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "分级增益")
        visible: root.frontendReady && !root.airspyPreset && root.panel.gainStages.length > 0
        ColumnLayout {
            width: parent.width
            spacing: 6
            Repeater {
                model: root.panel.gainStages.length
                delegate: LabeledSlider {
                    required property int index
                    readonly property var stage: root.panel.gainStages[index] || ({})
                    objectName: "hardwareGainStage" + index
                    Layout.fillWidth: true
                    enabled: root.canEditGain && !app.recordingIq
                    label: stage.name || ""
                    readonly property var levels: stage.steps || []
                    readonly property int selected: levels.indexOf(stage.value)
                    readonly property bool discrete: selected >= 0 && levels.length > 1
                    from: discrete ? 0 : (stage.min ?? 0)
                    to: discrete ? levels.length - 1 : (stage.max ?? 1)
                    stepSize: discrete ? 1 : Math.max(stage.step || 0, 0)
                    value: discrete ? selected : (stage.value ?? 0)
                    valueText: root.airspy ? Math.round(value) + qsTranslate("SDRX", " 档") : Number(stage.value ?? 0).toFixed(1) + " dB"
                    commitOnRelease: true
                    onMoved: value => app.applyDeviceGainStage(stage.name, discrete ? levels[Math.round(value)] : value)
                }
            }
        }
    }

    Card {
        Layout.fillWidth: true
        title: qsTranslate("SDRX", "接收机选项")
        visible: (root.frontendReady && root.hasReceiverOptions) || app.sourceId === "rtl_usb"
        ColumnLayout {
            width: parent.width
            spacing: 8
            FieldLabel { visible: app.directSamplingSupported || app.sourceId === "rtl_usb"; text: qsTranslate("SDRX", "采样模式") }
            SelectField {
                objectName: "directSamplingInput"
                Layout.fillWidth: true
                visible: app.directSamplingSupported || app.sourceId === "rtl_usb"
                enabled: app.directSamplingSupported && root.frontendReady && root.stopped && !app.recordingIq
                model: root.panel.samplingModes.map(mode => root.samplingText(mode))
                currentIndex: root.panel.samplingModes.indexOf(Number(app.settings["source.direct_sampling"]))
                displayText: count > 0 ? currentText : qsTranslate("SDRX", "检测设备后可用")
                onActivated: {
                    app.setSetting("source.direct_sampling", root.panel.samplingModes[index])
                    currentIndex = Qt.binding(() => root.panel.samplingModes.indexOf(Number(app.settings["source.direct_sampling"])))
                }
            }
            Toggle {
                objectName: "rtlAgcToggle"
                visible: app.rtlAgcSupported
                enabled: root.frontendReady && !app.recordingIq
                text: qsTranslate("SDRX", "RTL 数字 AGC")
                checked: app.settings["source.rtl_agc"]
                onToggled: {
                    app.setSetting("source.rtl_agc", checked)
                    checked = Qt.binding(() => app.settings["source.rtl_agc"])
                }
            }
            Toggle {
                objectName: "offsetTuningToggle"
                visible: app.offsetTuningSupported
                enabled: root.frontendReady && root.tunerActive && !app.recordingIq
                text: qsTranslate("SDRX", "偏移调谐")
                checked: app.settings["source.offset_tuning"]
                onToggled: {
                    app.setSetting("source.offset_tuning", checked)
                    checked = Qt.binding(() => app.settings["source.offset_tuning"])
                }
            }
            Toggle {
                objectName: "biasTeeToggle"
                visible: app.biasTeeSupported
                enabled: root.frontendReady && !app.recordingIq
                text: qsTranslate("SDRX", "偏置供电 · Bias-T")
                checked: app.settings["source.bias_tee"]
                onToggled: {
                    app.setSetting("source.bias_tee", checked)
                    checked = Qt.binding(() => app.settings["source.bias_tee"])
                }
                ToolTip.visible: hovered
                ToolTip.text: qsTranslate("SDRX", "通过天线接口为兼容的有源天线或前置放大器供电。")
            }
            RowLayout {
                visible: app.devicePpmSupported
                enabled: root.frontendReady
                Layout.fillWidth: true
                FieldLabel { Layout.fillWidth: false; text: qsTranslate("SDRX", "频率校正") }
                NumberField {
                    Layout.fillWidth: true
                    from: -1000; to: 1000
                    value: Math.round(app.devicePpm)
                    onValueModified: app.devicePpm = value
                }
                FieldLabel { Layout.fillWidth: false; text: "ppm" }
            }
        }
    }
    Card {
        Layout.fillWidth: true
        visible: root.frontendReady && !root.spyVerter
        title: qsTranslate("SDRX", "变频器")
        expanded: app.settings["source.frequency_shift_enabled"]
        ColumnLayout {
            width: parent.width
            spacing: 8
            Toggle { objectName: "frequencyShiftToggle"; text: qsTranslate("SDRX", "变频器偏移"); enabled: root.frontendReady && !app.recordingIq; checked: app.settings['source.frequency_shift_enabled']; onToggled: app.setSetting('source.frequency_shift_enabled', checked) }
            RowLayout {
                Layout.fillWidth: true
                InputField {
                    id: shiftInput
                    objectName: "frequencyShiftInput"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    enabled: root.frontendReady && app.settings['source.frequency_shift_enabled'] && !app.recordingIq
                    text: Number(app.settings['source.frequency_shift_hz']).toFixed(0)
                    validator: DoubleValidator { bottom: -9999999999; top: 9999999999; decimals: 0; notation: DoubleValidator.StandardNotation; locale: "C" }
                    onAccepted: app.setSetting('source.frequency_shift_hz', Number(text))
                    ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "射频频率 = 设备中心频率 + 此偏移，可输入负值")
                }
                FieldLabel { text: "Hz" }
                FlatButton { label: qsTranslate("SDRX", "应用"); compact: true; enabled: shiftInput.enabled && shiftInput.acceptableInput; onClicked: app.setSetting('source.frequency_shift_hz', Number(shiftInput.text)) }
            }
        }
    }
}
