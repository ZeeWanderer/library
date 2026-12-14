pragma ComponentBehavior: Bound
import QtQuick

// Each piece draws only its own rectangle in shared cabinet coordinates.
// A positive pitch identifies a scrollable page. The other pieces stay fixed.
ShaderEffect {
    required property WoodMaterial material
    property vector2d origin: Qt.vector2d(x, y)
    property real scroll: 0
    property real pitch: 0
    readonly property vector2d span: Qt.vector2d(width, height)
    readonly property vector2d extent: Qt.vector2d(material.width, material.height)
    readonly property real frame: material.inset
    readonly property real header: material.header
    readonly property int species: material.activeFinish === "japanese-cedar" ? 1
                                   : material.activeFinish === "cherry" ? 2 : 0
    readonly property var panelMap: material.panel
    readonly property var plankMap: material.plank
    readonly property var detailMap: material.detail
    fragmentShader: "qrc:/resources/wood/cabinet.frag.qsb"
}
