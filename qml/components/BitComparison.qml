import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    required property string received
    property alias known: reference.text
    property bool vectorMode: false
    property var match: ({})
    readonly property bool aided: vectorMode && align.checked
    readonly property string cleaned: known.replace(/\s/g,"")
    readonly property var result: visible && cleaned && received ? (aided ? match :
        app.bitErrors(received.substring(skip.value),cleaned,lengthBox.value)) : ({})
    onCleanedChanged: match = ({})
    onReceivedChanged: match = ({})
    onAidedChanged: match = ({})
    onVisibleChanged: if (!visible) match = ({})
    InputField {
        id: reference; Layout.fillWidth: true; maximumLength: 65536
        placeholderText: root.aided ? qsTranslate("SDRX","粘贴包含前导和载荷的 Gray 参考比特") : qsTranslate("SDRX","粘贴已知参考比特，按相同起点比较")
        font.family: Theme.fontMono
    }
    Flow {
        Layout.fillWidth: true
        visible: root.vectorMode || !!root.cleaned
        spacing: 12
        CheckBox {
            id: align
            visible: root.vectorMode
            checked: root.vectorMode
            text: qsTranslate("SDRX","自动对齐参考序列")
        }
        RowLayout {
            visible: root.aided
            Label { text: qsTranslate("SDRX","前导符号数") }
            NumberField { id: training; from: 32; to: 256; value: 64; onValueChanged: root.match = ({}) }
        }
        RowLayout {
            visible: !root.aided
            Label { text: qsTranslate("SDRX","跳过接收位数") }
            NumberField { id: skip; from: 0; to: Math.max(0,root.received.length-1) }
        }
        RowLayout {
            Label { text: qsTranslate("SDRX","每帧位数") }
            NumberField { id: lengthBox; from: 1; to: 65536; value: 128; onValueChanged: root.match = ({}) }
        }
        FlatButton {
            objectName: "alignVectorBits"
            visible: root.aided
            label: qsTranslate("SDRX","匹配前导")
            enabled: !!root.cleaned
            onClicked: root.match = app.matchVector(root.cleaned,training.value,lengthBox.value)
        }
    }
    Label {
        Layout.fillWidth: true
        visible: root.aided
        color: root.match.state !== undefined && !root.match.bits ? Theme.warning : Theme.textMuted
        wrapMode: Text.Wrap
        text: {
            switch (root.match.state) {
            case 0: return qsTranslate("SDRX","请输入二进制 Gray 码，长度须为完整符号。")
            case 1: return qsTranslate("SDRX","前导后至少保留 16 个符号，参考序列需完整落入冻结区间。")
            case 2: return qsTranslate("SDRX","未找到匹配的前导，请核对调制与比特顺序。")
            case 3: return qsTranslate("SDRX","前导存在歧义，请改用更长或不重复的序列。")
            case 4: return qsTranslate("SDRX","起始符号 %1 · 相关峰 %2 · 旋转 %3° · 载荷 EVM %4% · MER %5 dB")
                .arg(root.match.start).arg(root.match.correlation.toFixed(3)).arg(root.match.phase.toFixed(2))
                .arg(root.match.evm.toFixed(3)).arg(root.match.mer.toFixed(2))
            default: return qsTranslate("SDRX","前导用于确定起点、相位和增益。只测量其后的载荷，FER 排除末尾不完整帧。")
            }
        }
    }
    Label {
        Layout.fillWidth: true
        visible: root.aided && root.match.iqGain!==undefined
        color: Theme.text
        wrapMode: Text.Wrap
        text: visible ? qsTranslate("SDRX","前导参考轴   ·   I/Q 增益差 %1 dB   ·   正交误差 %2°")
            .arg(root.match.iqGain.toFixed(3)).arg(root.match.iqSkew.toFixed(3)) : ""
    }
    Label {
        Layout.fillWidth: true
        visible: root.aided ? !!root.match.bits : !!root.cleaned
        wrapMode: Text.Wrap
        color: root.result.bits ? Theme.accent : Theme.warning
        text: !root.result.bits ? qsTranslate("SDRX","需两段有效的二进制比特")
            : "BER  "+root.result.errors+" / "+root.result.bits+"  ("+(100*root.result.errors/root.result.bits).toFixed(4)+"%)    ·    FER  "
            + (root.result.frames ? root.result.failed+" / "+root.result.frames+"  ("+(100*root.result.failed/root.result.frames).toFixed(3)+"%)" : "—")
    }
}
