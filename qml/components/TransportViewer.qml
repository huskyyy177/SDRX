import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import SDRX 1.0

Dialog {
    id: viewer
    objectName: "transportViewer"
    readonly property var programmeInfo: guide.guide
    property url file
    property bool playing: false
    function showFile(path) {
        file=path
        playing=false
        guide.inspect(path)
        open()
    }
    title: qsTranslate("SDRX", "数字电视 · MPEG-TS")
    modal: true
    anchors.centerIn: parent
    width: Math.min(860, parent.width-30)
    height: Math.min(730, parent.height-30)
    standardButtons: Dialog.Close
    onClosed: { if (video.item) video.item.stop(); playing=false }
    ProgrammeGuide { id:guide }
    contentItem: ColumnLayout {
        RowLayout {
            Layout.fillWidth: true
            FlatButton { label:qsTranslate("SDRX", "打开传输流"); enabled:!guide.busy; onClicked:files.open() }
            FlatButton { label:qsTranslate("SDRX", "播放"); enabled:!!viewer.file.toString() && !!video.item; onClicked:{video.item.play(); viewer.playing=true} }
            FlatButton { label:qsTranslate("SDRX", "停止"); enabled:viewer.playing; onClicked:{video.item.stop();viewer.playing=false} }
            Item { Layout.fillWidth:true }
        }
        Rectangle {
            color:"#080c10"; Layout.fillWidth:true; Layout.fillHeight:true; Layout.minimumHeight:160
            Loader {
                id:video; anchors.fill:parent
                active:viewer.visible; source:active ? "TsVideo.qml" : ""
                onLoaded:item.file=Qt.binding(()=>viewer.file)
            }
            Text { anchors.centerIn:parent; textFormat:Text.PlainText; color:Theme.textMuted
                text:video.status===Loader.Error ? qsTranslate("SDRX", "请安装 Qt Multimedia 以播放电视节目") : (video.item && video.item.errorText ? video.item.errorText : "") }
        }
        RowLayout {
            Layout.fillWidth:true
            Text { text:qsTranslate("SDRX", "电子节目指南"); color:Theme.text; font.bold:true }
            SelectField { id:service; model:guide.guide.services || []; textRole:"name"; Layout.fillWidth:true }
            FlatButton { compact:true; label:qsTranslate("SDRX", "重读"); enabled:!guide.busy; onClicked:guide.inspect(viewer.file) }
        }
        Repeater {
            model:service.currentIndex>=0 && guide.guide.services && service.currentIndex<guide.guide.services.length ? (guide.guide.services[service.currentIndex].apps || []) : []
            delegate:FlatButton {
                required property var modelData
                label:"HbbTV · " + modelData.title; compact:true; Accessible.description:modelData.url
                onClicked:{webLink.text=modelData.url; webLink.open()}
            }
        }
        ListView {
            id:events; Layout.fillWidth:true; Layout.preferredHeight:145; clip:true
            model: service.currentIndex>=0 && guide.guide.services && service.currentIndex<guide.guide.services.length ? guide.guide.services[service.currentIndex].events : []
            delegate: Text {
                required property var modelData
                width:ListView.view.width; wrapMode:Text.Wrap; color:Theme.text; textFormat:Text.PlainText
                text:Qt.formatDateTime(new Date(modelData.start),"MM-dd hh:mm")+"    "+modelData.title+"    "+Math.round(modelData.duration/60)+qsTranslate("SDRX", " 分钟")+(modelData.text?"   "+modelData.text:"")
            }
            Text { visible:events.count===0; color:Theme.textMuted; text:guide.busy ? qsTranslate("SDRX", "正在读取节目表") : guide.guide.error || qsTranslate("SDRX", "此片段未收到 EIT 节目表") }
        }
    }
    Dialog {
        id:webLink; property string text:""; title:qsTranslate("SDRX", "在浏览器打开节目应用"); modal:true
        anchors.centerIn:parent; width:Math.min(520,viewer.width-24);standardButtons:Dialog.Open | Dialog.Cancel
        contentItem:Text { text:webLink.text; color:Theme.text; wrapMode:Text.WrapAnywhere; textFormat:Text.PlainText }
        onAccepted:Qt.openUrlExternally(text)
    }
    FileDialog { id:files; nameFilters:["MPEG-TS (*.ts *.mts)"]; onAccepted:viewer.showFile(selectedFile) }
}
