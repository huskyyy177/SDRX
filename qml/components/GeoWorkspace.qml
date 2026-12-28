import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

Rectangle {
    id:root
    color:Theme.bg
    property int page:0
    property Item mapHost
    property bool spectrum:true
    property var skyObjects:[]
    property var localObjects:[]
    property var strength:[]
    property double archiveTime:0
    property var frozen:[]
    property bool autoTune:true
    property bool showNearby:true
    property string selectedNorad:""
    property string requestedOrbit:""
    property string requestedForecast:""
    Component.onCompleted:{
        const saved=app.geo.station
        if(saved.lat!==undefined) {
            lat.text=String(saved.lat);lon.text=String(saved.lon)
            downlink.text=String(saved.hz);tle.text=saved.tle||""
            queue.restoreMode(saved.mode)
        }
    }
    readonly property bool playback:app.playbackDuration>0
    readonly property bool recorded:archiveTime>0 || playback
    // Empty text converts to zero in JS. Only make an observer from two
    // explicit, valid coordinates, including when viewing recorded targets.
    readonly property bool siteValid: !!lat.text.trim() && !!lon.text.trim() &&
                                      Math.abs(Number(lat.text))<=90 && Math.abs(Number(lon.text))<=180
    readonly property var siteFix: siteValid ? ({lat:Number(lat.text),lon:Number(lon.text)}) : null
    readonly property var selected:stationChart.selected
    signal dockRequested()
    signal closeRequested()
    signal openIq()
    signal calendarRequested()
    function openMcp() {page=5;mission.section=3}
    function openPlan(target) {mission.adopt(target);page=5}
    function choose(m) {
        if(!m || !m.hz || app.geo.automated || recorded || m.uid==="sample/orbit") return
        if(m.vfo!==undefined && app.vfos.some(v=>v.present && v.id===m.vfo)) app.activeVfo=m.vfo
        if(Math.abs(app.activeFrequency-m.hz)>0.5 || m.mode) app.geo.tune(m.hz,m.mode||"")
    }
    function matchFrequency() {
        if(page!==0 || !visible || recorded || app.passTracking.active) return
        const f=app.activeFrequency
        const same=m=>m.hz && Math.abs(m.hz-f)<1
        if(selected && same(selected)) return
        const m=stationChart.shown.find(same)
        if(m) stationChart.selectedUid=m.uid
    }
    function selectMarker(m) {
        stationChart.focusFix(m)
        if(autoTune) choose(m)
    }
    function showEvent(row) {
        if(playback && row.stream===app.wavPath && row.fileMs!==undefined) {
            archiveTime=0;page=0;app.seekPlayback(row.fileMs/1000)
            return
        }
        frozen=row.mission ? app.geo.missionSnapshot(row.mission,row.time) :
               row.stream && row.stream!=="live"?[]:app.geo.snapshot(row.time)
        if(row.lat!==undefined && !frozen.some(m=>m.uid===row.uid)) frozen=frozen.concat([row])
        archiveTime=row.time;page=0
        Qt.callLater(()=>{ if(row.lat!==undefined) stationChart.focusFix(row) })
    }
    function predict(days) {
        if(app.geo.computing || !siteValid) return
        resetForecast()
        requestedOrbit=JSON.stringify([tle.text,lat.text,lon.text,downlink.text])
        requestedForecast=app.geo.predict(tle.text,Number(lat.text),Number(lon.text),Number(downlink.text),days)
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
    component Note: Text {
        textFormat: Text.PlainText; color: Theme.textMuted; font.family: Theme.fontSans; font.pixelSize: Theme.smallSize
        wrapMode: Text.Wrap; Layout.fillWidth: true
    }
    component Heading: Text { color: Theme.text; font.family: Theme.fontSans; font.pixelSize: Theme.bodySize; font.bold: true }
    component Panel:Rectangle {
        color:Theme.surface;radius:Theme.radius;border.color:Theme.border
        Layout.fillHeight:true
    }
    component Rail:ScrollView {
        clip:true;contentWidth:availableWidth
        rightPadding:effectiveScrollBarWidth
        ScrollBar.horizontal.policy:ScrollBar.AlwaysOff
    }
    Connections {
        target:app.geo
        function onAptReady(image,orbit,utc) {stationChart.loadAptFile(image,orbit,utc,0)}
        function onStationChanged() {
            const saved=app.geo.station
            lat.text=String(saved.lat);lon.text=String(saved.lon);downlink.text=String(saved.hz)
            tle.text=saved.tle||"";queue.restoreMode(saved.mode)
        }
        function onCatalogChanged() {
            if(app.geo.updating || !root.selectedNorad || !app.geo.feed || app.geo.automated) return
            const row=app.geo.catalog.find(o=>o.norad===Number(root.selectedNorad))
            if(row && row.tle!==tle.text && automatic.checked) {
                tle.text=row.tle
                if(root.visible) root.predict(1)
            }
        }
        function onPredictionChanged() {
            if(!app.geo.computing && app.geo.prediction.track && app.geo.prediction.forecastId === root.requestedForecast &&
               root.requestedOrbit===JSON.stringify([tle.text,lat.text,lon.text,downlink.text])) {
                root.forecast=app.geo.prediction
                root.satellite=app.geo.prediction
            }
        }
    }
    Connections {
        target:app
        function onSourceChanged() {root.archiveTime=0}
        function onSettingsChanged() {root.matchFrequency()}
        function onTuningChanged() {root.matchFrequency()}
    }
    ColumnLayout {
        anchors.fill:parent;anchors.margins:9;spacing:7
        RowLayout {
            Layout.fillWidth:true
            Text {text:"SDRX";visible:root.width>1190*Theme.uiScale;color:Theme.accent;font.family:Theme.fontMono;font.bold:true;font.pixelSize:Theme.headingSize+2;font.letterSpacing:2}
            SegmentedControl {
                objectName:"geoPages";Layout.fillWidth:true;Layout.maximumWidth:780*Theme.uiScale
                model:[qsTranslate("SDRX", "地理空间"),qsTranslate("SDRX", "卫星过境"),qsTranslate("SDRX", "解码数据"),qsTranslate("SDRX", "传播分析"),qsTranslate("SDRX", "图层工具"),qsTranslate("SDRX", "任务中心")]
                currentIndex:root.page;onActivated:i=>root.page=i
            }
            Item {Layout.fillWidth:true}
            FlatButton {compact:true;visible:root.page===0;label:qsTranslate("SDRX", "频谱");checked:root.spectrum;onClicked:root.spectrum=!root.spectrum}
            FlatButton {compact:true;label:qsTranslate("SDRX", "并排");onClicked:root.dockRequested()}
            FlatButton {compact:true;label:qsTranslate("SDRX", "返回接收机");onClicked:root.closeRequested()}
        }
        RowLayout {
            visible:root.page===0;Layout.fillHeight:true;Layout.fillWidth:true;spacing:8
            Panel {
                Layout.preferredWidth:Math.min(root.width*.185,252*Theme.uiScale)
                Layout.minimumWidth:162
                ColumnLayout {
                    anchors.fill:parent;anchors.margins:10
                    RowLayout {
                        Layout.fillWidth:true
                        Heading {text:qsTranslate("SDRX", "目标")}
                        Note {text:targets.count+" / "+stationChart.shown.length;horizontalAlignment:Text.AlignRight}
                    }
                    SelectField {id:kind;Layout.fillWidth:true;model:[qsTranslate("SDRX", "全部类别"),qsTranslate("SDRX", "卫星"),qsTranslate("SDRX", "航空"),qsTranslate("SDRX", "海事"),qsTranslate("SDRX", "地面"),qsTranslate("SDRX", "当前频率")]}
                    ListView {
                        id:targets;Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:3
                        model:stationChart.shown.filter(m=>{
                            const group=m.kind==="sat"?1:["adsb","airport"].includes(m.kind)?2:["ais","port","route"].includes(m.kind)?3:4
                            return !kind.currentIndex || kind.currentIndex===group || (kind.currentIndex===5 && m.hz && Math.abs(m.hz-app.activeFrequency)<1)
                        })
                        delegate:ItemDelegate {
                            required property var modelData
                            width:ListView.view.width;height:50*Theme.uiScale
                            background:Rectangle {radius:4;color:stationChart.selectedUid===modelData.uid?Theme.accentSoft:Theme.surfaceAlt}
                            contentItem:Column {
                                Text {width:parent.width;text:modelData.call||modelData.id;color:Theme.text;font.bold:true;font.pixelSize:Theme.bodySize;elide:Text.ElideRight;textFormat:Text.PlainText}
                                Text {width:parent.width;text:stationChart.layerName(modelData)+"   "+(modelData.hz?app.formatFrequency(modelData.hz):modelData.source||"");color:Theme.textMuted;font.pixelSize:Theme.smallSize;elide:Text.ElideRight}
                            }
                            onClicked:root.selectMarker(modelData)
                        }
                    }
                    FlatButton {Layout.fillWidth:true;label:qsTranslate("SDRX", "管理解码器");onClicked:root.page=2}
                    FlatButton {Layout.fillWidth:true;label:qsTranslate("SDRX", "加载历史轨道示例");visible:!root.exampleOrbit.name && !root.recorded;onClicked:root.previewOrbit()}
                }
            }
            Panel {
                Layout.fillWidth:true
                ColumnLayout {
                    id:mapSlot;anchors.fill:parent;anchors.margins:8
                    StationMap {
                        id: stationChart
                        parent:docked ? root.mapHost : mapSlot
                        Layout.fillHeight:!docked
                        explorer:!docked
                        propagation:propagation.result.path||[]
                        onMarkerPicked:m=>{if(root.autoTune)root.choose(m)}
                        onLayerReady: error => mapFileError.text=error
                        docked: !!root.mapHost && root.mapHost.pinned
                        scrollViewport: docked ? root.mapHost.viewport : null
                        Layout.fillWidth: true
                        delayCurves:root.tdoaResult.curves || []
                        track:root.track
                        passForecast:root.exampleOrbit.name ? root.exampleOrbit : root.forecast
                        exampleEpoch:root.exampleOrbit.utc || 0
                        onExampleRequested:root.previewOrbit()
                        skyObjects:root.skyObjects
                        markers: {
                            if (!root.visible && !docked && !rotor.following) return []
                            const local=Array.from(root.localObjects)
                            if (root.siteValid)
                                local.push({uid:"observer",kind:"site",id:qsTranslate("SDRX","观测站"),lat:root.siteFix.lat,lon:root.siteFix.lon})
                            for (const [index,p] of (root.tdoaResult.fixes || []).entries())
                                local.push({uid:"tdoa/"+index,kind:"tdoa",id:"TDOA "+(index+1),hz:root.tdoaResult.hz,lon:p.lon,lat:p.lat,source:qsTranslate("SDRX","时差交点")})
                            if(root.archiveTime) return Array.from(root.frozen).concat(local)
                            if(root.playback && !root.exampleOrbit.name) return Array.from(app.geo.history).concat(local)
                            const result=local.concat(Array.from(root.strength),root.showNearby?Array.from(app.nearby.geoMarkers):[])
                            for (const channel of app.radioChannels)
                                for (const target of channel.targets) result.push(target)
                            const satellite=root.mapSatellite
                            if (satellite.lat!==undefined && (!root.playback || root.exampleOrbit.name)) {
                                const sample=!!root.exampleOrbit.name
                                result.push({uid:sample ? "sample/orbit" : "orbit",kind:"sat",id:satellite.name,
                                             lat:satellite.lat,lon:satellite.lon,altKm:satellite.alt,hz:sample?0:app.geo.task.kind==="sat"?app.geo.task.hz:Number(downlink.text),mode:queue.mode,
                                             source:sample ? qsTranslate("SDRX", "历史星历") : "SGP4"})
                            }
                            return root.playback?result:result.concat(Array.from(app.aprsNetwork.targets))
                        }
                    }
                }
            }
            Panel {
                Layout.preferredWidth:Math.min(root.width*.24,315*Theme.uiScale)
                Rail {
                    id:detailScroll;anchors.fill:parent;anchors.margins:11
                    ColumnLayout {
                        width:detailScroll.availableWidth;spacing:9
                        Heading {text:qsTranslate("SDRX", "目标详情")}
                        Note {text:root.selected?[root.selected.id,root.selected.call,root.selected.source,stationChart.trafficText(root.selected),stationChart.rangeFromSite(root.selected)].filter(Boolean).join("\n"):qsTranslate("SDRX", "点选地图目标，或在解码数据中心挂载接收模块。");color:Theme.text}
                        Note {visible:!!root.selected;text:root.selected?root.selected.lat.toFixed(5)+"°  "+root.selected.lon.toFixed(5)+"°\n"+(root.selected.hz?app.formatFrequency(root.selected.hz):"")+(root.selected.dbfs!==undefined?"   "+root.selected.dbfs.toFixed(1)+" dBFS":"")+"\n"+(root.selected.detail||""):"";wrapMode:Text.WrapAnywhere}
                        FlatButton {visible:!!root.selected && !!root.selected.hz;enabled:!root.recorded && !app.geo.automated;label:qsTranslate("SDRX", "调谐至目标");onClicked:root.choose(root.selected)}
                        FlatButton {
                            visible:!!root.selected && root.selected.uid!=="observer" && root.selected.uid!=="sample/orbit"
                            label:root.selected && root.selected.kind==="sat"?qsTranslate("SDRX", "规划卫星过境"):qsTranslate("SDRX", "创建观测任务")
                            enabled:!root.recorded
                            onClicked: {
                                if(root.selected.kind==="sat") root.page=1
                                else root.openPlan(root.selected)
                            }
                        }
                        CheckBox {text:qsTranslate("SDRX", "点选时联动 VFO");checked:root.autoTune;onClicked:root.autoTune=checked}
                        CheckBox {text:qsTranslate("SDRX", "卫星覆盖圈");checked:stationChart.footprint;onClicked:stationChart.footprint=checked}
                        Heading {text:qsTranslate("SDRX", "接收机")}
                        Note {text:app.formatFrequency(app.activeFrequency)+"  ·  "+app.demodModes[app.activeMode]+"\n"+app.signalDbfs.toFixed(1)+" dBFS"}
                        RowLayout {
                            FlatButton {label:qsTranslate("SDRX", "航空 AM");compact:true;onClicked:app.geo.tune(app.activeFrequency,"AM")}
                            FlatButton {label:qsTranslate("SDRX", "海事 NFM");compact:true;onClicked:app.geo.tune(app.activeFrequency,"NFM")}
                        }
                        RowLayout {
                            FlatButton {compact:true;label:app.recordingAudio?qsTranslate("SDRX", "结束音频"):qsTranslate("SDRX", "录音");checked:app.recordingAudio;enabled:!app.geo.automated;onClicked:app.toggleAudioRecording()}
                            FlatButton {compact:true;label:app.recordingIq?qsTranslate("SDRX", "结束 IQ"):qsTranslate("SDRX", "录 IQ");checked:app.recordingIq;enabled:!app.geo.automated;onClicked:app.toggleIqRecording()}
                        }
                        Note {text:qsTranslate("SDRX", "观测站   ")+(root.siteValid?lat.text+"°, "+lon.text+"°":"—")}
                        FlatButton {label:qsTranslate("SDRX", "编辑站址与星历");onClicked:root.page=1}
                        FlatButton {visible:app.geo.automated;label:qsTranslate("SDRX", "结束当前任务");onClicked:app.geo.cancel(-1)}
                    }
                }
            }
        }
        RowLayout {
            visible:root.page===0;Layout.fillWidth:true
            FlatButton {label:qsTranslate("SDRX", "打开 IQ");compact:true;onClicked:root.openIq()}
            FlatButton {label:app.running?qsTranslate("SDRX", "暂停"):qsTranslate("SDRX", "播放");visible:root.playback;compact:true;onClicked:app.toggleRunning()}
            FlatButton {label:qsTranslate("SDRX", "退出历史");visible:root.archiveTime>0;compact:true;onClicked:root.archiveTime=0}
            Note {text:root.archiveTime?new Date(root.archiveTime).toISOString():root.playback?(app.geo.replayUtc?new Date(app.geo.replayUtc).toISOString():qsTranslate("SDRX", "相对时间 · 按文件位置重建")):qsTranslate("SDRX", "实时  ·  ")+(app.running?qsTranslate("SDRX", "正在接收"):qsTranslate("SDRX", "接收机已停止"));color:Theme.accent;Layout.maximumWidth:315*Theme.uiScale}
            Slider {objectName:"geoTimeline";Layout.fillWidth:true;enabled:root.playback;from:0;to:Math.max(.001,app.playbackDuration);value:app.playbackPosition;onPressedChanged:if(!pressed && enabled){root.archiveTime=0;app.seekPlayback(value)}}
            Text {color:Theme.textMuted;text:root.playback?app.playbackPosition.toFixed(1)+" / "+app.playbackDuration.toFixed(1)+" s":qsTranslate("SDRX", "历史报文可在解码数据中心定位")}
        }
        RowLayout {
            visible:root.page===1;Layout.fillWidth:true;Layout.fillHeight:true
            Panel {
                Layout.preferredWidth:Math.min(root.width*.46,645*Theme.uiScale)
                Rail {
                    id:satScroll;objectName:"satelliteControls";anchors.fill:parent;anchors.margins:12
                    ColumnLayout {
                        width:satScroll.availableWidth;spacing:8
                        RowLayout {
                            Heading {text:qsTranslate("SDRX", "观测站与星历")}
                            Item {Layout.fillWidth:true}
                            FlatButton {objectName:"saveStation";compact:true;label:qsTranslate("SDRX", "保存站址与下行");enabled:root.siteValid;onClicked:app.geo.remember(Number(lat.text),Number(lon.text),tle.text,Number(downlink.text),queue.mode)}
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
                        RowLayout {
                            Layout.fillWidth:true
                            SelectField {id:group;Layout.fillWidth:true;model:["amateur","weather","stations","noaa","science","active"];Component.onCompleted:currentIndex=Math.max(0,model.indexOf(app.geo.feed.split("/")[0]))}
                            SelectField {id:orbitFormat;Layout.preferredWidth:105*Theme.uiScale;model:["OMM","TLE"];currentIndex:app.geo.feed.endsWith("/TLE")?1:0}
                            FlatButton {compact:true;label:app.geo.updating?qsTranslate("SDRX", "更新中"):qsTranslate("SDRX", "更新");enabled:!app.geo.updating;onClicked:app.geo.updateCatalog(group.currentText+(orbitFormat.currentIndex?"/TLE":""),automatic.checked)}
                            FlatButton {objectName:"importOrbit";compact:true;label:qsTranslate("SDRX", "导入");onClicked:orbitFile.open()}
                        }
                        CheckBox {id:automatic;text:qsTranslate("SDRX", "每 6 小时更新 CelesTrak ")+app.geo.feed;checked:!!app.geo.feed;onClicked:app.geo.updateCatalog(checked?group.currentText+(orbitFormat.currentIndex?"/TLE":""):"",checked)}
                        FileDialog {id:orbitFile;nameFilters:["TLE / OMM (*.txt *.tle *.json *.omm)"];onAccepted:app.geo.importCatalog(selectedFile)}
                        InputField {id:filter;Layout.fillWidth:true;visible:app.geo.catalog.length>0;placeholderText:qsTranslate("SDRX", "按 NORAD 或卫星名筛选")}
                        RowLayout {
                            visible:app.geo.catalog.length>0;Layout.fillWidth:true
                            SelectField {
                                id:catalog;Layout.fillWidth:true;implicitContentWidthPolicy:ComboBox.ContentItemImplicitWidth
                                model:app.geo.catalog.filter(row=>row.label.toLowerCase().includes(filter.text.toLowerCase()))
                                textRole:"label"
                                function applyEntry(i) {if(i>=0 && i<count){tle.text=model[i].tle;root.selectedNorad=String(model[i].norad);catalogNorad.text=root.selectedNorad}}
                                onActivated:i=>applyEntry(i)
                            }
                            FlatButton {compact:true;label:qsTranslate("SDRX", "载入");enabled:catalog.currentIndex>=0;onClicked:catalog.applyEntry(catalog.currentIndex)}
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
                        TextArea { id: tle; objectName:"satelliteTle"; onTextChanged: {root.resetForecast();root.satellite=({});if(activeFocus)root.selectedNorad=""} Layout.fillWidth: true; Layout.preferredHeight: 86; placeholderText: qsTranslate("SDRX", "输入卫星的两行 TLE"); wrapMode: TextEdit.WrapAnywhere; selectByMouse: true; font.family: Theme.fontMono }
                        RowLayout { Layout.fillWidth: true
                            InputField { id: downlink; onTextChanged:root.resetForecast(); Component.onCompleted:text=String(Math.round(app.activeFrequency)); Layout.fillWidth: true; Accessible.name: qsTranslate("SDRX", "卫星下行频率 Hz") }
                            FlatButton { enabled:root.siteValid && !app.geo.computing; label: qsTranslate("SDRX", "预报 24 小时"); onClicked: {root.predict(1)} }
                        }
                        Note { visible:!!text; text:root.forecast.error || (root.forecast.track ? ("AOS  " + (root.forecast.aos || "—") + "     LOS  " + (root.forecast.los || "—")) : "") }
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
                                enabled:app.passTracking.active || root.siteValid
                                onClicked: {
                                    if (app.passTracking.active) app.stopPassTracking()
                                    else app.startPassTracking(tle.text, Number(lat.text), Number(lon.text), Number(downlink.text), passPreset.currentIndex-1)
                                }
                            }
                        }
                        Note { text: app.passTracking.status; visible: text.length>0 }
                        Heading { text: qsTranslate("SDRX", "天线云台") }
                        RotatorControls { id: rotor; sky:root.sky; satellite:root.satellite; aircraft:stationChart.selected
                            siteLatitude:root.siteValid ? Number(lat.text) : NaN; siteLongitude:root.siteValid ? Number(lon.text) : NaN }
                    }
                }
            }
            Panel {
                Layout.fillWidth:true
                PassQueue {id:queue;anchors.fill:parent;anchors.margins:12;prediction:root.forecast;siteValid:root.siteValid;onForecastRequested:days=>root.predict(days)}
            }
        }
        DecoderHub {
            id:decoded; objectName:"missionHub"; site:root.siteFix;visible:root.page===2;Layout.fillHeight:true;Layout.fillWidth:true
            onLocate:row=>root.showEvent(row)
            onPlan:row=>{
                if (row.kind==="sat") root.page=1
                else root.openPlan(row)
            }
            onBackToReport:{root.page=5;mission.section=2}
        }
        MissionCenter {
            id:mission;objectName:"missionCenter"
            visible:root.page===5;Layout.fillHeight:true;Layout.fillWidth:true
            onGoTo:page=>root.page=page
            onCalendarRequested:root.calendarRequested()
            onShowEvents:job=>{decoded.showMission(job,0);root.page=2}
            onShowImage:(path,orbit,utc,channel)=>{
                stationChart.loadAptFile(path,orbit,utc,channel);root.page=0
            }
        }
        PropagationPanel {
            id:propagation;visible:root.page===3;Layout.fillHeight:true;Layout.fillWidth:true
            siteLat:root.siteValid ? Number(lat.text) : NaN;siteLon:root.siteValid ? Number(lon.text) : NaN;target:root.selected
            onShowPath:root.page=0
            onSampled:root.strength=app.geo.query('"kind":"sample"',0,0)
        }
        Rail {
            id:options;visible:root.page===4;Layout.fillHeight:true;Layout.fillWidth:true
            RowLayout {
                width:options.availableWidth;spacing:20
                ColumnLayout {
                    Layout.fillWidth:true;Layout.preferredWidth:520;Layout.alignment:Qt.AlignTop
                    Heading {text:qsTranslate("SDRX", "台站与海图")}
                    CheckBox {text:qsTranslate("SDRX", "显示已下载的机场和中继台");checked:root.showNearby;onClicked:root.showNearby=checked}
                    RowLayout {
                        FlatButton {label:qsTranslate("SDRX", "附近机场");enabled:root.siteValid && !app.nearby.busy;onClicked:app.nearby.select("OurAirports",Number(lat.text),Number(lon.text),100,true)}
                        FlatButton {label:qsTranslate("SDRX", "附近中继台");enabled:root.siteValid && !app.nearby.busy;onClicked:app.nearby.select("Hearham",Number(lat.text),Number(lon.text),100,true)}
                    }
                    Note {text:app.nearby.status||qsTranslate("SDRX", "按观测站筛选 100 km 内的 OurAirports 与 HearHam 数据")}
                    RowLayout {
                        FlatButton {label:qsTranslate("SDRX", "导入台站、港口和航道");onClicked:layerFile.open()}
                        FlatButton {label:qsTranslate("SDRX", "清除");onClicked:root.localObjects=[]}
                        FileDialog {id:layerFile;nameFilters:["GeoJSON (*.geojson *.json)"];onAccepted:root.localObjects=app.geo.loadLayer(selectedFile)}
                    }
                    Note {text:"GeoJSON Point / LineString · name, kind, hz, mode, description"}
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
                    CheckBox { id:aprsFeed; text:qsTranslate("SDRX", "APRS-IS 网关"); palette.windowText:Theme.text }
                    ColumnLayout { visible:aprsFeed.checked; Layout.fillWidth:true
                        RowLayout { Layout.fillWidth:true
                            InputField { id:aprsServer; Layout.fillWidth:true; placeholderText:qsTranslate("SDRX", "服务器:端口") }
                            InputField { id:aprsCall; Layout.preferredWidth:90; placeholderText:qsTranslate("SDRX", "呼号") }
                        }
                        RowLayout {
                            Note { text:qsTranslate("SDRX", "观测站半径 km") }
                            NumberField { id:aprsRadius; from:1; to:1000; value:50 }
                            FlatButton { label:app.aprsNetwork.active ? qsTranslate("SDRX", "断开网关") : qsTranslate("SDRX", "连接网关"); enabled:app.aprsNetwork.active || root.siteValid; onClicked:app.aprsNetwork.active ? app.aprsNetwork.close() : app.aprsNetwork.open(aprsServer.text,aprsCall.text,Number(lat.text),Number(lon.text),aprsRadius.value) }
                        }
                        Note { text:app.aprsNetwork.status; visible:text.length>0 }
                        Note { text:app.aprsNetwork.messages.slice(0,4).join("\n"); visible:text.length>0; Layout.fillWidth:true; wrapMode:Text.WrapAnywhere }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth:true;Layout.preferredWidth:520;Layout.alignment:Qt.AlignTop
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
            }
        }
        Text {visible:!!text;Layout.fillWidth:true;text:app.geo.archiveError||app.geo.status;elide:Text.ElideMiddle;color:app.geo.archiveError?Theme.warning:Theme.textMuted;font.pixelSize:Theme.smallSize;textFormat:Text.PlainText}
    }
    Timer { interval: 1000; running: (root.visible && root.page<=1) || (root.mapHost && root.mapHost.pinned) || rotor.following; repeat: true; triggeredOnStart: true
        onTriggered: {
            if (!root.siteValid) {
                root.sky=({});root.skyObjects=[];root.satellite=({});return
            }
            root.sky = app.observeSky(["sun","moon","star"][skyPick.currentIndex],Number(lat.text),Number(lon.text),Number(ra.text),Number(dec.text))
            const hz = app.passTracking.active ? app.passTracking.nominal : Number(downlink.text)
            const job=app.geo.task
            root.satellite = app.geo.automated && job.kind==="sat" ? app.observeSatellite(job.tle,job.lat,job.lon,job.hz,false)
                                            : tle.text ? app.observeSatellite(tle.text,Number(lat.text),Number(lon.text),hz,false) : ({})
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
}
