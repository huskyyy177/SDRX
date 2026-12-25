import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ScrollView {
    id: root
    objectName: "receiverCheck"
    property string feedback
    readonly property var r: visible ? app.receiverCheck : ({})
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    function hz(v) { return v === undefined ? "—" : Number(v).toFixed(0) + " Hz" }
    function value(v, unit) { return v === undefined ? "—" : String(v) + " " + unit }
    component Line: RowLayout {
        property string caption
        property string result
        Layout.fillWidth: true
        spacing: 12
        Text {
            text: parent.caption
            Layout.preferredWidth: Math.min(180 * Theme.uiScale, root.availableWidth * 0.33)
            color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            text: parent.result
            color: Theme.text; font.family: Theme.fontMono; font.pixelSize: Theme.bodySize
            wrapMode: Text.Wrap
        }
    }
    component Heading: Text {
        Layout.fillWidth: true
        Layout.topMargin: 6
        font.family: Theme.fontSans; font.weight: Font.DemiBold
        font.pixelSize: Theme.headingSize; color: Theme.accent
        wrapMode: Text.Wrap
    }
    ColumnLayout {
        width: root.availableWidth
        spacing: 9
        Heading { text: (root.r.status || "—") + "   ·   " + (root.r.source || "—") + "   #" + (root.r.receiver || "—") }
        Line { caption: qsTranslate("SDRX", "驱动与调谐器"); result: [root.r.driver,root.r.tuner].filter(Boolean).join("  /  ") || "—" }
        Line { caption: "SoapySDR"; visible: !!root.r.abi; result: (root.r.soapy || "") + "   ABI " + (root.r.abi || "") }
        Line { caption: qsTranslate("SDRX", "请求与回读"); visible: root.r.requestedRate !== undefined
            result: root.value(root.r.requestedRate,"Sa/s") + "   →   " + root.value(root.r.readbackRate,"Sa/s") }
        Line { caption: qsTranslate("SDRX", "实际采样率"); result: root.value(root.r.sampleRate,"Sa/s") }
        Line { caption: qsTranslate("SDRX", "USB 接收缓冲"); visible: root.r.bufferMode !== undefined
            result: [[qsTranslate("SDRX", "驱动默认"), qsTranslate("SDRX", "自动低延迟 · 8 ms"), qsTranslate("SDRX", "手动设置")][root.r.bufferMode],
                     root.r.bufferSize ? root.value(root.r.bufferSize, root.r.bufferUnit) : "",
                     root.r.bufferCount ? qsTranslate("SDRX", "%1 块").arg(root.r.bufferCount) : ""].filter(Boolean).join("  ·  ") }
        Line { caption: qsTranslate("SDRX", "驱动流 MTU"); visible: !!root.r.streamMtuSamples
            result: root.value(root.r.streamMtuSamples, "Sa") + (root.r.rtlBufferReadbackBytes ? "  /  " + root.value(root.r.rtlBufferReadbackBytes, "B") : "") }
        Line { caption: qsTranslate("SDRX", "预计传输间隔"); visible: !!root.r.estimatedBufferMs
            result: Number(root.r.estimatedBufferMs || 0).toFixed(2) + " ms" }
        Line { caption: qsTranslate("SDRX", "硬件本振"); visible: root.r.loHz !== undefined; result: root.hz(root.r.loHz) }
        Line { caption: qsTranslate("SDRX", "增益与频率校正"); visible: root.r.agc !== undefined
            result: (root.r.agc ? "AGC" : root.value(root.r.gainDb,"dB")) + "    " + root.value(root.r.ppm,"ppm") }
        Line { caption: "TUNER"; visible: root.r.tunerGainMin !== undefined
            result: (root.r.agc ? "AGC" : root.value(root.r.tunerGainDb,"dB")) + "   [" + root.r.tunerGainMin + " … " + root.r.tunerGainMax + "]" }
        Line { caption: qsTranslate("SDRX", "调谐器增益档"); visible: !!root.r.referenceGainDb
            result: (root.r.referenceGainDb || []).join("   ") + " dB" }
        Line { caption: qsTranslate("SDRX", "驱动量化"); visible: !!root.r.quantized
            result: qsTranslate("SDRX", "部分回读与请求值不同，以回读为准") }
        Heading { text: qsTranslate("SDRX", "调谐与数据连续性") }
        Line { caption: qsTranslate("SDRX", "拨盘与偏移"); result: root.hz(root.r.dialHz) + "   /   " + root.hz(root.r.offsetHz) }
        Line { caption: qsTranslate("SDRX", "通带"); result: root.hz(root.r.lowerHz) + "   –   " + root.hz(root.r.upperHz) }
        Line { caption: qsTranslate("SDRX", "末次收块 UTC"); result: root.r.lastBlockUtc || "—" }
        Line { caption: qsTranslate("SDRX", "IQ 样本与缺口"); result: (root.r.samples || 0) + "   /   " + (root.r.gaps || 0) }
        Line { caption: qsTranslate("SDRX", "驱动溢出与丢样"); result: (root.r.sourceOverflows || 0) + "   /   " + (root.r.lostSamples || 0) }
        Line { caption: qsTranslate("SDRX", "频谱丢样与跳窗"); result: (root.r.displayLost || 0) + "   /   " + (root.r.windowsSkipped || 0) }
        Line { caption: qsTranslate("SDRX", "FFT / 画面刷新"); result: Number(root.r.fftFps || 0).toFixed(1) + "   /   " + Number(root.r.spectrumFps || 0).toFixed(1) + " fps" }
        Line { caption: qsTranslate("SDRX", "近 2 秒帧间隔"); result: root.r.spectrumFps > 0
                ? "P95  " + root.r.frameGapP95Ms + " ms    MAX  " + root.r.frameGapMaxMs + " ms" : "—" }
        Text {
            visible: root.r.displayGuard > 0 && app.running
            Layout.fillWidth: true; wrapMode: Text.Wrap
            font.pixelSize: Theme.smallSize; color: Theme.warning
            text: qsTranslate("SDRX", "显示过载保护：级别 %1 · 上限 %2 帧/秒 · FFT 重叠 0%")
                    .arg(root.r.displayGuard || 0).arg(root.r.displayGuard === 1 ? 12 : 4)
        }
        Line { caption: qsTranslate("SDRX", "混音丢帧与欠载"); result: (root.r.mixLost || 0) + "   /   " + (root.r.monitorUnderruns || 0) }
        Line { caption: qsTranslate("SDRX", "IQ 与音频写入丢帧"); result: (root.r.iqWriteLost || 0) + "   /   " + (root.r.audioWriteLost || 0) }
        Text {
            Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.feedback ? Theme.accent : Theme.textMuted
            font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
            text: root.feedback || qsTranslate("SDRX", "自检摘要不含设备序列号、位置、路径或日志。末次收块是本机接收时刻。")
        }
    }
}
