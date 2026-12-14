pragma ComponentBehavior: Bound
import QtQuick

// Keep both the toolbar and the outer frame still while the two cases slide.
Item {
    id: pager
    required property var shelf
    required property real zoom
    required property real interfaceScale
    required property WoodMaterial material
    required property ShelfHint hints
    readonly property bool hintsEnabled: hints.allowed
    property bool selecting: false
    property var chosen: ({})
    signal activate(var entry, int index, int modifiers)
    signal context(var entry, point position)
    readonly property alias count: current.count
    readonly property alias currentPage: current
    readonly property alias scrollOffset: current.scrollOffset
    readonly property alias endClearance: current.endClearance
    readonly property var pages: shelf.collections
    readonly property int index: pages.indexOf(shelf.selectedSection)
    property int direction: 0
    property int destination: -1
    property real displacement: 0
    property real accumulated: 0
    property bool consumed: false
    signal selected(string name)
    clip: true

    function home() {
        reset()
        current.home()
    }
    function vertical(direction: int) {
        if (!slide.running && !swipe.active)
            current.scrollByKey(direction * 96)
    }
    function reset() {
        slide.stop()
        displacement = 0
        direction = 0
        destination = -1
    }
    function prepare(by: int) {
        destination = (index + by + pages.length) % pages.length
        direction = Math.sign(by)
    }
    function pick(name: string) {
        const target = pages.indexOf(name)
        if (target >= 0 && target !== index)
            step(target - index)
    }
    function settle(commit: bool) {
        slide.to = commit ? -direction : 0
        slide.duration = Math.max(80, Math.round(200 * Math.abs(slide.to - displacement)))
        slide.start()
    }
    function step(by: int) {
        if (swipe.active || current.reordering || shelf.busy || shelf.filtered || selecting)
            return
        // Finish the previous turn before interpreting a repeated key.
        if (slide.running)
            slide.complete()
        if (!by || index < 0 || pages.length < 2)
            return
        prepare(by)
        settle(true)
    }
    function wheel(delta: real, continuous: bool, phase: int) {
        if (phase === Qt.ScrollBegin || phase === Qt.ScrollEnd) {
            consumed = false
            accumulated = 0
            return
        }
        if (phase === Qt.ScrollMomentum)
            return
        inactivity.restart()
        if (continuous && consumed)
            return
        if (accumulated * delta < 0)
            accumulated = 0
        accumulated += delta
        const threshold = continuous ? 64 : 120
        if (Math.abs(accumulated) >= threshold) {
            const sign = Math.sign(accumulated)
            accumulated %= threshold
            consumed = continuous
            step(sign)
        }
    }
    Timer {
        id: inactivity
        interval: 240
        onTriggered: { pager.accumulated = 0; pager.consumed = false }
    }
    NumberAnimation {
        id: slide
        target: pager
        property: "displacement"
        // The bookshelf uses a standard UIKit begin/commit animation.
        easing.type: Easing.BezierSpline
        easing.bezierCurve: [0.42, 0, 0.58, 1, 1, 1]
        onFinished: {
            const dest = pager.destination
            const commit = to !== 0 && dest >= 0 && dest < pager.pages.length
            pager.reset()
            if (commit)
                pager.selected(pager.pages[dest])
        }
    }

    Bookshelf {
        id: current
        // Freeze the departing case at its actual scroll offset. The scene
        // graph can slide this snapshot without copying it back to the CPU.
        layer.enabled: pager.direction !== 0
        layer.live: false
        layer.smooth: true
        frozen: pager.direction !== 0
        hints: pager.hints
        selecting: pager.selecting
        chosen: pager.chosen
        onActivate: (entry, index, modifiers) => pager.activate(entry, index, modifiers)
        onContext: (entry, position) => pager.context(entry, position)
        shelf: pager.shelf
        zoom: pager.zoom
        interfaceScale: pager.interfaceScale
        material: pager.material
        width: pager.width
        height: pager.height
        x: width * pager.displacement
        onPageWheel: (delta, continuous, phase) => pager.wheel(delta, continuous, phase)
    }
    Loader {
        id: neighbour
        enabled: false
        active: pager.direction !== 0
        width: pager.width
        height: pager.height
        x: current.x + width * pager.direction
        sourceComponent: Bookshelf {
            primary: false
            shelf: pager.shelf
            zoom: pager.zoom
            interfaceScale: pager.interfaceScale
            material: pager.material
            entries: pager.shelf.entriesFor(pager.pages[pager.destination] || "")
        }
    }
    DragHandler {
        id: swipe
        enabled: !pager.selecting && !current.reordering && pager.pages.length > 1 && !slide.running
                 && !pager.shelf.busy && !pager.shelf.filtered
        yAxis.enabled: false
        target: null
        onTranslationChanged: {
            if (!active) return
            const displacementX = activeTranslation.x
            const by = -Math.sign(displacementX)
            if (by !== pager.direction) pager.prepare(by)
            pager.displacement = pager.direction ? Math.max(-1, Math.min(1, displacementX / pager.width)) : 0
        }
        onActiveChanged: {
            if (!active && pager.direction) {
                const pixels = Math.abs(pager.displacement) * pager.width
                const fling = -centroid.velocity.x * pager.direction > 600
                pager.settle(pixels > Math.min(140, pager.width * 0.20) || (pixels > 40 && fling))
            }
        }
        onCanceled: pager.reset()
    }
}
