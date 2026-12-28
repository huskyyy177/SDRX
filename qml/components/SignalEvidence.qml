import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SDRX 1.0

ColumnLayout {
    id: root
    property var reading: ({})
    property var decode: reading.decode || ({})
    property bool actionable: false
    property bool archived: false
    signal useDecoder(string key)
    spacing: 10
    function num(v, places, unit) {
        return typeof v === "number" && isFinite(v) ? v.toFixed(places) + unit : "—"
    }
    function percent(v) { return num(v * 100, 0, "%") }
    function localizedLabel(label) {
        if (!label) return ""
        const translated = qsTranslate("SDRX", label)
        return translated === label ? label.split(" / ").map(x => qsTranslate("SDRX", x)).join(" / ") : translated
    }
    function familyName(code) {
        return ({"analog":qsTranslate("SDRX", "模拟调制"),"carrier":qsTranslate("SDRX", "连续载波"),"multicarrier":qsTranslate("SDRX", "多载波"),"frequency-keyed":qsTranslate("SDRX", "频移键控"),
                 "linear-digital":qsTranslate("SDRX", "线性数字调制"),"pulsed":qsTranslate("SDRX", "脉冲信号")})[code] || ""
    }
    function syncName(code) {
        return ({"cyclic-prefix":qsTranslate("SDRX", "循环前缀同步"),"frequency-levels":qsTranslate("SDRX", "频率与时钟同步"),"pulse-pairs":qsTranslate("SDRX", "脉位同步"),
                 "carrier-clock":qsTranslate("SDRX", "载波与时钟同步"),"carrier":qsTranslate("SDRX", "载波同步"),"unlocked":qsTranslate("SDRX", "未锁定")})[code] || "—"
    }
    function stateName(code) {
        return ({"not-attempted":qsTranslate("SDRX", "未试解"),"no-frames":qsTranslate("SDRX", "未收到有效帧"),"failed":qsTranslate("SDRX", "解码失败"),"ambiguous-frames":qsTranslate("SDRX", "多个协议通过帧检查"),
                 "validated-frames":qsTranslate("SDRX", "帧通过协议检查"),"image-lines":qsTranslate("SDRX", "取得同步图像行"),
                 "decoder-output":qsTranslate("SDRX", "已有输出，协议未验证")})[code] || qsTranslate("SDRX", "等待分析")
    }
    function reasonList(items) {
        const names = {"band":qsTranslate("SDRX", "频段"),"modulation":qsTranslate("SDRX", "调制"),"pulses":qsTranslate("SDRX", "脉冲"),"symbol-rate":qsTranslate("SDRX", "符号率"),"bandwidth":qsTranslate("SDRX", "带宽"),
                       "unavailable":qsTranslate("SDRX", "模块不可用"),"sample-rate":qsTranslate("SDRX", "采样率不足"),"rate-mismatch":qsTranslate("SDRX", "速率不符"),
                       "shape-mismatch":qsTranslate("SDRX", "调制不符"),"passband":qsTranslate("SDRX", "通带不足"),"subcarrier-2400":qsTranslate("SDRX", "2.4 kHz 副载波"),
                       "mode-s-preamble":qsTranslate("SDRX", "Mode S 前导与脉位"),"pulse-mismatch":qsTranslate("SDRX", "脉位结构不符")}
        return (items || []).map(x => names[x] || x).join(" · ")
    }
    component Caption: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.smallSize
        textFormat: Text.PlainText
        elide: Text.ElideRight
        Layout.fillWidth: true
    }
    component Metric: ColumnLayout {
        required property string title
        required property string value
        spacing: 3
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Caption { text: parent.title }
        Caption { text: parent.value; color: Theme.text; font.pixelSize: Theme.bodySize; font.family: Theme.fontMono }
    }
    RowLayout {
        Layout.fillWidth: true
        Caption {
            text: root.reading.modulation === "Unknown" ? (root.familyName(root.reading.family) || qsTranslate("SDRX", "未分类")) : (root.reading.modulation || qsTranslate("SDRX", "等待信号"))
            font.bold: true; font.pixelSize: Theme.headingSize + 5; color: Theme.text
        }
        Caption { text: qsTranslate("SDRX", "特征评分   ") + root.percent(root.reading.classificationScore); horizontalAlignment: Text.AlignRight }
    }
    Caption {
        text: root.reading.error ? ({"no-signal":qsTranslate("SDRX", "未取得有效信号"),"outside-passband":qsTranslate("SDRX", "通带不完整"),
              "insufficient-samples":qsTranslate("SDRX", "连续样本不足"),"source-changed":qsTranslate("SDRX", "信号源已变化")})[root.reading.error] || root.reading.error
              : [root.reading.hz ? app.formatFrequency(root.reading.hz) : "",root.reading.modulation !== "Unknown" ? root.familyName(root.reading.family) : "",root.reading.band ? qsTranslate("SDRX", "频段参考  ") + root.localizedLabel(root.reading.band) : ""].filter(Boolean).join("   ·   ")
        color: root.reading.error ? Theme.warning : Theme.blue
        visible: !!text
        wrapMode: Text.Wrap
    }
    Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
    GridLayout {
        Layout.fillWidth: true; columns: 2; rowSpacing: 10; columnSpacing: 10
        Metric { title: qsTranslate("SDRX", "同步状态"); value: root.syncName(root.reading.synchronization) }
        Metric { title: qsTranslate("SDRX", "符号率"); value: root.num(root.reading.symbolRate, 2, " Bd") }
        Metric { title: root.reading.subcarrierHz ? qsTranslate("SDRX", "小数载波偏移") : qsTranslate("SDRX", "载波偏移"); value: root.num(root.reading.offsetHz, 2, " Hz") }
        Metric { title: qsTranslate("SDRX", "占用带宽 · 99%"); value: root.num(root.reading.occupiedHz, 0, " Hz") }
        Metric { title: root.reading.carrierFraction ? qsTranslate("SDRX", "载波功率占比") : root.reading.frequencyErrorHz !== undefined ? qsTranslate("SDRX", "鉴频误差") : root.reading.subcarrierHz ? qsTranslate("SDRX", "子载波间距") : "EVM"
                 value: root.reading.carrierFraction ? root.percent(root.reading.carrierFraction) : root.reading.frequencyErrorHz !== undefined ? root.num(root.reading.frequencyErrorHz, 2, " Hz") :
                        root.reading.subcarrierHz ? root.num(root.reading.subcarrierHz, 2, " Hz") : root.num(root.reading.evmPercent, 2, "%") }
        Metric { title: qsTranslate("SDRX", "循环谱峰值 α"); value: root.num(root.reading.cycleHz, 1, " Hz") }
    }
    Caption { visible: !!root.reading.bitsPreview; text: qsTranslate("SDRX", "判决预览   ") + (root.reading.bitsPreview || ""); font.family: Theme.fontMono }
    Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
    RowLayout {
        Caption { text: qsTranslate("SDRX", "协议候选"); color: Theme.text; font.bold: true; font.pixelSize: Theme.bodySize }
        Caption {
            text: root.reading.decision === "review" ? qsTranslate("SDRX", "证据不足或候选接近") :
                  root.reading.decoder ? qsTranslate("SDRX", "建议   ") + root.reading.decoder.toUpperCase() : qsTranslate("SDRX", "无明确匹配")
            horizontalAlignment: Text.AlignRight
            color: root.reading.decoder ? Theme.accent : Theme.textMuted
        }
    }
    Repeater {
        model: root.reading.candidates || []
        delegate: RowLayout {
            required property var modelData
            Layout.fillWidth: true; spacing: 8
            ColumnLayout {
                Layout.fillWidth: true; spacing: 3
                Caption { text: root.localizedLabel(modelData.label); color: Theme.text; font.pixelSize: Theme.bodySize }
                Caption { text: root.reasonList(modelData.reasons) + (modelData.trial ? "  ·  " + root.stateName(modelData.trial.state) : ""); wrapMode: Text.Wrap }
            }
            Text { text: root.percent(modelData.score); color: Theme.blue; font.family: Theme.fontMono; font.pixelSize: Theme.bodySize }
            FlatButton { label: qsTranslate("SDRX", "采用"); compact: true; visible: root.actionable; enabled: !!modelData.usable; onClicked: root.useDecoder(modelData.decoder) }
        }
    }
    Caption {
        visible: (root.reading.attempts || 0) > 0
        text: qsTranslate("SDRX", "快照试解   ") + (root.reading.attempts || 0) + "   ·   " + root.stateName((root.reading.decode || {}).state)
        color: (root.reading.decode || {}).validated ? Theme.accent : Theme.textMuted
        wrapMode: Text.Wrap
    }
    Caption {
        visible: root.archived && !!(root.reading.decode || {}).text
        text: (root.reading.decode || {}).text || ""
        maximumLineCount: 4; wrapMode: Text.WrapAnywhere
    }
    Rectangle {
        Layout.fillWidth: true; implicitHeight: evidence.height + 22
        color: root.decode.validated ? Theme.accentSoft : Theme.surfaceAlt; radius: 6
        ColumnLayout {
            id: evidence; x: 11; y: 11; width: parent.width - 22; spacing: 5
            Caption { text: (root.archived ? qsTranslate("SDRX", "持续解码    ") : qsTranslate("SDRX", "解码证据    ")) + root.stateName(root.decode.state); color: root.decode.validated ? Theme.accent : Theme.text; font.bold: true; font.pixelSize: Theme.bodySize }
            Caption {
                text: root.decode.decoder ? root.decode.decoder.toUpperCase() + "   ·   " + (root.decode.frames || 0) +
                      (root.decode.state === "image-lines" ? qsTranslate("SDRX", " 行") : qsTranslate("SDRX", " 次输出")) + qsTranslate("SDRX", "   ·   证据评分  ") + root.percent(root.decode.score) +
                      (root.decode.rejected !== undefined ? qsTranslate("SDRX", "   ·   拒帧 ") + root.decode.rejected : "") : qsTranslate("SDRX", "调制与频段只用于筛选候选，未验证的协议仍需复核。")
                wrapMode: Text.Wrap
            }
            Caption { visible: !!root.decode.text; text: root.decode.text || ""; wrapMode: Text.WrapAnywhere; maximumLineCount: 4 }
        }
    }
}
