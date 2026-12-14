pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import Library.Motion

Item {
    id: surface
    required property var shelf
    required property real zoom
    required property real interfaceScale
    required property WoodMaterial material
    // The finer finish adds a recessed tick and a denser-looking blue
    // weave. Both variants have identical logical dimensions.
    readonly property bool fineArt: interfaceScale * Screen.devicePixelRatio > 1
    property var entries: shelf.entries
    property bool selecting: false
    property var chosen: ({})
    property bool primary: true
    property ShelfHint hints
    property bool frozen: false
    readonly property bool reordering: grid.grabbed >= 0
    readonly property bool moving: frozen || grid.moving || wheelMotion.running || keyMotion.running
    onMovingChanged: if (moving) hints?.clear()
    onZoomChanged: {
        hints?.clear()
        stopMotion()
    }
    Shortcut {
        sequence: "Escape"
        enabled: surface.reordering && grid.retainedOffset < 0
        onActivated: grid.grabbed = -1
    }
    onFrozenChanged: if (frozen) {
        stopMotion()
        grid.cancelFlick()
    }
    signal activate(var entry, int index, int modifiers)
    signal context(var entry, point position)
    signal pageWheel(real delta, bool continuous, int phase)
    readonly property int count: grid.count
    readonly property real scrollOffset: wood.offset
    // Leave a glimpse of the back below the last board. The next cover
    // would start 20 points into a new row.
    readonly property int endClearance: 20
    // Fit in physical pixels once. Both dimensions round independently at
    // fractional zoom, so the width alone cannot predict a tall cover's size.
    readonly property real density: interfaceScale * Screen.devicePixelRatio
    readonly property real coverScale: Math.min(density, 600 / wood.bookWidth)
    readonly property size coverBox: Qt.size(Math.round(wood.bookWidth * coverScale),
                                             Math.round(wood.bookHeight * coverScale))
    function snap(value: real): real { return Math.round(value * density) / density }
    clip: true

    function stopMotion() {
        wheelMotion.stop()
        keyMotion.stop()
    }
    function home() {
        stopMotion()
        grid.positionViewAtBeginning()
    }
    // Keep the first visible book on screen when the grid reflows.
    function bookAnchor(): point {
        stopMotion()
        grid.cancelFlick()
        return Qt.point(grid.firstRow * wood.columns, wood.offset / wood.pitch - grid.firstRow)
    }
    function restoreAnchor(anchor: point) {
        grid.forceLayout()
        const row = Math.floor(anchor.x / wood.columns)
        const target = grid.originY + (row + anchor.y) * wood.pitch
        grid.contentY = Math.max(grid.originY, Math.min(grid.endY, target))
    }

    function scrollByKey(delta: real) {
        const pending = keyMotion.running ? keyMotion.to - grid.contentY : 0
        stopMotion()
        if (grid.flicking) grid.cancelFlick()
        const from = grid.contentY + (pending * delta > 0 ? pending : 0)
        keyMotion.to = Math.max(grid.originY, Math.min(grid.endY, from + delta))
        if (keyMotion.to !== grid.contentY)
            keyMotion.start()
    }
    NumberAnimation {
        id: keyMotion
        target: grid
        property: "contentY"
        duration: 100
        easing.type: Easing.OutCubic
    }
    WheelMotion { id: wheelMotion }
    FrameAnimation {
        running: wheelMotion.running
        onTriggered: {
            if (wheelMotion.running)
                grid.contentY = wheelMotion.advance()
        }
    }

    // Use the toolbar's falloff as a reusable soft edge. Each surface
    // receives its own projection, so the front of a ledge stays lit.
    component Shadow: Rectangle {
        gradient: Gradient {
            GradientStop { position: 0;    color: "#c0320700" }
            GradientStop { position: 0.06; color: "#a7320700" }
            GradientStop { position: 0.14; color: "#7b320700" }
            GradientStop { position: 0.28; color: "#51320700" }
            GradientStop { position: 0.44; color: "#2a320700" }
            GradientStop { position: 0.62; color: "#0e320700" }
            GradientStop { position: 0.80; color: "#04320700" }
            GradientStop { position: 1;    color: "#00320700" }
        }
    }

    // A taller book needs a taller opening. The board, binding and shadow
    // depths stay in the same logical points as the frame.
    Item {
        id: wood
        anchors.fill: parent
        readonly property int bookWidth: Math.round(111 * surface.zoom)
        readonly property int bookHeight: Math.round(150 * surface.zoom)
        readonly property int pitch: bookHeight + 42
        readonly property real railY: height - surface.material.railDepth
        // The shader starts the tread 29 points above the next row.
        // The cover baseline at 170 is five points behind the lip at 175.
        readonly property int treadDepth: 12
        readonly property int bookInset: 5
        readonly property real shadowReach: treadDepth + 8
        // iPad grid insets and minimum spacing. Distribute the extra width
        // between books, keeping the outside cells at the same inset.
        readonly property int sideInset: 42
        readonly property int minGap: 46
        readonly property int columns: Math.max(1, Math.floor((width - 2 * sideInset + minGap) /
                                                              (bookWidth + minGap)))
        readonly property real stride: (width - 2 * sideInset - bookWidth) / Math.max(1, columns - 1)
        readonly property real offset: grid.contentY - grid.originY

        WoodSurface {
            objectName: "shelfSurface"
            anchors.fill: parent
            material: surface.material
            origin: Qt.vector2d(material.inset, material.header)
            pitch: wood.pitch
            scroll: wood.offset
        }

        GridView {
            id: grid
            objectName: "shelfGrid"
            anchors.fill: parent
            // Keep the side walls inside the wheel and drag surface.
            // A fractional quotient can round up and make GridView wrap one
            // slot early. The delegate's stride distributes the remainder.
            cellWidth: Math.floor(width / wood.columns)
            cellHeight: wood.pitch
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            pixelAligned: false
            // GridView keeps the nearest delegates. Prepare the following
            // two rows in the direction of travel without building more UI.
            cacheBuffer: cellHeight
            // A held cover moves with the pointer. Its neighbours preview
            // the new order, but the catalog changes only once on release.
            property int grabbed: -1
            property double snapshot
            property point pointer
            property point start
            property real startY
            property bool dragging: false
            property real retainedOffset: -1
            property point refreshAnchor
            Connections {
                target: surface.shelf
                function onAboutToRefresh() { grid.refreshAnchor = surface.bookAnchor() }
                function onRefreshed() { surface.restoreAnchor(grid.refreshAnchor) }
                function onEdited() {
                    if (grid.retainedOffset < 0) return
                    grid.grabbed = -1
                    grid.forceLayout()
                    grid.contentY = Math.min(grid.endY, grid.originY + grid.retainedOffset)
                    grid.retainedOffset = -1
                }
                function onProblem() {
                    if (grid.retainedOffset >= 0) grid.grabbed = -1
                    grid.retainedOffset = -1
                }
            }
            readonly property int hoveredSlot: {
                if (!dragging || grabbed < 0 || pointer.x < 0 || pointer.x > width || pointer.y < 0 || pointer.y > height)
                    return -1
                // The dragged cell's centre decides when to make room.
                // Pressing near a book's edge must not change that threshold.
                const dy = pointer.y - start.y + contentY - startY
                const row = Math.floor(grabbed / wood.columns) + Math.round(dy / cellHeight)
                if (row < 0 || row * wood.columns >= count) return -1
                const next = grabbed % wood.columns + Math.round((pointer.x - start.x) / wood.stride)
                const column = Math.max(0, Math.min(wood.columns - 1, next))
                return Math.min(count - 1, row * wood.columns + column)
            }
            readonly property int destination: hoveredSlot < 0 ? grabbed : hoveredSlot
            interactive: !surface.reordering
            onGrabbedChanged: if (grabbed < 0) dragging = false
            function take(index: int, position: point) {
                surface.stopMotion()
                cancelFlick()
                // Pin the delegate for dragging without snapping a partially
                // visible row to the top of the viewport.
                const before = contentY
                currentIndex = index
                contentY = before
                snapshot = surface.shelf.version
                startY = contentY
                start = position
                pointer = position
                grabbed = index
            }
            function moveHeld(position: point) {
                if (retainedOffset >= 0) return
                pointer = position
                if (!dragging && Math.hypot(pointer.x - start.x, pointer.y - start.y)
                                 * surface.interfaceScale >= Application.styleHints.startDragDistance)
                    dragging = true
            }
            function drop() {
                const from = grabbed, to = destination
                if (!dragging || from < 0 || from === to || to < 0 || surface.shelf.busy) {
                    grabbed = -1
                    return
                }
                // Keep the preview in place until the catalog publishes the new model.
                retainedOffset = contentY - originY
                surface.shelf.reorderWork(surface.entries[from].workId, surface.entries[to].workId, snapshot)
            }
            Timer {
                interval: 16; repeat: true
                running: grid.dragging && grid.retainedOffset < 0 && grid.hoveredSlot >= 0 &&
                         (grid.pointer.y < 32 || grid.pointer.y > grid.height - 32)
                onTriggered: grid.contentY = Math.max(grid.originY, Math.min(grid.endY,
                    grid.contentY + (grid.pointer.y < 32 ? -6 : 6)))
            }
            property int lastRow: 0
            property bool ascending: false
            readonly property int firstRow: Math.max(0, Math.floor(wood.offset / cellHeight))
            readonly property int lastVisible: Math.ceil((wood.offset + height) / cellHeight)
            function warm() {
                if (!surface.primary || !surface.entries) return
                const row = ascending ? firstRow - 3 : lastVisible + 1
                const items = surface.entries.slice(Math.max(0, row * wood.columns),
                                                    Math.max(0, (row + 2) * wood.columns))
                surface.shelf.anticipate(items.map(item => item.coverKey), surface.coverBox)
            }
            onFirstRowChanged: {
                ascending = firstRow < lastRow
                lastRow = firstRow
                Qt.callLater(warm)
            }
            onLastVisibleChanged: Qt.callLater(warm)
            onCellWidthChanged: Qt.callLater(warm)
            Connections {
                target: surface
                function onCoverBoxChanged() { Qt.callLater(grid.warm) }
            }
            readonly property real endY: originY + contentHeight + bottomMargin - height
            onDragStarted: surface.stopMotion()
            onModelChanged: { surface.hints?.clear(); grabbed = -1; surface.stopMotion(); ascending = false; Qt.callLater(warm) }
            onWidthChanged: surface.stopMotion()
            onHeightChanged: surface.stopMotion()
            // The painted empty shelves have no delegates. Give an open
            // bookcase one row of travel until the books fill that space.
            bottomMargin: surface.shelf.root.length
                          ? Math.max(surface.material.railDepth > 0 ? surface.endClearance : 0,
                                     height + cellHeight - contentHeight) : 0
            model: surface.entries
            keyNavigationEnabled: false
            reuseItems: true
            delegate: Item {
                id: tile
                required property int index
                required property var modelData
                readonly property bool selected: surface.selecting && !!surface.chosen[modelData.workId]
                readonly property string label: [modelData.series, modelData.sequence, modelData.title,
                                                  modelData.author].filter(Boolean).join(" · ")
                width: grid.cellWidth
                height: grid.cellHeight
                readonly property bool lifted: grid.grabbed >= 0 && index === grid.grabbed && grid.retainedOffset < 0
                readonly property bool sliding: grid.dragging && grid.retainedOffset < 0 && !lifted
                // Never animate through a stale destination of -1 during pickup.
                readonly property int slot: !grid.dragging || grid.grabbed < 0 || grid.destination < 0 ? index :
                    index === grid.grabbed ? (lifted ? index : grid.destination) :
                    index > grid.grabbed && index <= grid.destination ? index - 1 :
                    index < grid.grabbed && index >= grid.destination ? index + 1 : index
                z: lifted ? 10 : 1
                transform: Translate {
                    x: tile.lifted ? grid.pointer.x - grid.start.x :
                       ((tile.slot % wood.columns) - (tile.index % wood.columns)) * wood.stride
                    y: tile.lifted ? grid.pointer.y - grid.start.y + grid.contentY - grid.startY :
                       (Math.floor(tile.slot / wood.columns) - Math.floor(tile.index / wood.columns)) * grid.cellHeight
                    Behavior on x { enabled: tile.sliding; NumberAnimation { duration: 120 } }
                    Behavior on y { enabled: tile.sliding; NumberAnimation { duration: 120 } }
                }
                Rectangle {
                    id: book
                    scale: tile.lifted ? 1.07 : 1
                    Behavior on scale { NumberAnimation { duration: 100 } }
                    readonly property bool hasArt: cover.status === Image.Ready && cover.sourceSize.width > 1
                    anchors.bottom: parent.bottom
                    // Anchor the resting jacket to the screen grid. Keep
                    // fractional positions throughout a scroll or drag.
                    anchors.bottomMargin: {
                        if (surface.moving || grid.dragging) return 22
                        const base = surface.material.header + tile.y - grid.contentY + tile.height - 22
                        return 22 + base - surface.snap(base)
                    }
                    x: {
                        const slot = wood.columns === 1 ? tile.width / 2
                            : wood.sideInset + (tile.index % wood.columns) * wood.stride + wood.bookWidth / 2
                        const inset = surface.material.inset
                        return surface.snap(inset + slot - width / 2) - inset - tile.x
                    }
                    width: hasArt ? cover.sourceSize.width / surface.coverScale : Math.round(100 * surface.zoom)
                    height: hasArt ? cover.sourceSize.height / surface.coverScale : wood.bookHeight
                    radius: 2
                    opacity: tile.modelData.available ? 1 : 0.55
                    color: ["#66362b", "#2b565a", "#405272", "#755636"][tile.modelData.fileId.charCodeAt(0) % 4]
                    border.color: "#512c20"
                    BorderImage {
                        z: -1
                        anchors.fill: parent
                        anchors.margins: -11
                        anchors.bottomMargin: -wood.bookInset
                        border { left: 22; right: 22; top: 22; bottom: 16 }
                        source: "qrc:/resources/book/shadow.svg"
                    }
                    Rectangle {
                        visible: !book.hasArt
                        anchors.fill: parent
                        anchors.margins: 7
                        anchors.leftMargin: 10
                        color: "transparent"
                        border.color: "#86eac784"
                    }
                    Column {
                        visible: !book.hasArt
                        anchors.centerIn: parent
                        width: parent.width - 28
                        spacing: 7
                        Text {
                            width: parent.width
                            text: tile.modelData.title
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            font.pixelSize: 13
                            horizontalAlignment: Text.AlignHCenter
                            maximumLineCount: 5
                            elide: Text.ElideRight
                            color: "#ffe6b7"
                            font.family: "serif"
                            font.bold: true
                        }
                        Text {
                            visible: text.length > 0
                            width: parent.width
                            text: tile.modelData.author
                            textFormat: Text.PlainText
                            color: "#e3c590"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }
                    Image {
                        id: cover
                        objectName: "bookCover"
                        anchors.fill: parent
                        source: tile.modelData.coverKey
                                ? "image://covers/" + tile.modelData.coverKey + "-"
                                  + surface.coverBox.width + "x" + surface.coverBox.height : ""
                        asynchronous: true
                        smooth: surface.moving || grid.dragging || book.scale !== 1
                                || surface.coverScale < surface.density
                    }
                    Image {
                        width: 6
                        height: parent.height
                        source: "qrc:/resources/book/binding.svg"
                        sourceSize: Qt.size(12, 300)
                    }
                    Loader {
                        active: tile.modelData.isNew
                        anchors { top: parent.top; right: parent.right; margins: -2 }
                        sourceComponent: NewBanner {
                            fine: surface.fineArt
                            scale: Math.min(1, book.width / 68, book.height / 72)
                            transformOrigin: Item.TopRight
                        }
                    }
                    // Wood receives light in the shader. Only covers crossing
                    // the header need the shorter shadow cast at book depth.
                    Item {
                        anchors.fill: parent
                        clip: true
                        visible: topShadow.y < height && topShadow.y + topShadow.height > 0
                        Shadow {
                            id: topShadow
                            width: parent.width
                            height: 28
                            y: grid.contentY - tile.y - book.y
                            opacity: 0.65
                        }
                    }
                    // Express the fixed rail edge in this moving cover's
                    // coordinates. Only a cover crossing the edge needs a clip.
                    Item {
                        anchors.fill: parent
                        clip: true
                        visible: surface.material.railDepth > 0 && coverShadow.y < height
                                 && coverShadow.y + coverShadow.height > 0
                        Shadow {
                            id: coverShadow
                            width: parent.width
                            height: wood.shadowReach * wood.bookInset / wood.treadDepth
                            y: wood.railY - (tile.y - grid.contentY + book.y) - height
                            rotation: 180
                            opacity: 0.65
                        }
                    }
                    Rectangle {
                        anchors.fill: parent
                        color: tile.selected ? "#80ffffff" : "transparent"
                    }
                    Image {
                        visible: tile.selected
                        anchors { bottom: parent.bottom; right: parent.right; margins: 1 }
                        width: 29; height: 29
                        source: !visible ? "" : surface.fineArt
                                ? "qrc:/resources/book/selection-checkmark-fine.svg"
                                : "qrc:/resources/book/selection-checkmark.svg"
                        sourceSize: surface.fineArt ? Qt.size(58, 58) : Qt.size(29, 29)
                    }
                    MouseArea {
                        id: hit
                        objectName: "bookHit"
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: tile.lifted ? Qt.ClosedHandCursor : Qt.PointingHandCursor
                        hoverEnabled: true
                        property bool held: false
                        preventStealing: tile.lifted
                        pressAndHoldInterval: 500
                        onPressed: {
                            held = false
                            surface.hints?.clear(hit)
                        }
                        onPressAndHold: mouse => {
                            if (mouse.button !== Qt.LeftButton || surface.frozen || surface.shelf.busy
                                    || surface.shelf.filtered || !surface.primary) return
                            held = true
                            grid.take(tile.index, mapToItem(grid, mouse.x, mouse.y))
                        }
                        onPositionChanged: mouse => {
                            if (tile.lifted) grid.moveHeld(mapToItem(grid, mouse.x, mouse.y))
                        }
                        onReleased: mouse => {
                            if (!tile.lifted) return
                            grid.moveHeld(mapToItem(grid, mouse.x, mouse.y))
                            grid.drop()
                        }
                        onCanceled: if (tile.lifted) grid.grabbed = -1
                        onClicked: mouse => {
                            if (surface.frozen || held) return
                            if (mouse.button === Qt.RightButton)
                                surface.context(tile.modelData, hit.mapToItem(null, mouse.x, mouse.y))
                            else
                                surface.activate(tile.modelData, tile.index, mouse.modifiers)
                        }
                        onExited: surface.hints?.clear(hit)
                        onEntered: {
                            if (surface.moving || pressed || !surface.hints) return
                            const book = tile.modelData
                            const byline = [book.author, book.series, book.sequence].filter(Boolean).join(" · ")
                            surface.hints.offer(hit, book.title + (book.available ? "" : " (missing)"), byline, 480)
                        }
                    }
                }
                Accessible.role: Accessible.Button
                Accessible.name: label
                Accessible.checkable: surface.selecting
                Accessible.checked: selected
                Accessible.onPressAction: surface.activate(modelData, index, 0)
            }
        }

        // Handle the whole wheel gesture over the viewport. Clicks and drags
        // still go to the books and GridView underneath.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.NoButton
            onWheel: (event) => {
                event.accepted = true
                if (grid.dragging || surface.frozen || surface.reordering) return

                // Qt Wayland can report both units for a mouse wheel. Use
                // its signed 120ths of a notch. Finger gestures have phases
                // and keep their pixel distance, including rounded zeroes.
                const angles = event.angleDelta
                const pixels = event.pixelDelta
                const phased = event.phase !== Qt.NoScrollPhase
                const units = phased || (!angles.x && !angles.y) ? pixels : angles
                const horizontal = Math.abs(units.x) > Math.abs(units.y)
                if (event.phase === Qt.ScrollBegin || event.phase === Qt.ScrollEnd)
                    surface.pageWheel(0, true, event.phase)
                if (horizontal || (event.modifiers & Qt.ShiftModifier)) {
                    const travel = horizontal ? units.x : units.y
                    if (travel)
                        surface.pageWheel(-travel, phased || (!angles.x && !angles.y), event.phase)
                    return
                }
                const angle = angles.y
                const wheel = event.phase === Qt.NoScrollPhase && angle !== 0
                if (event.phase === Qt.ScrollBegin)
                    surface.stopMotion()
                // KWin already accounts for speed and direction.
                const step = Application.styleHints.wheelScrollLines * 32
                const delta = -(wheel ? angle / 120 * step : event.pixelDelta.y) / surface.interfaceScale
                if (!delta) return

                if (grid.flicking) grid.cancelFlick()
                keyMotion.stop()
                if (wheel) {
                    wheelMotion.turn(grid.contentY, delta, grid.originY, grid.endY, surface.interfaceScale)
                } else {
                    wheelMotion.stop()
                    grid.contentY = Math.max(grid.originY, Math.min(grid.endY, grid.contentY + delta))
                }
            }
        }
    }
}
