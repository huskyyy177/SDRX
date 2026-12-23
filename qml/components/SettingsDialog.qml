import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

Dialog {
    id: root
    objectName: "settingsDialog"
    property int pageIndex: 0
    property var workspaceLayout: ({})
    property Item mapHost
    property string validationMessage: ""
    readonly property var categories: [qsTranslate("SDRX", "界面"), qsTranslate("SDRX", "频谱 / 瀑布"), qsTranslate("SDRX", "音频"), qsTranslate("SDRX", "录制"), qsTranslate("SDRX", "设备 / 高级"), "CAT / Hamlib", qsTranslate("SDRX", "无线电工作台")]
    readonly property var presentVfos: app.vfos.filter(channel => channel.present).map(channel => channel.name)
    readonly property var monitorRoutes: ["mix"].concat(presentVfos)
    readonly property var recordingRoutes: presentVfos.length > 1 && !app.settings["recording.on_squelch"] ? monitorRoutes : presentVfos
    function routeLabel(route) {
        return route === "mix" ? qsTranslate("SDRX", "全部通道混音") : "VFO " + route
    }
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(960, Overlay.overlay ? Overlay.overlay.width - 48 : 960)
    height: Math.min(760, Overlay.overlay ? Overlay.overlay.height - 48 : 760)
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.width: 1; border.color: Theme.border }

    function setting(key, fallback) {
        var value = app.settings[key]
        return value === undefined ? fallback : value
    }
    function apply(key, value) {
        validationMessage = ""
        return app.setSetting(key, value)
    }
    onOpened: {
        validationMessage = ""
        if (pageIndex === 2) app.refreshAudioOutputs()
        if (pageIndex === 5) app.refreshCatPorts()
    }
    onPageIndexChanged: {
        validationMessage = ""
        if (opened && pageIndex === 2) app.refreshAudioOutputs()
        if (opened && pageIndex === 5) app.refreshCatPorts()
        Qt.callLater(function() {
            if (settingsScroll.contentItem && settingsScroll.contentItem.contentY !== undefined)
                settingsScroll.contentItem.contentY = 0
        })
    }

    component Caption: Text {
        color: Theme.text
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    component SectionTitle: Text {
        color: Theme.text
        font.family: Theme.fontSans
        font.pixelSize: Theme.headingSize
        font.weight: Font.DemiBold
        Layout.fillWidth: true
        Layout.topMargin: 10
        Layout.bottomMargin: 2
    }
    component Divider: Rectangle {
        color: Theme.border
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        Layout.topMargin: 4
        Layout.bottomMargin: 4
    }
    component SettingToggle: CheckBox {
        property string settingKey: ""
        checked: root.setting(settingKey, false)
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        Layout.fillWidth: true
        onToggled: root.apply(settingKey, checked)
    }
    component HelpText: Text {
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.smallSize
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    readonly property var paletteNames: [qsTranslate("SDRX", "极光"), qsTranslate("SDRX", "余烬"), qsTranslate("SDRX", "冰蓝"), qsTranslate("SDRX", "经典"), qsTranslate("SDRX", "荧光"), qsTranslate("SDRX", "自定义")]
    component ColorButton: Button {
        required property string settingKey
        property string label: qsTranslate("SDRX", "选择颜色")
        property color swatchColor: root.setting(settingKey, "#62d9c8")
        implicitWidth: Math.round(37 * Theme.uiScale)
        implicitHeight: Math.round(28 * Theme.uiScale)
        Accessible.name: label
        background: Rectangle { radius: 4; color: parent.swatchColor; border.width: 1; border.color: parent.hovered || parent.activeFocus ? Theme.text : Theme.border }
        ToolTip.visible: hovered
        ToolTip.text: label
        onClicked: {
            colorPicker.settingKey = settingKey
            colorPicker.title = label
            colorPicker.selectedColor = root.setting(settingKey, "") || swatchColor
            colorPicker.open()
        }
    }
    ColorDialog {
        id: colorPicker
        property string settingKey: ""
        onAccepted: {
            if (!root.apply(settingKey, selectedColor.toString())) return
            if (settingKey === "display.spectrum_low" || settingKey === "display.spectrum_high")
                root.apply("display.spectrum_colormap", 5)
            if (settingKey === "display.waterfall_low" || settingKey === "display.waterfall_high")
                root.apply("display.colormap", 5)
        }
    }
    component SettingNumber: RowLayout {
        id: row
        required property string settingKey
        required property string label
        property int minimum: 0
        property int maximum: 100
        property int increment: 1
        property int fallback: 0
        Layout.fillWidth: true
        Caption { text: row.label }
        Item { Layout.fillWidth: true }
        NumberField {
            Layout.preferredWidth: 150 * Theme.uiScale
            from: row.minimum; to: row.maximum; stepSize: row.increment
            value: Math.round(root.setting(row.settingKey, row.fallback))
            Accessible.name: row.label
            onValueModified: root.apply(row.settingKey, value)
        }
    }
    function recordingLine(progress) {
        let seconds = Math.floor(progress.seconds)
        let mm = Math.floor(seconds / 60) % 60
        let hh = Math.floor(seconds / 3600)
        const two = (n) => n < 10 ? "0" + n : String(n)
        return (progress.bytes / 1048576).toFixed(2) + " MiB    " + two(hh) + ":" + two(mm) + ":" + two(seconds % 60)
            + qsTranslate("SDRX", "    丢帧 ") + progress.dropped
    }
    component SmoothingControl: LabeledSlider {
        required property string settingKey
        Layout.fillWidth: true
        from: 0; to: 0.95; stepSize: 0.01
        value: Number(root.setting(settingKey, 0))
        valueText: Math.round(value * 100) + "%"
        onMoved: root.apply(settingKey, value)
    }

    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 18
            Layout.topMargin: 16
            Layout.bottomMargin: 16
            Text { text: qsTranslate("SDRX", "设置"); color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.headingSize + 4; font.weight: Font.DemiBold }
            Item { Layout.fillWidth: true }
            FlatButton { label: qsTranslate("SDRX", "关闭"); compact: true; onClicked: root.close() }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            Rectangle {
                Layout.preferredWidth: Math.min(220, 166 + Theme.bodySize * 2)
                Layout.fillHeight: true
                color: Theme.bg
                ColumnLayout {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: 12
                    spacing: 8
                    Repeater {
                        model: root.categories
                        delegate: FlatButton {
                            required property int index
                            required property string modelData
                            objectName: "settingsCategory" + index
                            Layout.fillWidth: true
                            label: modelData
                            checked: root.pageIndex === index
                            ghost: true
                            onClicked: root.pageIndex = index
                        }
                    }
                }
            }
            Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
            ScrollView {
                id: settingsScroll
                objectName: "settingsScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: availableWidth
                contentHeight: settingsContent.implicitHeight
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical.policy: settingsScroll.contentHeight > settingsScroll.availableHeight ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                ScrollBar.vertical.interactive: true
                ColumnLayout {
                    id: settingsContent
                    width: settingsScroll.availableWidth
                    height: implicitHeight
                    spacing: 0
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 24
                        spacing: 14
                        Text { text: root.categories[root.pageIndex]; color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.headingSize + 2; font.weight: Font.DemiBold; Layout.fillWidth: true }

                        ColumnLayout {
                            visible: root.pageIndex === 0
                            Layout.fillWidth: true
                            spacing: 14
                            SectionTitle { text: qsTranslate("SDRX", "工作区") }
                            RowLayout {
                                Layout.fillWidth: true
                                SelectField { id: workspaces; model: app.workspaceNames; Layout.fillWidth: true }
                                FlatButton { label: qsTranslate("SDRX", "切换"); enabled: workspaces.currentIndex >= 0; onClicked: app.restoreWorkspace(workspaces.currentText) }
                                FlatButton { label: qsTranslate("SDRX", "更新快照"); enabled: workspaces.currentIndex >= 0; onClicked: app.saveWorkspace(workspaces.currentText, root.workspaceLayout, true) }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                InputField { id: workspaceName; placeholderText: qsTranslate("SDRX", "新工作区名称"); Layout.fillWidth: true }
                                FlatButton { label: qsTranslate("SDRX", "保存快照"); enabled: workspaceName.text.trim().length > 0; onClicked: { if (app.saveWorkspace(workspaceName.text.trim(), root.workspaceLayout)) workspaceName.clear() } }
                            }
                            SectionTitle { text: qsTranslate("SDRX", "键盘快捷键") }
                            RowLayout {
                                Layout.fillWidth: true
                                SelectField { id: keyAction; model: app.shortcuts; textRole: "label"; Layout.fillWidth: true; onCurrentIndexChanged: keyField.text = currentIndex >= 0 ? app.shortcuts[currentIndex].key : "" }
                                InputField { id: keyField; text: keyAction.currentIndex >= 0 ? app.shortcuts[keyAction.currentIndex].key : ""; placeholderText: "Alt+1"; Layout.preferredWidth: 120 }
                                FlatButton { label: qsTranslate("SDRX", "应用"); enabled: keyAction.currentIndex >= 0; onClicked: app.setShortcut(app.shortcuts[keyAction.currentIndex].action, keyField.text) }
                                FlatButton { label: qsTranslate("SDRX", "默认"); enabled: keyAction.currentIndex >= 0; onClicked: { const a = app.shortcuts[keyAction.currentIndex]; if (app.setShortcut(a.action, a.standard)) keyField.text = a.standard } }
                            }
                            Divider {}
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "界面语言") }
                                SelectField {
                                    objectName: "languageSetting"
                                    Layout.preferredWidth: 180
                                    model: [qsTranslate("SDRX", "简体中文"), "English"]
                                    currentIndex: app.uiLanguage === "en" ? 1 : 0
                                    onActivated: i => root.apply("display.language", i ? "en" : "zh_CN")
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "界面缩放") }
                                SelectField {
                                    objectName: "uiScaleSetting"
                                    Layout.preferredWidth: 180
                                    property var scales: [1, 1.15, 1.3, 1.5]
                                    model: ["100%", "115%", "130%", "150%"]
                                    currentIndex: Math.max(0, scales.indexOf(Number(root.setting("display.ui_scale", 1))))
                                    onActivated: root.apply("display.ui_scale", scales[currentIndex])
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "界面字体") }
                                SelectField {
                                    id: fontPicker
                                    objectName: "uiFontSetting"
                                    Layout.preferredWidth: Math.min(310 * Theme.uiScale, settingsScroll.availableWidth * 0.56)
                                    readonly property var families: Array.from(Theme.fontFamilies)
                                    model: [qsTranslate("SDRX", "自动（推荐）")].concat(families)
                                    currentIndex: families.indexOf(Theme.selectedFontFamily) + 1
                                    Accessible.name: qsTranslate("SDRX", "界面字体")
                                    onActivated: index => root.apply("display.font_family", index === 0 ? "" : families[index - 1])
                                }
                            }
                            HelpText {
                                objectName: "uiFontPreview"
                                text: qsTranslate("SDRX", "预览：无线电接收 · SDRX · 100.025 MHz")
                                color: Theme.text
                                font.pixelSize: Theme.bodySize
                            }
                            SettingToggle { text: qsTranslate("SDRX", "显示频段标记"); settingKey: "display.show_band_plan" }
                            SettingToggle { text: qsTranslate("SDRX", "演示自由调谐"); settingKey: "source.demo_free_tuning" }
                            Divider {}
                            SettingToggle { text: qsTranslate("SDRX", "接收面板停靠在右侧"); settingKey: "display.sidebar_right" }
                            RowLayout {
                                Caption { text: qsTranslate("SDRX", "接收面板宽度") }
                                NumberField { from: 245; to: 600; value: root.setting("display.sidebar_width", 0) || 318; onValueModified: root.apply("display.sidebar_width", value) }
                                FlatButton { compact: true; label: qsTranslate("SDRX", "自适应"); onClicked: root.apply("display.sidebar_width", 0) }
                            }
                            SectionTitle { text: qsTranslate("SDRX", "频段表") }
                            Flow {
                                Layout.fillWidth: true; spacing: 8
                                FlatButton { label: qsTranslate("SDRX", "更新 EiBi 时刻表"); onClicked: app.fetchBroadcastSchedule(false) }
                                FlatButton { label: qsTranslate("SDRX", "从 SkyWave 镜像更新"); onClicked: app.fetchBroadcastSchedule(true) }
                                FlatButton { label: qsTranslate("SDRX", "导入 EiBi CSV"); onClicked: broadcastCsv.open() }
                            }
                            HelpText { visible: app.scheduleStatus.length > 0; text: app.scheduleStatus }
                            Caption { text: qsTranslate("SDRX", "附近台站") }
                            RowLayout {
                                Layout.fillWidth: true
                                InputField { id: nearbyLat; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "纬度"); text: String(app.nearby.view.lat ?? ""); validator: DoubleValidator { bottom: -90; top: 90; locale: "C" } }
                                InputField { id: nearbyLon; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "经度"); text: String(app.nearby.view.lon ?? ""); validator: DoubleValidator { bottom: -180; top: 180; locale: "C" } }
                                NumberField { id: nearbyRadius; from: 1; to: 300; value: app.nearby.view.km || 50; Accessible.name: qsTranslate("SDRX", "搜索半径") }
                                Caption { text: "km" }
                            }
                            Flow {
                                Layout.fillWidth: true; spacing: 8
                                SelectField { id: nearbySource; model: ["OurAirports", "Hearham"]; currentIndex: app.nearby.view.provider === "Hearham" ? 1 : 0 }
                                FlatButton { label: qsTranslate("SDRX", "显示附近台标"); enabled: !app.nearby.busy && nearbyLat.acceptableInput && nearbyLon.acceptableInput && nearbyLat.text.length > 0 && nearbyLon.text.length > 0; onClicked: app.nearby.select(nearbySource.currentText, Number(nearbyLat.text), Number(nearbyLon.text), nearbyRadius.value, false) }
                                FlatButton { label: qsTranslate("SDRX", "更新目录"); enabled: !app.nearby.busy && nearbyLat.acceptableInput && nearbyLon.acceptableInput && nearbyLat.text.length > 0 && nearbyLon.text.length > 0; onClicked: app.nearby.select(nearbySource.currentText, Number(nearbyLat.text), Number(nearbyLon.text), nearbyRadius.value, true) }
                                FlatButton { label: qsTranslate("SDRX", "取消"); visible: app.nearby.busy; onClicked: app.nearby.cancelDownload() }
                                FlatButton { label: qsTranslate("SDRX", "清除台标"); enabled: !app.nearby.busy && !!app.nearby.view.provider; onClicked: app.nearby.clear() }
                            }
                            HelpText { visible: !!text; text: app.nearby.status || (app.nearby.view.provider ? qsTranslate("SDRX", "已显示附近台标 %1 条").arg(app.nearby.view.count) : "") }
                            HelpText {
                                objectName: "bandPlanSettingsStatus"
                                text: app.bandPlanStatus
                            }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 10
                                FlatButton { objectName: "importBandPlanButton"; enabled: !app.bandTransferActive; label: qsTranslate("SDRX", "导入…"); hint: qsTranslate("SDRX", "JSON 或 SDR# BandPlan XML"); onClicked: importBandPlanDialog.open() }
                                FlatButton { objectName: "exportBandPlanButton"; label: qsTranslate("SDRX", "导出…"); enabled: app.bandCount > 0 && !app.bandTransferActive; hint: qsTranslate("SDRX", "导出为 JSON 频段表"); onClicked: exportBandPlanDialog.open() }
                                FlatButton { visible: app.bandTransferActive; label:qsTranslate("SDRX","取消操作"); onClicked:app.cancelBandTransfer() }
                                FlatButton { objectName: "clearBandPlanButton"; label: qsTranslate("SDRX", "清空自定义表"); enabled: app.bandCount > 0 && !app.bandTransferActive; onClicked: { root.validationMessage = ""; app.clearBandPlan() } }
                            }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 1
                            Layout.fillWidth: true
                            spacing: 11
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 16
                                rowSpacing: 5
                                Caption { text: qsTranslate("SDRX", "主题") }
                                Caption { text: qsTranslate("SDRX", "视图") }
                                SelectField {
                                    objectName: "displayThemeSetting"
                                    Layout.fillWidth: true
                                    model: [qsTranslate("SDRX", "深色 · Dark"), qsTranslate("SDRX", "浅色 · Light")]
                                    currentIndex: Number(root.setting("display.theme", 0))
                                    onActivated: root.apply("display.theme", index)
                                }
                                SelectField {
                                    objectName: "displayViewSetting"
                                    Layout.fillWidth: true
                                    model: [qsTranslate("SDRX", "频谱 + 瀑布"), qsTranslate("SDRX", "仅频谱"), qsTranslate("SDRX", "仅瀑布")]
                                    currentIndex: Number(root.setting("display.view", 0))
                                    onActivated: root.apply("display.view", index)
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "界面强调色") }
                                Item { Layout.fillWidth: true }
                                Repeater {
                                    model: ["#62d9c8", "#70aaff", "#b392fa", "#ed9a5e", "#e783a3"]
                                    delegate: FlatButton {
                                        required property string modelData
                                        objectName: "uiAccent-" + modelData.slice(1)
                                        label: "●"; compact: true; ghost: true
                                        accentColor: modelData
                                        primary: root.setting("display.accent_color", "") === modelData
                                        hint: modelData
                                        contentItem: Text {
                                            text: parent.label; color: parent.primary ? Theme.textOn(parent.accentColor) : parent.accentColor
                                            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                        }
                                        onClicked: root.apply("display.accent_color", modelData)
                                    }
                                }
                                ColorButton { objectName: "uiAccentPicker"; settingKey: "display.accent_color"; label: qsTranslate("SDRX", "自定义界面强调色"); swatchColor: Theme.accent }
                                FlatButton { label: qsTranslate("SDRX", "默认"); compact: true; onClicked: root.apply("display.accent_color", "") }
                            }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 16
                                rowSpacing: 5
                                Caption { text: qsTranslate("SDRX", "FFT 窗函数") }
                                Caption { text: qsTranslate("SDRX", "FFT 点数") }
                                SelectField {
                                    objectName: "fftWindowSetting"
                                    Layout.fillWidth: true
                                    readonly property var windows: ["blackman-harris", "hann", "hamming", "rectangular", "blackman", "flat-top", "nuttall"]
                                    model: ["Blackman–Harris 4", "Hann", "Hamming", qsTranslate("SDRX", "矩形"), "Blackman", "Flat Top", "Nuttall"]
                                    currentIndex: windows.indexOf(String(root.setting("display.window", "blackman-harris")))
                                    onActivated: root.apply("display.window", windows[index])
                                }
                                SelectField {
                                    objectName: "fftSizeSetting"
                                    Layout.fillWidth: true
                                    readonly property var sizes: [1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304]
                                    model: ["1 024", "2 048", "4 096", "8 192", "16 384", "32 768", "65 536", "131 072", "262 144", "524 288", "1 048 576", "2 097 152", "4 194 304"]
                                    currentIndex: sizes.indexOf(Number(root.setting("display.fft_size", 4096)))
                                    onActivated: root.apply("display.fft_size", sizes[index])
                                }
                            }
                            SettingToggle { settingKey: "display.gpu_fft"; text: qsTranslate("SDRX", "大 FFT 优先使用 NVIDIA cuFFT（≥ 262144 点）") }
                            LabeledSlider {
                                objectName: "fftOverlapSetting"
                                Layout.fillWidth: true
                                label: qsTranslate("SDRX", "FFT 窗重叠率")
                                from: 0; to: 95; stepSize: 0.5; commitOnRelease: true
                                value: Number(root.setting("display.fft_overlap_percent", 0))
                                valueText: value + " %"
                                onMoved: function(v) { root.apply("display.fft_overlap_percent", v) }
                            }
                            HelpText {
                                text: qsTranslate("SDRX", "频点间隔 %1 Hz · 首帧采样约 %2 秒 · 理论 %3 帧/秒（限帧前）").arg((app.sampleRate / app.fftSize).toFixed(3)).arg((app.fftSize / app.sampleRate).toFixed(3)).arg((app.sampleRate / Math.round(app.fftSize * (1 - Number(root.setting("display.fft_overlap_percent", 0)) / 100))).toFixed(1))
                            }
                            Divider {}
                            GridLayout {
                                Layout.fillWidth: true
                                columns: width >= 570 * Theme.uiScale ? 2 : 1
                                columnSpacing: 20
                                rowSpacing: 20
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignTop
                                    spacing: 7
                                    SectionTitle { text: qsTranslate("SDRX", "频谱"); Layout.topMargin: 0 }
                                    Caption { text: qsTranslate("SDRX", "填充样式") }
                                    SelectField {
                                        objectName: "spectrumFillSetting"
                                        Layout.fillWidth: true
                                        model: [qsTranslate("SDRX", "仅曲线"), qsTranslate("SDRX", "动态渐变"), qsTranslate("SDRX", "静态渐变"), qsTranslate("SDRX", "单色填充")]
                                        currentIndex: Number(root.setting("display.fill_style", 1))
                                        onActivated: root.apply("display.fill_style", index)
                                    }
                                    Caption { text: qsTranslate("SDRX", "频谱色表") }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        SelectField {
                                            objectName: "spectrumPaletteSetting"
                                            Layout.fillWidth: true
                                            model: root.paletteNames
                                            currentIndex: Number(root.setting("display.spectrum_colormap", 0))
                                            onActivated: root.apply("display.spectrum_colormap", index)
                                        }
                                        ColorButton { settingKey: "display.spectrum_low"; label: qsTranslate("SDRX", "频谱自定义低端颜色") }
                                        ColorButton { settingKey: "display.spectrum_high"; label: qsTranslate("SDRX", "频谱自定义高端颜色") }
                                    }
                                    SmoothingControl { label: qsTranslate("SDRX", "上升平滑"); settingKey: "display.smoothing" }
                                    SmoothingControl { label: qsTranslate("SDRX", "衰减平滑"); settingKey: "display.spectrum_decay" }
                                    RefreshRateSlider {
                                        objectName: "spectrumRefreshSetting"
                                        Layout.fillWidth: true
                                        label: qsTranslate("SDRX", "频谱刷新上限"); unit: qsTranslate("SDRX", "帧/秒")
                                        rate: Number(root.setting("display.spectrum_rate", 0))
                                        onRateSelected: function(rate) { root.apply("display.spectrum_rate", rate) }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        SettingToggle { objectName: "markPeakSetting"; text: qsTranslate("SDRX", "标记实时峰值"); settingKey: "display.mark_peak" }
                                        SettingToggle { text: qsTranslate("SDRX", "峰值保持"); settingKey: "display.peak_hold" }
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignTop
                                    spacing: 7
                                    SectionTitle { text: qsTranslate("SDRX", "瀑布"); Layout.topMargin: 0 }
                                    Caption { text: qsTranslate("SDRX", "瀑布色表") }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        SelectField {
                                            objectName: "waterfallPaletteSetting"
                                            Layout.fillWidth: true
                                            model: root.paletteNames
                                            currentIndex: Number(root.setting("display.colormap", 0))
                                            onActivated: root.apply("display.colormap", index)
                                        }
                                        ColorButton { settingKey: "display.waterfall_low"; label: qsTranslate("SDRX", "瀑布自定义低端颜色") }
                                        ColorButton { settingKey: "display.waterfall_high"; label: qsTranslate("SDRX", "瀑布自定义高端颜色") }
                                    }
                                    SettingToggle { text: qsTranslate("SDRX", "独立瀑布色阶"); settingKey: "display.waterfall_independent" }
                                    ColumnLayout {
                                        visible: root.setting("display.waterfall_independent", false)
                                        Layout.fillWidth: true
                                        SettingNumber { label: qsTranslate("SDRX", "色阶下限 (dBFS)"); settingKey: "display.waterfall_db_min"; minimum: -200; maximum: Math.floor(root.setting("display.waterfall_db_max", -10) - 10); fallback: -120 }
                                        SettingNumber { label: qsTranslate("SDRX", "色阶上限 (dBFS)"); settingKey: "display.waterfall_db_max"; minimum: Math.ceil(root.setting("display.waterfall_db_min", -120) + 10); maximum: 20; fallback: -10 }
                                    }
                                    SettingToggle { objectName: "timeMarkersSetting"; text: qsTranslate("SDRX", "瀑布时间线"); settingKey: "display.time_markers" }
                                    SmoothingControl { label: qsTranslate("SDRX", "上升平滑"); settingKey: "display.waterfall_attack" }
                                    SmoothingControl { label: qsTranslate("SDRX", "衰减平滑"); settingKey: "display.waterfall_decay" }
                                    RefreshRateSlider {
                                        objectName: "waterfallRefreshSetting"
                                        Layout.fillWidth: true
                                        label: qsTranslate("SDRX", "瀑布刷新上限"); unit: qsTranslate("SDRX", "行/秒")
                                        rate: app.waterfallRate
                                        onRateSelected: function(rate) { app.waterfallRate = rate }
                                    }
                                    LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "频谱高度"); enabled: Number(root.setting("display.view", 0)) === 0; from: app.minSplitFraction; to: app.maxSplitFraction; stepSize: app.splitStep; value: Number(root.setting("display.split_fraction", app.splitFraction)); valueText: Math.round(value * 100) + "%"; onMoved: root.apply("display.split_fraction", value) }
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "标记颜色") }
                                ColorButton { objectName: "markerColorSetting"; settingKey: "display.marker_color"; label: qsTranslate("SDRX", "标记颜色") }
                            }
                            Divider {}
                            SectionTitle { text: qsTranslate("SDRX", "电平标尺") }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "下限 (dBFS)") }
                                NumberField { Layout.fillWidth: true; from: -200; to: Math.floor(app.dbMax - 10); stepSize: 5; value: Math.round(app.dbMin); onValueModified: app.dbMin = value }
                                Caption { text: qsTranslate("SDRX", "上限 (dBFS)") }
                                NumberField { Layout.fillWidth: true; from: Math.ceil(app.dbMin + 10); to: 20; stepSize: 5; value: Math.round(app.dbMax); onValueModified: app.dbMax = value }
                            }
                            RowLayout {
                                visible: root.setting("display.calibrated_power", false)
                                Caption { text: qsTranslate("SDRX", "S9 参考电平 (dBm)") }
                                CheckBox { text: "IARU"; checked: root.setting("display.s9_auto", true); onClicked: root.apply("display.s9_auto",checked) }
                                NumberField { enabled: !root.setting("display.s9_auto", true); from: -140; to: 0; value: root.setting("display.s9_dbm", -73); onValueModified: root.apply("display.s9_dbm", value) }
                            }
                            SettingToggle { text: qsTranslate("SDRX", "使用校准后的 dBm 标尺"); settingKey: "display.calibrated_power" }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "校准偏移 / dB") }
                                NumberField { objectName: "powerOffsetSetting"; Layout.preferredWidth: 180; from: -150; to: 150; value: Math.round(root.setting("display.power_offset_db", 0)); onValueModified: root.apply("display.power_offset_db", value) }
                            }
                            HelpText { text: qsTranslate("SDRX", "校准偏移需要用已知电平的参考信号确定。") }
                            SettingToggle { text: qsTranslate("SDRX", "信道功率使用设备校准曲线"); settingKey: "display.device_curve" }
                            RowLayout {
                                visible: root.setting("display.device_curve", false)
                                Layout.fillWidth: true
                                InputField { id: refSource; Layout.fillWidth: true; maximumLength: 120; placeholderText: qsTranslate("SDRX","参考源或仪器编号") }
                                InputField { id: refEnvironment; Layout.fillWidth: true; maximumLength: 200; placeholderText: qsTranslate("SDRX","测量环境或温度") }
                            }
                            RowLayout {
                                visible: root.setting("display.device_curve", false)
                                Caption { text: qsTranslate("SDRX","输入损耗 (dB)") }
                                InputField { id: refLoss; Layout.preferredWidth: 64; text: "0"; validator: DoubleValidator { bottom: 0; top: 150; locale: "C" } }
                                Caption { text: qsTranslate("SDRX","不确定度 (dB)") }
                                InputField { id: refUncertainty; Layout.preferredWidth: 64; placeholderText: "—"; validator: DoubleValidator { bottom: 0; top: 100; locale: "C" } }
                                Caption { text: qsTranslate("SDRX","有效天数") }
                                InputField { id: refDays; Layout.preferredWidth: 64; text: "365"; validator: IntValidator { bottom: 1; top: 3650 } }
                            }
                            RowLayout {
                                visible: root.setting("display.device_curve", false)
                                Caption { text: qsTranslate("SDRX", "已知输入 (dBm)") }
                                InputField { id: refLevel; objectName: "knownInputDbm"; Layout.preferredWidth: 75; text: "-60"; validator: DoubleValidator { bottom: -160; top: 20; locale: "C" } }
                                FlatButton {
                                    objectName: "measurePowerPoint"
                                    label: app.powerCalibration.measuring ? qsTranslate("SDRX", "测量中…") : qsTranslate("SDRX", "测量参考点")
                                    enabled: refLevel.acceptableInput && refDays.acceptableInput && refLoss.acceptableInput
                                             && (!refUncertainty.text || refUncertainty.acceptableInput) && app.receiveReady
                                             && app.powerCalibration.available && !app.powerCalibration.measuring && !app.powerCalibration.overloaded
                                    onClicked: app.measurePowerReferenceWithDetails(Number(refLevel.text), {
                                        source: refSource.text, environment: refEnvironment.text, loss: Number(refLoss.text),
                                        uncertainty: refUncertainty.text ? Number(refUncertainty.text) : -1, days: Number(refDays.text)
                                    })
                                }
                                FlatButton { label: qsTranslate("SDRX", "清除此配置的参考点"); enabled: app.powerCalibration.points > 0 && !app.powerCalibration.measuring; onClicked: clearCurve.open() }
                                Dialog {
                                    id: clearCurve; modal: true; title: qsTranslate("SDRX", "清除此配置的参考点？")
                                    standardButtons: Dialog.Yes | Dialog.No
                                    onAccepted: app.clearPowerReferences()
                                }
                            }
                            Caption {
                                visible: root.setting("display.device_curve", false) && app.powerCalibration.available
                                text: qsTranslate("SDRX", "当前增益轴 %1  %2 dB").arg(app.powerCalibration.gainAxis).arg(Number(app.powerCalibration.gain).toFixed(2))
                            }
                            HelpText {
                                visible: root.setting("display.device_curve", false) && !!text
                                text: app.powerCalibration.overloaded ? qsTranslate("SDRX","输入过载，已退回 dBFS")
                                    : app.powerCalibration.expired ? qsTranslate("SDRX","参考点已过期，已退回 dBFS")
                                    : app.powerCalibration.hold ? qsTranslate("SDRX","等待连续有效样本，暂用 dBFS")
                                    : app.powerCalibration.measuring ? qsTranslate("SDRX","已积分 %1 / %2 个样本").arg(app.powerCalibration.samples).arg(app.powerCalibration.target) : ""
                            }
                            ListView {
                                objectName: "powerReferenceList"
                                visible: root.setting("display.device_curve", false) && app.powerCalibration.points > 0
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(count, 5) * 28
                                clip: true
                                model: visible ? app.powerReferencePoints : []
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                                delegate: Caption {
                                    required property var modelData
                                    width: ListView.view.width
                                    height: 28
                                    verticalAlignment: Text.AlignVCenter
                                    text: qsTranslate("SDRX", "%1 MHz   ·   增益 %2 dB   ·   校正 %3 dB")
                                        .arg((modelData.hz / 1e6).toFixed(6)).arg(modelData.gain.toFixed(2)).arg(modelData.offset.toFixed(2))
                                        + (modelData.measured ? "  ·  " + modelData.measured.slice(0,10) : "")
                                        + (modelData.expired ? "  ·  " + qsTranslate("SDRX","已过期") : "")
                                    HoverHandler { id: referenceHover }
                                    ToolTip.visible: referenceHover.hovered
                                    ToolTip.text: [modelData.source, modelData.environment, modelData.expires,
                                        qsTranslate("SDRX","输入损耗 (dB)") + " " + modelData.loss,
                                        modelData.uncertainty >= 0 ? "±" + modelData.uncertainty + " dB" : "",
                                        "N = " + modelData.samples + "  ·  σ² = " + Number(modelData.variance).toExponential(3)
                                    ].filter(Boolean).join("\n")
                                }
                            }
                            HelpText {
                                visible: root.setting("display.device_curve", false)
                                text: qsTranslate("SDRX", "当前前端配置有 %1 个参考点。关闭自动增益并调到已知电平的稳定载波后测量。频率和增益超出参考范围时显示 dBFS。").arg(app.powerCalibration.points)
                            }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 2
                            Layout.fillWidth: true
                            spacing: 14
                            SectionTitle { text: qsTranslate("SDRX", "监听") }
                            Caption { text: qsTranslate("SDRX", "声音输出") }
                            RowLayout {
                                Layout.fillWidth: true
                                SelectField {
                                    id: audioOutputSelector
                                    objectName: "audioOutputSelector"
                                    Layout.fillWidth: true
                                    enabled: !app.running
                                    Accessible.name: qsTranslate("SDRX", "声音输出设备")
                                    model: app.audioOutputs
                                    textRole: "name"
                                    valueRole: "id"
                                    currentIndex: indexOfValue(root.setting("audio.output_id", ""))
                                    displayText: currentIndex >= 0 ? currentText
                                        : root.setting("audio.output_id", "") ? qsTranslate("SDRX", "已选设备不可用") : qsTranslate("SDRX", "系统默认输出")
                                    onActivated: {
                                        root.apply("audio.output_id", valueAt(index))
                                        currentIndex = Qt.binding(() => indexOfValue(root.setting("audio.output_id", "")))
                                    }
                                }
                                FlatButton {
                                    objectName: "refreshAudioOutputsButton"
                                    label: qsTranslate("SDRX", "刷新"); compact: true; onClicked: app.refreshAudioOutputs()
                                }
                            }
                            HelpText {
                                visible: app.running || (audioOutputSelector.count > 0 && audioOutputSelector.currentIndex < 0)
                                text: app.running ? qsTranslate("SDRX", "停止接收后可切换输出设备。") : qsTranslate("SDRX", "请重新选择可用设备或系统默认输出。")
                            }
                            SettingToggle {
                                objectName: "audioPluginsSetting"
                                text: qsTranslate("SDRX", "启用混音音频插件"); settingKey: "audio.plugins_enabled"
                                ToolTip.visible: hovered
                                ToolTip.text: qsTranslate("SDRX", "内置 AGC 开启时，混音链会跳过示例 Demo AGC，其他插件照常处理。")
                            }
                            FlatButton { label:qsTranslate("SDRX", "打开 SDR# 旧版面板…"); onClicked:sharpDll.open() }
                            HelpText { visible:app.sharpStatus.length>0; text:app.sharpStatus }
                            Caption { text: qsTranslate("SDRX", "监听通道") }
                            SelectField {
                                objectName: "monitorRouteSelector"
                                Layout.fillWidth: true
                                Accessible.name: qsTranslate("SDRX", "监听通道")
                                model: root.monitorRoutes.map(root.routeLabel)
                                currentIndex: root.monitorRoutes.indexOf(root.setting("audio.monitor_route", "mix"))
                                onActivated: root.apply("audio.monitor_route", root.monitorRoutes[index])
                            }
                            Divider {}
                            Caption { text: "VFO " + String.fromCharCode(65+app.activeVfo) + qsTranslate("SDRX", " 独立声卡输出") }
                            SelectField {
                                Layout.fillWidth: true; enabled: !app.running
                                readonly property var endpoints: [{id:"",name:qsTranslate("SDRX", "关闭独立输出")}].concat(app.audioOutputs.filter(d=>d.id.length>0))
                                model: endpoints; textRole: "name"; valueRole: "id"
                                currentIndex: indexOfValue(root.setting("audio.vfo_output", ""))
                                onActivated: root.apply("audio.vfo_output",valueAt(index))
                            }
                            SettingNumber { label: qsTranslate("SDRX", "输出延迟 (ms)"); settingKey: "audio.latency_ms"; minimum: 20; maximum: 250; increment: 5; fallback: 80 }
                            RowLayout {
                                SettingToggle { text: qsTranslate("SDRX", "单位增益"); settingKey: "audio.unity_gain" }
                                SettingToggle { text: qsTranslate("SDRX", "音频滤波"); settingKey: "audio.output_filter" }
                            }
                            SettingToggle { text: qsTranslate("SDRX", "自定义音频通带"); settingKey: "audio.filter_custom"; visible: root.setting("audio.output_filter", false) }
                            ColumnLayout {
                                visible: root.setting("audio.output_filter", false) && root.setting("audio.filter_custom", false)
                                Layout.fillWidth: true
                                SettingNumber { label: qsTranslate("SDRX", "高通截止 (Hz)"); settingKey: "audio.filter_highpass_hz"; minimum: 20; maximum: Math.ceil(root.setting("audio.filter_lowpass_hz", 3300)) - 1; fallback: 180 }
                                SettingNumber { label: qsTranslate("SDRX", "低通截止 (Hz)"); settingKey: "audio.filter_lowpass_hz"; minimum: Math.floor(root.setting("audio.filter_highpass_hz", 180)) + 1; maximum: 20000; fallback: 3300 }
                            }
                            LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "声像"); from: -1; to: 1; stepSize: 0.01; value: Number(root.setting("audio.pan", 0)); valueText: value === 0 ? qsTranslate("SDRX", "居中") : (value < 0 ? qsTranslate("SDRX", "左 ") : qsTranslate("SDRX", "右 ")) + Math.round(Math.abs(value) * 100) + "%"; onMoved: root.apply("audio.pan", value) }
                            LabeledSlider { Layout.fillWidth: true; label: qsTranslate("SDRX", "音量"); enabled: !root.setting("audio.unity_gain", false); from: 0; to: 1; stepSize: 0.01; value: Number(root.setting("audio.volume", 0.7)); valueText: Math.round(value * 100) + "%"; onMoved: root.apply("audio.volume", value) }
                            SettingToggle { objectName: "squelchEnabledSetting"; text: qsTranslate("SDRX", "启用静噪"); settingKey: "audio.squelch_enabled" }
                            SettingToggle { text: qsTranslate("SDRX", "按信噪比静噪"); settingKey: "audio.snr_squelch" }
                            LabeledSlider { Layout.fillWidth: true; visible: root.setting("audio.snr_squelch", false); label: qsTranslate("SDRX", "SNR 门限"); from: 0; to: 60; stepSize: 1; value: root.setting("audio.snr_threshold_db", 10); valueText: Math.round(value) + " dB"; onMoved: root.apply("audio.snr_threshold_db", value) }
                            LabeledSlider { Layout.fillWidth: true; visible: !root.setting("audio.snr_squelch", false); enabled: root.setting("audio.squelch_enabled", true); label: qsTranslate("SDRX", "静噪门限"); from: -140; to: 0; stepSize: 1; value: Number(root.setting("audio.squelch_db", -95)); valueText: Math.round(value) + " dBFS"; onMoved: root.apply("audio.squelch_db", value) }
                            SettingToggle { text: qsTranslate("SDRX", "监听静音"); settingKey: "audio.muted" }
                            Divider {}
                            SectionTitle { text: qsTranslate("SDRX", "自动增益控制") }
                            RowLayout {
                                Layout.fillWidth: true
                                SettingToggle { objectName: "builtinAgcSetting"; text: qsTranslate("SDRX", "启用内置 AGC"); settingKey: "audio.agc_enabled" }
                                Item { Layout.fillWidth: true }
                                FlatButton { objectName: "learnAgcButton"; label: qsTranslate("SDRX", "学习门限"); enabled: app.receiveReady && root.setting("audio.agc_enabled", false); onClicked: app.learnAgcThreshold() }
                            }
                            SettingNumber { label: qsTranslate("SDRX", "门限 (dBFS)"); settingKey: "audio.agc_threshold_db"; minimum: -100; maximum: 0; fallback: -50; enabled: root.setting("audio.agc_enabled", false) }
                            SegmentedControl {
                                objectName: "agcSpeedPresets"; Layout.fillWidth: true
                                enabled: root.setting("audio.agc_enabled", false)
                                readonly property var times: [100, 500, 1500]
                                model: [qsTranslate("SDRX", "快 · 100 ms"), qsTranslate("SDRX", "中 · 500 ms"), qsTranslate("SDRX", "慢 · 1500 ms")]
                                currentIndex: times.indexOf(Number(root.setting("audio.agc_decay_ms", 500)))
                                onActivated: (index) => root.apply("audio.agc_decay_ms", times[index])
                            }
                            SettingNumber { label: qsTranslate("SDRX", "衰减 (ms)"); settingKey: "audio.agc_decay_ms"; minimum: 20; maximum: 5000; increment: 20; fallback: 500; enabled: root.setting("audio.agc_enabled", false) }
                            SettingToggle { text: qsTranslate("SDRX", "使用保持"); settingKey: "audio.agc_hang"; enabled: root.setting("audio.agc_enabled", false) }
                            Divider {}
                            SectionTitle { text: "FM" }
                            SettingToggle { objectName: "stereoSetting"; text: qsTranslate("SDRX", "WFM 立体声"); settingKey: "audio.wfm_stereo" }
                            SettingToggle { visible: !!app.settings["audio.rds_enabled"]; text: qsTranslate("SDRX", "弱信号时验证并跟随 RDS 备频"); settingKey: "audio.rds_af_follow" }
                            SettingToggle { objectName: "rdsSetting"; text: qsTranslate("SDRX", "RDS 电台信息"); settingKey: "audio.rds_enabled" }
                            SettingToggle { objectName: "deemphasisSetting"; text: qsTranslate("SDRX", "去加重"); settingKey: "audio.deemphasis" }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "去加重时间") }
                                SelectField {
                                    objectName: "deemphasisTimeSetting"
                                    Layout.preferredWidth: 180
                                    enabled: root.setting("audio.deemphasis", true)
                                    model: ["50 µs", "75 µs"]
                                    currentIndex: Number(root.setting("audio.deemphasis_us", 75)) === 50 ? 0 : 1
                                    onActivated: root.apply("audio.deemphasis_us", currentIndex === 0 ? 50 : 75)
                                }
                            }
                            Divider {}
                            SectionTitle { text: "CW / AM" }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "CW 频移 / Hz") }
                                NumberField {
                                    objectName: "cwShiftSetting"
                                    Layout.preferredWidth: 180
                                    enabled: app.demodModes[app.demodIndex] === "CW"
                                    from: 100; to: 3000; stepSize: 50
                                    value: Math.round(root.setting("demod.cw_shift_hz", 700))
                                    onValueModified: root.apply("demod.cw_shift_hz", value)
                                }
                            }
                            SettingToggle {
                                objectName: "antiFadingSetting"
                                text: qsTranslate("SDRX", "AM 抗衰落"); settingKey: "demod.anti_fading"
                                enabled: app.demodModes[app.demodIndex] === "AM"
                                ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "使用同步检波减轻 AM 载波衰落的失真")
                            }
                            SettingToggle {
                                objectName: "lockCarrierSetting"
                                text: qsTranslate("SDRX", "AM 锁定载波"); settingKey: "demod.lock_carrier"
                                enabled: app.demodModes[app.demodIndex] === "AM"
                                ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "跟踪 AM 载波进行同步检波")
                            }
                            SettingToggle {
                                objectName: "stickyLockSetting"
                                text: qsTranslate("SDRX", "AM 粘滞锁定"); settingKey: "demod.sticky_lock"
                                enabled: app.demodModes[app.demodIndex] === "AM"
                                    && (root.setting("demod.lock_carrier", false) || root.setting("demod.anti_fading", false))
                                ToolTip.visible: hovered; ToolTip.text: qsTranslate("SDRX", "短暂衰落时保留载波频率估计，需先启用抗衰落或锁定载波")
                            }
                            Divider {}
                            SectionTitle { text: qsTranslate("SDRX", "噪声处理") }
                            SettingToggle { objectName: "noiseBlankerSetting"; text: qsTranslate("SDRX", "基带脉冲噪声抑制"); settingKey: "audio.noise_blanker" }
                            LabeledSlider { Layout.fillWidth: true; enabled: root.setting("audio.noise_blanker", false); label: qsTranslate("SDRX", "基带门限"); from: 2; to: 30; stepSize: 0.1; value: Number(root.setting("audio.noise_blanker_threshold", 8)); valueText: (20 * Math.log10(value)).toFixed(1) + " dB"; onMoved: root.apply("audio.noise_blanker_threshold", value) }
                            SettingNumber { label: qsTranslate("SDRX", "脉冲宽度 (µs)"); settingKey: "audio.noise_blanker_pulse_us"; minimum: 1; maximum: 500; fallback: 12; enabled: root.setting("audio.noise_blanker", false) }
                            SettingNumber { label: qsTranslate("SDRX", "检测窗口 (ms)"); settingKey: "audio.noise_blanker_window_ms"; minimum: 1; maximum: 250; fallback: 2; enabled: root.setting("audio.noise_blanker", false) }
                            Divider {}
                            SettingToggle { text: qsTranslate("SDRX", "音频脉冲噪声抑制"); settingKey: "audio.audio_blanker" }
                            LabeledSlider { Layout.fillWidth: true; enabled: root.setting("audio.audio_blanker", false); label: qsTranslate("SDRX", "音频门限"); from: 1; to: 29.5; stepSize: 0.5; value: Number(root.setting("audio.audio_blanker_threshold_db", 16)); valueText: value.toFixed(1) + " dB"; onMoved: root.apply("audio.audio_blanker_threshold_db", value) }
                            SettingNumber { label: qsTranslate("SDRX", "脉冲宽度 (µs)"); settingKey: "audio.audio_blanker_pulse_us"; minimum: 1; maximum: 500; fallback: 50; enabled: root.setting("audio.audio_blanker", false) }
                            SettingNumber { label: qsTranslate("SDRX", "检测窗口 (ms)"); settingKey: "audio.audio_blanker_window_ms"; minimum: 1; maximum: 250; fallback: 30; enabled: root.setting("audio.audio_blanker", false) }
                            Divider {}
                            SettingToggle { text: qsTranslate("SDRX", "FM 多径均衡（NFM / WFM）"); settingKey: "demod.multipath" }
                            SettingToggle { objectName: "noiseReductionSetting"; text: qsTranslate("SDRX", "音频自适应降噪"); settingKey: "audio.noise_reduction" }
                            SelectField {
                                objectName: "denoisePresetSelector"
                                Layout.fillWidth: true
                                enabled: root.setting("audio.noise_reduction", false)
                                readonly property var strengths: [0.25, 0.50, 0.8, 0.95]
                                model: [qsTranslate("SDRX", "轻度 · 保真"), qsTranslate("SDRX", "中度 · 语音"), qsTranslate("SDRX", "强 · 窄带语音"), qsTranslate("SDRX", "极强 · 弱信号"), qsTranslate("SDRX", "自定义")]
                                currentIndex: { let i = strengths.indexOf(Number(root.setting("audio.noise_reduction_strength", 0.5))); return i < 0 ? 4 : i }
                                onActivated: {
                                    if (index < strengths.length) root.apply("audio.noise_reduction_strength", strengths[index])
                                    else currentIndex = Qt.binding(() => { let i = strengths.indexOf(Number(root.setting("audio.noise_reduction_strength", 0.5))); return i < 0 ? 4 : i })
                                }
                            }
                            LabeledSlider { Layout.fillWidth: true; enabled: root.setting("audio.noise_reduction", false); label: qsTranslate("SDRX", "降噪强度"); from: 0; to: 1; stepSize: 0.01; value: Number(root.setting("audio.noise_reduction_strength", 0.5)); valueText: Math.round(value * 100) + "%"; onMoved: root.apply("audio.noise_reduction_strength", value) }
                            Divider {}
                            SettingToggle { objectName: "notchSetting"; text: qsTranslate("SDRX", "音频陷波"); settingKey: "audio.notch_enabled" }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "陷波频率 / Hz") }
                                NumberField { Layout.preferredWidth: 180; enabled: root.setting("audio.notch_enabled", false); from: 50; to: 15000; stepSize: 10; value: Math.round(root.setting("audio.notch_hz", 1000)); onValueModified: root.apply("audio.notch_hz", value) }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "陷波宽度 / Hz") }
                                NumberField { Layout.preferredWidth: 180; enabled: root.setting("audio.notch_enabled", false); from: 10; to: 2000; stepSize: 10; value: Math.round(root.setting("audio.notch_width_hz", 100)); onValueModified: root.apply("audio.notch_width_hz", value) }
                            }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 3
                            Layout.fillWidth: true
                            spacing: 14
                            CheckBox { visible: app.networkSource; text: qsTranslate("SDRX", "网络 IQ 断线后自动重连"); checked: root.setting("source.auto_reconnect", false); onClicked: root.apply("source.auto_reconnect", checked) }
                            SectionTitle { text: qsTranslate("SDRX", "预触发与外部解码器") }
                            RowLayout {
                                Caption { text: qsTranslate("SDRX", "预录秒数（0 关闭）") }
                                NumberField { from: 0; to: 30; value: root.setting("recording.pre_seconds",10); onValueModified: root.apply("recording.pre_seconds",value) }
                                Caption { text: "IQ " + Number(app.recordingProgress.preIQ||0).toFixed(1) + " s · AF " + Number(app.recordingProgress.preAudio||0).toFixed(1) + " s" }
                            }
                            RowLayout {
                                Caption { text: "UDP · 127.0.0.1" }
                                NumberField { id: udpPort; from: 1; to: 65535; enabled: !app.settings["decoder.udp_port"]; value: app.settings["decoder.udp_port"] || 7355 }
                                CheckBox { text: qsTranslate("SDRX", "转发监听音频"); checked: !!app.settings["decoder.udp_port"]; onClicked: app.setDecoderPort(checked ? udpPort.value : 0) }
                            }
                            HelpText { text: app.settings["decoder.udp_port"] ? "PCM S16LE · 48 kHz · mono · " + app.recordingProgress.udpPackets + " pkts · " + app.recordingProgress.udpErrors + " err" : qsTranslate("SDRX", "虚拟声卡：SDRX 输出选 Cable Input，外部解码器输入选 Cable Output（48 kHz）。") }
                            RowLayout {
                                Layout.fillWidth: true
                                SectionTitle { text: qsTranslate("SDRX", "基带 IQ") }
                                Item { Layout.fillWidth: true }
                                FlatButton { label: app.recordingIq ? qsTranslate("SDRX", "停止 IQ") : qsTranslate("SDRX", "录制 IQ"); enabled: app.receiveReady || app.recordingIq; onClicked: app.toggleIqRecording() }
                            }
                            SelectField {
                                model: ["WAV / RF64", "SigMF"]
                                currentIndex: root.setting("recording.sigmf", false) ? 1 : 0
                                enabled: !app.recordingIq
                                onActivated: root.apply("recording.sigmf", index === 1)
                            }
                            SelectField {
                                property var bits: [32, 16, 8]
                                model: ["Float32 · 8 B/IQ", "Int16 · 4 B/IQ", "UInt8 · 2 B/IQ"]
                                currentIndex: bits.indexOf(Number(root.setting("recording.iq_bits", 32)))
                                enabled: !app.recordingIq
                                onActivated: root.apply("recording.iq_bits", bits[index])
                            }
                            RowLayout {
                                Caption { text: qsTranslate("SDRX", "每天（本地时间）") }
                                NumberField { id: dailyHour; from: 0; to: 23; value: app.settings["recording.daily_minute"] >= 0 ? Math.floor(app.settings["recording.daily_minute"] / 60) : 8 }
                                Caption { text: ":" }
                                NumberField { id: dailyMinute; from: 0; to: 59; value: Math.max(0, app.settings["recording.daily_minute"]) % 60 }
                            }
                            RowLayout {
                                Caption { text: qsTranslate("SDRX", "时长 (秒)") }
                                NumberField { id: dailySeconds; from: 1; to: 86400; value: app.settings["recording.daily_seconds"] }
                                FlatButton { label: qsTranslate("SDRX", "保存每日计划"); onClicked: app.configureDaily(dailyHour.value*60+dailyMinute.value,dailySeconds.value,dailyHz.text,dailyDays.currentValue) }
                                FlatButton { label: qsTranslate("SDRX", "取消每日计划"); enabled: app.settings["recording.daily_minute"] >= 0; onClicked: app.setDailyIqSchedule(-1,dailySeconds.value) }
                            }
                            RowLayout {
                                InputField { id: dailyHz; objectName:"dailyTarget"; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX", "目标频率（空白保留当前频率）"); text: app.settings["recording.daily_hz"] ? app.settings["recording.daily_hz"] + " Hz" : "" }
                                SelectField { id: dailyDays; model: [{t:qsTranslate("SDRX", "每天"),v:127},{t:qsTranslate("SDRX", "工作日"),v:31},{t:qsTranslate("SDRX", "周末"),v:96}]; textRole:"t"; valueRole:"v"; currentIndex: Math.max(0,indexOfValue(app.settings["recording.daily_days"])) }
                            }
                            CheckBox { id: utcWindow; text: qsTranslate("SDRX", "一次性 UTC 时段"); checked: !!app.settings["recording.once_start"] || app.recordingProgress.onceActive }
                            ColumnLayout {
                                visible: utcWindow.checked; Layout.fillWidth: true
                                InputField { id: utcHz; objectName:"utcTarget"; Layout.fillWidth:true
                                    placeholderText: qsTranslate("SDRX", "UTC 目标频率（空白使用当前频率）")
                                    enabled: !app.settings["recording.once_start"]
                                    text: app.settings["recording.once_hz"] ? app.settings["recording.once_hz"]+" Hz" : "" }
                                InputField { id: utcStart; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "开始 · YYYY-MM-DDTHH:MM:SSZ"); text:app.settings["recording.once_start"] || "" }
                                InputField { id: utcEnd; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "结束 · YYYY-MM-DDTHH:MM:SSZ"); text:app.settings["recording.once_end"] || "" }
                                RowLayout {
                                    FlatButton { label:qsTranslate("SDRX", "安排录制"); enabled:!app.settings["recording.once_start"] && !app.recordingProgress.onceActive
                                        onClicked:app.scheduleUtcWindow(utcStart.text,utcEnd.text,utcHz.text.trim() || (app.tunedFrequency+" Hz")) }
                                    FlatButton { label:qsTranslate("SDRX", "取消定时"); enabled:!!app.settings["recording.once_start"] || app.recordingProgress.onceActive; onClicked:app.cancelUtcWindow() }
                                }
                            }
                            HelpText {
                                visible: text.length>0
                                text: (utcWindow.checked && (app.settings["recording.daily_minute"]>=0 || app.settings["recording.once_start"])
                                       ? app.previewScheduleOverlap(utcStart.text,utcEnd.text,dailyHour.value*60+dailyMinute.value,
                                                                    dailySeconds.value,Number(dailyDays.currentValue)||127) : "")
                                      || app.settings["recording.overlap"] || ""
                            }
                            ListView {
                                Layout.fillWidth: true; Layout.preferredHeight: Math.min(156,contentHeight)
                                visible: count>0; clip:true; spacing:6; model: app.settings["recording.jobs"] || []
                                ScrollBar.vertical: ScrollBar { }
                                delegate: Text {
                                    required property var modelData
                                    width: ListView.view.width-16; wrapMode: Text.WrapAnywhere; textFormat:Text.PlainText
                                    color: Theme.text; font.pixelSize:Theme.smallSize
                                    text: (modelData.once ? "UTC" : qsTranslate("SDRX","每日"))+" · "+modelData.id.slice(0,8)+" · "+
                                          modelData.source+"/"+modelData.input+" · "+(modelData.hz ? modelData.hz+" Hz" : qsTranslate("SDRX","当前频率"))+
                                          " · "+modelData.label+"\n"+modelData.start+" – "+modelData.end+
                                          (modelData.detail ? " · "+modelData.detail : "")+(modelData.file ? "\n"+modelData.file : "")
                                }
                            }
                            HelpText { text: root.recordingLine(app.recordingProgress.iq) }
                            ProgressBar {
                                Layout.fillWidth: true
                                visible: app.recordingIq
                                indeterminate: app.recordingProgress.limit <= 0
                                value: app.recordingProgress.limit > 0 ? 1 - app.recordingProgress.stopIn / app.recordingProgress.limit : 0
                            }
                            SettingNumber {
                                label: qsTranslate("SDRX", "自动停止 (秒) · 0 为手动"); settingKey: "recording.iq_duration_seconds"
                                maximum: 86400; increment: 30; enabled: !app.recordingIq
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "延时启动 (秒)") }
                                NumberField { id: iqDelay; Layout.fillWidth: true; from: 1; to: 86400; stepSize: 30; value: 60 }
                                FlatButton {
                                    label: app.recordingProgress.startIn < 0 ? qsTranslate("SDRX", "安排录制") : qsTranslate("SDRX", "取消定时")
                                    enabled: !app.recordingIq && (app.recordingProgress.startIn >= 0 || root.setting("recording.iq_duration_seconds", 0) > 0)
                                    onClicked: { if (app.recordingProgress.startIn >= 0) app.cancelIqSchedule(); else app.scheduleIqRecording(iqDelay.value) }
                                }
                            }
                            HelpText {
                                text: app.recordingProgress.startIn >= 0 ? qsTranslate("SDRX", "将在 ") + app.recordingProgress.startIn + qsTranslate("SDRX", " 秒后开始。请保持信号源接收。")
                                    : qsTranslate("SDRX", "定时任务在本次运行有效，开始时使用当前接收的 I/Q。")
                            }
                            Divider {}
                            RowLayout {
                                Layout.fillWidth: true
                                SectionTitle { text: qsTranslate("SDRX", "音频 WAV") }
                                Item { Layout.fillWidth: true }
                                FlatButton { label: app.recordingAudio ? qsTranslate("SDRX", "停止音频") : qsTranslate("SDRX", "录制音频"); enabled: app.receiveReady || app.recordingAudio; onClicked: app.toggleAudioRecording() }
                            }
                            HelpText { text: root.recordingLine(app.recordingProgress.audio) }
                            GridLayout {
                                Layout.fillWidth: true; columns: 2
                                Caption { text: qsTranslate("SDRX", "声道") }
                                Caption { text: qsTranslate("SDRX", "采样格式") }
                                SelectField {
                                    objectName: "recordingChannelsSelector"; Layout.fillWidth: true; enabled: !app.recordingAudio
                                    model: [qsTranslate("SDRX", "单声道"), qsTranslate("SDRX", "立体声")]
                                    currentIndex: Number(root.setting("recording.audio_channels", 2)) - 1
                                    onActivated: root.apply("recording.audio_channels", index + 1)
                                }
                                SelectField {
                                    objectName: "recordingEncodingSelector"; Layout.fillWidth: true; enabled: !app.recordingAudio
                                    readonly property var bits: [8, 16, 32]
                                    model: ["8-bit PCM", "16-bit PCM", "32-bit Float"]
                                    currentIndex: bits.indexOf(Number(root.setting("recording.audio_bits", 32)))
                                    onActivated: root.apply("recording.audio_bits", bits[index])
                                }
                            }
                            SettingToggle { objectName: "recordOnSquelch"; enabled: !app.recordingAudio; text: qsTranslate("SDRX", "按静噪分段录音"); settingKey: "recording.on_squelch" }
                            HelpText { visible: root.setting("recording.on_squelch", false); text: qsTranslate("SDRX", "选择单个 VFO，按录制布防。每次开门保存一个带 UTC 时间的 WAV 文件。") }
                            Caption { text: qsTranslate("SDRX", "音频录制通道") }
                            SelectField {
                                objectName: "recordingRouteSelector"
                                Layout.fillWidth: true
                                Accessible.name: qsTranslate("SDRX", "音频录制通道")
                                enabled: !app.recordingAudio
                                model: root.recordingRoutes.map(root.routeLabel)
                                currentIndex: root.recordingRoutes.indexOf(root.setting("recording.audio_route", "A"))
                                onActivated: root.apply("recording.audio_route", root.recordingRoutes[index])
                            }
                            HelpText {
                                visible: app.recordingAudio
                                text: qsTranslate("SDRX", "结束音频录制后可更换通道。")
                            }
                            Divider {}
                            Caption { text: qsTranslate("SDRX", "保存目录") }
                            InputField {
                                id: recordingPath
                                objectName: "recordingDirectorySetting"
                                Layout.fillWidth: true
                                text: (root.setting("recording_directory", "") || app.recordingDirectory)
                                onAccepted: root.apply("recording_directory", text.trim())
                                Binding { target: recordingPath; property: "text"; value: (root.setting("recording_directory", "") || app.recordingDirectory); when: !recordingPath.activeFocus }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                FlatButton { label: qsTranslate("SDRX", "选择目录…"); onClicked: recordingFolderDialog.open() }
                                FlatButton { label: qsTranslate("SDRX", "打开目录"); onClicked: app.openRecordingFolder() }
                                Item { Layout.fillWidth: true }
                                FlatButton { label: qsTranslate("SDRX", "应用路径"); onClicked: root.apply("recording_directory", recordingPath.text.trim()) }
                            }
                            Divider {}
                            RowLayout {
                                Layout.fillWidth: true
                                Caption { text: qsTranslate("SDRX", "分卷大小") }
                                SelectField {
                                    objectName: "recordingSegmentSetting"
                                    Layout.preferredWidth: 180
                                    property var sizes: [0, 256, 512, 1024, 2048, 4096, 8192, 16384]
                                    model: [qsTranslate("SDRX", "不限文件大小"), "256 MiB", "512 MiB", "1 GiB", "2 GiB", "4 GiB", "8 GiB", "16 GiB"]
                                    currentIndex: sizes.indexOf(Number(root.setting("recording.segment_mb", 0)))
                                    displayText: currentIndex >= 0 ? currentText : root.setting("recording.segment_mb", 0) + " MiB"
                                    onActivated: root.apply("recording.segment_mb", sizes[currentIndex])
                                }
                            }
                            SettingToggle { text: qsTranslate("SDRX", "保存 JSON 元数据"); settingKey: "recording.write_metadata" }
                            HelpText { visible: app.recordingIq || app.recordingAudio; text: qsTranslate("SDRX", "录制设置将在下次录制时使用。") }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 6
                            Layout.fillWidth: true
                            RadioWorkbench { settingsViewport: settingsScroll.contentItem; mapHost:root.mapHost; onDockRequested:{ root.mapHost.pinned=true; root.close() } }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 5
                            Layout.fillWidth: true
                            spacing: 14
                            SectionTitle { text: "Hamlib · rigctld" }
                            SelectField {
                                id: rigRole; enabled: !app.rigControl.active; Layout.fillWidth: true
                                model: [qsTranslate("SDRX", "监听本机调谐指令"), qsTranslate("SDRX", "连接电台的 rigctld")]
                                currentIndex: app.rigControl.client ? 1 : 0
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                InputField { id: rigHost; Layout.fillWidth: true; enabled: !app.rigControl.active && rigRole.currentIndex === 1; text: rigRole.currentIndex === 1 ? app.rigControl.host : "127.0.0.1"; Accessible.name: qsTranslate("SDRX", "rigctld 主机") }
                                NumberField { id: rigPort; enabled: !app.rigControl.active; from: 1; to: 65535; value: app.rigControl.port; Accessible.name: qsTranslate("SDRX", "rigctld 端口") }
                                FlatButton { objectName: "rigControlToggle"; compact: true; label: app.rigControl.active ? qsTranslate("SDRX", "关闭") : rigRole.currentIndex === 1 ? qsTranslate("SDRX", "连接") : qsTranslate("SDRX", "监听"); onClicked: app.rigControl.active ? app.stopRigControl() : app.startRigControl(rigRole.currentIndex === 1, rigHost.text, rigPort.value) }
                            }
                            HelpText { text: app.rigControl.status || qsTranslate("SDRX", "监听模式接受跟踪软件发送的接收频率。连接模式与外部电台双向同步当前 VFO 的频率。") }
                            SectionTitle { text: "Calico CAT" }
                            HelpText { text: qsTranslate("SDRX", "Kenwood TS-2000 · 19200 baud · 8N1 · 无流控 · 仅接收控制") }
                            Caption { text: qsTranslate("SDRX", "串口") }
                            RowLayout {
                                Layout.fillWidth: true
                                SelectField {
                                    objectName: "catPortSelector"
                                    Layout.fillWidth: true
                                    enabled: !app.catConnected
                                    model: [qsTranslate("SDRX", "选择串口")].concat(app.catPorts)
                                    currentIndex: Math.max(0, app.catPorts.indexOf(app.catPort) + 1)
                                    onActivated: app.catPort = index > 0 ? app.catPorts[index - 1] : ""
                                }
                                FlatButton { label: qsTranslate("SDRX", "刷新"); compact: true; onClicked: app.refreshCatPorts() }
                                FlatButton {
                                    label: app.catConnected ? qsTranslate("SDRX", "断开") : qsTranslate("SDRX", "启用 CAT")
                                    primary: app.catConnected
                                    enabled: app.catConnected || app.catPorts.indexOf(app.catPort) >= 0
                                    onClicked: app.toggleCat()
                                }
                            }
                            HelpText {
                                objectName: "catStatusText"
                                text: app.catStatus || (app.catPorts.length ? qsTranslate("SDRX", "外部程序可通过串口读取和控制 VFO 频率及模式。")
                                    : qsTranslate("SDRX", "未发现串口。使用同一台电脑上的软件可配置一对虚拟串口。"))
                            }
                        }

                        ColumnLayout {
                            visible: root.pageIndex === 4
                            Layout.fillWidth: true
                            spacing: 14
                            SettingToggle { text: qsTranslate("SDRX", "按设备和频段记忆手动总增益"); settingKey: "source.remember_band_gain" }
                            SectionTitle { text: qsTranslate("SDRX", "远程设备") }
                            InputField {
                                id: remoteAddress
                                objectName: "settingsRemoteAddress"
                                Layout.fillWidth: true
                                placeholderText: "tcp://192.168.1.100:55132"
                                text: app.remoteAddress
                                onAccepted: { root.validationMessage = ""; if (app.applyRemoteAddress(text.trim())) app.refreshDevices() }
                                Binding { target: remoteAddress; property: "text"; value: app.remoteAddress; when: !remoteAddress.activeFocus }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                FlatButton { label: qsTranslate("SDRX", "搜索远端"); enabled: remoteAddress.text.trim().length > 0; onClicked: { root.validationMessage = ""; if (app.applyRemoteAddress(remoteAddress.text.trim())) app.refreshDevices() } }
                                FlatButton { label: qsTranslate("SDRX", "本机设备"); onClicked: { root.validationMessage = ""; if (app.applyRemoteAddress("")) app.refreshDevices() } }
                                Item { Layout.fillWidth: true }
                            }
                            HelpText { text: app.deviceStatus }
                            Divider {}
                            Caption { text: qsTranslate("SDRX", "SoapySDR 连接参数") }
                            InputField {
                                id: connectionArgs
                                objectName: "settingsDeviceArguments"
                                Layout.fillWidth: true
                                placeholderText: "driver=rtlsdr,serial=…"
                                text: app.deviceArguments
                                onAccepted: { root.validationMessage = ""; app.applyDeviceArguments(text.trim()) }
                                Binding { target: connectionArgs; property: "text"; value: app.deviceArguments; when: !connectionArgs.activeFocus }
                            }
                            FlatButton { label: qsTranslate("SDRX", "应用连接参数"); onClicked: { root.validationMessage = ""; app.applyDeviceArguments(connectionArgs.text.trim()) } }
                            Divider {}
                            SectionTitle { text: qsTranslate("SDRX", "配置与诊断") }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 10
                                FlatButton { label: qsTranslate("SDRX", "配置目录"); onClicked: app.openConfigFolder() }
                                FlatButton { label: qsTranslate("SDRX", "日志目录"); onClicked: app.openLogFolder() }
                                FlatButton { label: qsTranslate("SDRX", "复制诊断"); onClicked: app.copyDiagnostics() }
                            }
                            HelpText { text: app.configPath }
                        }
                    }
                }
            }
        }
        Rectangle {
            visible: root.validationMessage.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: settingsError.implicitHeight + 24
            color: Theme.bg
            Text { id: settingsError; anchors.fill: parent; anchors.margins: 12; text: root.validationMessage; color: Theme.danger; font.pixelSize: Theme.bodySize; wrapMode: Text.WordWrap }
        }
    }
    FileDialog { id:sharpDll; title:qsTranslate("SDRX", "选择 SDR# 插件"); nameFilters:["SDR# (*.dll)"]; onAccepted:sharpDeps.open() }
    FolderDialog { id:sharpDeps; title:qsTranslate("SDRX", "选择含 SDRSharp.Common.dll 的目录"); onAccepted:app.openSharpPanel(sharpDll.selectedFile,selectedFolder) }
    FolderDialog {
        id: recordingFolderDialog
        title: qsTranslate("SDRX", "录制保存目录")
        onAccepted: { root.validationMessage = ""; app.setRecordingDirectory(selectedFolder) }
    }
    FileDialog { id: broadcastCsv; title: "EiBi CSV"; nameFilters:["EiBi (*.csv)"]; onAccepted: app.importBroadcastSchedule(selectedFile) }
    FileDialog {
        id: importBandPlanDialog
        objectName: "importBandPlanDialog"
        title: qsTranslate("SDRX", "导入频段表")
        nameFilters: [qsTranslate("SDRX", "频段表 (*.json *.xml)"), qsTranslate("SDRX", "JSON 频段表 (*.json)"), "SDR# BandPlan (*.xml)"]
        onAccepted: { root.validationMessage = ""; app.requestBandTransfer(selectedFile,true) }
    }
    FileDialog {
        id: exportBandPlanDialog
        objectName: "exportBandPlanDialog"
        title: qsTranslate("SDRX", "导出频段表")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTranslate("SDRX", "JSON 频段表 (*.json)")]
        onAccepted: { root.validationMessage = ""; app.requestBandTransfer(selectedFile,false) }
    }
    Connections {
        target: app
        function onErrorOccurred(message) { if (root.visible) root.validationMessage = message }
    }
}

