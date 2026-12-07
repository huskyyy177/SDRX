import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: panel
    Layout.fillWidth: true
    CheckBox { id: visibleControls; objectName: "stationHardwareToggle"; text: qsTranslate("SDRX", "飞梭、射频前端与外部仪器"); palette.windowText: Theme.text }
    ColumnLayout {
        visible: visibleControls.checked; Layout.fillWidth: true
        component LabelText: Text { color: Theme.textMuted; font.pixelSize: Theme.smallSize; textFormat: Text.PlainText; wrapMode: Text.Wrap }
        RowLayout {
            FlatButton { label: app.shuttle.active ? qsTranslate("SDRX", "断开飞梭") : qsTranslate("SDRX", "连接 Contour 飞梭"); onClicked: app.shuttle.active ? app.shuttle.close() : app.shuttle.open() }
            LabelText { Layout.fillWidth: true; text: app.shuttle.status || qsTranslate("SDRX", "内轮逐步调谐，外环连续调谐，首键静音") }
        }
        SelectField { id: device; objectName: "stationDeviceChoice"; model: [qsTranslate("SDRX", "LimeRFE 接收前端"), qsTranslate("SDRX", "VISA / SCPI 仪器"), qsTranslate("SDRX", "Shelly Gen2+ 插座")]; Accessible.name: qsTranslate("SDRX", "外部设备") }
        ColumnLayout {
            visible: device.currentIndex===0; Layout.fillWidth: true
            RowLayout {
                InputField { id: serial; Layout.preferredWidth: 90; placeholderText: qsTranslate("SDRX", "COM 口") }
                SelectField { id: band; objectName: "stationBandChoice"; Layout.fillWidth: true; model: [qsTranslate("SDRX", "宽带低段"), qsTranslate("SDRX", "宽带高段"), "HF", "70 MHz", "145 MHz", "220 MHz", "435 MHz", "920 MHz", "1.28 GHz", "2.4 GHz", "3.5 GHz"]; Accessible.name: qsTranslate("SDRX", "LimeRFE 接收滤组") }
            }
            RowLayout {
                CheckBox { id: notch; text: qsTranslate("SDRX", "FM 陷波"); palette.windowText: Theme.text }
                SelectField { id: attenuation; objectName: "stationAttenuationChoice"; model: ["0 dB", "2 dB", "4 dB", "6 dB", "8 dB", "10 dB", "12 dB", "14 dB"]; Accessible.name:qsTranslate("SDRX", "前端衰减") }
                FlatButton { compact:true; label:qsTranslate("SDRX", "读状态"); enabled:!app.instruments.busy; onClicked:app.instruments.lime(serial.text,band.currentIndex+1,notch.checked,attenuation.currentIndex,false) }
                FlatButton { compact:true; label:qsTranslate("SDRX", "应用接收设置"); enabled:!app.instruments.busy; onClicked:app.instruments.lime(serial.text,band.currentIndex+1,notch.checked,attenuation.currentIndex,true) }
            }
        }
        ColumnLayout {
            visible: device.currentIndex===1; Layout.fillWidth:true
            InputField { id: resource; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "VISA 资源名，如 GPIB0::5::INSTR") }
            RowLayout {
                InputField { id: command; Layout.fillWidth:true; text:"*IDN?"; Accessible.name:qsTranslate("SDRX", "SCPI 指令") }
                FlatButton { label:qsTranslate("SDRX", "发送"); enabled:!app.instruments.busy && resource.text.trim().length>0; onClicked:app.instruments.visa(resource.text,command.text) }
            }
        }
        ColumnLayout {
            visible: device.currentIndex===2; Layout.fillWidth:true
            RowLayout {
                InputField { id: address; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "插座主机或 IP 地址") }
                NumberField { id: channel; from:0; to:255; value:0; Accessible.name:qsTranslate("SDRX", "插座输出编号") }
            }
            RowLayout {
                enabled:!app.instruments.busy && address.text.trim().length>0
                FlatButton { label:qsTranslate("SDRX", "查询"); onClicked:app.instruments.outlet(address.text,channel.value,"read") }
                FlatButton { label:qsTranslate("SDRX", "开启"); onClicked:app.instruments.outlet(address.text,channel.value,"on") }
                FlatButton { label:qsTranslate("SDRX", "关闭"); onClicked:app.instruments.outlet(address.text,channel.value,"off") }
            }
        }
        LabelText { text:app.instruments.status; visible:text.length>0; Layout.fillWidth:true }
    }
}
