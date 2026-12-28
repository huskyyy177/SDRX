import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

ColumnLayout {
    id: root
    objectName: "radioWorkbench"
    Layout.fillWidth: true
    spacing: 10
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
    SegmentedControl { Layout.fillWidth: true; model: [qsTranslate("SDRX", "接收信道"),qsTranslate("SDRX", "发射信道"),qsTranslate("SDRX", "设备")]; currentIndex: root.page; onActivated: index=>root.page=index }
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
    ColumnLayout { visible: root.page===2; Layout.fillWidth: true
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
