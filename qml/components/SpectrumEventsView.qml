import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "spectrumEventsView"
    spacing: 9
    readonly property var monitor: app.spectrumMonitor
    readonly property var counters: monitor.stats
    readonly property var rows: historyMode ? monitor.history : monitor.activeEvents
    property bool historyMode: false
    property string message: ""
    property bool invalidFilter: false
    signal planRequested(var target)
    function query() {
        message = ""
        invalidFilter = false
        let center = app.centerFrequency, span = filter.currentIndex === 1 ? app.sampleRate : 0
        if (filter.currentIndex === 2) {
            const lo = Number(startHz.text), hi = Number(endHz.text)
            if (!startHz.text.trim() || !endHz.text.trim() || !(lo >= 0 && hi > lo && hi <= 1e10)) {
                message = qsTranslate("SDRX","请按升序输入频率范围，单位 Hz。")
                invalidFilter = true
                return
            }
            center = (lo+hi)/2
            span = hi-lo
        }
        if (age.currentIndex === 5) {
            if (!monitor.searchUtc(center,span,startTime.text,endTime.text)) {
                message = qsTranslate("SDRX","请检查 UTC 日期和先后顺序，可用 YYYY-MM-DD 或 YYYY-MM-DD hh:mm:ss。")
                invalidFilter = true
                return
            }
        } else monitor.search(center,span,[0,1,24,168,720][age.currentIndex])
        list.currentIndex = -1
    }
    onVisibleChanged: if (visible && historyMode && !rows.length) query()
    component Note: Text {
        color: Theme.textMuted
        font.family: Theme.fontSans
        font.pixelSize: Theme.bodySize
        wrapMode: Text.Wrap
    }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        defaultSuffix: "csv"
        nameFilters: ["CSV (*.csv)"]
        onAccepted: root.message = root.monitor.exportCsv(selectedFile) ? qsTranslate("SDRX","已保存事件")
            : qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    Flow {
        Layout.fillWidth: true
        spacing: 10
        enabled: !root.monitor.enabled
        RowLayout {
            Note { text: qsTranslate("SDRX","每侧参考") }
            NumberField { id: train; from: 4; to: 128; value: 20 }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","保护单元") }
            NumberField { id: guard; from: 0; to: 64; value: 4 }
        }
        RowLayout {
            Note { text: "Pfa" }
            SelectField { id: probability; model: ["1e-3","1e-4","1e-5","1e-6","1e-7","1e-8"]; currentIndex: 2 }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","最少命中") }
            NumberField { id: hits; from: 1; to: 30; value: 2 }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","保持 ms") }
            NumberField { id: hold; from: 0; to: 10000; value: 250; stepSize: 50 }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        FlatButton {
            objectName: "spectrumEventSwitch"
            primary: true
            compact: true
            enabled: app.receiveReady || root.monitor.enabled
            label: root.monitor.enabled ? qsTranslate("SDRX","停止监测") : qsTranslate("SDRX","开始监测")
            onClicked: {
                if (root.monitor.enabled) root.monitor.stop()
                else root.monitor.start(train.value,guard.value,probability.currentIndex+3,hits.value,hold.value)
            }
        }
        Note {
            Layout.fillWidth: true
            text: qsTranslate("SDRX","已分析 %1 窗 · 跳过 %2 窗 · 丢弃 %3 项 · 待保存 %4 项")
                .arg(root.counters.windows || 0).arg(root.counters.excluded || 0)
                .arg(root.counters.dropped || 0).arg(root.counters.pending || 0)
        }
    }
    Flow {
        Layout.fillWidth: true
        spacing: 6
        FlatButton {
            compact: true; checked: !root.historyMode
            label: qsTranslate("SDRX","当前") + "  " + root.monitor.activeEvents.length
            onClicked: root.historyMode=false
        }
        FlatButton {
            compact: true; checked: root.historyMode
            label: qsTranslate("SDRX","历史") + "  " + root.monitor.history.length
            onClicked: { root.historyMode=true; root.query() }
        }
        SelectField {
            id: age; visible: root.historyMode
            model: [qsTranslate("SDRX","全部时间"),"1 h","24 h","7 d","30 d",qsTranslate("SDRX","指定时间段")]
            onActivated: if (currentIndex !== 5) root.query()
        }
        SelectField {
            id: filter; visible: root.historyMode
            model: [qsTranslate("SDRX","全部频率"),qsTranslate("SDRX","当前频段"),qsTranslate("SDRX","指定频段")]
            onActivated: if (currentIndex !== 2) root.query()
        }
        FlatButton {
            visible: root.historyMode; label: qsTranslate("SDRX","查询")
            compact: true; enabled: !root.monitor.busy; onClicked: root.query()
        }
        FlatButton {
            visible: root.historyMode; label: qsTranslate("SDRX","本页 CSV"); compact: true
            enabled: root.rows.length>0 && !root.monitor.busy && !root.invalidFilter
            onClicked: save.open()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: root.historyMode && age.currentIndex === 5
        Note { text: "UTC" }
        InputField { id: startTime; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX","起始 · 含"); onAccepted: root.query() }
        InputField { id: endTime; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX","截止 · 不含"); onAccepted: root.query() }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: root.historyMode && filter.currentIndex === 2
        Note { text: "Hz" }
        InputField { id: startHz; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX","下限 · Hz"); onAccepted: root.query() }
        InputField { id: endHz; Layout.fillWidth: true; placeholderText: qsTranslate("SDRX","上限 · Hz"); onAccepted: root.query() }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: root.historyMode
        FlatButton {
            objectName: "eventsNewer"; compact: true
            label: qsTranslate("SDRX","较新记录")
            enabled: root.monitor.page>1 && !root.monitor.busy
            onClicked: root.monitor.navigate(false)
        }
        Note { text: qsTranslate("SDRX","第 %1 页").arg(root.monitor.page) }
        FlatButton {
            objectName: "eventsOlder"; compact: true
            label: qsTranslate("SDRX","更早记录")
            enabled: root.monitor.more && !root.monitor.busy
            onClicked: root.monitor.navigate(true)
        }
        Note { Layout.fillWidth: true; text: qsTranslate("SDRX","本页时间线 · 点击信号查看记录") }
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 150*Theme.uiScale
        visible: root.historyMode && root.rows.length>0
        color: Theme.bg; border.color: Theme.border; radius: 5
        Canvas {
            id: timeline
            anchors.fill: parent; anchors.margins: 6
            property var samples: root.historyMode ? root.rows : []
            property int selected: list.currentIndex
            property var segments: []
            onSamplesChanged: requestPaint()
            onSelectedChanged: requestPaint()
            onVisibleChanged: if (visible) requestPaint()
            onPaint: {
                const c=getContext("2d")
                c.clearRect(0,0,width,height)
                const points=[]
                if (!samples.length) { segments=[]; return }
                const first=samples[samples.length-1].timeMs
                let last=first+1, low=Infinity, high=-Infinity
                for (const e of samples) {
                    last=Math.max(last,e.timeMs+e.duration*1000)
                    low=Math.min(low,e.frequency-e.width/2)
                    high=Math.max(high,e.frequency+e.width/2)
                }
                const x0=109*Theme.uiScale, w=width-x0-6, h=height-40*Theme.uiScale, y0=10*Theme.uiScale
                if (w<=0 || h<=0) return
                c.font=Theme.smallSize+"px '"+Theme.fontMono+"'"
                c.strokeStyle=Theme.border.toString(); c.fillStyle=Theme.textMuted.toString()
                c.lineWidth=1; c.textAlign="right"
                for (let i=0;i<=2;i++) {
                    const y=y0+h*i/2
                    c.beginPath(); c.moveTo(x0,y); c.lineTo(x0+w,y); c.stroke()
                    c.fillText(Math.round(high-i*(high-low)/2)+" Hz",x0-8,y+4)
                }
                const t=last-first
                c.textAlign="left"; c.fillText(samples[samples.length-1].utc+" UTC",x0,height-4)
                c.textAlign="right"; c.fillText("+"+(t/1000).toFixed(3)+" s",x0+w,height-4)
                for (let i=0;i<samples.length;i++) {
                    const e=samples[i], x=x0+w*(e.timeMs-first)/t
                    const y=y0+h*(high-e.frequency)/Math.max(.001,high-low)
                    const end=Math.min(x0+w, x+Math.max(3,w*1000*e.duration/t))
                    points.push({x:x,y:y,end:end})
                    c.strokeStyle=Theme.accent.toString()
                    c.globalAlpha=Math.min(.96,Math.max(.35,e.snr/30))
                    c.lineWidth=3; c.beginPath(); c.moveTo(x,y); c.lineTo(end,y); c.stroke()
                }
                c.globalAlpha=1
                if (selected>=0 && selected<points.length) {
                    const p=points[selected]
                    c.lineWidth=5; c.strokeStyle=Theme.warning.toString()
                    c.beginPath(); c.moveTo(p.x,p.y); c.lineTo(p.end,p.y); c.stroke()
                }
                segments=points
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: mouse => {
                    let pos=-1, best=14*Theme.uiScale
                    for (let i=0;i<timeline.segments.length;i++) {
                        const p=timeline.segments[i]
                        const d=Math.hypot(Math.max(0,p.x-mouse.x,mouse.x-p.end),mouse.y-p.y)
                        if (d<best) { pos=i; best=d }
                    }
                    if (pos>=0) { list.currentIndex=pos; list.positionViewAtIndex(pos,ListView.Contain) }
                }
            }
        }
    }
    ListView {
        id: list
        Layout.fillWidth: true
        Layout.preferredHeight: 278*Theme.uiScale
        clip: true
        spacing: 4
        model: root.rows
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            required property var modelData
            required property int index
            id: entry
            color: root.historyMode && ListView.isCurrentItem ? Theme.accentSoft : index%2 ? Theme.surfaceAlt : Theme.bg
            TapHandler { onTapped: list.currentIndex=entry.index }
            width: list.width-14
            height: contents.implicitHeight+14
            radius: 5
            ColumnLayout {
                id: contents
                anchors.centerIn: parent
                width: parent.width-16
                spacing: 3
                RowLayout {
                    Layout.fillWidth: true
                    Note { text: app.formatFrequency(entry.modelData.frequency); color: Theme.accent; font.family: Theme.fontMono }
                    Note { text: entry.modelData.peak.toFixed(1)+" dBFS   ·   SNR "+entry.modelData.snr.toFixed(1)+" dB"; Layout.fillWidth: true }
                    Note { text: entry.modelData.utc+" UTC"; font.pixelSize: Theme.smallSize }
                    FlatButton {
                        objectName: "cfarPlan" + entry.index
                        compact: true
                        label: qsTranslate("SDRX","创建任务")
                        onClicked: {
                            const target = root.monitor.observation(entry.modelData.eventKey)
                            if (target.hz) root.planRequested(target)
                        }
                    }
                }
                Note {
                    Layout.fillWidth: true; font.pixelSize: Theme.smallSize
                    text: qsTranslate("SDRX","带宽 %1 Hz · 跨时 %2 s · 覆盖 %3 s · 命中 %4 窗")
                        .arg(entry.modelData.width.toFixed(1)).arg(entry.modelData.duration.toFixed(3))
                        .arg(entry.modelData.observed.toFixed(3)).arg(entry.modelData.hits)
                        +(root.historyMode && !entry.modelData.ended ? "   ·   "+qsTranslate("SDRX","快照") : "")
                }
            }
        }
        Note {
            anchors.centerIn: parent
            visible: !list.count
            text: root.historyMode ? qsTranslate("SDRX","没有匹配的历史事件") : qsTranslate("SDRX","暂无达到门限的信号")
        }
    }
    Note {
        Layout.fillWidth: true
        visible: text.length>0
        text: root.monitor.error || root.message
        color: root.monitor.error || root.invalidFilter ? Theme.danger : Theme.accent
    }
    Note {
        Layout.fillWidth: true
        text: qsTranslate("SDRX","CA-CFAR 逐窗估计局部噪声，Pfa 为理论单元虚警率。关闭窗口后继续监测，停收时结束。按首次发现时间查询本机历史，每页 250 条。时间线横轴为经过时间，纵轴为峰值频率，线长为事件跨度。")
    }
}
