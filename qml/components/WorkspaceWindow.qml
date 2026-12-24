import QtQuick
import QtQuick.Controls
import SDRX 1.0

// Each receiver owns its tools, but they have independent desktop stacking,
// native title bars and taskbar entries. Raising RX must not hide its controls.
ApplicationWindow {
    id: tool
    required property ApplicationWindow receiverWindow
    property bool placed: false
    property bool maximizedBeforeMinimize: false
    transientParent: null
    flags: Qt.Window
    modality: Qt.NonModal
    visible: false
    color: Theme.bg
    palette: receiverWindow.palette
    font.family: Theme.fontSans
    font.pixelSize: Theme.bodySize

    onVisibilityChanged: {
        if (visibility === Window.Windowed || visibility === Window.Maximized)
            maximizedBeforeMinimize = visibility === Window.Maximized
    }

    function present(fullScreen) {
        if (!placed) {
            const display = receiverWindow.screen
            width = Math.max(minimumWidth, Math.min(width, receiverWindow.width - 96, display.width - 64))
            height = Math.max(minimumHeight, Math.min(height, receiverWindow.height - 96, display.height - 110))
            x = Math.round(Math.max(display.virtualX + 8, Math.min(
                receiverWindow.x + (receiverWindow.width - width) / 2, display.virtualX + display.width - width - 8)))
            y = Math.round(Math.max(display.virtualY + 36, Math.min(
                receiverWindow.y + (receiverWindow.height - height) / 2, display.virtualY + display.height - height - 64)))
            placed = true
        }
        if (fullScreen) showFullScreen()
        else if (visibility === Window.Minimized && maximizedBeforeMinimize) showMaximized()
        else if (!visible || visibility === Window.Minimized || visibility === Window.FullScreen) showNormal()
        raise()
        requestActivate()
    }
}
