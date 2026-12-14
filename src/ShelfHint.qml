pragma ComponentBehavior: Bound
import QtQuick

// One timer for the window. This is painted in the scene, so showing a hint
// never creates a popup, grabs focus or participates in outside dismissal.
PopoverSurface {
    id: bubble
    required property bool allowed
    property Item owner
    enabled: false
    visible: false
    width: Math.min(340, Math.max(110, Math.ceil(Math.max(title.implicitWidth, detail.implicitWidth)) + 36))
    height: Math.max(46, lines.implicitHeight + 24)
    Connections {
        target: bubble.parent
        function onWidthChanged() { bubble.clear() }
        function onHeightChanged() { bubble.clear() }
    }
    onAllowedChanged: if (!allowed) clear()
    onOwnerChanged: if (!owner) clear()

    function clear(item) {
        if (item && owner !== item) return
        delay.stop()
        visible = false
        owner = null
    }
    function offer(item: Item, heading: string, extra: string, ms: int) {
        clear()
        if (!allowed || !heading) return
        owner = item
        title.text = heading
        detail.text = extra
        delay.interval = ms
        delay.start()
    }
    Timer {
        id: delay
        onTriggered: {
            const item = bubble.owner
            if (!item || !item.visible || !bubble.allowed) return
            const top = item.mapToItem(bubble.parent, item.width / 2, 0)
            const bottom = item.mapToItem(bubble.parent, item.width / 2, item.height)
            bubble.above = bottom.y + bubble.height + 24 > bubble.parent.height
            bubble.x = Math.round(Math.max(5, Math.min(bubble.parent.width - bubble.width - 5, top.x - bubble.width / 2)))
            bubble.y = Math.round(Math.max(5, bubble.above ? top.y - bubble.height - 17 : bottom.y + 17))
            bubble.tip = Math.round(Math.max(29, Math.min(bubble.width - 29, top.x - bubble.x)))
            bubble.visible = true
        }
    }
    Column {
        id: lines
        anchors.centerIn: parent
        spacing: 3
        width: parent.width - 32
        component Line: Text {
            width: lines.width
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            maximumLineCount: 2
            color: bubble.night ? "white" : "#643712"
        }
        Line { id: title; font { pixelSize: 15; family: "serif"; bold: true } }
        Line { id: detail; visible: !!text; font.pixelSize: 13; color: bubble.night ? "#d6d6d6" : "#825a38" }
    }
}
