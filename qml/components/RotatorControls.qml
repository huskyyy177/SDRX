import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: panel
    required property var sky
    required property var aircraft
    required property real siteLatitude
    required property real siteLongitude
    required property var satellite
    readonly property bool following: follow.running
    property string aircraftUid: ""
    function aircraftAngles() {
        const a=aircraft
        if (!a || a.kind!=="adsb" || !Number.isFinite(a.altFt) || Date.now()-a.time>15000) return null
        return app.aircraftLook(siteLatitude,siteLongitude,a.lat,a.lon,a.altFt)
    }
    property real lastAz: NaN
    property real lastEl: NaN
    Layout.fillWidth: true

    RowLayout {
        Layout.fillWidth: true
        SelectField {
            id: protocol; objectName: "rotatorProtocolChoice"; model: ["rotctld", "GS-232 A/B", "SPID ROT2Prog"]
            enabled: !app.rotator.active; Accessible.name: qsTranslate("SDRX", "云台协议")
        }
        InputField {
            id: address; Layout.fillWidth: true; enabled: !app.rotator.active
            text: protocol.currentIndex===0 ? "127.0.0.1:4533" : ""
            placeholderText: protocol.currentIndex===0 ? qsTranslate("SDRX", "主机:端口") : qsTranslate("SDRX", "COM 口或 tcp://主机:端口")
            Accessible.name: qsTranslate("SDRX", "云台连接地址")
        }
        InputField {
            id: baud; visible: protocol.currentIndex!==0; enabled: !app.rotator.active
            text: "9600"; Layout.preferredWidth: 72; Accessible.name: qsTranslate("SDRX", "串口波特率")
        }
        FlatButton { compact: true; label: app.rotator.active ? qsTranslate("SDRX", "断开") : qsTranslate("SDRX", "连接")
            onClicked: {
                if (app.rotator.active) { follow.stop(); app.rotator.disconnectDevice() }
                else app.rotator.connectDevice(["rotctld","gs232","spid"][protocol.currentIndex], address.text, Number(baud.text))
            }
        }
    }
    Text {
        Layout.fillWidth: true; wrapMode:Text.Wrap; color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
        text: app.rotator.status + (app.rotator.ready ? qsTranslate("SDRX", "    方位 ") + app.rotator.azimuth.toFixed(1) + qsTranslate("SDRX", "°    仰角 ") + app.rotator.elevation.toFixed(1) + "°" : "")
    }
    RowLayout {
        Layout.fillWidth: true
        SelectField { id: source; Layout.fillWidth:true; objectName: "rotatorTargetChoice"; model: [qsTranslate("SDRX", "手动角度"), qsTranslate("SDRX", "卫星"), qsTranslate("SDRX", "天体"), qsTranslate("SDRX", "选中的 ADS-B 飞机")]; enabled: !follow.running }
        InputField { id: az; visible: source.currentIndex===0; placeholderText: qsTranslate("SDRX", "方位 °"); Layout.preferredWidth: 80; Accessible.name: qsTranslate("SDRX", "指令方位角") }
        InputField { id: el; visible: source.currentIndex===0; placeholderText: qsTranslate("SDRX", "仰角 °"); Layout.preferredWidth: 80; Accessible.name: qsTranslate("SDRX", "指令仰角") }
    }
    RowLayout {
        Layout.fillWidth:true
        FlatButton { compact: true; label: source.currentIndex===0 ? qsTranslate("SDRX", "转向") : qsTranslate("SDRX", "开始跟踪")
            enabled: !app.geo.automated && app.rotator.ready && !follow.running && (source.currentIndex!==3 || !!panel.aircraftAngles()) && (source.currentIndex!==0 || (az.text.length>0 && el.text.length>0 && Number(az.text)>=0 && Number(az.text)<=360 && Number(el.text)>=0 && Number(el.text)<=180))
            onClicked: {
                if (source.currentIndex===0) app.rotator.point(Number(az.text),Number(el.text))
                else { panel.lastAz=NaN; panel.lastEl=NaN; panel.aircraftUid=panel.aircraft ? panel.aircraft.uid : ""; follow.start() }
            }
        }
        FlatButton { compact: true; label: qsTranslate("SDRX", "停止转动"); enabled: app.rotator.ready; onClicked: { follow.stop(); app.geo.stopRotor() } }
    }
    Timer {
        id: follow; interval: 1000; repeat: true; triggeredOnStart: true
        onTriggered: {
            if (!app.rotator.ready) { stop(); return }
            if (source.currentIndex===3 && (!panel.aircraft || panel.aircraft.uid!==panel.aircraftUid)) {
                app.rotator.stopMotion(); stop(); return
            }
            const target = source.currentIndex===1 ? panel.satellite : source.currentIndex===3 ? panel.aircraftAngles() : panel.sky
            if (!target || !Number.isFinite(target.az) || !Number.isFinite(target.el) || target.el<0) {
                if (Number.isFinite(panel.lastAz)) app.rotator.stopMotion()
                panel.lastAz=NaN; panel.lastEl=NaN; return
            }
            const azimuth = (target.az % 360 + 360) % 360
            if (Number.isFinite(panel.lastAz) && Math.abs(azimuth-panel.lastAz)<0.5 && Math.abs(target.el-panel.lastEl)<0.5) return
            if (!app.rotator.point(azimuth,target.el)) { stop(); return }
            panel.lastAz=azimuth; panel.lastEl=target.el
        }
    }
    Connections { target:app.geo; function onJobsChanged(){if(app.geo.automated && follow.running){ follow.stop(); app.rotator.stopMotion() }} }
    Connections { target: app.rotator; function onChanged() { if (!app.rotator.ready) follow.stop() } }
}
