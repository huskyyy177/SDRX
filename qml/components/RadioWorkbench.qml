import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

ColumnLayout {
    id: root
    property var skyObjects: []
    objectName: "radioWorkbench"
    Layout.fillWidth: true
    spacing: 10
    property Item mapHost
    property Flickable settingsViewport
    signal dockRequested()
    property int page: 0
    readonly property var keyWindow: visible && page === 1 ? root.Window.window : null
    onKeyWindowChanged: app.attachWorkbenchWindow(keyWindow)
    onPageChanged: if (page!==1) app.releasePtt()
    onVisibleChanged: if (!visible) app.releasePtt()
    // Include draft edits too, even before the operator presses Add.
    readonly property string txDraft: JSON.stringify([txKey, String(media), txOffset.text, txTone.text,
        deviation.text, msg.text, call.text, dest.text, mmsi.text, dac.value, fi.value, useMic.checked,
        manualKey.checked, paddleKey.checked, paddlePort.text, paddleWpm.value, sweepEnd.text, sweepStep.text,
        dwell.value, listen.text, listenPort.value, txTvWidth.khz, txSymbols.text, endpoint.text, udpPort.value,
        txRate.text, txHz.text, txGain.text, seconds.value, centerListEnabled.checked, centerList.text, centerDwell.value])
    onTxDraftChanged: app.invalidatePtt()
    function outputOptions() {
        return {endpoint:endpoint.text, port:udpPort.value, rate:Number(txRate.text), frequency:Number(txHz.text), gain:Number(txGain.text), seconds:seconds.value, centers:centerListEnabled.checked ? centerList.text : "", centerDwellMs:centerDwell.value}
    }
    property var satellite: ({})
    property var tdoaResult: ({})
    property var sky: ({})
    property var forecast: ({})
    property var exampleOrbit: ({})
    readonly property var mapSatellite: exampleOrbit.name ? exampleOrbit : satellite
    readonly property var track: exampleOrbit.track || forecast.track || []
    function resetForecast() { forecast=({}); exampleOrbit=({}) }
    function previewOrbit() {
        if (exampleOrbit.name) { exampleOrbit=({}); return }
        const result=app.sampleMapOrbit(Number(lat.text),Number(lon.text))
        if (!result.track) return
        exampleOrbit=result; stationChart.following=false; stationChart.selectedUid=""
        stationChart.changeProjection(1); stationChart.zoom=.84
        stationChart.setCenter(result.lon-38,Math.min(65,result.lat+18))
    }
    function openContact(heard, mode) {
        heardPick.model=heard; heardPick.currentIndex=heard.length ? 0 : -1
        contactMode.text=mode; heardOnly.checked=true; theirCall.text=""
        contactHz.text=String(Math.round(app.activeFrequency)); contactUtc.text=new Date().toISOString().slice(0,19)+"Z"
        if (heard.length) loadHeard(heard[0]); contactDialog.open()
    }
    function loadHeard(row) {
        contactHz.text=String(Math.round(row.hz)); contactUtc.text=row.utc
        const words=row.text.split(/\s+/).slice(2)
        theirCall.text=words.slice(1).find(w=>/[A-Z]/.test(w) && /[0-9]/.test(w) && !/^[A-R]{2}[0-9]{2}$/.test(w)) || ""
    }
    Dialog {
        id:contactDialog; modal:true; anchors.centerIn:Overlay.overlay; title:qsTranslate("SDRX","业余日志 · ADIF"); width:Math.min(480,(Overlay.overlay ? Overlay.overlay.width : 504)-24)
        contentItem: ColumnLayout {
            SelectField { id:heardPick; Layout.fillWidth:true; visible: count>0; textRole:"text"; onActivated:root.loadHeard(model[index]) }
            InputField { id:myCall; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX","本站呼号") }
            InputField { id:theirCall; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX","对方呼号") }
            RowLayout {
                InputField { id:contactBand; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX","频段，如 20m") }
                InputField { id:contactMode; Layout.fillWidth:true; placeholderText:"FT8 / SSB / CW" }
            }
            RowLayout { Note {text:"RF (Hz)"} InputField {id:contactHz; Layout.fillWidth:true} }
            RowLayout { Note {text:"UTC"} InputField {id:contactUtc; Layout.fillWidth:true} }
            CheckBox { id:heardOnly; text:qsTranslate("SDRX","收听记录 (SWL)，已完成双向通联可取消勾选") }
            RowLayout {
                FlatButton { label:qsTranslate("SDRX","取消"); onClicked:contactDialog.close() }
                FlatButton { label:qsTranslate("SDRX","写入 contacts.adi"); onClicked:if(app.logContact(myCall.text,theirCall.text,contactBand.text,contactMode.text,Number(contactHz.text),contactUtc.text,heardOnly.checked)) contactDialog.close() }
            }
        }
    }
    property int imageChannel: -1
    onTxKeyChanged: media = ""
    property url media
    readonly property bool observation: ["hline","solar","sid"].includes(rxKey)
    property string rxKey: rxPick.currentIndex >= 0 ? app.rxModules[rxPick.currentIndex].key : ""
    property string txKey: txPick.currentIndex >= 0 ? app.txModules[txPick.currentIndex].key : ""
    component TvWidth: SelectField {
        property bool t2: false
        readonly property int khz: Math.round(Number(currentText) * 1000)
        model: t2 ? ["8", "7", "6", "1.712"] : ["8", "7", "6"]
        Accessible.name: qsTranslate("SDRX", "电视频道带宽 MHz")
    }
    function mountRx(parallel) {
        const beacon = root.rxKey==="vor" && (beaconLat.text.trim() || beaconLon.text.trim())
                       ? {name:beaconId.text, lat:beaconLat.text, lon:beaconLon.text, declination:beaconDec.text} : {}
        if (root.rxKey==="lora")
            return app.mountReceiver(root.rxKey,parallel,45.45,170,false,{sf:sf.currentIndex+7,bw:Number(loraBw.currentText)*1000,cr:cr.currentIndex+1})
        if (root.rxKey==="adsb" && (surfaceLat.text.trim() || surfaceLon.text.trim()))
            return app.mountReceiver(root.rxKey,parallel,45.45,170,false,{lat:surfaceLat.text.trim(),lon:surfaceLon.text.trim()})
        const rtty = root.rxKey==="rtty"
        return app.mountReceiver(root.rxKey,parallel,rtty ? Number(baud.text) : 45.45,rtty ? shift.value : 170,rtty && reverse.checked,root.rxKey==="p25p2" ? {service:p25Network.text} : ["dab","drm"].includes(root.rxKey) ? {service:dabService.text} : ["dvbs","dvbs2"].includes(root.rxKey) ? {symbols:Number(rxSymbols.text)} : ["dvbt","dvbt2"].includes(root.rxKey) ? {tvKhz:rxTvWidth.khz} : root.observation ? {integration:Number(obsSeconds.text)} : beacon)
    }
    component Note: Text {
        textFormat: Text.PlainText; color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
        wrapMode: Text.Wrap; Layout.fillWidth: true
    }
    component Heading: Text { color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize; font.bold: true }
    SegmentedControl { Layout.fillWidth: true; model: [qsTranslate("SDRX", "接收信道"),qsTranslate("SDRX", "发射信道"),qsTranslate("SDRX", "特色功能"),qsTranslate("SDRX", "设备")]; currentIndex: root.page; onActivated: index=>root.page=index }
    ColumnLayout {
        visible: root.page===0; Layout.fillWidth: true
        Heading { text: "VFO " + String.fromCharCode(65+app.activeVfo) + "  ·  " + (app.activeFrequency/1e6).toFixed(6) + " MHz" }
        SelectField { id: rxPick; objectName: "nativeRxPicker"; Layout.fillWidth: true; model: app.rxModules; textRole: "label" }
        RowLayout {
            visible: root.rxKey==="rtty"; Layout.fillWidth: true
            Note { text: qsTranslate("SDRX", "波特率") } InputField { id: baud; Layout.preferredWidth: 85; text: "45.45"; Accessible.name: qsTranslate("SDRX", "波特率") }
            Note { text: qsTranslate("SDRX", "频移 Hz") } NumberField { id: shift; from: 50; to: 1000; value: 170; Layout.preferredWidth: 100 }
            CheckBox { id: reverse; text: qsTranslate("SDRX", "反极性") }
        }
        Note {
            readonly property var current: app.rxModules[rxPick.currentIndex] || {}
            text: qsTranslate("SDRX","最低采样率 %1 Sa/s").arg(root.rxKey==="lora" ? 192000*(1<<loraBw.currentIndex) : current.minRate || 0)
        }
        RowLayout {
            visible: root.rxKey==="lora"; Layout.fillWidth: true
            SelectField { id: sf; Layout.fillWidth: true; model: ["SF7","SF8","SF9","SF10","SF11","SF12"] }
            SelectField { id: loraBw; Layout.fillWidth: true; model: ["125","250","500"] }
            Note { text: "kHz" }
            SelectField { id: cr; Layout.fillWidth: true; model: ["4/5","4/6","4/7","4/8"] }
        }
        RowLayout {
            visible: root.rxKey==="adsb"; Layout.fillWidth: true
            InputField { id: surfaceLat; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX","地面 CPR 参考纬度（可选）") }
            InputField { id: surfaceLon; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX","参考经度") }
        }
        InputField { id:p25Network; visible:root.rxKey==="p25p2"; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "WACN + SYSID + NAC（11 位十六进制，可留空）") }
        FlatButton { visible:["dvbt","dvbt2","dvbs","dvbs2"].includes(root.rxKey); compact:true; label:qsTranslate("SDRX", "打开已有电视录制"); onClicked:savedTv.open() }
        RowLayout { visible:root.observation
            Note { text:qsTranslate("SDRX", "积分时间（秒）") } InputField { id:obsSeconds; text:"5"; Layout.preferredWidth:80 }
            Note { text:qsTranslate("SDRX", "使用当前 VFO 通带，观测结果写入录制目录 CSV。") }
        }
        Note { visible:root.rxKey==="psk31"; text:qsTranslate("SDRX", "将 VFO 调到 BPSK31 信号中心，接收文字将连续显示。") }
        Note { visible:root.rxKey==="wefax"; text:qsTranslate("SDRX", "调到黑、白频率的中点。每分钟 120 行，逐行接收后可保存 PNG。") }
        Note { visible:["dcf77","wwvb","jjy","msf","tdf"].includes(root.rxKey); text:qsTranslate("SDRX", "调到授时载波中心。收齐并校验完整分钟后显示报文中的 UTC 时间。") }
        Note { visible:root.rxKey==="ft8"; text:qsTranslate("SDRX", "调到 USB 拨盘频率，约 15 秒后显示通带内通过校验的 FT8 报文。") }
        RowLayout { visible:["dvbt","dvbt2"].includes(root.rxKey); Note { text:qsTranslate("SDRX", "频道带宽 MHz") } TvWidth { id:rxTvWidth; t2:root.rxKey==="dvbt2" } }
        RowLayout { visible:["dvbs","dvbs2"].includes(root.rxKey); Note { text:qsTranslate("SDRX", "符号率 Bd") } InputField { id:rxSymbols; text:"250000" } }
        Note { visible:["dvbs","dvbs2","dvbt","dvbt2"].includes(root.rxKey); text:qsTranslate("SDRX", "同步后的 MPEG-TS 保存到录制目录。") }
        InputField { id:dabService; Layout.fillWidth:true; visible:["dab","drm"].includes(root.rxKey); placeholderText:qsTranslate("SDRX", "广播节目名（留空选择首个音频节目）") }
        GridLayout {
            visible:root.rxKey==="vor"; Layout.fillWidth:true; columns:4
            Note { text:qsTranslate("SDRX", "VOR 台站（地图可选）") } InputField { id:beaconId; placeholderText:qsTranslate("SDRX", "台站名"); Layout.fillWidth:true }
            Note { text:qsTranslate("SDRX", "台站磁差（东正）") } InputField { id:beaconDec; text:"0"; Layout.preferredWidth:70 }
            Note { text:qsTranslate("SDRX", "台站纬度 °") } InputField { id:beaconLat; placeholderText:"−90 … 90"; Layout.fillWidth:true }
            Note { text:qsTranslate("SDRX", "台站经度 °") } InputField { id:beaconLon; placeholderText:"−180 … 180"; Layout.fillWidth:true }
        }
        RowLayout {
            FlatButton { objectName: "mountNativeRx"; label: qsTranslate("SDRX", "挂到当前 VFO"); onClicked: root.mountRx(false) }
            FlatButton { label: qsTranslate("SDRX", "并行添加 VFO"); onClicked: root.mountRx(true) }
            FlatButton { compact: true; label: app.running ? qsTranslate("SDRX", "停止接收") : qsTranslate("SDRX", "启动接收"); onClicked: app.running ? app.stop() : app.start() }
        }
        FlatButton { label:qsTranslate("SDRX","手工填写 ADIF 日志"); onClicked:root.openContact([],app.demodModes[app.activeMode]) }
        Note { visible: root.rxKey==="file"; text: qsTranslate("SDRX", "录制滤波后的复数 I/Q。关闭模块后可从录制目录回放浮点 WAV。") }
        Note { visible: root.rxKey==="afc"; text: qsTranslate("SDRX", "在窄带载波上闭环调整本 VFO。") }
        Note { visible: root.rxKey==="adsb"; text: qsTranslate("SDRX", "1090ES 接收需要至少 2 MSa/s，调谐到所选采样窗口内的信号中心。") }
        Repeater {
            model: app.radioChannels
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                RowLayout {
                    Layout.fillWidth: true
                    Heading { text: "VFO " + modelData.name + "  ·  " + modelData.label }
                    Item { Layout.fillWidth: true }
                    FlatButton { visible:["dvbt","dvbt2","dvbs","dvbs2"].includes(modelData.key) && modelData.frames>0; label:qsTranslate("SDRX", "播放与节目表"); compact:true; onClicked:tvViewer.showFile(modelData.file) }
                    FlatButton { visible: ["apt","wefax","atv625","atv525"].includes(modelData.key) && modelData.frames>0; compact: true; label: qsTranslate("SDRX", "保存图像"); onClicked: {root.imageChannel=modelData.id; aptDialog.open()} }
                    FlatButton { visible:modelData.key==="ft8" && modelData.heard.length>0; compact:true; label:"ADIF…"; onClicked:root.openContact(modelData.heard.slice(),"FT8") }
                    FlatButton { compact: true; ghost: true; label: qsTranslate("SDRX", "卸载"); onClicked: app.unmountReceiver(modelData.id) }
                }
                Note {
                    visible: modelData.speechDelayMs > 0 || modelData.expiredSpeechFrames > 0
                    text: qsTranslate("SDRX","语音队列 %1 ms · 已丢弃 %2 个过期帧").arg(Math.round(modelData.speechDelayMs)).arg(modelData.expiredSpeechFrames)
                }
                Image {
                    id:preview; Layout.fillWidth:true; Layout.preferredHeight:visible?190:0; fillMode:Image.PreserveAspectFit; cache:false
                    visible:["wefax","apt","atv625","atv525"].includes(modelData.key) && modelData.frames>0
                    Timer { interval:["wefax","apt"].includes(modelData.key) ? 3000 : 200; running:preview.visible; repeat:true; triggeredOnStart:true; onTriggered:preview.source=app.radioPicture(modelData.id) }
                }
                Note { text: modelData.status + "   ·   " + modelData.rate.toFixed(0) + " Sa/s   ·   " + modelData.samples + qsTranslate("SDRX", " 样本   ·   ") + modelData.frames + qsTranslate("SDRX", " 条结果")
                    + (typeof modelData.rejected === "number" ? qsTranslate("SDRX"," · 拒收 %1").arg(modelData.rejected) : "") }
                Note { visible: modelData.text.length>0; font.family: Theme.fontMono; color: Theme.text; text: modelData.text.slice(-500) }
            }
        }
    }
    ColumnLayout {
        visible: root.page===1; Layout.fillWidth: true
        SelectField { id: txPick; objectName: "nativeTxPicker"; Layout.fillWidth: true; model: app.txModules; textRole: "label" }
        RowLayout {
            Layout.fillWidth: true
            Note { text: qsTranslate("SDRX", "通道频偏 Hz") } InputField { id: txOffset; text: "0"; Layout.preferredWidth: 92 }
            Note { text: qsTranslate("SDRX", "测试音 Hz") } InputField { id: txTone; text: "1000"; Layout.preferredWidth: 80 }
            Note { text: qsTranslate("SDRX", "FM 频偏 Hz") } InputField { id: deviation; text: root.txKey==="wfm" ? "75000":"2500"; Layout.preferredWidth: 90 }
        }
        RowLayout { visible:["dvbt","dvbt2"].includes(root.txKey); Note { text:qsTranslate("SDRX", "频道带宽 MHz") } TvWidth { id:txTvWidth; t2:root.txKey==="dvbt2" } }
        RowLayout { visible:["dvbs","dvbs2"].includes(root.txKey); Note { text:qsTranslate("SDRX", "符号率 Bd") } InputField { id:txSymbols; text:"250000" } }
        InputField { id: msg; visible: ["rtty","cw","ax25","dot15","lora","ais"].includes(root.txKey); text: root.txKey==="ais" ? "53445258" : root.txKey==="dot15" ? "010001" : "SDRX TEST"; Layout.fillWidth: true; placeholderText: root.txKey==="ais" ? qsTranslate("SDRX", "应用数据（十六进制）") : root.txKey==="dot15" ? qsTranslate("SDRX", "MAC 帧十六进制") : qsTranslate("SDRX", "电文") }
        RowLayout { visible:root.txKey==="ais"; Layout.fillWidth:true
            InputField { id:mmsi; placeholderText:qsTranslate("SDRX", "本台 MMSI"); Layout.fillWidth:true }
            Note { text:"DAC" } NumberField { id:dac; from:0; to:1023 }
            Note { text:"FI" } NumberField { id:fi; from:0; to:63 }
        }
        RowLayout { visible: root.txKey==="ax25" || root.txKey==="m17"; Note { text: qsTranslate("SDRX", "源 / 目的呼号") } InputField { id: call; text: "NOCALL" } InputField { id: dest; text: "APRS" } }
        RowLayout { visible: ["dab","dvbs","dvbs2","dvbt","dvbt2","drm","atv625","atv525","iqfile","am","nfm","wfm","usb","lsb","dsb","dv1600","dv700","m17","angel61"].includes(root.txKey); Layout.fillWidth: true
            FlatButton { compact: true; label:root.txKey==="dab" ? qsTranslate("SDRX", "选择 ETI 节目流") : ["dvbs","dvbs2","dvbt","dvbt2"].includes(root.txKey) ? qsTranslate("SDRX", "选择 MPEG-TS") : root.txKey==="iqfile" ? qsTranslate("SDRX", "选择 I/Q 文件") : root.txKey.startsWith("atv") ? qsTranslate("SDRX", "选择图像") : qsTranslate("SDRX", "选择音频"); onClicked: mediaDialog.open() }
            Note { text: String(root.media).split("/").pop() || (root.txKey==="dab" ? qsTranslate("SDRX", "请选择 .eti") : ["dvbs","dvbs2","dvbt","dvbt2"].includes(root.txKey) ? qsTranslate("SDRX", "请选择 .ts") : root.txKey==="iqfile" ? qsTranslate("SDRX", "请选择 .sdriq") : (root.txKey.startsWith("atv") ? qsTranslate("SDRX", "使用灰阶测试图") : qsTranslate("SDRX", "使用测试音"))) }
            FlatButton { visible: String(root.media)!==""; ghost: true; compact: true; label: qsTranslate("SDRX", "清除"); onClicked: root.media="" }
        }
        RowLayout { Layout.fillWidth:true; visible:["udpin","remotein"].includes(root.txKey)
            Note { text:qsTranslate("SDRX", "本机监听") }
            InputField { id:listen; Layout.fillWidth:true; text:"127.0.0.1"; Accessible.name:qsTranslate("SDRX", "网络基带监听地址") }
            NumberField { id:listenPort; from:1; to:65535; value:root.txKey==="remotein" ? 9090 : 7355; Accessible.name:qsTranslate("SDRX", "监听端口") }
        }
        CheckBox { id: useMic; visible: ["am","nfm","wfm","usb","lsb","dsb"].includes(root.txKey); text: qsTranslate("SDRX", "使用系统默认麦克风") }
        CheckBox { id: manualKey; visible: root.txKey==="cw"; text: qsTranslate("SDRX", "手动电键（按住 K 发码）") }
        RowLayout {
            visible:root.txKey==="cw"; Layout.fillWidth:true
            CheckBox { id:paddleKey; text: "USB Paddle"; enabled:!!app.txState.paddlePort }
            InputField { id:paddlePort; placeholderText:"COM"; Layout.preferredWidth:74; enabled:!app.txState.paddlePort }
            FlatButton { label:app.txState.paddlePort || qsTranslate("SDRX", "连接电键"); enabled: !app.txState.busy; onClicked:app.connectPaddle(app.txState.paddlePort ? "" : paddlePort.text.trim().toUpperCase()) }
            NumberField { id:paddleWpm; from:5; to:60; value:20; Accessible.name:"WPM" } Note { text:"WPM" }
        }
        RowLayout { visible: root.txKey==="sweep"
            Note { text: qsTranslate("SDRX", "终点频偏 / 步长 (Hz) / 驻留 (ms)") }
            InputField { id: sweepEnd; text: "10000"; Layout.preferredWidth: 80 }
            InputField { id: sweepStep; text: "1000"; Layout.preferredWidth: 70 }
            NumberField { id: dwell; from: 10; to: 10000; value: 100 }
        }
        FlatButton { label: qsTranslate("SDRX", "添加到发射基带"); enabled: !app.txState.busy; onClicked: app.addTxChannel(root.txKey,{microphone:useMic.checked,manualKey:manualKey.checked,paddle:paddleKey.checked && !!app.txState.paddlePort,wpm:paddleWpm.value,sweepEnd:Number(sweepEnd.text),sweepStep:Number(sweepStep.text),dwellMs:dwell.value,listen:listen.text,port:listenPort.value,tvKhz:txTvWidth.khz,symbols:Number(txSymbols.text),offset:Number(txOffset.text),tone:Number(txTone.text),deviation:Number(deviation.text),text:msg.text,dac:dac.value,function:fi.value,source:root.txKey==="ais" ? mmsi.text : call.text,destination:dest.text,input:root.media}) }
        Repeater {
            model: app.txState.channels
            delegate: RowLayout {
                required property int index; required property var modelData; Layout.fillWidth: true
                Note { text: (index+1) + "   " + modelData.label + "    " + modelData.offset + " Hz" }
                FlatButton { compact: true; ghost: true; enabled: !app.txState.busy; label: qsTranslate("SDRX", "移除"); onClicked: app.removeTxChannel(index) }
            }
        }
        RowLayout {
            Note { text: qsTranslate("SDRX", "输出设备") } SelectField { id: sink; onCurrentIndexChanged: app.releasePtt(); model: [qsTranslate("SDRX", "I/Q 文件 (.sdriq)"),"UDP · GNU Radio CF32",qsTranslate("SDRX", "SoapySDR 硬件"),qsTranslate("SDRX", "远程 I/Q · FEC")]; Layout.fillWidth: true; enabled: !app.txState.busy }
        }
        RowLayout { visible: sink.currentIndex!==0; Layout.fillWidth: true
            InputField { id: endpoint; Layout.fillWidth: true; text: sink.currentIndex!==2 ? "127.0.0.1" : ""; placeholderText: qsTranslate("SDRX", "Soapy 设备参数，如 driver=plutosdr") }
            NumberField { visible: sink.currentIndex===1 || sink.currentIndex===3; id: udpPort; from: 1; to: 65535; value: sink.currentIndex===3 ? 9090 : 7355 }
            InputField { visible: sink.currentIndex===2; id: txGain; objectName:"txGainInput"; text: "0"; placeholderText: qsTranslate("SDRX", "增益 dB"); Layout.preferredWidth: 80 }
        }
        RowLayout { Layout.fillWidth: true
            Note { text: qsTranslate("SDRX", "中心 Hz") } InputField { id: txHz; text: String(Math.round(app.centerFrequency)); Layout.preferredWidth: 115 }
            Note { text: "Sa/s" } InputField { id: txRate; text: "240000"; Layout.preferredWidth: 95 }
            Note { text: sink.currentIndex===2 ? qsTranslate("SDRX", "限时 (秒)") : qsTranslate("SDRX", "秒") } NumberField { id: seconds; from: 1; to: 120; value: 5; Layout.preferredWidth: 84 }
        }
        RowLayout {
            FlatButton {
                objectName: "runNativeTx"; visible:sink.currentIndex!==2
                enabled: !app.txState.busy && app.txState.channels.length>0
                label: [qsTranslate("SDRX", "生成 I/Q 文件"),qsTranslate("SDRX", "开始 UDP 输出"),"",qsTranslate("SDRX", "开始远程输出")][sink.currentIndex]
                onClicked: app.runTransmitter(["file","udp","","remote"][sink.currentIndex],root.outputOptions())
            }
            CheckBox {
                visible:sink.currentIndex===2; enabled:!app.txState.busy && app.txState.channels.length>0 && app.txState.canArm
                text:qsTranslate("SDRX", "允许本次发射"); checked:app.txState.ptt!=="idle"
                onClicked: {app.armPtt(checked); checked=Qt.binding(()=>app.txState.ptt!=="idle")}
            }
            FlatButton {
                visible: sink.currentIndex === 2; enabled: app.txState.canArm && !app.txState.busy && app.txState.channels.length > 0
                label: app.txState.remoteArmed ? qsTranslate("SDRX", "撤销 API 授权") : qsTranslate("SDRX", "允许 API 触发一次")
                onClicked: { if (app.txState.remoteArmed) app.releasePtt(); else app.armRemotePtt(root.outputOptions()) }
            }
            FlatButton {
                objectName:"hardwarePtt"; visible:sink.currentIndex===2; enabled:app.txState.ptt!=="idle" && !app.txState.remoteArmed
                label:app.txState.ptt==="keyed" ? qsTranslate("SDRX", "发射中 · 松开停发") : qsTranslate("SDRX", "按住 PTT"); checked:app.txState.ptt==="keyed"; accentColor:Theme.danger
                onPressed:app.pressPtt(root.outputOptions()); onReleased:app.releasePtt(); onCanceled:app.releasePtt()
                onDownChanged:if (!down) app.releasePtt()
            }
            FlatButton { visible: app.txState.busy; label: qsTranslate("SDRX", "停止输出"); onClicked: app.stopTransmitter() }
            FlatButton { visible: !!app.txState.file && !app.txState.busy; label: qsTranslate("SDRX", "回放生成的 I/Q"); onClicked: app.playTxFile() }
        }
        CheckBox { id:centerListEnabled; visible:sink.currentIndex===2; text:qsTranslate("SDRX", "按本机频点表依次重调"); enabled:!app.txState.busy }
        RowLayout { visible:sink.currentIndex===2 && centerListEnabled.checked; Layout.fillWidth:true
            InputField { id:centerList; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "按顺序输入中心频率 Hz，用逗号分隔") }
            NumberField { id:centerDwell; from:50; to:10000; value:200; Accessible.name:"ms" } Note {text:"ms"}
        }
        Note { text: app.txState.status }
    }
    ColumnLayout {
        visible: root.page===2; Layout.fillWidth: true
        RowLayout {
            Layout.fillWidth:true
            Heading { text:qsTranslate("SDRX", "目标地图") } Item { Layout.fillWidth:true }
            FlatButton { compact:true; label:root.mapHost && root.mapHost.pinned ? qsTranslate("SDRX", "移回设置") : qsTranslate("SDRX", "与频谱并排显示"); onClicked:{ if (root.mapHost.pinned) root.mapHost.pinned=false; else root.dockRequested() } }
        }
        ColumnLayout {
            id: mapSlot
            Layout.fillWidth: true
            visible: !root.mapHost || !root.mapHost.pinned
        }
        ColumnLayout {
            id: mapPanel
            parent: root.mapHost && root.mapHost.pinned ? root.mapHost : mapSlot
            Layout.fillWidth: true
            spacing: Math.round(8 * Theme.uiScale)
            StationMap {
                id: stationChart
                onLayerReady: error => mapFileError.text=error
                docked: !!root.mapHost && root.mapHost.pinned
                scrollViewport: docked ? root.mapHost.viewport : root.settingsViewport
                Layout.fillWidth: true
                delayCurves:root.tdoaResult.curves || []
                track:root.track
                passForecast:root.exampleOrbit.name ? root.exampleOrbit : root.forecast
                exampleEpoch:root.exampleOrbit.utc || 0
                onExampleRequested:root.previewOrbit()
                skyObjects:root.skyObjects
                markers: {
                    if (!visible) return []
                    const result=[]
                    for (const channel of app.radioChannels)
                        for (const target of channel.targets) result.push(target)
                    for (const [index,p] of (root.tdoaResult.fixes || []).entries())
                        result.push({uid:"tdoa/"+index,kind:"tdoa",id:"TDOA "+(index+1),lon:p.lon,lat:p.lat,source:qsTranslate("SDRX","时差交点")})
                    const satellite=root.mapSatellite
                    if (satellite.lat!==undefined) {
                        const sample=!!root.exampleOrbit.name
                        result.push({uid:sample ? "sample/orbit" : "orbit",kind:"sat",id:satellite.name,
                                     lat:satellite.lat,lon:satellite.lon,altKm:satellite.alt,
                                     source:sample ? qsTranslate("SDRX", "历史星历") : "SGP4"})
                    }
                    if (lat.text.trim() && lon.text.trim() && Math.abs(Number(lat.text))<=90 && Math.abs(Number(lon.text))<=180)
                        result.push({uid:"observer",kind:"site",id:qsTranslate("SDRX", "观测站"),lat:Number(lat.text),lon:Number(lon.text)})
                    return result.concat(app.aprsNetwork.targets)
                }
            }
            CheckBox { id:showTdoa; text:qsTranslate("SDRX", "三站 SigMF 时差定位"); palette.windowText:Theme.text }
            ColumnLayout {
                visible:showTdoa.checked; Layout.fillWidth:true
                Repeater {
                    id:tdoaRows; model:3
                    delegate:RowLayout {
                        id:site; required property int index; property url file; Layout.fillWidth:true
                        function input() { return {file:file, lat:siteLat.text, lon:siteLon.text} }
                        FlatButton { label:String.fromCharCode(65+site.index)+" · SigMF"+(site.file.toString() ? " ✓" : ""); hint:site.file.toString(); onClicked:siteFile.open() }
                        InputField { id:siteLat; placeholderText:qsTranslate("SDRX", "纬度"); Layout.fillWidth:true }
                        InputField { id:siteLon; placeholderText:qsTranslate("SDRX", "经度"); Layout.fillWidth:true }
                        FileDialog { id:siteFile; nameFilters:["SigMF (*.sigmf-meta)"]; onAccepted:site.file=selectedFile }
                    }
                }
                CheckBox { id:commonEpoch; text:qsTranslate("SDRX", "确认三站设备时间戳共用同一时钟纪元") }
                RowLayout {
                    FlatButton { label:qsTranslate("SDRX", "计算时差与交点"); enabled: commonEpoch.checked; onClicked:{
                        const inputs=[]; for (let i=0;i<tdoaRows.count;++i) inputs.push(tdoaRows.itemAt(i).input())
                        root.tdoaResult=app.analyzeTdoa(inputs,true)
                        if (root.tdoaResult.center) {const p=root.tdoaResult.center;stationChart.setCenter(p.lon,p.lat);stationChart.zoom=24}
                    } }
                    FlatButton { label:qsTranslate("SDRX", "清除"); visible:!!root.tdoaResult.curves; onClicked:root.tdoaResult=({}) }
                }
                Note { visible:!!text; text:root.tdoaResult.error || (root.tdoaResult.delays ? root.tdoaResult.delays.map((d,i)=>String.fromCharCode(66+i)+"−A  "+d.us.toFixed(3)+" µs · r="+d.correlation.toFixed(2)).join("     ")+"    "+qsTranslate("SDRX", "候选交点 %1").arg(root.tdoaResult.fixes.length) : "") }
            }
            CheckBox { id: mapFiles; objectName: "mapFileControlsToggle"; text:qsTranslate("SDRX", "本地地图图层"); palette.windowText:Theme.text }
            ColumnLayout {
                visible:mapFiles.checked; Layout.fillWidth:true
                Flow {
                    Layout.fillWidth: true; spacing: 6
                    FlatButton { label:qsTranslate("SDRX", "导入信标 GeoJSON"); onClicked:beaconFile.open() }
                    FlatButton { label:qsTranslate("SDRX", "导入经纬度云图"); onClicked:cloudFile.open() }
                    FlatButton { visible:stationChart.hasCloud; label:qsTranslate("SDRX", "清除云图"); onClicked:stationChart.clearCloud() }
                }
                Flow {
                    Layout.fillWidth: true; spacing: 6
                    FlatButton { label:qsTranslate("SDRX", "打开离线底图 MBTiles"); onClicked:tileFile.open() }
                    FlatButton { visible:stationChart.hasTiles; label:qsTranslate("SDRX", "恢复内置底图"); onClicked:stationChart.clearTiles() }
                }
                FileDialog { id:tileFile; nameFilters:[qsTranslate("SDRX", "栅格地图 (*.mbtiles)")]; onAccepted:mapFileError.text=stationChart.openTiles(selectedFile) }
                GridLayout {
                    columns:4; Layout.fillWidth:true
                    Repeater { model:[qsTranslate("SDRX", "西经界 °"),qsTranslate("SDRX", "南纬界 °"),qsTranslate("SDRX", "东经界 °"),qsTranslate("SDRX", "北纬界 °")]; delegate:Note { required property string modelData; text:modelData } }
                    InputField { id:cloudWest; text:"-180"; Layout.fillWidth:true }
                    InputField { id:cloudSouth; text:"-90"; Layout.fillWidth:true }
                    InputField { id:cloudEast; text:"180"; Layout.fillWidth:true }
                    InputField { id:cloudNorth; text:"90"; Layout.fillWidth:true }
                }
                Note { text:qsTranslate("SDRX", "APT 轨道配准 · 使用下方卫星 TLE 和图像首行时刻") }
                RowLayout {
                    Layout.fillWidth:true
                    InputField { id: aptStart; placeholderText:qsTranslate("SDRX", "首行 UTC（ISO 8601）"); Layout.fillWidth:true }
                    SelectField { id: aptBand; objectName: "aptBandPicker"; model:[qsTranslate("SDRX", "图像 A"),qsTranslate("SDRX", "图像 B")]; Accessible.name:qsTranslate("SDRX", "APT 通道") }
                }
                Flow {
                    Layout.fillWidth: true; spacing: 6
                    FlatButton { label:qsTranslate("SDRX", "配准本地 APT"); onClicked:aptMapFile.open() }
                    FlatButton { label:qsTranslate("SDRX", "配准活动 VFO"); enabled:app.radioChannels.some(c=>c.id===app.activeVfo && c.key==="apt" && c.frames>=2)
                        onClicked:mapFileError.text=stationChart.loadAptScan(app.aptSnapshot(app.activeVfo),tle.text,aptStart.text,aptBand.currentIndex) }
                }
                RowLayout {
                    Layout.fillWidth:true
                    InputField { id:aptNorad; placeholderText:"NORAD ID"; Layout.preferredWidth:100 }
                    FlatButton { label:qsTranslate("SDRX", "查询历史星历"); enabled:Number(aptNorad.text)>0 && aptStart.text.length>0
                        onClicked:{mapFileError.text=qsTranslate("SDRX", "正在查询 SatChecker");app.fetchAptOrbit(Number(aptNorad.text),aptStart.text)} }
                    FlatButton { label:qsTranslate("SDRX", "匹配历史 TLE"); enabled: Number(aptNorad.text)>0 && aptStart.text.length>0; onClicked:orbitArchive.open() }
                    FlatButton { label:qsTranslate("SDRX", "估计实机首行 UTC"); enabled:app.sourceIndex===2 && app.radioChannels.some(c=>c.id===app.activeVfo && c.key==="apt" && c.frames>=2); onClicked:aptStart.text=app.aptTimeEstimate(app.activeVfo) }
                }
                Connections { target:app
                    function onAptOrbitReady(norad,utc,result) {
                        if (norad!==Number(aptNorad.text) || utc!==aptStart.text) return
                        if (result.tle) { tle.text=result.tle; mapFileError.text="IAU CPS SatChecker · "+qsTranslate("SDRX", "与首行时间相差 %1 天").arg(Math.abs(result.ageDays).toFixed(2)) }
                        else mapFileError.text=result.error
                    }
                }
                FileDialog { id:orbitArchive; nameFilters:["TLE (*.tle *.txt)"]; onAccepted:{
                    const match=app.matchAptTle(selectedFile,Number(aptNorad.text),aptStart.text)
                    if (match.tle) {tle.text=match.tle; mapFileError.text=qsTranslate("SDRX", "与首行时间相差 %1 天").arg(Math.abs(match.ageDays).toFixed(2))} else mapFileError.text=match.error
                } }
                FileDialog { id:aptMapFile; nameFilters:[qsTranslate("SDRX", "APT 双通道图像 (*.png *.bmp *.jpg)")]; onAccepted:mapFileError.text=stationChart.loadAptFile(selectedFile,tle.text,aptStart.text,aptBand.currentIndex) }
                FlatButton { visible:stationChart.layerLoading; compact:true; label:qsTranslate("SDRX","取消图层加载"); onClicked:stationChart.cancelLoad() }
                Note { id:mapFileError; visible:text.length>0 }
                FileDialog { id:beaconFile; nameFilters:[qsTranslate("SDRX", "点信标 (*.geojson *.json)")]; onAccepted:mapFileError.text=stationChart.loadBeacons(selectedFile) }
                FileDialog { id:cloudFile; nameFilters:[qsTranslate("SDRX", "等经纬度云图 (*.png *.jpg *.jpeg)")]; onAccepted:mapFileError.text=stationChart.loadCloud(selectedFile,Number(cloudWest.text),Number(cloudSouth.text),Number(cloudEast.text),Number(cloudNorth.text)) }
            }
            RowLayout { Layout.fillWidth: true; Note { text: qsTranslate("SDRX", "观测站纬度 / 经度 °") } InputField { id: lat; objectName:"siteLatitude"; onTextChanged:root.resetForecast(); text: "0"; Layout.preferredWidth: 85 } InputField { id: lon; objectName:"siteLongitude"; onTextChanged:root.resetForecast(); text: "0"; Layout.preferredWidth: 85 } }
            ColumnLayout {
                Layout.fillWidth: true
                SelectField { id: skyPick; Layout.fillWidth: true; objectName: "skyTargetPicker"; model: [qsTranslate("SDRX", "太阳"),qsTranslate("SDRX", "月球"),qsTranslate("SDRX", "赤道坐标射电源")] }
                RowLayout {
                    Layout.fillWidth: true
                    InputField { id: ra; objectName:"sourceRa"; visible: skyPick.currentIndex===2; placeholderText: qsTranslate("SDRX", "赤经 h"); Layout.preferredWidth: 80 }
                    InputField { id: dec; objectName:"sourceDec"; visible: skyPick.currentIndex===2; placeholderText: qsTranslate("SDRX", "赤纬 °"); Layout.preferredWidth: 80 }
                    Note { text: root.sky.az===undefined ? (root.sky.error || "") : qsTranslate("SDRX", "方位 ") + root.sky.az.toFixed(2) + qsTranslate("SDRX", "°  仰角 ") + root.sky.el.toFixed(2) + "°" }
                }
            }
            Heading { text: qsTranslate("SDRX", "卫星过境 · SGP4") }
            RowLayout {
                Layout.fillWidth:true
                InputField { id:catalogNorad; placeholderText: "NORAD ID"; Layout.preferredWidth:110; enabled: !app.satelliteCatalogBusy }
                FlatButton { label:qsTranslate("SDRX", "查询 SatNOGS 下行"); enabled: Number(catalogNorad.text)>0 && !app.satelliteCatalogBusy; onClicked:app.fetchDownlinks(Number(catalogNorad.text)) }
            }
            Note { visible:!!text; text:app.satelliteCatalogStatus }
            RowLayout {
                visible:app.satelliteDownlinks.length>0; Layout.fillWidth:true
                SelectField { id:catalogChoice; model:app.satelliteDownlinks; textRole:"label"; Layout.fillWidth:true }
                FlatButton { label:qsTranslate("SDRX", "采用下行频率"); onClicked:{const entry=app.satelliteDownlinks[catalogChoice.currentIndex];if(entry)downlink.text=String(entry.hz)} }
            }
            TextArea { id: tle; objectName:"satelliteTle"; onTextChanged: {root.resetForecast();root.satellite=({})} Layout.fillWidth: true; Layout.preferredHeight: 86; placeholderText: qsTranslate("SDRX", "输入卫星的两行 TLE"); wrapMode: TextEdit.WrapAnywhere; selectByMouse: true; font.family: Theme.fontMono }
            RowLayout { Layout.fillWidth: true
                InputField { id: downlink; text: String(Math.round(app.activeFrequency)); Layout.fillWidth: true; Accessible.name: qsTranslate("SDRX", "卫星下行频率 Hz") }
                FlatButton { label: qsTranslate("SDRX", "预报 24 小时"); onClicked: {root.exampleOrbit=({}); root.forecast=app.observeSatellite(tle.text,Number(lat.text),Number(lon.text),Number(downlink.text),true); root.satellite=root.forecast} }
            }
            Note { visible:!!text; text:root.forecast.error || (root.forecast.track ? ("AOS  " + (root.forecast.aos || "—") + "     LOS  " + (root.forecast.los || "—")) : "") }
            FlatButton { label: qsTranslate("SDRX", "安排本次过境 IQ 录制"); enabled: (!!root.forecast.aos || !!root.forecast.passInProgress) && !!root.forecast.los && !app.settings["recording.once_start"] && !app.recordingProgress.onceActive
                onClicked: app.scheduleUtcWindow(root.forecast.passInProgress ? new Date().toISOString() : root.forecast.aos,root.forecast.los,downlink.text+" Hz") }
            PassPlot { Layout.fillWidth:true; forecast:root.exampleOrbit.name ? root.exampleOrbit : root.forecast }
            Note { visible: text.length > 0; text: root.satellite.az===undefined ? "" : qsTranslate("SDRX", "方位 ") + root.satellite.az.toFixed(1)+qsTranslate("SDRX", "°   仰角 ")+root.satellite.el.toFixed(1)+qsTranslate("SDRX", "°   多普勒 ")+root.satellite.doppler.toFixed(0)+qsTranslate("SDRX", " Hz   星历年龄 ")+root.satellite.age.toFixed(1)+qsTranslate("SDRX", " 天") }
            GridLayout {
                Layout.fillWidth: true
                columns: width >= 420 * Theme.uiScale ? 2 : 1
                SelectField {
                    id: passPreset; objectName: "passPresetChoice"; Layout.fillWidth: true; enabled: !app.passTracking.active
                    model: [qsTranslate("SDRX", "沿用当前模式与下行频率")].concat(app.bookmarks.map(m => m.name))
                    Accessible.name: qsTranslate("SDRX", "AOS 预设")
                }
                FlatButton { label: app.passTracking.active ? qsTranslate("SDRX", "停止过境调谐") : qsTranslate("SDRX", "启用过境调谐")
                    onClicked: {
                        if (app.passTracking.active) app.stopPassTracking()
                        else app.startPassTracking(tle.text, Number(lat.text), Number(lon.text), Number(downlink.text), passPreset.currentIndex-1)
                    }
                }
            }
            Note { text: app.passTracking.status; visible: text.length>0 }
        }
        Timer { interval: 1000; running: (root.visible && root.page===2) || (root.mapHost && root.mapHost.pinned) || rotor.following; repeat: true; triggeredOnStart: true
            onTriggered: {
                if (!lat.text.trim() || !lon.text.trim() || !(Math.abs(Number(lat.text))<=90 && Math.abs(Number(lon.text))<=180)) {
                    root.sky=({});root.skyObjects=[];root.satellite=({});return
                }
                root.sky = app.observeSky(["sun","moon","star"][skyPick.currentIndex],Number(lat.text),Number(lon.text),Number(ra.text),Number(dec.text))
                const hz = app.passTracking.active ? app.passTracking.nominal : Number(downlink.text)
                root.satellite = tle.text ? app.observeSatellite(tle.text,Number(lat.text),Number(lon.text),hz,false) : ({})
                if (stationChart.skyMode) {
                    const coordinates=[{id:qsTranslate("SDRX", "太阳"),type:"sun",color:"#ffc766"},{id:qsTranslate("SDRX", "月球"),type:"moon",color:"#d6e8f7"}]
                    if (ra.text.trim() && dec.text.trim()) coordinates.push({id:qsTranslate("SDRX", "射电源"),type:"star",color:"#b9a7f4"})
                    let bodies=[]
                    for (const entry of coordinates) {
                        const p=app.observeSky(entry.type,Number(lat.text),Number(lon.text),Number(ra.text),Number(dec.text))
                        if (p.az!==undefined) bodies.push({id:entry.id,color:entry.color,az:p.az,el:p.el})
                    }
                    if (root.satellite.az!==undefined) bodies.push({id:qsTranslate("SDRX", "卫星"),color:"#fc987d",az:root.satellite.az,el:root.satellite.el})
                    root.skyObjects=bodies
                }
            }
        }
        CheckBox { id:aprsFeed; text:qsTranslate("SDRX", "APRS-IS 网关"); palette.windowText:Theme.text }
        ColumnLayout { visible:aprsFeed.checked; Layout.fillWidth:true
            RowLayout { Layout.fillWidth:true
                InputField { id:aprsServer; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "服务器:端口") }
                InputField { id:aprsCall; Layout.preferredWidth:90; placeholderText:qsTranslate("SDRX", "呼号") }
            }
            RowLayout {
                Note { text:qsTranslate("SDRX", "观测站半径 km") }
                NumberField { id:aprsRadius; from:1; to:1000; value:50 }
                FlatButton { label:app.aprsNetwork.active ? qsTranslate("SDRX", "断开网关") : qsTranslate("SDRX", "连接网关"); onClicked:app.aprsNetwork.active ? app.aprsNetwork.close() : app.aprsNetwork.open(aprsServer.text,aprsCall.text,Number(lat.text),Number(lon.text),aprsRadius.value) }
            }
            Note { text:app.aprsNetwork.status; visible:text.length>0 }
            Note { text:app.aprsNetwork.messages.slice(0,4).join("\n"); visible:text.length>0; Layout.fillWidth:true; wrapMode:Text.WrapAnywhere }
        }
        Heading { text: qsTranslate("SDRX", "天线云台") }
        RotatorControls { id: rotor; sky:root.sky; satellite:root.satellite; aircraft:stationChart.selected
            siteLatitude:lat.text.trim() ? Number(lat.text) : NaN; siteLongitude:lon.text.trim() ? Number(lon.text) : NaN }
        StationHardware {}
        Heading { text: qsTranslate("SDRX", "VST3 音效路由") }
        SelectField {
            readonly property var routes: [{ label: qsTranslate("SDRX", "混音"), id: -1 }].concat(
                app.vfos.filter(v => v.present).map(v => ({ label: "VFO " + v.name, id: v.id })))
            model: routes; textRole: "label"
            currentIndex: routes.findIndex(v => v.id === app.effectRoute)
            onActivated: app.effectRoute = routes[index].id
        }
        RowLayout {
            Layout.fillWidth: true
            FlatButton { compact: true; label: qsTranslate("SDRX", "加载 VST3 文件"); onClicked: effectFile.open() }
            FlatButton { compact: true; label: qsTranslate("SDRX", "打开插件包"); onClicked: effectFolder.open() }
            Note { text: app.audioEffect.name || "" }
            CheckBox { visible: !!app.audioEffect.name; text: qsTranslate("SDRX", "旁路"); checked: !!app.audioEffect.bypassed; onClicked: app.bypassAudioEffect(checked) }
            FlatButton { compact: true; visible: !!app.audioEffect.name; label: qsTranslate("SDRX", "卸载"); onClicked: app.unloadAudioEffect() }
        }
        RowLayout {
            Layout.fillWidth: true; visible: parameter.count>0
            SelectField { id: parameter; model: app.audioEffect.parameters || []; textRole: "label"; Layout.fillWidth: true }
            Slider {
                from: 0; to: 1; Layout.fillWidth: true
                value: parameter.currentIndex>=0 && app.audioEffect.parameters ? app.audioEffect.parameters[parameter.currentIndex].value : 0
                onMoved: app.setEffectParameter(parameter.currentIndex,value)
            }
        }
        FileDialog { id: effectFile; title: qsTranslate("SDRX", "选择 VST3 音频效果"); nameFilters: ["VST3 (*.vst3)"]; onAccepted: app.loadAudioEffect(selectedFile) }
        FolderDialog { id: effectFolder; title: qsTranslate("SDRX", "选择 .vst3 插件包目录"); onAccepted: app.loadAudioEffect(selectedFolder) }
        Heading { text: qsTranslate("SDRX", "AX.25 基带误包率测试") }
        RowLayout {
            Layout.fillWidth: true
            Note { text: qsTranslate("SDRX", "包数") } NumberField { id: perCount; from: 1; to: 128; value: 24; Layout.preferredWidth: 82 }
            Note { text: qsTranslate("SDRX", "信噪比 dB") } NumberField { id: perSnr; from: -30; to: 60; value: 15; Layout.preferredWidth: 82 }
            Note { text: qsTranslate("SDRX", "噪声种子") } NumberField { id: perSeed; from: 0; to: 65535; value: 73; Layout.preferredWidth: 86 }
            FlatButton { objectName: "runPacketTrial"; compact: true; label: app.packetTrial.busy ? qsTranslate("SDRX", "停止") : qsTranslate("SDRX", "测量"); onClicked: app.packetTrial.busy ? app.cancelPacketTrial() : app.startPacketTrial(perCount.value,perSnr.value,perSeed.value) }
        }
        Note {
            readonly property var report: app.packetTrial
            text: report.busy ? qsTranslate("SDRX", "正在解调带高斯噪声的编号包") : (report.error || (report.sent ? (report.cancelled ? qsTranslate("SDRX", "已停止 · ") : "") + report.snr + qsTranslate("SDRX", " dB · 收到 ") + report.received + " / " + report.sent + "    PER " + (100*(report.sent-report.received)/report.sent).toFixed(1) + "%" : ""))
            visible: text.length>0
        }
        Heading { text:qsTranslate("SDRX", "即时 I/Q 回放") }
        RowLayout {
            CheckBox { text:qsTranslate("SDRX", "缓存最近 8 秒"); checked:app.replayState.enabled; onClicked:app.enableReplay(checked) }
            Note { text:Number(app.replayState.seconds).toFixed(2)+qsTranslate("SDRX", " 秒 · 最多 32 MiB") }
            FlatButton {
                compact:true
                label:app.replayState.busy ? qsTranslate("SDRX","取消导出") : qsTranslate("SDRX", "保存片段")
                enabled:app.replayState.busy || app.replayState.seconds>0
                onClicked:app.replayState.busy ? app.cancelReplayExport() : app.saveReplay()
            }
            FlatButton { compact:true; label:qsTranslate("SDRX", "回放片段"); enabled:!!app.replayState.file && !app.recordingAudio && !app.recordingIq; onClicked:app.playReplay() }
        }
        Heading { text: qsTranslate("SDRX", "天线尺寸") }
        Note { text: qsTranslate("SDRX", "按当前 VFO，自由空间波长 ") + (299792458/app.activeFrequency).toFixed(3) + qsTranslate("SDRX", " m，半波偶极总长 ") + (0.95*299792458/app.activeFrequency/2).toFixed(3)+qsTranslate("SDRX", " m（缩短系数 0.95）。") }
    }
    ColumnLayout { visible: root.page===3; Layout.fillWidth: true
        Heading { text: qsTranslate("SDRX", "接收基带输入") } SelectField { Layout.fillWidth: true; model: app.sourceModes; currentIndex: app.sourceChoiceIndex; onActivated: i=>app.selectSource(i) }
        Note { text: app.sourceName + "   ·   " + app.sampleRate.toFixed(0) + " Sa/s" }
        FlatButton { label: qsTranslate("SDRX", "打开本地 I/Q"); onClicked: iqDialog.open() }
        Note { text: qsTranslate("SDRX", "硬件增益、天线和连接参数在主界面的设备卡中调整。发射信道可选文件、UDP 或硬件输出。") }
    }
    TransportViewer { id:tvViewer; parent:Overlay.overlay }
    FileDialog { id: savedTv; nameFilters:["MPEG-TS (*.ts *.mts)"]; onAccepted:tvViewer.showFile(selectedFile) }
    FileDialog { id: iqDialog; nameFilters: ["I/Q (*.sdriq *.wav *.sigmf-meta)"]; onAccepted: app.loadWavFile(selectedFile) }
    FileDialog { id: mediaDialog; nameFilters:root.txKey==="dab" ? ["ETI(NI) (*.eti)"] : ["dvbs","dvbs2","dvbt","dvbt2"].includes(root.txKey) ? ["MPEG-TS (*.ts)"] : root.txKey.startsWith("atv") ? [qsTranslate("SDRX", "图像 (*.png *.jpg *.bmp)")] : root.txKey==="iqfile" ? ["I/Q (*.sdriq)"] : [qsTranslate("SDRX", "音频 (*.wav *.flac *.mp3)")]; onAccepted: root.media=selectedFile }
    FileDialog { id: aptDialog; fileMode: FileDialog.SaveFile; defaultSuffix: "png"; nameFilters: [qsTranslate("SDRX", "图像 (*.png)")]; onAccepted: app.saveAptImage(root.imageChannel,selectedFile) }
}
