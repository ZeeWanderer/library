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
    width: Math.min(1084, Screen.desktopAvailableWidth)
    height: Math.min(872, Screen.desktopAvailableHeight)
    minimumWidth: 396
    minimumHeight: 490 + 2*surface.margin

    readonly property bool full: visibility === Window.FullScreen || visibility === Window.Maximized
    readonly property bool fullscreen: visibility === Window.FullScreen
    property bool restoreMaximized: false
    readonly property int padX: full ? 8 : Math.round(Math.min(30,width*0.035))
    ReaderSurface { id: surface }
    readonly property int viewportHeight: height - 2*surface.margin
    readonly property int padY: full ? 10 : Math.round(Math.min(62,viewportHeight*0.074))
    readonly property int columns: width-padX*2 > (viewportHeight-padY*2)*1.08 && !book.singlePages ? 2 : 1
    readonly property real aspect: columns === 2 ? 1024/748 : 768/1004
    readonly property int bookWidth: Math.round(Math.min(width-padX*2,(viewportHeight-padY*2)*aspect))
    readonly property int bookHeight: Math.round(Math.min(viewportHeight-padY*2,(width-padX*2)/aspect))
    readonly property real maxLift: current.height / (columns === 2 ? 3 : 2)
    readonly property real paperScale: Math.max(0.75,Math.min(1.6,bookWidth/(512*columns),bookHeight/748))
    readonly property rect coverRect: Qt.rect(Math.floor((width-bookWidth)/2),Math.floor((height-bookHeight)/2),bookWidth,bookHeight)
    readonly property bool canTurn: active && !controls.directory && !controls.panel
    readonly property bool turning: dragging || settle.running
    Core.Settings {
        id: settings
        category: "reader"
        property int size: 19
        property int theme: 0
    }
    property alias textSize: settings.size
    property alias theme: settings.theme
    // The display scales the physical leaves. Repaginate when their logical
    // height changes so that the type stays at the chosen reading size.
    readonly property int fontPoints: Math.max(10,Math.min(42, Math.round(textSize*748/bookHeight)))
    function toggleFullscreen() {
        if (!fullscreen) {
            restoreMaximized = visibility === Window.Maximized
            showFullScreen()
        } else if (restoreMaximized) showMaximized()
        else showNormal()
    }
    function updateSurface() {
        surface.fit(reader, full ? Qt.rect(0,0,0,0) : coverRect, Math.ceil(maxLift))
        if (reader.total) resizeDelay.restart()
    }
    onCoverRectChanged: Qt.callLater(updateSurface)
    onMaxLiftChanged: Qt.callLater(updateSurface)
    onVisibleChanged: Qt.callLater(updateSurface)
    onFullChanged: Qt.callLater(updateSurface)
    onFontPointsChanged: resizeDelay.restart()
    Timer {
        id: resizeDelay
        interval: 60
        onTriggered: {
            if (reader.turning) restart()
            else book.resizeText(reader.fontPoints)
        }
    }
    readonly property int first: book.position - (book.position - 1) % columns
    readonly property int total: book.count
    readonly property string failure: book.error
    readonly property bool ready: book.available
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
            reader.path = file
            book.open(file,"","","")
        }
        onOpened: {
            reader.read()
            resizeDelay.restart()
        }
        onPagesChanged: Qt.callLater(reader.resume)
    }
    Component.onCompleted: {
        updateSurface()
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
    Shortcut { sequences: ["Ctrl++", "Ctrl+="]; enabled: reader.canTurn; onActivated: controls.adjust(1) }
    Shortcut { sequence: "Ctrl+-"; enabled: reader.canTurn; onActivated: controls.adjust(-1) }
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
        // Match the shader's paper rectangle so the stationary text is
        // sampled on the pixel grid instead of filtering the spread twice.
        width: reader.bookWidth - 2 * Math.round(25 * reader.paperScale)
        height: reader.bookHeight - 2 * Math.round(5.5 * reader.paperScale)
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
                visible: !controls.directory && book.displayable && !reader.failure && page <= reader.total
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: width > 20
                    opacity: controls.shown ? 1 : 0.58
                    y: Math.round(controls.topInset+15.5-5.5*reader.paperScale-height/2)
                    text: reader.columns === 1 || leaf.index === 1 ? reader.bookTitle : reader.author
                    textFormat: Text.PlainText
                    width: Math.max(0, parent.width - (controls.shown ? 2*(controls.headSpace-25*reader.paperScale) : 48))
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    color: reader.theme === 2 ? "#565452" : "#71563e"
                    font.pixelSize: 13 * spread.scaleFactor
                    font.bold: true
                }
                ReaderLeaf {
                    document: book
                    number: leaf.page
                    anchors.centerIn: parent
                    width: parent.width * (book.fixedLayout ? 0.99 : 0.955)
                    height: parent.height * 0.89
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: parent.height * 0.027
                    text: leaf.page + " of " + reader.total
                    font.pixelSize: 11 * spread.scaleFactor
                    font.bold: true
                    color: reader.theme === 2 ? "#484744" : "#61492f"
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
    ShaderEffectSource { id: present; sourceItem: current; hideSource: true; visible: false }
    ShaderEffectSource { id: following; sourceItem: next; hideSource: true; visible: false }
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
        property size inset: Qt.size(0, reader.turning ? Math.min(reader.coverRect.y, Math.ceil(reader.maxLift)+2) : 0)
        property real theme: reader.theme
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
        enabled: !controls.directory
        anchors.fill: parent
        property real startX
        property real startY
        property real lastX
        property double lastTime
        property real speed
        property bool moved
        preventStealing: true
        property bool middle
        onPressed: mouse => {
            middle = mouse.x > width * 0.27 && mouse.x < width * 0.73
            startX = lastX = mouse.x
            startY = mouse.y
            moved = false
            if (!reader.begin(mouse.x > width/2 ? 1 : -1, mouse.y/height, false)) return
            reader.dragging = true
            lastTime = Date.now()
            speed = 0
        }
        onPositionChanged: mouse => {
            if (!reader.dragging) return
            const time = Date.now()
            const travel = (startX-mouse.x) * reader.side
            if (Math.abs(travel) > 4 || Math.abs(startY-mouse.y) > 4) moved = true
            if (time > lastTime) {
                speed = (lastX-mouse.x)*reader.side*1000/(time-lastTime)
                lastTime = time
                lastX = mouse.x
            }
            reader.amount = Math.min(0.999,Math.max(0,travel*reader.columns/(2*width)))
            reader.offset = (mouse.y-startY)*reader.columns/width
        }
        onReleased: mouse => {
            if (middle && !moved && !settle.running && Math.abs(mouse.x-startX)<5 && Math.abs(mouse.y-startY)<5) {
                reader.resetTurn()
                controls.shown = !controls.shown
                return
            }
            if (!reader.dragging) return
            const velocity = Date.now() - lastTime < 95 ? speed : 0
            const across = reader.amount * 2 / reader.columns
            if (!moved) reader.offset = reader.anchor > 0.5 ? -0.18 : 0.18
            reader.finish(!moved || (velocity > -300 && (across > 0.36 || (velocity > 300 && across > 0.035))))
        }
        onCanceled: { if (reader.dragging) reader.finish(false) }
    }
    MouseArea {
        parent: cover
        width: parent.width
        height: Math.max(39,parent.height * 0.072)
        z: 2
        onPressed: reader.startSystemMove()
    }
    ReaderControls {
        id: controls
        z: 4
        parent: cover
        anchors.fill: parent
        reader: reader
        document: book
    }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onPressed: mouse => controls.context(mouse.x-cover.x, mouse.y-cover.y)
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
