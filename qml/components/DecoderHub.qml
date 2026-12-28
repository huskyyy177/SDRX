import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id:root;spacing:8
    signal locate(var row)
    signal plan(var row)
    signal backToReport()
    property var mission: ({})
    property int offset: 0
    readonly property bool filtered: !!mission.id
    function showMission(job, first) {
        mission = job || ({})
        offset = first || 0
        selected = null
        error = ""
        refresh()
        events.positionViewAtBeginning()
    }
    property var site:null
    function mount(parallel) {
        const key=modulePick.model[modulePick.currentIndex].key
        const reference=key==="adsb" && referenceSite.checked && site?site:{}
        app.mountReceiver(key,parallel,45.45,170,false,reference)
    }
    property var rows:[]
    property var selected:null
    property string error:""
    function refresh() {
        if (filtered) {
            rows = app.geo.missionEvents(mission.id,100,offset)
            return
        }
        function utc(s) {
            s=s.trim()
            if(!s) return 0
            if(!/[T ]/.test(s)) s+="T00:00:00"
            return Date.parse(/[zZ]|[+-]\d\d:\d\d$/.test(s)?s:s+"Z")
        }
        const a=utc(fromField.text)
        const b=utc(toField.text)
        if(!isFinite(a)||!isFinite(b)||(b && a>b)){error=qsTranslate("SDRX", "请输入有效的 ISO 8601 时间范围");return}
        error=""
        rows=app.geo.query(search.text,a,b)
    }
    onVisibleChanged:if(visible)refresh()
    Timer {interval:1500;repeat:true;running:root.visible && !root.filtered && live.checked && app.running;onTriggered:root.refresh()}
    component Info:Text {color:Theme.text;font.pixelSize:Theme.bodySize;elide:Text.ElideRight;textFormat:Text.PlainText}
    RowLayout {
        Layout.fillWidth:true
        visible: !root.filtered
        SelectField {id:modulePick;Layout.fillWidth:true;model:app.rxModules;textRole:"label"}
        CheckBox {id:referenceSite;text:qsTranslate("SDRX", "站址解地面位");enabled:!!root.site;visible:modulePick.currentIndex>=0 && modulePick.model[modulePick.currentIndex].key==="adsb"}
        FlatButton {label:qsTranslate("SDRX", "挂载当前 VFO");enabled:!app.geo.automated;onClicked:root.mount(false)}
        FlatButton {label:qsTranslate("SDRX", "新建信道");enabled:!app.geo.automated;onClicked:root.mount(true)}
        SelectField {id:format;model:["CSV","JSON","GeoJSON"];Layout.preferredWidth:125*Theme.uiScale}
        FlatButton {label:qsTranslate("SDRX", "导出结果");enabled:root.rows.length>0;onClicked:save.open()}
        FileDialog {id:save;fileMode:FileDialog.SaveFile;defaultSuffix:format.currentText.toLowerCase();onAccepted:app.geo.exportRows(selectedFile,format.currentText,root.rows)}
    }
    ListView {
        visible: !root.filtered; Layout.fillWidth:true;Layout.preferredHeight:Math.min(145*Theme.uiScale,contentHeight);clip:true;model:app.radioChannels
        delegate:RowLayout {
            required property var modelData
            width:ListView.view.width;height:36*Theme.uiScale
            Info {text:"VFO "+modelData.name+"   "+modelData.label;Layout.preferredWidth:235*Theme.uiScale}
            Info {text:app.formatFrequency(modelData.frequency)+"    "+modelData.frames+qsTranslate("SDRX", " 帧");Layout.fillWidth:true}
            Info {text:modelData.rejected==null?qsTranslate("SDRX", "拒帧率 —"):qsTranslate("SDRX", "拒帧 ")+modelData.rejected+"   "+(100*modelData.rejected/Math.max(1,modelData.rejected+modelData.frames)).toFixed(2)+"%";Layout.preferredWidth:155*Theme.uiScale}
            Info {text:modelData.status;Layout.fillWidth:true;color:Theme.accent}
            FlatButton {label:qsTranslate("SDRX", "卸载");compact:true;enabled:!app.geo.automated;onClicked:app.unmountReceiver(modelData.id)}
        }
    }
    RowLayout {
        visible: root.filtered
        FlatButton {label:qsTranslate("SDRX", "返回任务");compact:true;onClicked:root.backToReport()}
        Info {text:root.mission.name || "";font.bold:true;Layout.fillWidth:true}
        Info {text:(root.offset+1)+" – "+(root.offset+root.rows.length)+" / "+(root.mission.archivedEvents||0)}
        FlatButton {label:qsTranslate("SDRX", "上一页");compact:true;enabled:root.offset>0;onClicked:root.showMission(root.mission,root.offset-100)}
        FlatButton {label:qsTranslate("SDRX", "下一页");compact:true;enabled:root.offset+root.rows.length<root.mission.archivedEvents;onClicked:root.showMission(root.mission,root.offset+100)}
        FlatButton {label:qsTranslate("SDRX", "全部报文");compact:true;onClicked:root.showMission({},0)}
    }
    RowLayout {
        visible: !root.filtered
        InputField {id:search;Layout.fillWidth:true;placeholderText:qsTranslate("SDRX", "协议、呼号、MMSI、ICAO、报文内容");onAccepted:root.refresh()}
        InputField {id:fromField;Layout.preferredWidth:195*Theme.uiScale;placeholderText:qsTranslate("SDRX", "起始 UTC · ISO 8601");onAccepted:root.refresh()}
        InputField {id:toField;Layout.preferredWidth:195*Theme.uiScale;placeholderText:qsTranslate("SDRX", "结束 UTC · ISO 8601");onAccepted:root.refresh()}
        CheckBox {id:live;text:qsTranslate("SDRX", "实时");checked:true}
        FlatButton {label:qsTranslate("SDRX", "检索");onClicked:root.refresh()}
    }
    Info {text:root.error||((root.filtered ? "" : qsTranslate("SDRX", "最新 ")+root.rows.length+qsTranslate("SDRX", " 条 / 上限 500    ·    "))+qsTranslate("SDRX", "UTC   /   协议   /   标识   /   信号强度   /   报文"));color:Theme.textMuted}
    RowLayout {
        Layout.fillHeight:true;Layout.fillWidth:true
        ListView {
            id:events;objectName:"decodedEvents";Layout.fillHeight:true;Layout.fillWidth:true;clip:true;model:root.rows
            ScrollBar.vertical:ScrollBar {}
            delegate:ItemDelegate {
                required property int index
                required property var modelData
                width:ListView.view.width;height:36*Theme.uiScale
                background:Rectangle {color:root.selected && root.selected.utc===modelData.utc && root.selected.detail===modelData.detail?Theme.accentSoft:index%2?Theme.surface:Theme.surfaceAlt}
                contentItem:RowLayout {
                    Info {text:modelData.utc.slice(5,19).replace("T"," ");font.family:Theme.fontMono;Layout.preferredWidth:137*Theme.uiScale}
                    Info {text:modelData.kind.toUpperCase();color:Theme.accent;Layout.preferredWidth:76*Theme.uiScale}
                    Info {text:modelData.call||modelData.id||modelData.source;Layout.preferredWidth:85*Theme.uiScale}
                    Info {text:modelData.dbfs===undefined?"—":modelData.dbfs.toFixed(1);Layout.preferredWidth:56*Theme.uiScale}
                    Info {text:modelData.detail||app.formatFrequency(modelData.hz);Layout.fillWidth:true}
                }
                onClicked:root.selected=modelData
            }
            Info {visible:!events.count;anchors.centerIn:parent;text:qsTranslate("SDRX", "尚无匹配报文。请先调谐、挂载解码器并启动接收。");color:Theme.textMuted}
        }
        Rectangle {
            Layout.fillHeight:true;Layout.preferredWidth:root.width*.32;color:Theme.surface;radius:Theme.radius
            ColumnLayout {
                anchors.fill:parent;anchors.margins:11
                Info {text:qsTranslate("SDRX", "原始报文与字段");font.bold:true}
                ScrollView {
                    Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                    TextArea {readOnly:true;selectByMouse:true;wrapMode:TextEdit.WrapAnywhere;color:Theme.text;font.family:Theme.fontMono;font.pixelSize:Theme.smallSize;text:root.selected?JSON.stringify(root.selected,null,2):qsTranslate("SDRX", "选择左侧报文查看详情")}
                }
                FlatButton {label:qsTranslate("SDRX", "在地图定位此时刻");Layout.fillWidth:true;enabled:!!root.selected && root.selected.lat!==undefined;onClicked:root.locate(root.selected)}
                FlatButton {
                    objectName:"eventPlan";Layout.fillWidth:true
                    label:root.selected && root.selected.kind==="sat" ? qsTranslate("SDRX", "规划卫星过境") : qsTranslate("SDRX", "创建观测任务")
                    enabled:!!root.selected && !!root.selected.hz && app.sourceIndex!==1
                    onClicked:root.plan(root.selected)
                }
            }
        }
    }
}
