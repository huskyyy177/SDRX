import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ScrollView {
    id:root;clip:true;contentWidth:availableWidth
    property double siteLat:0
    property double siteLon:0
    readonly property bool siteValid: Number.isFinite(siteLat) && Number.isFinite(siteLon)
    onSiteLatChanged: result=({})
    onSiteLonChanged: result=({})
    property var target:null
    property var result:({})
    signal showPath()
    signal sampled()
    component Caption:Text {font.pixelSize:Theme.bodySize;color:Theme.text;textFormat:Text.PlainText;wrapMode:Text.Wrap;Layout.fillWidth:true}
    RowLayout {
        width:root.availableWidth;spacing:22
        ColumnLayout {
            Layout.preferredWidth:root.width*.48;Layout.alignment:Qt.AlignTop;spacing:10
            Caption {text:qsTranslate("SDRX", "传播路径  ·  发射端 → 观测站 ")+(root.siteValid?root.siteLat.toFixed(4)+"°, "+root.siteLon.toFixed(4)+"°":"—");font.bold:true}
            RowLayout {
                InputField {id:latitude;Layout.fillWidth:true;placeholderText:qsTranslate("SDRX", "发射台纬度 °")}
                InputField {id:longitude;Layout.fillWidth:true;placeholderText:qsTranslate("SDRX", "经度 °")}
                FlatButton {label:qsTranslate("SDRX", "采用目标");enabled:!!root.target;onClicked:{latitude.text=String(root.target.lat);longitude.text=String(root.target.lon)}}
            }
            RowLayout {
                Caption {text:qsTranslate("SDRX", "频率 Hz")}
                InputField {id:freq;text:String(Math.round(app.activeFrequency));Layout.fillWidth:true}
                FlatButton {label:qsTranslate("SDRX", "当前 VFO");onClicked:freq.text=String(Math.round(app.activeFrequency))}
            }
            RowLayout {
                Caption {text:qsTranslate("SDRX", "天线离地高度 m  ·  发射 / 接收")}
                InputField {id:tx;text:"30";Layout.preferredWidth:82}
                InputField {id:rx;text:"2";Layout.preferredWidth:82}
            }
            Caption {text:qsTranslate("SDRX", "等距地形高程 m  ·  从发射端到接收端，包含两端，留空按平地估算")}
            TextArea {id:profile;Layout.fillWidth:true;Layout.preferredHeight:84;wrapMode:TextEdit.Wrap;placeholderText:qsTranslate("SDRX", "例如 50, 62, 81, 45, 30")}
            RowLayout {
                Caption {text:qsTranslate("SDRX", "电离层虚高 km / 临界频率 MHz")}
                InputField {id:layer;text:"300";Layout.preferredWidth:82}
                InputField {id:critical;text:"5";Layout.preferredWidth:82}
            }
            RowLayout {
                Caption {text:qsTranslate("SDRX", "发射 EIRP dBm / 接收增益 dBi")}
                InputField {id:eirp;text:"30";Layout.preferredWidth:82}
                InputField {id:gain;text:"0";Layout.preferredWidth:82}
            }
            RowLayout {
                FlatButton {label:qsTranslate("SDRX", "计算路径");enabled:root.siteValid && !!latitude.text.trim() && !!longitude.text.trim()
                    onClicked:root.result=app.geo.link(Number(latitude.text),Number(longitude.text),root.siteLat,root.siteLon,Number(freq.text),Number(tx.text),Number(rx.text),Number(layer.text),Number(critical.text),profile.text)}
                FlatButton {label:qsTranslate("SDRX", "在地图显示");enabled:!!root.result.path;onClicked:root.showPath()}
                FlatButton {label:qsTranslate("SDRX", "清除路径");onClicked:root.result=({})}
            }
        }
        ColumnLayout {
            Layout.fillWidth:true;Layout.alignment:Qt.AlignTop;spacing:14
            Caption {text:qsTranslate("SDRX", "链路估算");font.bold:true}
            Caption {
                readonly property var r:root.result
                text:r.error||(!r.path?qsTranslate("SDRX", "填写发射站位置，或从地图选取目标后计算。"):
                    qsTranslate("SDRX", "大圆距离   ")+r.km.toFixed(2)+qsTranslate("SDRX", " km     初始方位   ")+r.az.toFixed(1)+qsTranslate("SDRX", "°\n几何视距上限   ")+r.horizon.toFixed(2)+" km"+
                    (r.clearance===undefined?"":qsTranslate("SDRX", "\n最小地形净空   ")+r.clearance.toFixed(1)+" m")+
                    qsTranslate("SDRX", "\n路径损耗   ")+r.loss.toFixed(1)+qsTranslate("SDRX", " dB\n预计接收功率   ")+(Number(eirp.text)+Number(gain.text)-r.loss).toFixed(1)+" dBm"+
                    (r.muf?qsTranslate("SDRX", "\n单跳路径   ")+r.hop.toFixed(1)+" km     MUF   "+r.muf.toFixed(2)+" MHz":qsTranslate("SDRX", "\n超出该虚高的单跳范围")))
                lineHeight:1.55;color:Theme.accent
            }
            Caption {text:qsTranslate("SDRX", "采用球形地球、自由空间损耗、主障碍物单刀刃绕射和单跳正割近似。虚高和临界频率为手工输入。未校准的 dBFS 不能直接与 dBm 比较。");color:Theme.textMuted}
            Caption {text:qsTranslate("SDRX", "场强采样  ·  ")+app.formatFrequency(app.activeFrequency)+"   "+app.signalDbfs.toFixed(1)+" dBFS";font.bold:true}
            RowLayout {
                FlatButton {label:qsTranslate("SDRX", "记录观测站场强");enabled:root.siteValid && app.receiveReady && !app.playbackDuration;onClicked:{app.geo.measure(root.siteLat,root.siteLon);root.sampled()}}
                FlatButton {label:qsTranslate("SDRX", "显示采样分布");onClicked:{root.sampled();root.showPath()}}
            }
        }
    }
}
