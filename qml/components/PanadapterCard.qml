import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

Rectangle {
    id: root
    color: Theme.bg
    radius: 10
    border.width: 1
    border.color: Theme.border
    property bool measureMarkers: false
    property real markerA: NaN
    property real markerB: NaN
    property real markerRowA: NaN
    property real markerRowB: NaN
    function markerPoint(index, hz, y) {
        const top = plot.height * spectrumFraction
        const row = app.waterfallPaused && plotMode !== 1 && y >= top ? Math.max(0,Math.min(1,(y-top)/(plot.height-top))) : NaN
        if (index === 0) { markerA = hz; markerRowA = row } else { markerB = hz; markerRowB = row }
    }
    Connections { target: app; function onDisplayChanged() { if (!app.waterfallPaused) { root.markerRowA=NaN; root.markerRowB=NaN } } }
    function rowInfo(y) {
        const revision = spectrumItem.rowRevision
        return spectrumItem.waterfallRow(y)
    }
    function ageLabel(y, digits) {
        const row = rowInfo(y)
        return row.valid && isFinite(row.age) ? "−" + row.age.toFixed(digits) + "s" : "—"
    }
    function cursorTime(y) {
        if (!cursorVisible || spectrumFraction >= 1 || y < plot.height * spectrumFraction) return ""
        const row = rowInfo(Math.min(1, (y / plot.height - spectrumFraction) / (1 - spectrumFraction)))
        if (!row.valid) return ""
        let label = isFinite(row.age) ? "−" + row.age.toFixed(4) + " s" : qsTranslate("SDRX", "时间未知")
        if (row.repeat) label += " · " + qsTranslate("SDRX", "重复行")
        if (row.merged > 0) label += " · " + qsTranslate("SDRX", "合并 %1 帧，取最强窗").arg(row.merged + 1)
        if (row.gap || row.unknown) label += " · " + qsTranslate("SDRX", "采样或显示缺口")
        return "  " + label
    }
    readonly property string markerTime: {
        if (!measureMarkers || !app.waterfallPaused || !isFinite(markerRowA) || !isFinite(markerRowB)) return ""
        const revision = spectrumItem.rowRevision
        const dt = spectrumItem.rowDelta(markerRowA, markerRowB)
        return "Δt " + (isFinite(dt) ? (dt * 1000).toFixed(3) + " ms" : qsTranslate("SDRX", "时间未知")) + "    "
    }
    property int markerTarget: 0
    property int markerRevision: 0
    function markerPower(hz) { const revision=markerRevision; return spectrumItem.binPower(hz) }
    readonly property real dbA: measureMarkers && app.receiveReady ? markerPower(markerA) : NaN
    readonly property real dbB: measureMarkers && app.receiveReady ? markerPower(markerB) : NaN
    readonly property real visibleSpan: app.sampleRate / app.zoom
    readonly property real viewCenter: app.centerFrequency + app.viewOffset
    readonly property int plotMode: Number(app.settings["display.view"])
    readonly property real spectrumFraction: plotMode === 1 ? 1 : (plotMode === 2 ? 0 : app.splitFraction)
    readonly property color markerInk: app.settings["display.marker_color"] || Theme.accent
    readonly property bool markPeak: Boolean(app.settings["display.mark_peak"])
    readonly property bool timeMarkers: Boolean(app.settings["display.time_markers"])
    readonly property bool hardwareDisconnected: app.sourceIndex === 2 && !app.devicePanel.isOpen

    readonly property bool cursorVisible: tuneArea.containsMouse && !tuneArea.pressed && !dividerMouse.containsMouse
    readonly property bool calibrated: Boolean(app.settings["display.calibrated_power"]) && !app.settings["display.device_curve"]
    readonly property bool colorFillEnabled: Boolean(app.settings["display.color_trace"])
    readonly property real powerOffset: calibrated ? Number(app.settings["display.power_offset_db"] || 0) : 0
    readonly property bool showBandPlan: Boolean(app.settings["display.show_band_plan"])
    readonly property var visibleBands: {
        if (!showBandPlan) return []
        var left = viewCenter - visibleSpan / 2
        var right = viewCenter + visibleSpan / 2
        const revision = app.bandRevision
        return app.visibleBandLabels(left, right, Math.max(8, Math.min(200, Math.floor(plot.width / (12 * Theme.uiScale)))))
    }
    FontMetrics { id: bandFont; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize; font.weight: Font.DemiBold }
    // A short interval can be narrower than a character in the overview. Place its
    // name in a free lane, keeping the interval itself at its true coordinates.
    readonly property var bandLayout: {
        const left = viewCenter - visibleSpan / 2
        const occupied = [[], []]
        return visibleBands.map(function(entry) {
            const start = Math.max(0, (Number(entry.start) - left) / visibleSpan * plot.width)
            const end = Math.min(plot.width, (Number(entry.end) - left) / visibleSpan * plot.width)
            const w = Math.min(plot.width, 180 * Theme.uiScale, bandFont.advanceWidth(entry.name) + 16 * Theme.uiScale)
            const x = Math.max(0, Math.min(plot.width - w, (start + end - w) / 2))
            const gap = 3 * Theme.uiScale
            const lane = occupied.findIndex(row => row.every(box => x >= box[1] + gap || x + w + gap <= box[0]))
            if (lane >= 0) occupied[lane].push([x,x+w])
            return { entry: entry, start: start, end: end, nameX: x, nameWidth: w, lane: lane }
        })
    }
    readonly property bool secondaryEnabled: Boolean(app.settings["secondary.enabled"])
    readonly property real headerHeight: toolbar.height + (toolbarViewport.contentWidth > toolbarViewport.width ? toolbarScroll.implicitHeight : 0)
    readonly property real axisHeight: Math.round(26 * Theme.uiScale)
    readonly property int maxAxisTicks: plot.width < 560 * Theme.uiScale ? 3 : (plot.width < 1030 * Theme.uiScale ? 5 : 9)
    readonly property bool wideToolbar: width >= 820 * Theme.uiScale
    readonly property var sortedStations: app.bookmarks
        .map((station, index) => ({ station: station, sourceIndex: index, frequency: station.frequency + station.offsetHz }))
        .filter(entry => entry.station.showOnSpectrum)
        .sort((a, b) => a.frequency - b.frequency)
    readonly property var visibleStations: {
        if (!app.settings["display.show_bookmarks"] || plot.width <= 0) return []
        const left = viewCenter - visibleSpan / 2
        const right = viewCenter + visibleSpan / 2
        const result = []
        let last = -Infinity
        for (const entry of sortedStations) {
            if (entry.frequency < left) continue
            if (entry.frequency > right) break
            const center = Math.max(64 * Theme.uiScale,
                Math.min(plot.width - 64 * Theme.uiScale, xOf(entry.frequency)))
            if (center - last < 128 * Theme.uiScale) {
                result[result.length - 1].entries.push(entry)
                continue
            }
            result.push({station: entry.station, sourceIndex: entry.sourceIndex, frequency: entry.frequency, entries: [entry]})
            last = center
        }
        return result
    }
    readonly property real stationHeight: visibleStations.length ? Math.round(26 * Theme.uiScale) : 0

    Dialog {
        id: stationChoices; property var stations: []
        modal: true; anchors.centerIn: Overlay.overlay
        title: qsTranslate("SDRX", "选择收藏频率")
        width: Math.min(450 * Theme.uiScale, root.width); height: Math.min(400 * Theme.uiScale, 98 + stations.length * 40 * Theme.uiScale)
        contentItem: ListView {
            clip: true; model: stationChoices.stations
            delegate: ItemDelegate { required property var modelData; width: ListView.view.width
                text: modelData.station.name + "  ·  " + app.formatFrequency(modelData.frequency) + "  ·  " + modelData.station.mode
                onClicked: { app.recallBookmark(modelData.sourceIndex); stationChoices.close() }
            }
        }
    }
    function xOf(hz) { return plot.width * ((hz - viewCenter) / visibleSpan + 0.5) }
    function hzAt(x) { return viewCenter + (x / Math.max(1, plot.width) - 0.5) * visibleSpan }
    function setZoomFactor(factor) {
        app.zoom = factor
        if (app.zoom <= 1) app.viewOffset = 0
        else app.centerView()
    }
    function sampled(hz) { return Math.abs(hz - app.centerFrequency) <= app.sampleRate / 2 }
    readonly property bool canRetuneOverview: app.activeVfo === 0 && app.freeTuning && !app.sampleRatePending
    function hitChannel(x, y) {
        const tolerance = 5 * Theme.uiScale
        let best = { channel: -1, edge: 0, score: Infinity }
        for (let channel = 0; channel < vfoOverlays.count; ++channel) {
            const item = vfoOverlays.itemAt(channel)
            if (!item || !item.visible) continue
            const centerDistance = Math.abs(x - item.centerX)
            const inSpectrum = root.plotMode === 2 || y < plot.height * root.spectrumFraction
            if (centerDistance <= tolerance ||
                (inSpectrum && x >= item.leftX && x <= item.rightX)) {
                const score = centerDistance - (channel === app.activeVfo ? 0.1 : 0)
                if (score < best.score) best = { channel: channel, edge: 0, score: score }
            }
            if (!inSpectrum) continue
            for (const side of [-1, 1]) {
                const edgeX = side < 0 ? item.leftX : item.rightX
                if (edgeX < 0 || edgeX > plot.width || Math.abs(edgeX - item.centerX) < tolerance * 2)
                    continue
                const distance = Math.abs(x - edgeX)
                const score = distance - (channel === app.activeVfo ? 0.1 : 0)
                if (distance <= tolerance && score < best.score)
                    best = { channel: channel, edge: side, score: score }
            }
        }
        return best
    }

    Component.onCompleted: app.attachSpectrumItem(spectrumItem)
    Flickable {
        id: toolbarViewport
        objectName: "spectrumToolbarViewport"
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
        anchors.leftMargin: 11; anchors.rightMargin: 9
        height: root.headerHeight
        contentWidth: Math.max(width, toolbar.implicitWidth)
        contentHeight: height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.HorizontalFlick
        ScrollBar.horizontal: ScrollBar {
            id: toolbarScroll
            objectName: "spectrumToolbarScrollBar"
            policy: toolbarViewport.contentWidth > toolbarViewport.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            interactive: true
        }
        RowLayout {
            id: toolbar
            width: toolbarViewport.contentWidth
            height: Math.round(43 * Theme.uiScale)
            spacing: 6
            Rectangle {
                visible: root.wideToolbar
                Layout.preferredWidth: 3; Layout.preferredHeight: 15 * Theme.uiScale
                color: app.activeVfo === 0 ? Theme.accent : Theme.blue; radius: 2
            }
            Text {
                visible: root.wideToolbar
                text: qsTranslate("SDRX", "频谱工作台"); color: Theme.text; font.pixelSize: Theme.bodySize; font.weight: Font.DemiBold
                Layout.rightMargin: 8
            }
            Text { text: qsTranslate("SDRX", "缩放"); visible: root.width >= 620 * Theme.uiScale; color: Theme.textMuted; font.pixelSize: Theme.smallSize }
            Slider {
                id: zoomSlider
                objectName: "spectrumZoomSlider"
                Layout.fillWidth: true
                Layout.minimumWidth: 52 * Theme.uiScale
                Layout.preferredWidth: (root.wideToolbar ? 160 : 74) * Theme.uiScale
                Layout.maximumWidth: 280 * Theme.uiScale
                from: Math.log(app.minimumZoom) / Math.LN2; to: Math.log(app.maximumZoom) / Math.LN2
                value: Math.log(app.zoom) / Math.LN2
                onMoved: root.setZoomFactor(Math.pow(2, value))
                Accessible.name: qsTranslate("SDRX", "频谱缩放")
                background: Rectangle {
                    x: zoomSlider.leftPadding
                    y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - height / 2
                    width: zoomSlider.availableWidth; height: 4; radius: 2
                    color: Theme.border
                    Rectangle {
                        width: zoomSlider.visualPosition * parent.width; height: parent.height; radius: 2
                        color: Theme.accent
                    }
                }
                handle: Rectangle {
                    x: zoomSlider.leftPadding + zoomSlider.visualPosition * (zoomSlider.availableWidth - width)
                    y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - height / 2
                    width: 12 * Theme.uiScale; height: width; radius: width / 2
                    color: zoomSlider.pressed ? Theme.text : Theme.accent
                    border.width: zoomSlider.activeFocus ? 1 : 0; border.color: Theme.text
                }
                ToolTip.visible: hovered || pressed
                ToolTip.text: app.zoom.toFixed(2) + qsTranslate("SDRX", "× · Ctrl + 滚轮可在光标处缩放")
                ToolTip.delay: 500
            }
            Text {
                Layout.preferredWidth: 43 * Theme.uiScale
                text: app.zoom < 1 ? Number((app.zoom * 100).toPrecision(2)) + "%" : app.zoom.toFixed(1) + "×"; color: Theme.accent
                font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
            }
            NumberField {
                id: spanInput
                objectName: "spectrumSpanInput"
                Layout.preferredWidth: 137 * Theme.uiScale
                stepSize: Math.max(1, Math.round(root.visibleSpan / 20))
                function syncFromReceiver() {
                    const rate = app.sampleRate
                    from = Math.ceil(rate / app.maximumZoom)
                    to = Math.round(rate / app.minimumZoom)
                    value = Math.round(rate / app.zoom)
                }
                Component.onCompleted: syncFromReceiver()
                Connections {
                    target: app
                    function onSourceChanged() { spanInput.syncFromReceiver() }
                    function onDisplayChanged() { spanInput.syncFromReceiver() }
                }
                onValueModified: root.setZoomFactor(app.sampleRate / Math.max(1, value))
                Accessible.name: qsTranslate("SDRX", "显示跨度，Hz")
                ToolTip.visible: hovered; ToolTip.delay: 650
                ToolTip.text: qsTranslate("SDRX", "频谱显示跨度 · Hz")
            }
            Text { visible: root.wideToolbar; text: "Hz"; color: Theme.textMuted; font.pixelSize: Theme.smallSize }
            FlatButton {
                visible: root.wideToolbar && app.minimumZoom < 1
                objectName: "spectrumOverviewButton"
                label: qsTranslate("SDRX", "总览"); compact: true; ghost: true
                hint: qsTranslate("SDRX", "查看采样中心周围 8 MHz"); onClicked: root.setZoomFactor(app.minimumZoom)
            }
            FlatButton {
                objectName: "spectrumFullSpanButton"
                label: qsTranslate("SDRX", "全宽"); compact: true; ghost: true
                hint: qsTranslate("SDRX", "显示完整采样窗口"); onClicked: app.zoomAt(1, 0.5)
            }
            FlatButton { label: "M1 / M2"; compact:true; checked:root.measureMarkers; hint:qsTranslate("SDRX", "依次点击频谱放置两个测量游标，拖动调整"); onClicked:{root.measureMarkers=!root.measureMarkers;root.markerTarget=0;root.markerA=NaN;root.markerB=NaN;root.markerRowA=NaN;root.markerRowB=NaN} }
            FlatButton { label: qsTranslate("SDRX", "居中"); compact: true; ghost: true; hint: qsTranslate("SDRX", "把活动通道移至视图中央"); onClicked: app.centerView() }
            Item { Layout.fillWidth: root.wideToolbar }
            FlatButton {
                id: levelsButton
                objectName: "spectrumLevelsButton"
                label: qsTranslate("SDRX", "电平"); compact: true; ghost: true; checked: levelPanel.opened
                hint: qsTranslate("SDRX", "调整频谱和瀑布的显示电平范围")
                onClicked: levelPanel.open()
                Popup {
                    id: levelPanel
                    objectName: "spectrumLevelsPopup"
                    y: levelsButton.height + 7; x: levelsButton.width - width
                    width: 246 * Theme.uiScale
                    padding: 13 * Theme.uiScale
                    focus: true
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    background: Rectangle { color: Theme.surface; radius: Theme.radius; border.color: Theme.border }
                    contentItem: ColumnLayout {
                        spacing: 9
                        Text {
                            text: qsTranslate("SDRX", "显示范围 · dBFS"); color: Theme.text
                            font.pixelSize: Theme.bodySize; font.weight: Font.DemiBold
                        }
                        RowLayout {
                            Text { text: qsTranslate("SDRX", "上限"); color: Theme.textMuted; font.pixelSize: Theme.smallSize }
                            NumberField {
                                objectName: "spectrumDbMaxQuick"
                                Layout.fillWidth: true; from: Math.ceil(app.dbMin + 10); to: 20
                                value: Math.round(app.dbMax); stepSize: 5; onValueModified: app.dbMax = value
                                Accessible.name: qsTranslate("SDRX", "显示上限，dBFS")
                            }
                        }
                        RowLayout {
                            Text { text: qsTranslate("SDRX", "下限"); color: Theme.textMuted; font.pixelSize: Theme.smallSize }
                            NumberField {
                                objectName: "spectrumDbMinQuick"
                                Layout.fillWidth: true; from: -200; to: Math.floor(app.dbMax - 10)
                                value: Math.round(app.dbMin); stepSize: 5; onValueModified: app.dbMin = value
                                Accessible.name: qsTranslate("SDRX", "显示下限，dBFS")
                            }
                        }
                        FlatButton {
                            Layout.alignment: Qt.AlignRight
                            objectName: "spectrumLevelsReset"
                            label: qsTranslate("SDRX", "恢复默认"); compact: true; ghost: true
                            onClicked: app.resetDisplayLevels()
                        }
                    }
                }
            }
            FlatButton {
                objectName: "spectrumFillButton"
                label: root.colorFillEnabled ? qsTranslate("SDRX", "彩色") : qsTranslate("SDRX", "单色")
                compact: true; checked: root.colorFillEnabled
                hint: qsTranslate("SDRX", "切换频谱曲线下方的填充颜色，不改变瀑布色表")
                Accessible.name: qsTranslate("SDRX", "频谱填充：") + label
                onClicked: app.setSetting("display.color_trace", !root.colorFillEnabled)
            }
            FlatButton {
                label: app.waterfallPaused ? qsTranslate("SDRX", "继续") : qsTranslate("SDRX", "暂停")
                compact: true; checked: app.waterfallPaused
                hint: qsTranslate("SDRX", "暂停瀑布滚动；频谱继续实时更新")
                onClicked: app.waterfallPaused = !app.waterfallPaused
            }
            FlatButton { visible: app.waterfallPaused; label: "◀"; compact: true; enabled: spectrumItem.reviewIndex + 1 < spectrumItem.reviewDepth; hint: qsTranslate("SDRX", "上一帧频谱"); onClicked: spectrumItem.stepReview(1) }
            Text { visible: app.waterfallPaused && spectrumItem.reviewIndex > 0; color: Theme.text; text: isFinite(spectrumItem.reviewAge) ? "−" + spectrumItem.reviewAge.toFixed(3) + " s" : qsTranslate("SDRX", "时间未知") }
            FlatButton { visible: app.waterfallPaused; label: "▶"; compact: true; enabled: spectrumItem.reviewIndex > 0; hint: qsTranslate("SDRX", "下一帧频谱"); onClicked: spectrumItem.stepReview(-1) }
            FlatButton {
                label: "?"; compact: true; ghost: true
                hint: qsTranslate("SDRX", "点通带选 A/B · 拖中心线调谐 · 拖通带边缘改带宽\n滚轮按步进调谐 · Ctrl + 滚轮缩放 · 右键拖动平移")
            }
        }
    }
    Rectangle { x: 1; y: root.headerHeight; width: parent.width - 2; height: 1; color: Theme.border }
    Item {
        x: plot.x; y: root.headerHeight + 1
        width: plot.width; height: root.stationHeight
        visible: height > 0
        clip: true
        Repeater {
            model: root.visibleStations.length
            delegate: FlatButton {
                required property int index
                readonly property var modelData: root.visibleStations[index] || {station: {name: "", mode: ""}, frequency: 0, sourceIndex: -1, entries: []}
                readonly property var station: modelData.station
                x: Math.max(0, Math.min(parent.width - width, root.xOf(modelData.frequency) - width / 2))
                y: 2
                width: Math.min(parent.width, 126 * Theme.uiScale, implicitWidth)
                height: parent.height - 4
                compact: true; ghost: true; label: station.name + (modelData.entries.length > 1 ? "  +" + (modelData.entries.length - 1) : "")
                hint: app.formatFrequency(modelData.frequency) + " · " + station.mode + qsTranslate("SDRX", " · 调谐活动通道")
                onClicked: { if (modelData.entries.length > 1) { stationChoices.stations = modelData.entries; stationChoices.open() } else app.recallBookmark(modelData.sourceIndex) }
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom
                    width: Math.min(parent.width - 14, 30); height: 1; color: Theme.blue
                }
            }
        }
    }
    Item {
        id: plot
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.bottom: parent.bottom
        anchors.leftMargin: 49 * Theme.uiScale; anchors.rightMargin: 45 * Theme.uiScale
        anchors.topMargin: root.headerHeight + root.stationHeight + 1; anchors.bottomMargin: root.axisHeight
        clip: true
        SpectrumItem {
            id: spectrumItem
            onPeakChanged: if (root.measureMarkers) ++root.markerRevision
            onRowsCleared: { root.markerRowA = NaN; root.markerRowB = NaN }
            objectName: "receiverSpectrum"
            anchors.fill: parent
            colormap: app.colormap
            zoom: app.zoom
            viewOffset: app.viewOffset
            peakHold: app.peakHold
            waterfallPaused: app.waterfallPaused
            waterfallRate: app.waterfallRate
            splitFraction: app.splitFraction
        }
        component UnsampledArea: Rectangle {
            required property bool leftSide
            readonly property real edge: Math.max(0, Math.min(plot.width,
                root.xOf(app.centerFrequency + (leftSide ? -0.5 : 0.5) * app.sampleRate)))
            x: leftSide ? 0 : edge
            width: leftSide ? edge : plot.width - edge
            height: plot.height
            visible: app.zoom < 1 && !app.sampleRatePending && width > 0
            color: Theme.surfaceAlt
            Rectangle { x: parent.leftSide ? parent.width - 1 : 0; width: 1; height: parent.height; color: Theme.textMuted }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter; y: 9 * Theme.uiScale
                text: qsTranslate("SDRX", "未采样"); visible: parent.width > implicitWidth + 20
                color: Theme.textMuted; font.pixelSize: Theme.smallSize
            }
        }
        UnsampledArea { leftSide: true; objectName: "unsampledLeft" }
        UnsampledArea { leftSide: false; objectName: "unsampledRight" }
        Repeater {
            model: app.ifOptions.show_notches && app.ifOptions.notch_enabled ? app.ifOptions.markers : []
            delegate: Rectangle {
                required property var modelData
                required property int index
                objectName: "mainIfNotch" + index
                readonly property real middle: root.xOf(app.activeFrequency + modelData.offset)
                width: Math.max(2, modelData.width * plot.width / root.visibleSpan)
                x: middle - width / 2; height: plot.height * root.spectrumFraction
                color: Theme.warning; opacity: 0.32
            }
        }
        Repeater {
            model: 9
            delegate: Rectangle {
                required property int index
                x: plot.width * index / 8; width: 1; height: plot.height
                color: Theme.text; opacity: index === 4 ? 0.12 : 0.055
            }
        }
        Repeater {
            model: root.plotMode === 2 ? 0 : 5
            delegate: Rectangle {
                required property int index
                x: 0; y: plot.height * root.spectrumFraction * index / 4
                width: plot.width; height: 1; color: Theme.text; opacity: index === 4 ? 0.16 : 0.075
            }
        }
        Repeater {
            model: root.timeMarkers && root.plotMode !== 1 ? 4 : 0
            delegate: Rectangle {
                required property int index
                objectName: "waterfallTimeLine" + index
                x: 0; y: plot.height * (root.spectrumFraction + (1 - root.spectrumFraction) * (index + 1) / 5)
                width: plot.width; height: 1; color: "#70ffffff"
                Text {
                    anchors.left: parent.left; anchors.leftMargin: 6
                    anchors.bottom: parent.top; anchors.bottomMargin: 2
                    text: root.ageLabel((index + 1) / 5, 3)
                    color: "white"; style: Text.Outline; styleColor: "#101721"
                    font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
                }
            }
        }
        Item {
            objectName: spectrumItem.reviewIndex > 0 ? "historyPeakMarker" : "livePeakMarker"
            readonly property real peakX: root.xOf(app.centerFrequency + spectrumItem.peakOffset)
            visible: root.markPeak && root.plotMode !== 2 && app.receiveReady && spectrumItem.hasPeak
                     && peakX >= 0 && peakX <= plot.width && spectrumItem.peakPower >= app.dbMin
            x: peakX
            y: Math.max(6, Math.min(1, (app.dbMax - spectrumItem.peakPower) / (app.dbMax - app.dbMin)) * plot.height * root.spectrumFraction - 4)
            Rectangle { width: 8; height: 8; x: -4; y: -1; radius: 2; rotation: 45; color: spectrumItem.reviewIndex > 0 ? Theme.warning : root.markerInk; border.color: Theme.bg }
        }
        Repeater {
            model: root.bandLayout.length
            delegate: Item {
                id: bandLabel
                required property int index
                readonly property var modelData: root.bandLayout[index] || { entry: {name: "", start: 0, end: 0, index: -1}, start: 0, end: 0, lane: -1, nameX: 0, nameWidth: 0 }
                readonly property var entry: modelData.entry
                readonly property bool selectable: modelData.lane >= 0 && (Number(entry.index) >= 0 || !!entry.provider)
                x: entry.marker && modelData.lane >= 0 ? modelData.nameX : modelData.start
                width: entry.marker && modelData.lane >= 0 ? modelData.nameWidth : Math.max(1, modelData.end - modelData.start)
                objectName: "spectrumBandLabel" + index
                height: 22 * Theme.uiScale
                y: Math.max(0, (root.plotMode === 2 ? plot.height : plot.height * root.spectrumFraction - (root.plotMode === 0 ? 4 : 0))
                           - height * (1 + Math.max(0, modelData.lane)))
                z: 4
                Rectangle {
                    anchors.bottom: parent.bottom; x: bandLabel.modelData.start - bandLabel.x
                    width: Math.max(1, bandLabel.modelData.end - bandLabel.modelData.start); height: 2; color: Theme.accent
                }
                Rectangle {
                    x: bandLabel.modelData.nameX - bandLabel.x
                    width: bandLabel.modelData.nameWidth
                    height: parent.height - 2; radius: 4
                    color: Theme.accentSoft; border.color: Theme.accent
                    visible: bandLabel.modelData.lane >= 0
                    Text {
                        anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6
                        verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignHCenter
                        text: bandLabel.entry.name; color: Theme.text; font: bandFont.font
                        elide: Text.ElideRight
                    }
                }
                MouseArea {
                    id: bandHover
                    x: bandLabel.modelData.nameX - bandLabel.x
                    width: bandLabel.modelData.nameWidth
                    height: bandLabel.height
                    enabled: bandLabel.modelData.lane >= 0
                    hoverEnabled: true
                    acceptedButtons: bandLabel.selectable ? Qt.LeftButton : Qt.NoButton
                    cursorShape: bandLabel.selectable ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: bandLabel.entry.provider ? app.applyTunedFrequency(String(bandLabel.entry.start) + " Hz") : app.selectBand(Number(bandLabel.entry.index))
                }
                ToolTip.visible: bandHover.containsMouse
                ToolTip.text: bandLabel.entry.name + " · " + app.formatFrequency(Number(bandLabel.entry.start))
                              + (bandLabel.entry.marker ? "" : " – " + app.formatFrequency(Number(bandLabel.entry.end)))
                              + (bandLabel.entry.provider ? " · " + bandLabel.entry.provider + " · " + Number(bandLabel.entry.km).toFixed(1) + " km" : bandLabel.entry.schedule ? " · EiBi UTC" : bandLabel.selectable ? "" : qsTranslate("SDRX", " · 常用频段参考"))
                ToolTip.delay: 500
            }
        }
        Repeater {
            id: vfoOverlays
            model: app.vfos.length
            delegate: Item {
                id: vfo
                required property int index
                objectName: "vfoOverlay" + index
                readonly property var channel: app.vfos[index] || ({})
                readonly property bool selected: app.activeVfo === index
                readonly property color ink: index === 0 ? root.markerInk : index === 1 ? Theme.blue : Qt.hsla((index * 0.41) % 1, 0.68, 0.65, 1)
                readonly property real tuned: channel.frequency || 0
                readonly property real bandwidth: channel.bandwidth || 0
                readonly property string mode: channel.mode || ""
                readonly property real centerX: root.xOf(tuned)
                readonly property real leftX: root.xOf(tuned - (mode === "USB" ? 0 : mode === "LSB" ? bandwidth : bandwidth / 2))
                readonly property real rightX: root.xOf(tuned + (mode === "LSB" ? 0 : mode === "USB" ? bandwidth : bandwidth / 2))
                anchors.fill: parent
                visible: Boolean(channel.present)
                Rectangle {
                    x: Math.max(0, vfo.leftX)
                    width: Math.max(0, Math.min(plot.width, vfo.rightX) - x)
                    height: plot.height * (root.plotMode === 2 ? 1 : root.spectrumFraction)
                    color: Qt.rgba(vfo.ink.r, vfo.ink.g, vfo.ink.b, vfo.selected ? 0.13 : 0.065)
                }
                Repeater {
                    model: [vfo.leftX, vfo.rightX]
                    delegate: Rectangle {
                        required property real modelData
                        x: modelData; width: 1; height: plot.height * (root.plotMode === 2 ? 1 : root.spectrumFraction)
                        visible: Math.abs(modelData - vfo.centerX) > 2
                        color: vfo.ink; opacity: vfo.selected ? 0.65 : 0.28
                    }
                }
                Rectangle {
                    visible: vfo.centerX >= 0 && vfo.centerX <= plot.width
                    x: Math.round(vfo.centerX); width: vfo.selected ? 2 : 1; height: plot.height
                    color: vfo.ink; opacity: vfo.selected ? 0.9 : 0.62
                }
                Rectangle {
                    visible: vfo.centerX >= 0 && vfo.centerX <= plot.width
                    x: Math.max(3, Math.min(plot.width - width - 3, vfo.centerX + 5))
                    y: 8 * Theme.uiScale
                       + (index === 1 && Math.abs(root.xOf(app.tunedFrequency) - vfo.centerX) < 90 * Theme.uiScale
                          ? 21 * Theme.uiScale : 0)
                    width: channelLabel.implicitWidth + 10; height: 19 * Theme.uiScale; radius: 3
                    color: vfo.selected ? vfo.ink : Theme.bg
                    border.color: vfo.ink
                    Text {
                        id: channelLabel
                        anchors.centerIn: parent
                        text: vfo.channel.name + " · " + vfo.mode
                        color: vfo.selected ? Theme.bg : vfo.ink
                        font.family: Theme.fontMono; font.pixelSize: Theme.smallSize; font.weight: Font.DemiBold
                    }
                }
            }
        }
        Rectangle {
            visible: root.cursorVisible && app.receiveReady
            x: Math.round(tuneArea.mouseX)
            width: 1; height: plot.height
            color: Theme.text; opacity: 0.34
        }
        Repeater {
            model: root.measureMarkers ? [root.markerA,root.markerB] : []
            delegate: Rectangle { required property int index; required property real modelData; visible: isFinite(modelData); x:root.xOf(modelData); width:1; height:plot.height; color:index===0 ? Theme.accent : Theme.warning
                Text { x:3; y:22+index*18; text:"M"+(index+1); color:parent.color; font.bold:true }
            }
        }
        Rectangle {
            visible: root.measureMarkers; anchors.horizontalCenter: parent.horizontalCenter; y:3; color:Theme.surface; radius:4; width:measureText.implicitWidth+12; height:measureText.implicitHeight+6
            Text { id:measureText; anchors.centerIn:parent; color:Theme.text; font.family:Theme.fontMono; text:root.markerTime + (isFinite(root.markerB) ? "Δf " + (root.markerB-root.markerA).toFixed(0) + " Hz    Δ " + (isFinite(root.dbB-root.dbA) ? (root.dbB-root.dbA).toFixed(1)+" dB" : "—") : (isFinite(root.markerA) ? qsTranslate("SDRX", "选择 M2") : qsTranslate("SDRX", "选择 M1"))) }
        }
        Repeater {
            model: root.measureMarkers && app.waterfallPaused ? [root.markerRowA,root.markerRowB] : []
            delegate: Rectangle {
                required property real modelData
                visible: isFinite(modelData); width: plot.width; height: 1; color: Theme.warning
                y: visible ? plot.height*(root.spectrumFraction+(1-root.spectrumFraction)*modelData) : 0
            }
        }
        MouseArea {
            id: tuneArea
            objectName: "spectrumTuneArea"
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            cursorShape: panning ? Qt.ClosedHandCursor : (pressed ? edge !== 0 : hoverHit.edge !== 0)
                         ? Qt.SizeHorCursor : Qt.CrossCursor
            readonly property var hoverHit: root.hitChannel(mouseX, mouseY)
            property int movingMarker: -1
            property bool panning: false
            property bool dragging: false
            property bool outsidePress: false
            property int edge: 0
            property real startX: 0
            property real startOffset: 0
            property real startFrequency: 0
            property real startBandwidth: 0
            property real hzPerPixel: 0
            property real widthScale: 2
            function snap(hz) { return Math.round(hz / app.frequencyStep) * app.frequencyStep }
            onPressed: (mouse) => {
                if (root.measureMarkers && mouse.button===Qt.LeftButton) {
                    const hz=root.hzAt(mouse.x)
                    if (!root.sampled(hz)) { outsidePress=true; return }
                    movingMarker = Math.abs(root.xOf(root.markerA)-mouse.x)<7 ? 0 : Math.abs(root.xOf(root.markerB)-mouse.x)<7 ? 1 : root.markerTarget
                    root.markerPoint(movingMarker,hz,mouse.y)
                    root.markerTarget=1-movingMarker;return
                }
                panning = mouse.button !== Qt.LeftButton
                dragging = false
                edge = 0
                startX = mouse.x
                startOffset = app.viewOffset
                hzPerPixel = root.visibleSpan / Math.max(1, width)
                outsidePress = !root.sampled(root.hzAt(mouse.x))
                if (panning || outsidePress) return
                if (app.scanning) app.scanning = false
                const hit = root.hitChannel(mouse.x, mouse.y)
                if (hit.channel >= 0) {
                    app.activeVfo = hit.channel
                    edge = hit.edge
                } else {
                    app.tuneInWindow(snap(root.hzAt(mouse.x)))
                }
                startFrequency = app.activeFrequency
                startBandwidth = app.activeBandwidth
                const mode = app.demodModes[app.activeMode]
                widthScale = mode === "USB" || mode === "LSB" ? 1 : 2
            }
            onPositionChanged: (mouse) => {
                if (pressed && movingMarker>=0) { const hz=root.hzAt(mouse.x); if (root.sampled(hz)) { root.markerPoint(movingMarker,hz,mouse.y) };return }
                if (!pressed || (!panning && outsidePress)) return
                const movement = mouse.x - startX
                if (Math.abs(movement) < 3 && !dragging) return
                dragging = true
                if (panning) {
                    app.viewOffset = startOffset - movement * hzPerPixel
                } else if (edge !== 0) {
                    app.resizeActivePassband(Math.round((startBandwidth + edge * movement * hzPerPixel * widthScale) / app.bandwidthStepHz) * app.bandwidthStepHz)
                } else {
                    const tunedDelta = Math.round(movement * hzPerPixel / app.frequencyStep) * app.frequencyStep
                    app.tuneInWindow(startFrequency + tunedDelta)
                }
            }
            onReleased: { panning=false; movingMarker=-1 }
            onCanceled: { panning=false; movingMarker=-1 }
            onDoubleClicked: (mouse) => {
                if (root.measureMarkers || mouse.button !== Qt.LeftButton) return
                const hz = root.hzAt(mouse.x)
                if (root.sampled(hz)) app.centerView()
                else if (root.canRetuneOverview && hz >= 1 && hz < 1e10) {
                    if (app.scanning) app.scanning = false
                    app.activeFrequency = Math.max(1, Math.min(9999999999, snap(hz)))
                }
            }
            onWheel: (wheel) => {
                if (wheel.angleDelta.y === 0) return
                if (wheel.modifiers & Qt.ControlModifier) {
                    app.zoomAt(app.zoom * Math.pow(1.25, wheel.angleDelta.y / 120), wheel.x / width)
                } else {
                    if (app.scanning) app.scanning = false
                    const step = app.frequencyStep * ((wheel.modifiers & Qt.ShiftModifier) ? 10 : 1)
                    app.tuneInWindow(app.activeFrequency + (wheel.angleDelta.y > 0 ? step : -step))
                }
                wheel.accepted = true
            }
        }
        Rectangle {
            id: divider
            visible: root.plotMode === 0
            x: 0; y: Math.round(plot.height * root.spectrumFraction) - 3
            width: plot.width; height: 7
            color: dividerMouse.containsMouse || dividerMouse.pressed ? Theme.accentSoft : Theme.border
            Text { anchors.centerIn: parent; text: "···"; color: Theme.textMuted; font.pixelSize: Theme.bodySize; height: 16 }
            MouseArea {
                id: dividerMouse
                anchors.fill: parent
                anchors.topMargin: -3; anchors.bottomMargin: -3
                hoverEnabled: true; cursorShape: Qt.SplitVCursor
                onPositionChanged: (mouse) => {
                    if (pressed) {
                        var point = mapToItem(plot, mouse.x, mouse.y)
                        app.splitFraction = Math.max(app.minSplitFraction, Math.min(app.maxSplitFraction, point.y / plot.height))
                    }
                }
            }
        }
        Rectangle {
            visible: root.cursorVisible && app.receiveReady
            anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 7
            width: cursorLabel.implicitWidth + 14; height: cursorLabel.implicitHeight + 8
            radius: 4; color: Theme.bg; border.color: Theme.border
            Text {
                id: cursorLabel
                anchors.centerIn: parent
                readonly property real hz: root.hzAt(tuneArea.mouseX)
                readonly property var band: root.cursorVisible ? (root.visibleBands.find(e => e.marker && Math.abs(root.xOf(e.start) - tuneArea.mouseX) <= 3)
                    || root.visibleBands.find(e => hz >= Number(e.start) && hz < Number(e.end))) : null
                text: app.formatFrequency(hz) + (band ? " · " + band.name : "") + root.cursorTime(tuneArea.mouseY)
                      + (root.sampled(hz) ? "" : root.canRetuneOverview ? qsTranslate("SDRX", " · 未采样，双击调谐") : qsTranslate("SDRX", " · 未采样"))
                color: Theme.text; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
            }
        }
        Rectangle {
            visible: !app.receiveReady
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(18, (plot.height * (root.plotMode === 2 ? 1 : root.spectrumFraction) - height) / 2)
            width: Math.min(280, plot.width - 28)
            height: 78
            radius: 10
            color: Theme.surface
            border.color: Theme.border
            Column {
                anchors.centerIn: parent
                spacing: 6
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: app.networkSource ? (app.running ? qsTranslate("SDRX", "等待服务器 IQ 数据") : qsTranslate("SDRX", "服务器未连接"))
                          : root.hardwareDisconnected ? qsTranslate("SDRX", "硬件未连接") : app.sourceIndex === 2 ? qsTranslate("SDRX", "设备已就绪") : qsTranslate("SDRX", "接收已停止")
                    color: Theme.text
                    font.pixelSize: Theme.bodySize
                    font.weight: Font.DemiBold
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: app.networkSource ? (app.running ? qsTranslate("SDRX", "正在等待服务器发送 IQ") : qsTranslate("SDRX", "在左侧输入地址，或按 F5 连接"))
                          : root.hardwareDisconnected ? qsTranslate("SDRX", "请在左侧选择接收设备") : qsTranslate("SDRX", "按 F5 或点击启动接收")
                    color: Theme.textMuted
                    font.pixelSize: Theme.smallSize
                }
            }
        }
        Text {
            anchors.left: parent.left; anchors.bottom: parent.bottom; anchors.margins: 10
            visible: app.waterfallPaused
            text: qsTranslate("SDRX", "瀑布已暂停") + " · " + (spectrumItem.reviewIndex > 0
                    ? qsTranslate("SDRX", "历史频谱与峰值") : qsTranslate("SDRX", "实时频谱与峰值"))
            color: Theme.textMuted; font.pixelSize: Theme.smallSize; opacity: 0.85
            Rectangle { anchors.fill: parent; anchors.margins: -4; color: Theme.bg; opacity: 0.9; z: -1; radius: 2 }
        }
    }
    Repeater {
        model: root.plotMode === 2 ? 0 : 5
        delegate: Text {
            required property int index
            x: 3
            y: plot.y + plot.height * root.spectrumFraction * index / 4 - (index === 0 ? 0 : height / 2)
            width: 38 * Theme.uiScale; horizontalAlignment: Text.AlignRight
            text: (app.dbMax - (app.dbMax - app.dbMin) * index / 4 + root.powerOffset).toFixed(0)
            color: Theme.textMuted; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize
        }
    }
    Text {
        visible: root.plotMode !== 2
        x: 8; y: root.plotMode === 1 ? plot.y - height - 2 : plot.y + plot.height * root.spectrumFraction + 14
        text: root.calibrated ? "dBm*" : "dBFS"
        color: Theme.textMuted; font.pixelSize: Theme.smallSize
        HoverHandler { id: axisHover }
        ToolTip.visible: axisHover.hovered && root.calibrated
        ToolTip.text: qsTranslate("SDRX", "显示已加外部校准偏移；需在设置中按设备、增益与频段校准。")
        ToolTip.delay: 500
    }
    Repeater {
        model: root.plotMode === 1 ? 0 : 5
        delegate: Text {
            required property int index
            x: plot.x + plot.width + 7
            y: plot.y + plot.height * root.spectrumFraction + (plot.height * (1 - root.spectrumFraction)) * index / 4 - height / 2
            text: index === 0 ? (app.waterfallPaused ? qsTranslate("SDRX","暂停点") : qsTranslate("SDRX", "现在"))
                              : root.ageLabel(index / 4, 1)
            color: Theme.textMuted; font.family: Theme.fontMono; renderType: Text.NativeRendering; font.pixelSize: Theme.smallSize
        }
    }
    Rectangle {
        objectName: "frequencyRuler"
        x: plot.x; y: root.height - root.axisHeight; width: plot.width; height: root.axisHeight; color: Theme.surface
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top; anchors.topMargin: 34 * Theme.uiScale
            visible: app.receiveReady && app.fftSize >= 262144 && spectrumItem.frameSize !== app.fftSize
            text: qsTranslate("SDRX", "正在采集首帧 FFT · 约 %1 秒").arg((app.fftSize / app.sampleRate).toFixed(2))
            color: Theme.textMuted; font.pixelSize: Theme.smallSize
        }
        FontMetrics { id: tickFont; font.family: Theme.fontMono; font.pixelSize: Theme.smallSize }
        Repeater {
            model: {
                const width = plot.width
                const gap = 6 * Theme.uiScale
                if (width <= 0 || root.visibleSpan <= 0) return []
                for (const count of [9, 5, 3, 2, 1]) {
                    if (count > root.maxAxisTicks) continue
                    const intervals = Math.max(1, count - 1)
                    const decimals = Math.max(3, Math.min(6, Math.ceil(Math.log10(1e6 * intervals / root.visibleSpan))))
                    const labels = []
                    let nextLeft = 0
                    for (let i = 0; i < count; ++i) {
                        const position = count === 1 ? 0.5 : i / intervals
                        const mhz = (root.viewCenter + (position - 0.5) * root.visibleSpan) / 1e6
                        const text = mhz.toFixed(decimals)
                        const labelWidth = Math.ceil(tickFont.advanceWidth(text))
                        const left = Math.max(0, Math.min(width - labelWidth, width * position - labelWidth / 2))
                        if (labelWidth > width || left < nextLeft) break
                        labels.push({left, text})
                        nextLeft = left + labelWidth + gap
                    }
                    if (labels.length === count) return labels
                }
                return []
            }
            delegate: Text {
                required property var modelData
                objectName: "frequencyTick"
                x: modelData.left
                anchors.verticalCenter: parent.verticalCenter
                text: modelData.text
                color: Theme.textMuted; font: tickFont.font; renderType: Text.NativeRendering
            }
        }
    }
    Text { anchors.left: parent.left; anchors.bottom: parent.bottom; anchors.margins: 8; text: "MHz"; color: Theme.textMuted; font.pixelSize: Theme.smallSize }
}
