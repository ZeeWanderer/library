pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

// One surface for the toolbar and cover menus. The window owns outside
// clicks until release so a dismissal cannot also activate the button below.
Popup {
    id: panel
    required property real pointer
    property bool night: false
    property bool above: false
    property bool showTip: true
    // Popup.x can be reported back in overlay coordinates after positioning.
    // Keep both the requested position and the arrow in the parent's units.
    readonly property int leftEdge: Math.round(Math.max(5, Math.min(parent.width - width - 5, pointer - width / 2)))
    readonly property int tip: Math.max(29, Math.min(width - 29, Math.round(pointer - leftEdge)))
    readonly property string face: Qt.fontFamilies().includes("Georgia") ? "Georgia" : "serif"
    width: 336
    padding: 14
    topPadding: 18
    x: leftEdge
    y: 50
    focus: true
    dim: false
    closePolicy: Popup.CloseOnEscape
    background: PopoverSurface {
        night: panel.night
        tip: panel.showTip ? panel.tip : -1
        above: panel.above
    }
}
