// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "ofdmView"
    spacing: 9
    readonly property var f: visible && app.probeFrame.ofdm ? app.probeFrame : ({})
    readonly property bool locked: !!f.useful
    readonly property var sizes: [0,32,64,128,256,512,1024,2048,4096]
    readonly property var divisors: [0,4,8,16,32]
    readonly property bool valid: !n.currentIndex || !cp.currentIndex || sizes[n.currentIndex] >= 4*divisors[cp.currentIndex]
    property string status: ""
    property bool accepted: true
    property bool edited: false
    signal clockRequested(real rate)
    property var pinned: null
    readonly property int candidate: Math.round(cursor.reading.alpha || 0)
    onFChanged: if (!f.hold || !f.rate) pinned=null
    readonly property bool tracked: root.valid && root.accepted && !root.edited && root.f.tracking===4
    readonly property var s: root.valid && root.f.scf ? root.f.scf : ({})
    readonly property var bin: root.f.useful && root.accepted && !root.edited && section.currentIndex===1 ? app.ofdmCarrier(carrier.value) : ({})
    onBinChanged: if (constellation.available) constellation.requestPaint()
    function update() {
        status = ""
        pinned=null
        edited=false
        accepted=valid && app.configureOfdm(sizes[n.currentIndex],divisors[cp.currentIndex],follow.checked ? -1 : lag.value,{
            modulation: modulation.currentIndex, searchBins: search.value, pilots: pilots.text, polarity: signs.text,
            scfBins: Number(resolution.currentText), scfZoom: [1,4,16,0][zoom.currentIndex],
            scfFocus: zoom.currentIndex===3 ? focusHz.value : 0
        })
    }
    component Note: Text {
        font.family: Theme.fontSans; font.pixelSize: Theme.bodySize; color: Theme.textMuted; wrapMode: Text.Wrap
    }
    FileDialog {
        id: save
        fileMode: FileDialog.SaveFile
        nameFilters: ["CSV (*.csv)"]; defaultSuffix: "csv"
        property bool map: false
        onAccepted: root.status = (map ? app.exportScf(selectedFile) : app.exportInstrument(selectedFile)) ? qsTranslate("SDRX","已导出分析结果") :
            qsTranslate("SDRX","无法写入，请选择新的文件名")
    }
    RowLayout {
        Layout.fillWidth: true
        SelectField {
            id: section; objectName: "ofdmSection"
            model: [qsTranslate("SDRX","同步与循环相关"),qsTranslate("SDRX","子载波与导频"),qsTranslate("SDRX","二维循环谱 · SCF")]
        }
        Note { text: root.status; color: Theme.accent; Layout.fillWidth: true }
    }
    Flow {
        Layout.fillWidth: true; spacing: 10
        RowLayout {
            Note { text: "FFT" }
            SelectField {
                id: n; implicitWidth: 110*Theme.uiScale
                model: root.sizes.map(v => v ? "" + v : qsTranslate("SDRX","自动"))
                onActivated: root.update()
            }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX","循环前缀") }
            SelectField {
                id: cp; implicitWidth: 110*Theme.uiScale
                model: root.divisors.map(v => v ? "1/" + v : qsTranslate("SDRX","自动"))
                onActivated: root.update()
            }
        }
        FlatButton {
            compact: true; enabled: checked || (root.valid && !!root.f.rate); checked: !!root.f.hold
            label: checked ? qsTranslate("SDRX","继续") : qsTranslate("SDRX","冻结")
            onClicked: app.holdInstrument(!root.f.hold)
        }
        FlatButton {
            compact: true; enabled: root.valid && root.accepted && !root.edited && !!root.f.rate && (section.currentIndex!==2 || !!root.s.bins); label: section.currentIndex===2 ? "SCF CSV" : "CSV"
            onClicked: { app.holdInstrument(true); save.map=section.currentIndex===2; save.open() }
        }
    }
    Note {
        Layout.fillWidth: true
        color: root.locked && root.valid && root.accepted && !root.edited ? Theme.accent : Theme.warning
        text: !root.valid ? qsTranslate("SDRX","循环前缀至少需要 4 个样本") :
            !root.accepted || root.edited ? qsTranslate("SDRX","请检查并应用子载波与导频设置") :
            !root.f.rate ? qsTranslate("SDRX","等待 32768 个连续的滤波后中频样本") :
            !root.locked ? qsTranslate("SDRX","未发现稳定的循环前缀，仍可观察循环相关和二维循环谱。") :
            qsTranslate("SDRX","FFT %1   ·   CP %2   ·   %3 个完整符号   ·   相关系数 %4")
                .arg(root.f.useful).arg(root.f.prefix).arg(root.f.symbols).arg(root.f.correlation.toFixed(4))
    }
    Note {
        visible: root.locked && root.valid && root.accepted && !root.edited
        Layout.fillWidth: true; color: Theme.text
        text: visible ? qsTranslate("SDRX","子载波间隔 %1 Hz   ·   符号率 %2 Bd   ·   分数频偏 %3 Hz   ·   PAPR %4 dB")
            .arg(root.f.spacing.toFixed(3)).arg(root.f.symbolRate.toFixed(3)).arg(root.f.offset.toFixed(3)).arg(root.f.papr.toFixed(1)) : ""
    }
    ColumnLayout {
        visible: section.currentIndex===0 && root.accepted && !root.edited
        Layout.fillWidth: true
        spacing: 9
        ProbePlot {
            visible: root.locked && root.valid
            Layout.fillWidth: true; Layout.preferredHeight: 195*Theme.uiScale
            frame: root.f.carriers || ({})
            floorDb: -135
        }
        Note {
            visible: root.locked && root.valid
            Layout.fillWidth: true
            text: qsTranslate("SDRX","子载波功率已校正分数频偏。要测量整数偏移与信道响应，请在子载波页填写导频。")
        }
        Flow {
            Layout.fillWidth: true; spacing: 12
            CheckBox {
                id: follow; checked: true
                text: qsTranslate("SDRX","时延跟随 FFT 长度")
                onClicked: root.update()
            }
            RowLayout {
                Note { text: qsTranslate("SDRX","时延 · 样本") }
                NumberField {
                    id: lag; from: 0; to: 4096; enabled: !follow.checked; implicitWidth: 125*Theme.uiScale
                    value: follow.checked ? root.f.lag || 0 : 0
                    onValueModified: root.update()
                }
            }
        }
        Note {
            Layout.fillWidth: true; color: Theme.text
            text: qsTranslate("SDRX","归一化循环相关谱") + (root.valid && root.f.cycleHz > 0 && root.f.cycleDb > -150 ?
                "    ·    " + root.f.cycleHz.toFixed(2) + " Hz    ·    " + root.f.cycleDb.toFixed(1) + " dB" : "")
        }
        ProbePlot {
            Layout.fillWidth: true; Layout.preferredHeight: 180*Theme.uiScale
            frame: root.valid ? root.f.cyclic || ({}) : ({})
            floorDb: -95; unit: "dB"
        }
        Note {
            Layout.fillWidth: true
            text: qsTranslate("SDRX","对延迟共轭乘积去均值并加 Hann 窗，取正负循环频率中较强的一侧。时延为 0 时分析功率周期。单个峰不能确定调制方式。")
        }
    }
    ColumnLayout {
        visible: section.currentIndex===1
        Layout.fillWidth: true
        spacing: 9
        Flow {
            Layout.fillWidth: true
            spacing: 10
            SelectField {
                id: modulation; objectName: "ofdmModulation"
                model: [qsTranslate("SDRX","仅观察"),"BPSK","QPSK","8PSK","16QAM","64QAM","256QAM","1024QAM","16APSK"]
                onActivated: root.update()
            }
            RowLayout {
                visible: modulation.currentIndex!==0
                Note { text: qsTranslate("SDRX","整数搜索 ±") }
                NumberField {
                    id: search; from: 0; to: 64; value: 8; implicitWidth: 104*Theme.uiScale
                    onValueModified: root.update()
                }
            }
            RowLayout {
                Note { text: qsTranslate("SDRX","子载波编号") }
                NumberField {
                    id: carrier; objectName: "ofdmBin"
                    from: -Math.floor((root.f.useful||4096)/2); to: -from-1
                    value: 1; implicitWidth: 130*Theme.uiScale
                }
            }
        }
        RowLayout {
            visible: modulation.currentIndex!==0
            Layout.fillWidth: true
            Note { text: qsTranslate("SDRX","固定导频") }
            InputField {
                id: pilots; objectName: "ofdmPilots"
                Layout.fillWidth: true; maximumLength: 2048
                font.family: Theme.fontMono
                placeholderText: "-21:1,-7:1,7:1,21:-1"
                onTextEdited: root.edited=true
                onAccepted: root.update()
            }
            Note { text: qsTranslate("SDRX","极性") }
            InputField {
                id: signs; objectName: "ofdmPolarity"
                Layout.preferredWidth: 120*Theme.uiScale
                maximumLength: 1024; placeholderText: "++-+…"
                font.family: Theme.fontMono
                onTextEdited: root.edited=true
                onAccepted: root.update()
            }
            FlatButton { label: qsTranslate("SDRX","应用"); compact: true; onClicked: root.update() }
        }
        Note {
            visible: modulation.currentIndex!==0
            Layout.fillWidth: true
            text: qsTranslate("SDRX","导频格式为 编号:I:Q，逗号分隔，默认值为 1、0。极性可留空，或从首个完整符号开始填写重复的 + 和 -。")
        }
        Note {
            Layout.fillWidth: true
            color: root.tracked ? Theme.accent : Theme.warning
            text: root.edited ? qsTranslate("SDRX","导频已修改，请应用后再测量。") :
                  !root.accepted ? qsTranslate("SDRX","请填写 2 至 64 个不重复的带内导频。极性仅限 + 和 -。") :
                  !root.locked ? qsTranslate("SDRX","需要稳定的循环前缀才能显示子载波。") :
                  root.f.tracking===4 ? qsTranslate("SDRX","整数频偏 %1 格   ·   总频偏 %2 Hz   ·   导频得分 %3   ·   %4 路数据   ·   EVM %5")
                    .arg(root.f.integer).arg(root.f.totalHz.toFixed(2)).arg(root.f.pilotScore.toFixed(3))
                    .arg(root.f.dataCount).arg(root.f.evm===undefined ? "—" : root.f.evm.toFixed(2)+"%")
                  : [qsTranslate("SDRX","仅校正分数频偏，星座保留未知信道和相位。"),qsTranslate("SDRX","需要至少 6 个完整符号及带内导频。"),
                     qsTranslate("SDRX","导频相关不足，保留原始网格。"),qsTranslate("SDRX","整数频偏有多个候选，保留原始网格。")][root.f.tracking||0] || ""
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 15
            visible: root.locked && root.accepted && !root.edited
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredWidth: 294*Theme.uiScale
                Layout.preferredHeight: 222*Theme.uiScale
                color: Theme.bg; radius: 6; border.color: Theme.border
                Canvas {
                    id: constellation
                    anchors.fill: parent; anchors.margins: 6
                    onPaint: {
                        const c=getContext("2d"), p=root.bin, w=width/2, h=height/2
                        c.clearRect(0,0,width,height)
                        c.strokeStyle=Theme.border.toString()
                        c.beginPath()
                        c.moveTo(0,h); c.lineTo(width,h); c.moveTo(w,0); c.lineTo(w,height); c.stroke()
                        c.font=Math.max(12,Theme.smallSize)+"px '"+Theme.fontMono+"'"
                        c.fillStyle=Theme.textMuted.toString(); c.fillText("Q",w+5,12); c.fillText("I",width-10,h-5)
                        if (!p.points) return
                        const scale=Math.min(w,h)/p.scale
                        c.strokeStyle="#539be9"
                        c.beginPath()
                        const n=p.reference.length>128 ? 1.5 : 4
                        for (let i=0;i<p.reference.length;i+=2) {
                            const x=w+p.reference[i]*scale, y=h-p.reference[i+1]*scale
                            c.moveTo(x-n,y); c.lineTo(x+n,y); c.moveTo(x,y-n); c.lineTo(x,y+n)
                        }
                        c.stroke()
                        c.fillStyle=Theme.accent.toString()
                        for (let i=0;i<p.points.length;i+=2) c.fillRect(w+scale*p.points[i]-1.4,h-scale*p.points[i+1]-1.4,2.8,2.8)
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 10
                Note {
                    Layout.fillWidth: true; color: Theme.text
                    text: !root.bin.points ? "—" : root.bin.corrected ? qsTranslate("SDRX","均衡后星座") : qsTranslate("SDRX","原始星座")
                }
                Note {
                    Layout.fillWidth: true
                    text: root.bin.points ? "k = "+root.bin.bin+"   ·   "+(root.bin.bin*root.f.spacing).toFixed(1)+" Hz    "+
                        ([qsTranslate("SDRX","导频范围外"),qsTranslate("SDRX","空载波"),qsTranslate("SDRX","导频"),qsTranslate("SDRX","数据")][root.bin.kind]||"") : ""
                }
                Note { text: root.bin.points ? qsTranslate("SDRX","接收功率 %1 dBFS").arg(root.bin.level.toFixed(2)) : "" }
                Note { visible: root.bin.gain!==undefined; text: visible ? "H(k)   "+root.bin.gain.toFixed(2)+" dB   ∠ "+root.bin.phase.toFixed(1)+"°" : "" }
                Note {
                    color: Theme.accent; font.pixelSize: Theme.headingSize
                    text: root.bin.evm===undefined ? "EVM   —" : "EVM   "+root.bin.evm.toFixed(3)+"%"
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: root.tracked
            Note { text: trace.currentIndex===3 ? qsTranslate("SDRX","逐符号公共相位") : qsTranslate("SDRX","单击频点选择子载波"); Layout.fillWidth: true }
            SelectField {
                id: trace
                model: [qsTranslate("SDRX","逐载波 EVM"),qsTranslate("SDRX","信道幅度"),qsTranslate("SDRX","信道相位"),qsTranslate("SDRX","公共相位")]
            }
        }
        MeasurementTrace {
            visible: root.tracked
            Layout.fillWidth: true
            Layout.preferredHeight: 150*Theme.uiScale
            marker: trace.currentIndex===3 ? NaN : carrier.value
            dots: trace.currentIndex===0
            positive: dots
            wrapPhase: trace.currentIndex>=2
            xUnit: trace.currentIndex===3 ? "#" : "bin"
            yUnit: ["%","dB","°","°"][trace.currentIndex] || "%"
            samples: {
                const a=[], mode=trace.currentIndex, p=root.f.profile
                if (!p || !visible) return a
                if (mode===3) {
                    for (let i=0;i<root.f.phases.length;++i) a.push(i,root.f.phases[i])
                } else for (let j=0;j<p.length;j+=5) a.push(p[j],mode===0 && p[j+1]<0 ? null : p[j+1+mode])
                return a
            }
            onSelected: value => { if (trace.currentIndex!==3) carrier.value=Math.round(value) }
        }
    }
    ColumnLayout {
        visible: section.currentIndex===2
        Layout.fillWidth: true
        spacing: 10
        Flow {
            Layout.fillWidth: true; spacing: 10
            SelectField {
                id: mapScale; objectName: "scfMetric"
                model: [qsTranslate("SDRX","谱相关密度"),qsTranslate("SDRX","幅值平方相干度")]
            }
            RowLayout {
                Note { text: zoom.currentIndex===3 ? qsTranslate("SDRX","频点数") : qsTranslate("SDRX","窗长") }
                SelectField {
                    id: resolution
                    model: ["64","128","256","512"]; currentIndex: 1
                    onActivated: root.update()
                }
            }
            RowLayout {
                Note { text: qsTranslate("SDRX","循环频率范围") }
                SelectField {
                    id: zoom; objectName: "scfRange"
                    model: ["Fs","Fs / 4","Fs / 16",qsTranslate("SDRX","精查 α")]; currentIndex: 1
                    onActivated: {
                        if (currentIndex===3) focusHz.value=Math.round(root.pinned ? root.candidate : root.f.cycleHz || root.candidate)
                        root.update()
                    }
                }
            }
            RowLayout {
                visible: zoom.currentIndex===3
                Note { text: qsTranslate("SDRX","中心 α · Hz") }
                NumberField {
                    id: focusHz; objectName: "scfFocusHz"
                    from: 0; to: 1000000000; value: 0; implicitWidth: 142*Theme.uiScale
                    onValueModified: root.update()
                }
            }
        }
        Note {
            Layout.fillWidth: true
            text: root.s.averages ? qsTranslate("SDRX","整窗 Hann   ·   频域平滑 %1 点   ·   Δf %2 Hz   ·   Δα %3 Hz")
                .arg(root.s.averages).arg(root.s.step.toFixed(2)).arg(root.s.alphaStep.toFixed(4)) :
                root.s.bins ? qsTranslate("SDRX","%1 个 Hann 窗   ·   RBW %2 Hz   ·   Δf %3 Hz   ·   Δα %4 Hz")
                .arg(root.s.frames).arg(root.s.rbw.toFixed(2)).arg(root.s.step.toFixed(2)).arg(root.s.alphaStep.toFixed(2))
                : qsTranslate("SDRX","等待连续样本生成二维循环谱")
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 324*Theme.uiScale
            color: Theme.bg; border.color: Theme.border; radius: 6
            Item {
                id: imageArea
                anchors { fill: parent; leftMargin: 78*Theme.uiScale; rightMargin: 18; topMargin: 24; bottomMargin: 32 }
                visible: !!root.s.bins
                ScfPlot {
                    objectName: "scfHeatmap"
                    anchors.fill: parent
                    surface: root.s
                    layerName: mapScale.currentIndex===0 ? "density" : "coherence"
                }
                Repeater {
                    model: 5
                    delegate: Note {
                        required property int index
                        x: -width-9
                        y: (1-index/4)*imageArea.height-height/2
                        text: (((root.s.firstAlpha||0)+(root.s.alphaStep||0)*Math.round(((root.s.bins||1)-1)*index/4))/1000)
                            .toFixed(root.s.averages ? 4 : 2)
                        font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
                    }
                }
                Repeater {
                    model: 5
                    delegate: Note {
                        required property int index
                        x: index*imageArea.width/4 - (index===4 ? width : index ? width/2 : 0)
                        y: imageArea.height+6
                        text: ((root.f.rate||0)*(index/4-.5)/1000).toFixed(1)+(index===4 ? " kHz" : "")
                        font.family: Theme.fontMono; font.pixelSize: Theme.smallSize
                    }
                }
                Note { x: -64*Theme.uiScale; y: -21; text: "α · kHz"; font.pixelSize: Theme.smallSize }
                Note { anchors.horizontalCenter: parent.horizontalCenter; y: -21; text: qsTranslate("SDRX","基带频率 f"); font.pixelSize: Theme.smallSize }
                Rectangle {
                    visible: cursor.containsMouse || !!root.pinned
                    x: cursor.containsMouse ? cursor.mouseX : root.pinned ? (root.pinned.col+.5)*parent.width/root.s.bins : 0
                    width: 1; height: parent.height; color: "#cef3ff"; opacity: 0.76
                }
                Rectangle {
                    visible: cursor.containsMouse || !!root.pinned
                    y: cursor.containsMouse ? cursor.mouseY : root.pinned ? (1-(root.pinned.row+.5)/root.s.bins)*parent.height : 0
                    height: 1; width: parent.width; color: "#cef3ff"; opacity: 0.76
                }
                MouseArea {
                    id: cursor; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.CrossCursor
                    onClicked: {
                        if (reading.f===undefined) return
                        root.pinned={ col: cell.col, row: cell.row }
                        app.holdInstrument(true)
                    }
                    readonly property var cell: {
                        const n=root.s.bins, peak=root.s.peak
                        if (n && !containsMouse && root.pinned) return root.pinned
                        if (!n || (!containsMouse && peak<0)) return ({})
                        const col=containsMouse ? Math.min(n-1,Math.floor(mouseX*n/width)) : peak%n
                        const row=containsMouse ? Math.max(0,n-1-Math.floor(mouseY*n/height)) : Math.floor(peak/n)
                        return { col: col, row: row }
                    }
                    readonly property var reading: cell.row===undefined ? ({}) : app.inspectScf(cell.col,cell.row)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !!root.s.bins
            Note { text: mapScale.currentIndex===0 ? ((root.s.maxDb||0)-50)+" dBFS/Hz" : "MSC   −40 dB" }
            ScfPlot { Layout.fillWidth: true; Layout.preferredHeight: 9; surface: root.s; layerName: "legend" }
            Note { text: mapScale.currentIndex===0 ? (root.s.maxDb||0)+" dBFS/Hz" : "0 dB" }
        }
        Note {
            Layout.fillWidth: true
            font.family: Theme.fontMono; color: Theme.accent
            text: {
                const p=cursor.reading
                if (p.f===undefined) return "—"
                return (cursor.containsMouse ? "" : (root.pinned ? qsTranslate("SDRX","已选频点") : qsTranslate("SDRX","非零 α 峰值"))+"   ")+
                    "f "+p.f.toFixed(1)+" Hz   ·   α "+p.alpha.toFixed(root.s.averages ? 3 : 1)+" Hz   ·   "+p.db.toFixed(2)+
                    " dBFS/Hz   ·   MSC "+(p.msc===undefined ? "—" : p.msc.toFixed(4))
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Note {
                Layout.fillWidth: true
                text: qsTranslate("SDRX","单击冻结并选点。α = 0 为双边功率谱密度。循环峰可能是谐波，需用星座验证符号率。")
            }
            FlatButton {
                objectName: "scfTryClock"
                compact: true
                label: qsTranslate("SDRX","VSA 试算 %1 Bd").arg(root.candidate || "—")
                enabled: root.candidate>0 && root.candidate<=Math.min(10000000,root.f.rate/2) &&
                         root.candidate*root.f.samples>=69*root.f.rate
                onClicked: {
                    const rate=root.candidate
                    app.holdInstrument(true)
                    root.clockRequested(rate)
                }
            }
            SelectField {
                id: slice; objectName: "scfSlice"
                model: [qsTranslate("SDRX","关闭截面"),qsTranslate("SDRX","固定 α 看频率"),qsTranslate("SDRX","固定 f 看循环频率")]
            }
        }
        MeasurementTrace {
            visible: slice.currentIndex>0 && !!root.s.bins
            Layout.fillWidth: true
            Layout.preferredHeight: 148*Theme.uiScale
            xUnit: "Hz"
            yUnit: mapScale.currentIndex===0 ? "dBFS/Hz" : "MSC"
            positive: mapScale.currentIndex!==0
            marker: cursor.reading.f===undefined ? NaN : slice.currentIndex===2 ? cursor.reading.alpha : cursor.reading.f
            samples: {
                const column=slice.currentIndex===2
                const index=column ? cursor.cell.col : cursor.cell.row
                if (!visible || index===undefined) return []
                return app.scfSlice(index,column,mapScale.currentIndex!==0)
            }
        }
    }
}
