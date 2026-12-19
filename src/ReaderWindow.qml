pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import Library.Reader
import QtCore as Core

Window {
    id: reader
    objectName: "bookReader"
    property string fileId
    property string libraryRoot
    property string libraryId
    property string path
    property var instance: null
    property string bookTitle: book.title || path.split("/").pop().replace(/\.[^.]*$/, "") || "Library Reader"
    property string author: book.author
    readonly property bool managed: libraryRoot.length > 0
    signal read()
    title: bookTitle
    visible: true
    flags: Qt.Window | Qt.FramelessWindowHint
    transientParent: null
    // Keep the Wayland surface translucent for its entire lifetime. Changing
    // its clear color to opaque can leave a stale compositor opaque region
    // when restoring a fullscreen or maximized window.
    color: "transparent"
    Rectangle {
        anchors.fill: parent
        visible: reader.full
        color: "#171510"
    }
    // Start near the original spread ratio, in KDE logical coordinates.
    // Only use the display to choose a starting size. A resize is freeform.
    readonly property real openingScale: Math.min(2,
        (Screen.desktopAvailableWidth*0.90-60)/1024, (Screen.desktopAvailableHeight*0.81-124)/748)
    readonly property size openingSize: Qt.size(Math.round(1024*openingScale)+60,Math.round(748*openingScale)+124)
    width: openingSize.width
    height: openingSize.height
    minimumWidth: 396
    minimumHeight: 490 + 2*surface.margin

    readonly property bool full: visibility === Window.FullScreen || visibility === Window.Maximized
    readonly property bool fullscreen: visibility === Window.FullScreen
    property bool restoreMaximized: false
    readonly property int padX: full ? 0 : Math.round(Math.min(30,width*0.035))
    ReaderSurface { id: surface }
    readonly property int viewportHeight: height - 2*surface.margin
    function resetWindowSize() {
        if (visibility !== Window.Windowed) return
        // The existing surface includes both transparent curl margins.
        width = openingSize.width
        height = openingSize.height + 2*surface.margin
    }
    readonly property int padY: full ? 0 : Math.round(Math.min(62,viewportHeight*0.074))
    readonly property int bookWidth: width-2*padX
    readonly property int bookHeight: viewportHeight-2*padY
    readonly property int columns: !book.singlePages && bookWidth >= 800 && bookWidth >= 1.05*bookHeight ? 2 : 1
    readonly property real maxLift: current.height / (columns === 2 ? 3 : 2)
    readonly property real paperScale: Math.max(0.75,Math.min(1.6,bookWidth/(512*columns),bookHeight/748))
    readonly property rect coverRect: Qt.rect(Math.floor((width-bookWidth)/2),Math.floor((height-bookHeight)/2),bookWidth,bookHeight)
    readonly property bool canTurn: active && !book.resumeWarning && !controls.directory && !controls.panel
    readonly property bool canResizeText: active && !controls.directory && (!controls.panel || controls.panel === "appearance") && !book.fixedLayout
    readonly property bool turning: dragging || settle.running
    Core.Settings {
        id: settings
        category: "reader"
        // Zero leaves the initial font up to the display until the first edit.
        property int size: 0
        property int theme: 0
    }
    property alias theme: settings.theme
    ReaderThemes { id: palettes; selected: reader.theme }
    readonly property bool automaticTextSize: settings.size === 0
    property int textSize: 19
    property bool initialized: false
    function initialFont(): int {
        // Qt's physical DPI is in device-independent dots. Bound the
        // influence of monitors with missing or inaccurate dimensions.
        const density = Math.max(96, Math.min(135, Screen.pixelDensity*25.4))
        return Math.max(18, Math.min(28, Math.round(19*Math.sqrt(openingScale*density/100))))
    }
    function resetTextSize() {
        if (book.fixedLayout) return
        textSize = initialFont()
        // Clear even an explicit size that matches this monitor's default.
        settings.size = 0
    }

    // The engine uses points. Let text occupy the available leaf at the
    // same scale in every window shape, with space for the header and folio.
    readonly property real pageUnit: 0.93
    readonly property real dpr: Screen.devicePixelRatio
    readonly property int insetX: Math.round(25*paperScale)
    readonly property int insetY: Math.round(5.5*paperScale)
    readonly property int typeWidth: bookWidth-2*insetX
    readonly property int typeHeight: bookHeight-2*insetY
    readonly property int pageWidth: Math.round(typeWidth*0.955/(columns*pageUnit))
    readonly property real textTop: Math.max(44,bookHeight*0.0605)
    readonly property int pageHeight: Math.floor((controls.scrubberTop-insetY-textTop)/pageUnit)
    readonly property size pageLayout: Qt.size(pageWidth,pageHeight)
    readonly property size singleLayout: Qt.size(Math.round(typeWidth*0.955/pageUnit),pageHeight)
    // Keep layout in points. Snap both the leaf and its enclosing texture
    // to the same device grid, including fractional Wayland scales.
    readonly property size spreadPixels: Qt.size(Math.round(typeWidth*dpr),Math.round(typeHeight*dpr))
    function snap(value: real): real { return Math.round(value*dpr)/dpr }
    function layoutText() {
        if (turning) resizeDelay.restart()
        else book.repaginate(pageLayout,singleLayout,textSize,pageUnit*dpr)
    }
    onPageLayoutChanged: if (initialized) resizeDelay.restart()
    onDprChanged: if (initialized) resizeDelay.restart()
    onTextSizeChanged: {
        if (!initialized) return
        settings.size = textSize
        resizeDelay.stop()
        layoutText()
    }
    function toggleFullscreen() {
        if (!fullscreen) {
            restoreMaximized = visibility === Window.Maximized
            showFullScreen()
        } else if (restoreMaximized) showMaximized()
        else showNormal()
    }
    function updateSurface() {
        surface.fit(reader, full ? Qt.rect(0,0,0,0) : coverRect, Math.ceil(maxLift))
    }
    onCoverRectChanged: Qt.callLater(updateSurface)
    onMaxLiftChanged: Qt.callLater(updateSurface)
    onVisibleChanged: Qt.callLater(updateSurface)
    onFullChanged: {
        if (controls.panel === "window") controls.panel = ""
        Qt.callLater(updateSurface)
    }
    Timer {
        id: resizeDelay
        interval: 60
        onTriggered: reader.layoutText()
    }
    readonly property int first: book.position - (book.position - 1) % columns
    readonly property int total: book.count
    readonly property string failure: book.error
    readonly property bool ready: book.available && !book.resumeWarning
    property int side: 1
    property int destination: 0
    property int queued: 0
    property real amount: 0
    property real anchor: 0.75
    property real offset: 0
    property bool dragging: false

    ReaderDocument {
        id: book
        objectName: "readerDocument"
        onChosen: file => {
            if (reader.instance) reader.instance.claimSelection(file)
            else reader.openSelection(file)
        }
        onOpened: reader.read()
        onPagesChanged: Qt.callLater(reader.resume)
    }
    Connections {
        target: reader.instance
        function onSelectionResolved(file) { reader.openSelection(file) }
    }
    function openSelection(file) {
        if (!file) { close(); return }
        path = file
        layoutText()
        book.open(file,"","","")
    }
    Component.onCompleted: {
        textSize = settings.size > 0 ? Math.max(13,Math.min(31,settings.size)) : initialFont()
        initialized = true
        updateSurface()
        layoutText()
        if (path) book.open(path,fileId,libraryRoot,libraryId)
        else Qt.callLater(reader.chooseBook)
    }
    function chooseBook() { picker.open() }
    FileDialog {
        id: picker
        objectName: "readerFilePicker"
        title: "Open book"
        nameFilters: ["Ebooks (*.epub *.fb2 *.mobi *.prc *.EPUB *.FB2 *.MOBI *.PRC)"]
        onAccepted: book.choose(selectedFile)
        onRejected: if (!reader.path) reader.close()
    }
    // A single-page book can change the surface margins just as its first
    // turn starts. Let Qt finish resizing the buffer before checking the view.
    property int turnHeight: 0
    function checkTurnHeight() {
        if ((turning || queued) && turnHeight !== viewportHeight) resetTurn()
    }
    onWidthChanged: resetTurn()
    onViewportHeightChanged: Qt.callLater(checkTurnHeight)
    onActiveChanged: {
        if (!active) {
            controls.panel = ""
            queued = 0
            if (dragging) resetTurn()
        }
    }

    function resetTurn() {
        settle.stop()
        dragging = false
        amount = 0
        destination = 0
        queued = 0
    }
    function begin(direction: int, y: real, queue: bool): bool {
        if (!canTurn || dragging || failure) return false
        turnHeight = viewportHeight
        if (settle.running || !ready) {
            if (queue) queued = direction
            return false
        }
        const target = first + direction * (book.rightToLeft ? -columns : columns)
        if (target < 1 || target > total) return false
        if (!book.ready(target, columns)) {
            if (queue) queued = direction
            return false
        }
        side = direction
        destination = target
        anchor = y
        offset = 0
        return true
    }
    function resume() {
        if (!queued || settle.running || dragging || !active) return
        const turn = queued
        queued = 0
        step(turn)
    }
    function step(direction: int) {
        if (begin(direction, 0.91, true)) {
            offset = -0.18
            finish(true)
        }
    }
    function finish(commit: bool) {
        dragging = false
        settle.to = commit ? 1 : 0
        settle.duration = Math.max(90, Math.round(300 * Math.abs(settle.to - amount)))
        settle.start()
    }
    NumberAnimation {
        id: settle
        target: reader
        property: "amount"
        easing.type: Easing.InOutCubic
        onFinished: {
            const page = reader.destination
            reader.amount = 0
            reader.destination = 0
            if (to === 1) book.settle(page)
            Qt.callLater(reader.resume)
        }
    }

    Shortcut { sequence: "Left"; enabled: reader.canTurn; onActivated: reader.step(-1) }
    Shortcut { sequence: "Right"; enabled: reader.canTurn; onActivated: reader.step(1) }
    Shortcut { sequence: "F11"; enabled: reader.active; onActivated: reader.toggleFullscreen() }
    Shortcut { sequence: "Ctrl+F"; enabled: reader.active; onActivated: controls.find() }
    Shortcut { sequence: "Ctrl+T"; enabled: reader.active; onActivated: controls.toggleDirectory() }
    Shortcut { sequence: "Ctrl+D"; enabled: reader.canTurn; onActivated: controls.toggleBookmark() }
    Shortcut { sequences: ["Ctrl++", "Ctrl+="]; enabled: reader.canResizeText; onActivated: controls.adjust(1) }
    Shortcut { sequence: "Ctrl+-"; enabled: reader.canResizeText; onActivated: controls.adjust(-1) }
    Shortcut { sequence: "Ctrl+0"; enabled: reader.canResizeText; onActivated: reader.resetTextSize() }
    Shortcut { sequence: "Ctrl+W"; enabled: reader.active; onActivated: reader.close() }
    Shortcut { sequence: "Ctrl+O"; enabled: reader.active && !reader.managed; onActivated: reader.chooseBook() }
    Shortcut {
        sequence: "Escape"
        enabled: reader.active
        onActivated: {
            if (reader.dragging || settle.running) reader.resetTurn()
            else if (controls.panel) controls.panel = ""
            else if (controls.directory) controls.toggleDirectory()
            else if (reader.fullscreen) reader.toggleFullscreen()
            else reader.close()
        }
    }

    component Spread: Rectangle {
        id: spread
        required property int start
        width: reader.spreadPixels.width / reader.dpr
        height: reader.spreadPixels.height / reader.dpr
        color: "#f8f8f8"
        readonly property real scaleFactor: reader.paperScale
        Repeater {
            model: reader.columns
            Item {
                id: leaf
                required property int index
                readonly property int page: spread.start + (book.rightToLeft ? reader.columns - 1 - index : index)
                width: spread.width / reader.columns
                height: spread.height
                x: index * width
                visible: !controls.directory && book.displayable && !reader.failure && (book.previewing || page <= reader.total)
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: width >= Math.min(64,implicitWidth)
                    opacity: controls.shown ? 1 : 0.58
                    y: Math.round(controls.topInset+15.5-5.5*reader.paperScale-height/2)
                    text: reader.columns === 1 || leaf.index === 1 ? reader.bookTitle : reader.author
                    textFormat: Text.PlainText
                    width: Math.max(0, parent.width - (controls.shown ? 2*(controls.headSpace-25*reader.paperScale) : 48))
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    color: palettes.current.heading
                    font.pixelSize: 13 * spread.scaleFactor
                    font.bold: true
                }
                ReaderLeaf {
                    document: book
                    number: leaf.page
                    x: reader.snap(leaf.x+(leaf.width-width)/2)-leaf.x
                    y: reader.snap(book.fixedLayout ? (leaf.height-height)/2 : reader.textTop)
                    width: book.fixedLayout ? parent.width*0.99 : reader.snap(reader.pageWidth*reader.pageUnit)
                    height: book.fixedLayout ? parent.height*0.89 : reader.snap(reader.pageHeight*reader.pageUnit)
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: parent.height * 0.027
                    text: book.previewing ? "" : leaf.page + " of " + reader.total
                    font.pixelSize: 11 * spread.scaleFactor
                    font.bold: true
                    color: palettes.current.folio
                }
            }
        }
        Text {
            visible: !!reader.failure || (!book.displayable && !controls.directory)
            width: parent.width * 0.36
            x: parent.width * (reader.columns === 1 ? 0.32 : 0.07)
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignHCenter
            text: reader.failure || (!reader.path ? "Choose a book" : reader.total ? "Laying out pages…" : "Opening book…")
            wrapMode: Text.Wrap
            color: "#624932"
            font.pixelSize: 17
        }
    }
    Spread { id: current; start: reader.first }
    Spread { id: next; start: reader.destination || reader.total + 1 }
    component PageTexture: ShaderEffectSource {
        textureSize: reader.spreadPixels
        hideSource: true
        visible: false
    }
    PageTexture { id: present; sourceItem: current }
    PageTexture { id: following; sourceItem: next }
    ShaderEffect {
        id: sheet
        objectName: "bookSheet"
        // Only a turning sheet needs the clear strips above and below the book.
        x: reader.coverRect.x
        y: reader.coverRect.y - inset.height
        width: reader.bookWidth
        height: reader.bookHeight + 2*inset.height
        property variant currentMap: present
        property variant nextMap: following
        property size canvas: Qt.size(reader.bookWidth,reader.bookHeight)
        property rect spreadRect: Qt.rect(
            reader.snap(x+reader.insetX)-x,
            reader.snap(reader.coverRect.y+reader.insetY)-reader.coverRect.y,
            current.width,current.height)
        property size inset: Qt.size(0, reader.turning ? Math.min(reader.coverRect.y, Math.ceil(reader.maxLift)+2) : 0)
        property color paperTint: palettes.current.paper
        property color inkTint: palettes.current.ink
        property color stockTint: palettes.current.stock
        property color boardTint: palettes.current.board
        property color footTint: palettes.current.boardFoot
        property color clothTint: palettes.current.cloth
        property color bindingTint: palettes.current.lining
        property color gutterTint: palettes.current.gutter
        property real night: palettes.current.dark ? 1 : 0
        property real overhang: reader.full ? 0 : 0.85
        property real columns: reader.columns
        property real progress: reader.amount
        property real direction: reader.side
        property real anchorY: reader.anchor
        property real lift: Math.sign(reader.offset) * Math.min(Math.abs(reader.offset), reader.maxLift*columns/current.width)
        property real binding: columns === 2 ? 0.5 : book.rightToLeft ? 1 : 0
        fragmentShader: "qrc:/resources/reader/page-turn.frag.qsb"
    }

    Item {
        id: cover
        objectName: "hardcover"
        x: reader.coverRect.x
        y: reader.coverRect.y
        width: reader.bookWidth
        height: reader.bookHeight
    }
    MouseArea {
        id: paper
        z: 1
        parent: cover
        enabled: !controls.directory && !controls.panel
        anchors.fill: parent
        property real startX
        property real startY
        property real lastX
        property double lastTime
        property real speed
        property bool moved
        preventStealing: true
        // Wayland can split one wheel click into several signed angle deltas.
        // Like Okular's single-page mode, turn once at a full Qt wheel step.
        property int wheelAngle: 0
        readonly property bool acceptsWheel: reader.canTurn && !pressed
        onAcceptsWheelChanged: wheelAngle = 0
        onWheel: event => {
            const y = event.angleDelta.y
            event.accepted = acceptsWheel && event.modifiers === Qt.NoModifier
                             && event.phase === Qt.NoScrollPhase && event.angleDelta.x === 0 && y !== 0
            if (!event.accepted) {
                wheelAngle = 0
                return
            }
            wheelAngle += y
            if (Math.abs(wheelAngle) < 120) return
            wheelAngle = 0
            reader.step((y < 0 ? 1 : -1) * (book.rightToLeft ? -1 : 1))
        }
        // iPad tap bands at 768×1004 and 1024×748. The top corners
        // narrow to leave the running head and toolbar available.
        readonly property bool portrait: height > width
        readonly property real scaleUnit: Math.max(0.7,Math.min(1.6,
            width/(portrait ? 768 : 1024),height/(portrait ? 1004 : 748)))
        readonly property real header: (portrait ? 70 : 50)*scaleUnit
        readonly property real edge: (portrait ? 110 : 82)*scaleUnit
        readonly property real corner: (portrait ? 70 : 30)*scaleUnit
        onPressed: mouse => {
            startX = lastX = mouse.x
            startY = mouse.y
            moved = false
            lastTime = Date.now()
            speed = 0
        }
        onPositionChanged: mouse => {
            if (!moved) {
                if (Math.hypot(mouse.x-startX,mouse.y-startY) < Qt.styleHints.startDragDistance) return
                moved = true
                if (!reader.full && startY < header && Math.min(startX,width-startX) > corner) {
                    reader.startSystemMove()
                    return
                }
                if (!reader.begin(startX > width/2 ? 1 : -1, startY/height, false)) return
                reader.dragging = true
            }
            if (!reader.dragging) return
            const time = Date.now()
            const travel = (startX-mouse.x) * reader.side
            if (time > lastTime) {
                speed = (lastX-mouse.x)*reader.side*1000/(time-lastTime)
                lastTime = time
                lastX = mouse.x
            }
            reader.amount = Math.min(0.999,Math.max(0,travel*reader.columns/(2*width)))
            reader.offset = (mouse.y-startY)*reader.columns/width
        }
        onReleased: {
            if (!moved) {
                if (Math.min(startX,width-startX) >= (startY < header ? corner : edge)) {
                    controls.toggleControls()
                } else if (reader.begin(startX > width/2 ? 1 : -1,startY/height,true)) {
                    reader.offset = reader.anchor > 0.5 ? -0.18 : 0.18
                    reader.finish(true)
                }
                return
            }
            if (!reader.dragging) return
            const velocity = Date.now() - lastTime < 95 ? speed : 0
            const across = reader.amount * 2 / reader.columns
            reader.finish(velocity > -300 && (across > 0.36 || (velocity > 300 && across > 0.035)))
        }
        onCanceled: { if (reader.dragging) reader.finish(false) }
    }
    MouseArea {
        parent: cover
        enabled: controls.directory && !controls.panel && !reader.full
        width: parent.width
        height: Math.max(39,parent.height * 0.072)
        z: 2
        onPressed: reader.startSystemMove()
    }
    ReaderControls {
        id: controls
        themes: palettes
        z: 4
        parent: cover
        anchors.fill: parent
        reader: reader
        document: book
    }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        enabled: !reader.turning
        onPressed: mouse => controls.context(mouse.x-cover.x, mouse.y-cover.y)
    }
    Item {
        id: recovery
        objectName: "positionRecovery"
        parent: cover
        anchors.fill: parent
        visible: !!book.resumeWarning
        z: 10
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: wheel => wheel.accepted = true }
        PopoverSurface {
            anchors.centerIn: parent
            width: Math.min(366,parent.width-28)
            height: notice.implicitHeight + 92
            night: controls.night
            Text {
                id: notice
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 16 }
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: controls.ink
                font.pixelSize: 15
                text: book.resumeWarning + " Your saved position is unchanged. Continuing lets future turns update it."
            }
            Row {
                anchors { bottom: parent.bottom; bottomMargin: 12; horizontalCenter: parent.horizontalCenter }
                spacing: 8
                PopoverButton { width: 100; night: controls.night; text: "Close"; onClicked: reader.close() }
                PopoverButton {
                    objectName: "acceptRecovery"
                    width: 150
                    night: controls.night
                    text: "Continue here"
                    onClicked: book.continueReading()
                }
            }
        }
    }
    WindowEdges {
        window: reader
        parent: cover
        anchors.fill: parent
        toolbarPadding: 6
        toolbarHeight: 6
        grip: 9
    }
}
