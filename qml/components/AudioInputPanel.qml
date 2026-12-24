// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

Popup {
    id: panel
    objectName: "audioInputPanel"
    required property var analyzer
    signal applied()
    property int kind: 0
    property url filePath
    property string errorText
    property string deviceId: ""
    readonly property bool device: kind === 2 || kind === 3
    readonly property bool generated: kind === 5
    readonly property bool dual: kind > 0 && kind < 5
    readonly property bool clockVisible: generated || kind === 4 || (kind === 2 && exclusive.checked)
    readonly property bool rangeVisible: generated && wave.currentIndex >= 1 && wave.currentIndex <= 3
    readonly property var deviceRows: analyzer.inputDevices
    readonly property var kinds: [qsTranslate("SDRX", "接收机"), qsTranslate("SDRX", "文件 · WAV / FLAC"),
        qsTranslate("SDRX", "声卡输入"), qsTranslate("SDRX", "系统回环"), "UDP · PCM", qsTranslate("SDRX", "内部参考")]
    readonly property var waves: [qsTranslate("SDRX", "正弦"), qsTranslate("SDRX", "对数扫频"), qsTranslate("SDRX", "双音"),
        qsTranslate("SDRX", "多音 · 8 音"), "MLS", qsTranslate("SDRX", "白噪声"), qsTranslate("SDRX", "粉红噪声")]
    anchors.centerIn: Overlay.overlay
    width: Math.min(500 * Theme.uiScale, parent.width - 18)
    height: Math.min(form.implicitHeight + 38, parent.height - 14)
    padding: 16
    modal: true
    focus: true
    background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
    function matchEndpoint() {
        if (!device) return
        const row = deviceRows.findIndex(d => d.id === deviceId)
        endpoint.currentIndex = deviceId ? (row < 0 ? -1 : row + 1) : 0
    }
    onDeviceRowsChanged: Qt.callLater(matchEndpoint)
    onAboutToShow: {
        errorText = ""
        kind = analyzer.input.kind
        source.currentIndex = kind
        const active = analyzer.input.options || {}
        deviceId = active.device || ""
        if (kind === 1) {
            filePath = active.file
            repeatFile.checked = !!active.loop
        }
        if (dual) relation.currentIndex = active.pair || 0
        if (device || kind === 1) {
            leftChannel.value = (active.left ?? 0) + 1
            rightChannel.value = (active.right ?? 1) + 1
        }
        if (kind === 2) exclusive.checked = !!active.exclusive
        if (kind === 4) {
            port.value = active.port || 7356
            network.checked = !!active.lan
            format.currentIndex = active.pcm16 ? 1 : 0
        }
        if (clockVisible) clockHz.value = active.rate || 48000
        if (generated) {
            wave.currentIndex = active.wave || 0
            firstHz.value = active.first ?? 1000
            lastHz.value = active.last ?? 7000
            level.value = active.level ?? -12
            period.value = active.seconds ?? 5
        }
        if (device) analyzer.listInputs(kind === 3)
    }
    function applyInput() {
        const options = {kind: kind, rate: clockVisible ? clockHz.value : 48000, file: filePath, loop: repeatFile.checked,
            left: kind === 4 ? 0 : leftChannel.value - 1, right: kind === 4 ? 1 : rightChannel.value - 1,
            pair: dual ? relation.currentIndex : 0, exclusive: exclusive.checked,
            device: device ? deviceId : "",
            port: port.value, lan: network.checked, pcm16: format.currentIndex === 1,
            wave: wave.currentIndex, first: firstHz.value, last: lastHz.value, level: level.value, seconds: period.value}
        if (rangeVisible && options.first >= options.last) {
            errorText = qsTranslate("SDRX", "上限频率需高于下限频率")
            return
        }
        errorText = analyzer.selectInput(options)
        if (!errorText) {
            applied()
            close()
        }
    }
    component LabelText: Text {
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        verticalAlignment: Text.AlignVCenter
    }
    contentItem: ScrollView {
        id: view
        clip: true
        contentWidth: Math.max(0, width - 8)
        contentHeight: form.implicitHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ColumnLayout {
            id: form
            width: view.contentWidth
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                LabelText {
                    Layout.fillWidth: true
                    text: qsTranslate("SDRX", "分析输入")
                    font.weight: Font.DemiBold; font.pixelSize: Theme.bodySize + 3; color: Theme.text
                }
                FlatButton { label: qsTranslate("SDRX", "关闭"); compact: true; onClicked: panel.close() }
            }
            SelectField {
                id: source
                objectName: "audioSourceKind"
                Layout.fillWidth: true
                model: panel.kinds
                onActivated: index => {
                    if (index !== panel.kind) panel.deviceId = index === panel.analyzer.input.kind ?
                        (panel.analyzer.input.options.device || "") : ""
                    panel.kind = index
                    panel.errorText = ""
                    if (panel.device) panel.analyzer.listInputs(index === 3)
                }
            }
            RowLayout {
                visible: panel.kind === 1
                Layout.fillWidth: true
                FlatButton { label: qsTranslate("SDRX", "选择文件"); onClicked: openFile.open() }
                LabelText {
                    Layout.fillWidth: true; elide: Text.ElideMiddle
                    color: Theme.text
                    text: panel.filePath.toString() ? decodeURIComponent(panel.filePath.toString().split("/").pop()) : "WAV / FLAC"
                }
            }
            RowLayout {
                visible: panel.device
                Layout.fillWidth: true
                SelectField {
                    id: endpoint
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    model: [qsTranslate("SDRX", "默认设备")].concat(panel.deviceRows.map(d => d.name))
                    displayText: currentIndex < 0 ? qsTranslate("SDRX", "等待所选设备") : currentText
                    onActivated: index => panel.deviceId = index > 0 ? panel.deviceRows[index-1].id : ""
                }
                FlatButton { label: qsTranslate("SDRX", "刷新"); onClicked: panel.analyzer.listInputs(panel.kind === 3) }
            }
            CheckBox { id: exclusive; visible: panel.kind === 2; text: "WASAPI Exclusive" }
            CheckBox { id: repeatFile; visible: panel.kind === 1; text: qsTranslate("SDRX", "循环读取") }
            GridLayout {
                Layout.fillWidth: true
                visible: panel.dual || panel.generated
                columns: 2; columnSpacing: 12; rowSpacing: 9
                LabelText { visible: panel.kind === 4; text: qsTranslate("SDRX", "端口") }
                NumberField { id: port; visible: panel.kind === 4; Layout.fillWidth: true; from: 1; to: 65535; value: 7356 }
                LabelText { visible: panel.kind === 4; text: qsTranslate("SDRX", "格式") }
                SelectField { id: format; visible: panel.kind === 4; Layout.fillWidth: true; model: ["F32LE · L R", "S16LE · L R"] }
                LabelText { visible: panel.clockVisible; text: qsTranslate("SDRX", "采样率 · Hz") }
                NumberField {
                    id: clockHz; objectName: "audioInputClock"
                    visible: panel.clockVisible; Layout.fillWidth: true; from: 8000; to: 192000; value: 48000
                }
                LabelText { visible: panel.dual; text: qsTranslate("SDRX", "通道关系") }
                SelectField {
                    id: relation; objectName: "audioInputRelation"
                    visible: panel.dual; Layout.fillWidth: true
                    model: [qsTranslate("SDRX", "立体声"), qsTranslate("SDRX", "R 测量 / L 参考"), qsTranslate("SDRX", "滤波后 / 原始输入")]
                }
                LabelText { visible: panel.kind === 1 || panel.device; text: qsTranslate("SDRX", "通道 · L / R") }
                RowLayout {
                    visible: panel.kind === 1 || panel.device; Layout.fillWidth: true
                    NumberField { id: leftChannel; Layout.fillWidth: true; from: 1; to: 32; value: 1 }
                    NumberField { id: rightChannel; Layout.fillWidth: true; from: 1; to: 32; value: 2 }
                }
                LabelText { visible: panel.generated; text: qsTranslate("SDRX", "测试信号") }
                SelectField { id: wave; objectName: "audioWave"; visible: panel.generated; Layout.fillWidth: true; model: panel.waves
                    onActivated: index => {
                        if (index === 2) { firstHz.value = 1300; lastHz.value = 1800 }
                        if (index === 1 || index === 3) { firstHz.value = 100; lastHz.value = Math.min(16000, Math.floor(clockHz.value*.45)) }
                    } }
                LabelText { visible: firstHz.visible; text: panel.rangeVisible ? qsTranslate("SDRX", "下限 · Hz") : qsTranslate("SDRX", "频率 · Hz") }
                NumberField {
                    id: firstHz; Layout.fillWidth: true; visible: panel.generated && wave.currentIndex < 4
                    from: wave.currentIndex === 0 ? 20 : 10
                    to: Math.min(wave.currentIndex === 0 ? 9900 : 96000, Math.floor(clockHz.value/2)-1)
                    value: 1000
                }
                LabelText { visible: panel.rangeVisible; text: qsTranslate("SDRX", "上限 · Hz") }
                NumberField {
                    id: lastHz; Layout.fillWidth: true; visible: panel.rangeVisible
                    from: 11; to: Math.floor(clockHz.value/2)-1; value: 7000
                }
                LabelText { visible: period.visible; text: qsTranslate("SDRX", "扫频时长 · s") }
                NumberField { id: period; Layout.fillWidth: true; visible: panel.generated && wave.currentIndex === 1; from: 1; to: 120; value: 5 }
                LabelText { visible: panel.generated; text: qsTranslate("SDRX", "电平 · dBFS") }
                NumberField { id: level; visible: panel.generated; Layout.fillWidth: true; from: -60; to: -3; value: -12 }
            }
            CheckBox { id: network; visible: panel.kind === 4; text: qsTranslate("SDRX", "允许局域网输入") }
            LabelText {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: [qsTranslate("SDRX", "选择接收机后，可在顶部切换 VFO、采样点与参考点。"),
                       qsTranslate("SDRX", "按文件原始采样率读取。多通道文件可任选两路，单声道默认复制到两路。"),
                       qsTranslate("SDRX", "共享模式使用设备时钟。独占模式要求设备支持所选采样率。"),
                       qsTranslate("SDRX", "采集所选播放设备的系统回环。关闭工作区即释放设备。"),
                       qsTranslate("SDRX", "每包为无头、小端、交错双声道 PCM。默认仅接收来自本机的输入。"),
                       qsTranslate("SDRX", "仅用于内部测量，不送往扬声器。可用 MLS 或噪声比较分析滤波前后的频响。")][panel.kind]
            }
            LabelText { Layout.fillWidth: true; visible: !!text; wrapMode: Text.Wrap; color: Theme.danger; text: panel.errorText }
            FlatButton {
                objectName: "audioInputApply"
                Layout.fillWidth: true; label: qsTranslate("SDRX", "应用输入")
                enabled: (panel.kind !== 1 || !!panel.filePath.toString()) && (!panel.device || endpoint.currentIndex >= 0)
                onClicked: panel.applyInput()
            }
        }
    }
    FileDialog {
        id: openFile
        title: qsTranslate("SDRX", "选择文件")
        fileMode: FileDialog.OpenFile
        nameFilters: ["WAV / FLAC (*.wav *.flac)"]
        onAccepted: panel.filePath = selectedFile
    }
}
