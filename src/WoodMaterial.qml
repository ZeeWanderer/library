pragma ComponentBehavior: Bound
import QtQuick

// The frame and both pages of a swipe share one set of mipmapped scans.
// Keep the previous image and its calibration together while decoding a change.
Item {
    id: material
    required property string finish
    required property real inset
    required property real header
    readonly property real railDepth: inset / 2
    readonly property alias panel: panel
    readonly property alias plank: plank
    readonly property alias detail: detail
    readonly property string activeFinish: panel.loaded
    visible: false

    Image {
        id: panel
        objectName: "shelfGrain"
        property string loaded: ""
        source: "qrc:/resources/wood/" + (material.finish === "apple" ? "apple-panel" : material.finish) + ".png"
        mipmap: true
        cache: false
        asynchronous: true
        retainWhileLoading: true
        onStatusChanged: if (status === Image.Ready) loaded = material.finish
    }
    Image {
        id: plank
        source: "qrc:/resources/wood/apple-plank.png"
        mipmap: true
    }
    Image {
        id: detail
        source: "qrc:/resources/wood/maple-detail.png"
        mipmap: true
    }
}
