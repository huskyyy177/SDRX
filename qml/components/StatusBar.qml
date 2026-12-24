import QtQuick
import QtQuick.Layouts
import SDRX 1.0

Rectangle {
    id: root
    readonly property color receiveColor: app.receiveReady ? Theme.accent : app.running ? Theme.warning : Theme.textMuted
    implicitHeight: 32 * Theme.uiScale
    color: Theme.surface
    Rectangle { width: parent.width; height: 1; color: Theme.border }
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 16; anchors.rightMargin: 16
        spacing: 14
        Rectangle { implicitWidth: 6; implicitHeight: 6; radius: 3; color: root.receiveColor }
        Text { text: app.receiveReady ? qsTranslate("SDRX", "正在接收") : app.running ? qsTranslate("SDRX", "等待 IQ") : qsTranslate("SDRX", "接收已停止"); color: root.receiveColor; font.pixelSize: Theme.smallSize }
        Text {
            text: app.sampleRatePending ? qsTranslate("SDRX", "采样率待确认") : app.sampleRate >= 1000000 ? (app.sampleRate / 1000000).toFixed(2) + " MSa/s" : (app.sampleRate / 1000).toFixed(1) + " kSa/s"
            color: Theme.textMuted; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize
        }
        Rectangle { implicitWidth: 1; implicitHeight: 12; color: Theme.border }
        Text {
            readonly property real windowSeconds: app.fftSize / app.sampleRate
            visible: root.width >= 1100 * Theme.uiScale
            text: app.receiveReady && windowSeconds >= 1
                ? qsTranslate("SDRX", "FFT 窗长 %1 s").arg(windowSeconds.toFixed(2))
                : root.width >= 1250 * Theme.uiScale
                  ? qsTranslate("SDRX", "FFT %1 · 画面 %2 fps").arg(app.fftFps.toFixed(1)).arg(app.spectrumFps.toFixed(1))
                  : qsTranslate("SDRX", "画面 %1 fps").arg(app.spectrumFps.toFixed(1))
            color: Theme.textMuted; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize
        }
        Text { text: qsTranslate("SDRX", "解调 DSP ") + app.dspLoad.toFixed(1) + "%"; color: app.dspLoad > 85 ? Theme.warning : Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize }
        Text { visible: root.width >= 900 * Theme.uiScale; text: qsTranslate("SDRX", "频谱 FFT ") + app.fftLoad.toFixed(1) + "%"; color: app.fftLoad > 85 ? Theme.warning : Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize }
        Text {
            text: app.sourceOverflows > 0
                ? qsTranslate("SDRX", "丢样 %1 · 溢出 %2 次").arg(app.droppedSamples.toFixed(0)).arg(app.sourceOverflows)
                : qsTranslate("SDRX", "丢样 ") + app.droppedSamples.toFixed(0)
            color: app.droppedSamples > 0 || app.sourceOverflows > 0 ? Theme.warning : Theme.textMuted
            font.family: Theme.fontSans; renderType: Text.QtRendering; font.pixelSize: Theme.smallSize
        }
        Item { Layout.fillWidth: true }
        Text {
            visible: root.width >= 900 * Theme.uiScale
            text: app.audioRunning ? qsTranslate("SDRX", "音频 ") + app.audioBufferMs.toFixed(0) + qsTranslate("SDRX", " ms · 欠载 ") + app.audioUnderruns : qsTranslate("SDRX", "音频输出未运行")
            color: app.receiveReady && !app.audioRunning ? Theme.warning : Theme.textMuted; font.family: Theme.fontSans; renderType: Text.QtRendering; font.pixelSize: Theme.smallSize
        }
        Rectangle { visible: root.width >= 1400 * Theme.uiScale; implicitWidth: 1; implicitHeight: 12; color: Theme.border }
        Text { visible: root.width >= 1400 * Theme.uiScale; text: "SDRX " + app.version; color: Theme.textMuted; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize }
    }
}


