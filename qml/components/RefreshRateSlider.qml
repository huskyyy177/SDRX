LabeledSlider {
    id: root
    required property real rate
    required property string unit
    signal rateSelected(real rate)

    from: 1
    to: app.maxManualRefreshRate + 1
    stepSize: 1
    value: rate === 0 ? to : rate
    valueText: value === to ? qsTranslate("SDRX", "不限") : Math.round(value) + " " + unit
    onMoved: function(position) { root.rateSelected(position === root.to ? 0 : position) }
}
