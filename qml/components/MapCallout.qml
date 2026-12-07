import QtQuick
import SDRX 1.0

Rectangle {
    id: card
    objectName: "mapCallout"
    required property EarthSurface surface
    required property var fix
    required property string measurements
    property real altitudeKm: 0
    onAltitudeKmChanged: locate()
    property vector3d markerPoint: Qt.vector3d(0, 0, -1)
    readonly property real inset: 4 * Theme.uiScale
    readonly property real gap: 14 * Theme.uiScale

    function locate() {
        markerPoint = surface && fix ? surface.projectAtAltitude(fix.lon, fix.lat, altitudeKm) : Qt.vector3d(0, 0, -1)
    }
    onFixChanged: locate()
    Component.onCompleted: locate()
    Connections {
        target: card.surface
        function onViewChanged() { card.locate() }
        function onWidthChanged() { card.locate() }
        function onHeightChanged() { card.locate() }
    }

    visible: surface.visible && markerPoint.z >= 0 && markerPoint.x >= 0 && markerPoint.x <= surface.width
             && markerPoint.y >= 0 && markerPoint.y <= surface.height && height + 2 * inset <= surface.height
    width: Math.max(0, Math.min(surface.width - 2 * inset, 232 * Theme.uiScale,
                                Math.max(title.implicitWidth, report.implicitWidth, coordinates.implicitWidth) + 4 * inset))
    height: lines.implicitHeight + 2 * inset
    readonly property bool fitsRight: markerPoint.x + gap + width <= surface.width - inset
    readonly property bool fitsLeft: markerPoint.x - gap - width >= inset
    x: fitsRight ? markerPoint.x + gap : fitsLeft ? markerPoint.x - gap - width
       : Math.max(inset, Math.min(surface.width - width - inset, markerPoint.x - width / 2))
    y: {
        let top = markerPoint.y - height / 2
        if (!fitsRight && !fitsLeft)
            top = markerPoint.y + gap + height + inset <= surface.height ? markerPoint.y + gap : markerPoint.y - gap - height
        return Math.max(inset, Math.min(surface.height - height - inset, top))
    }
    color: Theme.surface
    border.color: Theme.accent
    radius: 4

    Column {
        id: lines
        x: 2 * card.inset
        y: card.inset
        width: Math.max(0, card.width - 4 * card.inset)
        spacing: 1
        component Line: Text {
            width: lines.width
            color: Theme.text
            font.family: Theme.fontSans
            font.pixelSize: Theme.smallSize
            textFormat: Text.PlainText
            elide: Text.ElideRight
        }
        Line {
            id: title
            font.bold: true
            text: !card.fix ? "" : card.fix.call && card.fix.call !== card.fix.id
                  ? card.fix.call + "  ·  " + card.fix.id : card.fix.id
        }
        Line {
            id: report
            visible: text.length > 0
            text: card.measurements
            wrapMode: Text.Wrap
            maximumLineCount: 3
        }
        Line {
            id: coordinates
            color: Theme.textMuted
            text: card.fix ? Number(card.fix.lat).toFixed(4) + "°, " + Number(card.fix.lon).toFixed(4) + "°" : ""
        }
    }
}
