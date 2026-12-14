pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes

Item {
    id: panel
    property bool night: false
    property bool above: false
    property int tip: -1
    readonly property bool pointed: tip >= 0
    Rectangle {
        x: -3; y: 4; width: parent.width + 6; height: parent.height + 2
        color: panel.night ? "#66000000" : "#40260600"; radius: 10
    }

    // One continuous contour keeps fractional scales from opening a seam
    // through the tip. Keep the stroke centred on half points at 1x.
    Shape {
        id: frame
        anchors.fill: parent
        visible: panel.pointed
        preferredRendererType: Shape.CurveRenderer
        readonly property string outline: {
            const x = panel.tip + 0.5
            const up = panel.above ? "" : " H" + (x - 18) + " l18 -18 18 18"
            const down = panel.above ? " H" + (x + 18) + " l-18 18 -18 -18" : ""
            return "M8.5 1.5" + up + " H" + (width - 8.5)
                + " a7 7 0 0 1 7 7 V" + (height - 8.5)
                + " a7 7 0 0 1 -7 7" + down + " H8.5"
                + " a7 7 0 0 1 -7 -7 V8.5 a7 7 0 0 1 7 -7 Z"
        }
        ShapePath {
            fillColor: "transparent"
            strokeColor: "#33ffffff"
            strokeWidth: 3
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: frame.outline }
        }
        ShapePath {
            fillColor: panel.night ? "#333333" : "#f1eee5"
            strokeColor: panel.night ? "#090909" : "#835f39"
            strokeWidth: 1
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: frame.outline }
        }
    }
    Rectangle {
        visible: !panel.pointed
        anchors.fill: parent
        radius: 8; color: panel.night ? "#333333" : "#f2ede4"
        border.width: 2; border.color: panel.night ? "#090909" : "#75533a"
        Rectangle {
            anchors.fill: parent; anchors.margins: 2
            radius: 6; color: "transparent"; border.color: panel.night ? "#555555" : "#fffffb"
        }
    }
}
