pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtCore as Core

ApplicationWindow {
    id: win
    required property var shelf
    readonly property bool opened: shelf.root.length > 0
    readonly property string caption: shelf.root.split("/").pop().replace(/\.library$/, "") || "Library"
    readonly property bool maximized: visibility === Window.Maximized
    readonly property bool fullScreen: visibility === Window.FullScreen
    property bool restoreMaximized: false
    readonly property string currentSection: shelf.selectedSection
    flags: Qt.Window | Qt.FramelessWindowHint
    // Match Reader's opening limits in KDE logical pixels. Set the size once
    // so later screen changes cannot overwrite a manually resized window.
    Component.onCompleted: {
        const baseWidth = 1024 + 2 * frame.thickness
        const baseHeight = 812 + frame.thickness + shelves.endClearance
        const scale = Math.min(2, 0.90 * Math.min(Screen.width, Screen.desktopAvailableWidth) / baseWidth,
                                0.81 * Math.min(Screen.height, Screen.desktopAvailableHeight) / baseHeight)
        width = Math.max(minimumWidth, Math.round(baseWidth * scale))
        height = Math.max(minimumHeight, Math.round(baseHeight * scale))
    }
    minimumWidth: Math.ceil((640 + 2 * frame.thickness) * interfaceScale)
    minimumHeight: Math.ceil(400 * interfaceScale)
    title: caption
    visible: true
    color: "#d19f5e"
    font.pixelSize: 14
    palette.highlight: "#905537"

    property var sessions: null
    function quitIfEmpty() {
        if (!visible && (!sessions || sessions.empty)) Qt.quit()
    }
    onClosing: event => { if (event.accepted) Qt.callLater(quitIfEmpty) }
    Connections {
        target: win.sessions
        function onChanged() { Qt.callLater(win.quitIfEmpty) }
    }

    Core.Settings {
        id: display
        category: "shelf"
        property string wood: "apple"
        property bool matchSingleEpub: false
        // Use the old eighth-scale settings only as defaults on upgrade.
        property real bookPercent: 100 + 12.5 * Number(value("zoomStep", 0))
        property real interfacePercent: 100 + 12.5 * Number(value("interfaceStep", 0))
    }
    function bounded(percent: real): real { return Math.max(75, Math.min(150, percent)) }
    readonly property real bookPercent: bounded(display.bookPercent)
    readonly property real interfacePercent: bounded(display.interfacePercent)
    readonly property real interfaceScale: interfacePercent / 100
    readonly property bool fractionalScale: !Number.isInteger(interfaceScale * Screen.devicePixelRatio)
    // All dimensions below are logical. Qt applies the monitor scale separately.
    Scale {
        id: uiTransform
        xScale: win.interfaceScale
        yScale: win.interfaceScale
    }
    Overlay.overlay.transform: uiTransform
    readonly property string woodFinish: ["japanese-cedar", "cherry"].includes(display.wood)
                                          ? display.wood : "apple"
    function zoomBy(points: real) {
        const anchor = shelves.currentPage.bookAnchor()
        display.bookPercent = bounded(bookPercent + points)
        shelves.currentPage.restoreAnchor(anchor)
    }
    function interfaceBy(points: real) {
        const anchor = shelves.currentPage.bookAnchor()
        display.interfacePercent = bounded(interfacePercent + points)
        if (width < minimumWidth) width = minimumWidth
        if (height < minimumHeight) height = minimumHeight
        shelves.currentPage.restoreAnchor(anchor)
    }
    function toggleMaximized() {
        if (fullScreen) toggleFullScreen()
        else if (maximized) showNormal()
        else showMaximized()
    }
    function toggleFullScreen() {
        if (!fullScreen) {
            restoreMaximized = maximized
            showFullScreen()
        } else if (restoreMaximized) showMaximized()
        else showNormal()
    }
    function showSection(name: string) {
        shelf.filter(name, search.text)
        shelves.home()
    }
    property bool finding: false
    property string moveDestination
    readonly property bool idle: !shelves.currentPage.reordering && !libraryMenu.visible && !sections.visible && !actions.blocked
                                 && !newName.visible && !sectionDialog.visible && !error.visible
                                 && !openFolder.visible && !parentFolder.visible && !addFiles.visible
    readonly property bool canNavigate: opened && idle && !search.activeFocus && !shelf.busy
    readonly property bool browsing: canNavigate && !actions.selecting
    function findBooks() {
        finding = true
        search.forceActiveFocus()
        search.selectAll()
    }
    function closeSearch() {
        search.clear()
        shelf.filter(currentSection, "")
        finding = false
        shelves.forceActiveFocus()
    }
    readonly property var activeMenu: sections.visible ? sections :
                                      libraryMenu.visible ? libraryMenu : actions.menu.visible ? actions.menu : null
    onActiveChanged: if (!active && activeMenu && !sections.saving && !sections.composing) activeMenu.close()
    function toggleMenu(menu: var) {
        shelfHint.clear()
        const active = activeMenu
        if (sections.saving) return
        if (active) active.close()
        if (active === menu || !menu) return
        shelves.reset()
        menu.open()
    }
    function pickCollection() { toggleMenu(sections) }
    function startSelection() {
        shelves.reset()
        shelves.forceActiveFocus()
        actions.selecting = true
    }
    Shortcut { sequence: "Left"; enabled: win.browsing; onActivated: shelves.step(-1) }
    Shortcut { sequence: "Right"; enabled: win.browsing; onActivated: shelves.step(1) }
    Shortcut { sequence: "Up"; enabled: win.canNavigate; onActivated: shelves.vertical(-1) }
    Shortcut { sequence: "Down"; enabled: win.canNavigate; onActivated: shelves.vertical(1) }
    Shortcut { sequences: ["Ctrl++", "Ctrl+="]; enabled: win.idle; onActivated: win.zoomBy(5) }
    Shortcut { sequence: "Ctrl+-"; enabled: win.idle; onActivated: win.zoomBy(-5) }
    Shortcut { sequence: "Ctrl+0"; enabled: win.idle; onActivated: win.zoomBy(100 - win.bookPercent) }
    Shortcut { sequence: "F11"; onActivated: win.toggleFullScreen() }
    Shortcut { sequences: [StandardKey.Quit]; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+F"; enabled: win.opened && win.idle && !actions.selecting; onActivated: win.findBooks() }
    Shortcut { sequence: "/"; enabled: win.browsing; onActivated: win.findBooks() }
    Shortcut { sequence: "Ctrl+O"; enabled: win.browsing; onActivated: addFiles.open() }
    Shortcut { sequence: "Ctrl+Shift+O"; enabled: win.idle && !win.shelf.busy; onActivated: openFolder.open() }
    // Window shortcuts are suspended when a popup owns focus. Keep only
    // the three popover toggles available in that scope.
    Shortcut {
        context: Qt.ApplicationShortcut
        sequence: "Ctrl+,"
        enabled: !actions.selecting && (win.idle || !!win.activeMenu)
        onActivated: win.toggleMenu(libraryMenu)
    }
    Shortcut {
        context: Qt.ApplicationShortcut
        sequence: "Ctrl+L"
        enabled: win.browsing || !actions.selecting && !!win.activeMenu
        onActivated: win.pickCollection()
    }
    Shortcut {
        sequence: "Ctrl+N"
        enabled: win.browsing
        onActivated: { win.pickCollection(); sections.compose("") }
    }
    Shortcut {
        sequence: "Ctrl+E"
        enabled: win.canNavigate
        onActivated: actions.selecting ? actions.finish() : win.startSelection()
    }
    Shortcut { sequence: "Ctrl+A"; enabled: win.canNavigate; onActivated: actions.selectAll() }
    Shortcut {
        context: Qt.ApplicationShortcut
        sequence: "Ctrl+M"; enabled: (win.canNavigate || sections.visible) && actions.count > 0
        onActivated: win.pickCollection()
    }
    Shortcut {
        sequences: ["F2", "Ctrl+I"]; enabled: win.canNavigate && actions.count === 1
        onActivated: actions.edit(actions.chosen[actions.ids[0]])
    }
    Shortcut {
        sequence: "Escape"; enabled: win.canNavigate && (actions.selecting || win.finding)
        onActivated: actions.selecting ? actions.finish() : win.closeSearch()
    }

    component BarButton: WoodButton {
        property string hint
        onHoveredChanged: {
            if (hovered && !down) shelfHint.offer(this, hint, "", 650)
            else shelfHint.clear(this)
        }
        onDownChanged: if (down) shelfHint.clear(this)
        onVisibleChanged: if (!visible) shelfHint.clear(this)
    }
    Item {
        id: scene
        width: win.width / win.interfaceScale
        height: win.height / win.interfaceScale
        transform: uiTransform

        WoodMaterial {
            id: timber
            objectName: "woodMaterial"
            anchors.fill: parent
            header: bar.height
            inset: frame.inset
            finish: win.woodFinish
        }
        WoodSurface {
            material: timber
            width: scene.width
            height: bar.height
        }
        Repeater {
            model: frame.visible ? 2 : 0
            WoodSurface {
                required property int index
                material: timber
                x: index ? scene.width - width : 0
                y: bar.height
                width: frame.inset
                height: scene.height - y
            }
        }

        WindowEdges {
            id: frame
            objectName: "windowFrame"
            window: win
            toolbarPadding: bar.padding
            toolbarHeight: bar.height
            anchors.fill: parent
        }
        Item {
            id: bar
            objectName: "titleBar"
            readonly property int padding: 7
            width: parent.width
            height: 44
            Item {
                anchors.fill: parent
                TapHandler { onDoubleTapped: win.toggleMaximized() }
                DragHandler {
                    target: null
                    onActiveChanged: if (active) win.startSystemMove()
                }
            }
            Row {
                id: leftGroup
                x: bar.padding
                y: bar.padding
                spacing: 9
                BarButton {
                    id: settingsButton
                    objectName: "libraryButton"
                    down: pressed || libraryMenu.visible
                    visible: !actions.selecting
                    text: "Settings"
                    hint: "Library and display settings  Ctrl+,"
                    onClicked: win.toggleMenu(libraryMenu)
                }
                BarButton {
                    id: collectionsButton
                    objectName: "collectionsButton"
                    down: pressed || sections.visible
                    visible: win.opened
                    text: actions.selecting ? "Move" : "Collections"
                    hint: actions.selecting ? "Move selection  Ctrl+M" : "Collections  Ctrl+L"
                    enabled: !win.shelf.busy && (!actions.selecting || actions.count > 0)
                    onClicked: win.pickCollection()
                }
                BarButton {
                    visible: actions.selecting && actions.count === 1
                    text: "Details"
                    hint: "Edit book details  F2"
                    onClicked: actions.edit(actions.chosen[actions.ids[0]])
                }
            }
            ActionPopover {
                id: libraryMenu
                objectName: "libraryMenu"
                pointer: leftGroup.x + settingsButton.x + settingsButton.width / 2
                choices: [
                    { label: "New library…", disabled: win.shelf.busy },
                    { label: "Open library…", hint: "Ctrl+Shift+O", disabled: win.shelf.busy },
                    { label: "Book size", control: "bookSize", percent: win.bookPercent, group: true },
                    { label: "Interface size", control: "interfaceSize", percent: win.interfacePercent },
                    { label: "Wood", control: "wood", selected: win.woodFinish, options: [
                        { name: "apple", label: "Apple" },
                        { name: "japanese-cedar", label: "Cedar", fullName: "Japanese cedar" },
                        { name: "cherry", label: "Cherry" }
                    ] },
                    { label: win.fullScreen ? "Exit full screen" : "Full screen", hint: "F11", group: true }
                ]
                onOptionPicked: value => display.wood = value
                onAdjust: (control, points) => {
                    if (control === "bookSize") win.zoomBy(points)
                    else win.interfaceBy(points)
                }
                onTriggered: index => {
                    switch (index) {
                    case 0: newName.open(); break
                    case 1: openFolder.open(); break
                    case 5: win.toggleFullScreen(); break
                    }
                }
            }
            Collections {
                id: sections
                objectName: "collectionsMenu"
                shelf: win.shelf
                pointer: leftGroup.x + collectionsButton.x + collectionsButton.width / 2
                heightLimit: scene.height - y - 9
                moving: actions.selecting
                checkedName: moving ? actions.commonSection : win.currentSection
                onPicked: name => {
                    if (moving) {
                        win.moveDestination = name
                        const books = actions.entries.filter(entry => actions.chosen[entry.workId])
                        win.shelf.move(books.map(entry => entry.workId), name, win.shelf.version)
                    } else {
                        if (win.finding) win.closeSearch()
                        shelves.pick(name)
                    }
                }
                onSaved: name => {
                    if (moving) Qt.callLater(win.pickCollection)
                    else if (!original) win.showSection(name)
                }
            }
            Text {
                objectName: "shelfTitle"
                anchors.centerIn: parent
                width: bar.centerWidth(actions.selecting ? 0 : 37)
                horizontalAlignment: Text.AlignHCenter
                opacity: actions.selecting ? 1 : Math.max(0, 1 - searchBox.expansion * 5)
                text: actions.selecting ? (sections.visible ?
                      (actions.commonSection ? "Move from " + actions.commonSection : "Move to collection") :
                      actions.count ? actions.count + " selected" : "Select books") : win.currentSection || win.caption
                textFormat: Text.PlainText
                font.pixelSize: 20
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 14
                font.bold: true
                color: "#542508"
                style: Text.Sunken
                styleColor: "#ffe1a4"
                elide: Text.ElideRight
            }
            function centerWidth(reserve: int): int {
                return Math.max(0, width - 2 * (padding + 8 + Math.max(leftGroup.width, rightGroup.width + reserve)))
            }
            Row {
                id: rightGroup
                anchors.right: parent.right
                anchors.rightMargin: bar.padding
                y: bar.padding
                spacing: 7
                BarButton {
                    visible: actions.selecting
                    text: actions.count && actions.count === shelves.count ? "Deselect all" : "Select all"
                    hint: "Select all visible books  Ctrl+A"
                    onClicked: {
                        if (actions.count === shelves.count) actions.chosen = ({})
                        else actions.selectAll()
                    }
                }
                BarButton {
                    objectName: "selectButton"
                    visible: win.opened || win.shelf.busy
                    working: win.shelf.busy
                    text: actions.selecting ? "Done" : "Edit"
                    hint: actions.selecting ? "Finish editing" : "Select books  Ctrl+E"
                    enabled: !win.shelf.busy
                    onClicked: actions.selecting ? actions.finish() : win.startSelection()
                }
                BarButton {
                    visible: win.opened && !actions.selecting
                    text: bar.width < 755 ? "+" : "Add books"
                    Accessible.name: "Add books"
                    hint: "Add books  Ctrl+O"
                    enabled: !win.shelf.busy
                    onClicked: addFiles.open()
                }
                Row {
                    spacing: 2
                    component WindowButton: BarButton {
                        width: 30
                        font.pixelSize: 16
                        hint: Accessible.name
                    }
                    WindowButton {
                        text: "−"
                        Accessible.name: "Minimize"
                        onClicked: win.showMinimized()
                    }
                    WindowButton {
                        objectName: "maximizeButton"
                        text: win.maximized || win.fullScreen ? "❐" : "□"
                        Accessible.name: win.fullScreen ? "Exit full screen" : win.maximized ? "Restore" : "Maximize"
                        onClicked: win.toggleMaximized()
                    }
                    WindowButton {
                        objectName: "closeButton"
                        text: "×"
                        Accessible.name: "Close"
                        onClicked: win.close()
                    }
                }
            }
            // Both edges follow one progress value between fixed endpoints. The
            // well and its magnifier stay in the scene when direction reverses.
            Item {
                id: searchBox
                objectName: "searchBox"
                visible: win.opened && !actions.selecting
                readonly property real dock: rightGroup.x - 7 - height
                readonly property int fullWidth: Math.min(370, bar.centerWidth(0))
                readonly property real fullX: (bar.width - fullWidth) / 2
                property real expansion: win.finding ? 1 : 0
                Behavior on expansion { NumberAnimation { duration: 260; easing.type: Easing.InOutQuad } }
                readonly property bool recessed: findButton.down || win.finding || expansion > 0
                x: Math.round(dock + (fullX - dock) * expansion)
                y: bar.padding
                width: Math.round(height + (fullWidth - height) * expansion)
                height: 30

                Image {
                    visible: !searchBox.recessed
                    width: 30; height: 30
                    // Render both half-point bevels before sampling a 1× screen.
                    sourceSize: Qt.size(60, 60)
                    source: "qrc:/resources/toolbar/search-button.svg"
                }
                BorderImage {
                    visible: searchBox.recessed
                    anchors.fill: parent
                    source: "qrc:/resources/toolbar/search-field.svg"
                    border { left: 14; right: 14; top: 14; bottom: 15 }
                    smooth: win.fractionalScale
                }
                Item {
                    objectName: "searchLens"
                    x: 8; y: 7; width: 15; height: 15
                    Image {
                        anchors.fill: parent
                        visible: searchBox.recessed
                        sourceSize: Qt.size(30, 30)
                        source: "qrc:/resources/toolbar/search-magnifier.svg"
                    }
                }
                BarButton {
                    id: findButton
                    objectName: "findButton"
                    anchors.fill: parent
                    visible: !win.finding
                    hint: searchBox.expansion === 0 ? "Search  Ctrl+F" : ""
                    Accessible.name: "Search"
                    onClicked: win.findBooks()
                    background: Rectangle {
                        radius: 15
                        color: !searchBox.recessed && findButton.hovered
                               ? "#18ffffff" : "transparent"
                    }
                }
                TextField {
                    id: search
                    objectName: "searchField"
                    anchors.fill: parent
                    enabled: win.finding
                    focusPolicy: Qt.ClickFocus
                    visible: win.finding || searchBox.expansion > 0
                    opacity: Math.min(1, Math.max(0, (width - 116) / 44))
                    clip: true
                    font.pixelSize: 14
                    placeholderText: "Search all books"
                    color: "white"
                    placeholderTextColor: "#b3ffffff"
                    leftPadding: 31; rightPadding: 29
                    background: Item {}
                    onTextEdited: { win.shelf.filter(win.currentSection, text); shelves.home() }
                    Keys.onEscapePressed: win.closeSearch()
                    onAccepted: shelves.forceActiveFocus()
                    Text {
                        id: noResults
                        anchors.right: parent.right
                        anchors.rightMargin: 31
                        anchors.verticalCenter: parent.verticalCenter
                        visible: win.shelf.filtered && !win.shelf.busy && shelves.count === 0
                                 && search.width > search.contentWidth + implicitWidth + 82
                        color: "#ffefd5"
                        font.pixelSize: 12
                        text: "No matches"
                    }
                    ToolButton {
                        objectName: "clearSearch"
                        anchors.right: parent.right
                        anchors.rightMargin: 3
                        anchors.verticalCenter: parent.verticalCenter
                        width: 25; height: 25
                        padding: 0
                        focusPolicy: Qt.NoFocus
                        enabled: search.width > 116
                        Accessible.name: search.text ? "Clear search" : "Close search"
                        onClicked: {
                            if (!search.text) win.closeSearch()
                            else { search.clear(); win.showSection(win.currentSection); search.forceActiveFocus() }
                        }
                        background: Item {}
                        contentItem: Item {
                            Image {
                                anchors.centerIn: parent
                                width: 19; height: 19
                                sourceSize: Qt.size(38, 38)
                                source: "qrc:/resources/toolbar/search-clear.svg"
                            }
                        }
                    }
                }
            }
        }

        // Popups are in the Qt overlay, above this shield. Route one complete
        // outside click to a toolbar anchor or dismiss, never to a book below.
        MouseArea {
            z: 100
            anchors.fill: parent
            visible: !!win.activeMenu
            acceptedButtons: Qt.AllButtons
            onWheel: event => { event.accepted = true }
            onClicked: mouse => {
                function hit(item) {
                    return item.visible && item.enabled && item.contains(mapToItem(item, mouse.x, mouse.y))
                }
                const left = mouse.button === Qt.LeftButton
                win.toggleMenu(left && hit(settingsButton) ? libraryMenu
                             : left && hit(collectionsButton) ? sections : null)
            }
        }
        BookActions {
            id: actions
            objectName: "bookActions"
            interfaceScale: win.interfaceScale
            anchors.fill: parent
            shelf: win.shelf
            entries: shelves.currentPage.entries
            onRequestMove: Qt.callLater(win.pickCollection)
        }
        CollectionPager {
            selecting: actions.selecting
            chosen: actions.chosen
            onActivate: (entry, index, modifiers) => actions.activate(entry, index, modifiers)
            onContext: (entry, position) => actions.showMenu(entry, actions.mapFromItem(null, position))
            id: shelves
            onSelected: (name) => win.showSection(name)
            objectName: "bookshelf"
            shelf: win.shelf
            hints: shelfHint
            material: timber
            zoom: win.bookPercent / 100
            interfaceScale: win.interfaceScale
            anchors.fill: parent
            anchors.topMargin: bar.height
            anchors.leftMargin: frame.inset
            anchors.rightMargin: frame.inset
            anchors.bottomMargin: frame.inset
        }
        Item {
            id: rail
            objectName: "frameRail"
            visible: frame.visible
            anchors.bottom: parent.bottom
            anchors.left: shelves.left
            anchors.right: shelves.right
            height: frame.thickness
            readonly property real depth: timber.railDepth
            WoodSurface {
                material: timber
                origin: Qt.vector2d(rail.x, rail.y - rail.depth)
                width: rail.width
                height: rail.height + rail.depth
                y: -rail.depth
            }
        }
        Rectangle {
            objectName: "libraryWelcome"
            parent: shelves.currentPage
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.round(40 - shelves.scrollOffset)
            visible: !win.opened && !win.shelf.busy
            width: 330
            height: 96
            radius: 8
            color: "#fbefd6"
            border.color: "#865025"
            Column {
                anchors.centerIn: parent
                spacing: 11
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Your bookshelf"
                    font.bold: true
                    font.pixelSize: 18
                    color: "#502d17"
                }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 10
                    BarButton { text: "New library…"; onClicked: newName.open() }
                    BarButton { text: "Open library…"; onClicked: openFolder.open() }
                }
            }
        }
        ShelfHint {
            id: shelfHint
            objectName: "shelfHint"
            z: 90
            allowed: win.active && win.idle && !win.shelf.busy
        }
    }
    FolderDialog {
        id: openFolder
        title: "Open a .library folder"
        onAccepted: { actions.finish(); win.closeSearch(); shelves.home(); win.shelf.open(selectedFolder) }
    }
    // Keep typing and action shortcuts independent of button focus. The
    // native folder and file pickers retain their own keyboard policies.
    component Prompt: Dialog {
        parent: scene
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onOpened: {
            for (const kind of [Dialog.Ok, Dialog.Cancel, Dialog.Close]) {
                const button = standardButton(kind)
                if (button) button.focusPolicy = Qt.NoFocus
            }
        }
    }
    component NameField: TextField {
        width: 290
        focusPolicy: Qt.ClickFocus
        selectByMouse: true
        background: Rectangle { color: "#fffdfa"; radius: 5; border.color: "#b58b5a" }
    }
    Prompt {
        id: newName
        title: "New library"
        NameField { id: libraryName; text: "My Library" }
        onAccepted: parentFolder.open()
    }
    FolderDialog {
        id: parentFolder
        title: "Choose where to create the library"
        onAccepted: { actions.finish(); win.closeSearch(); shelves.home(); win.shelf.create(selectedFolder, libraryName.text) }
    }
    FileDialog {
        id: addFiles
        title: "Copy books into this library"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Books (*.epub *.pdf *.cbz *.fb2 *.azw3 *.mobi *.djvu *.cbr)"]
        onAccepted: {
            sectionName.text = win.currentSection || "Books"
            sectionDialog.open()
        }
    }
    Prompt {
        id: sectionDialog
        title: "Add to collection"
        Column {
            spacing: 8
            NameField { id: sectionName; placeholderText: "Collection name"; width: parent.width }
            width: isbnLookup.visible ? 370 : 290
            CheckBox {
                id: isbnLookup
                visible: addFiles.selectedFiles.length === 1 && /\.epub$/i.test(String(addFiles.selectedFiles[0]))
                checked: display.matchSingleEpub
                focusPolicy: Qt.ClickFocus
                text: "Look up single EPUBs by ISBN on import"
            }
            Text {
                visible: isbnLookup.visible
                width: parent.width
                wrapMode: Text.Wrap
                text: "Only the ISBN goes to Open Library. This choice is remembered. You review matches before saving."
                color: "#774c2a"
            }
        }
        onAccepted: {
            win.closeSearch()
            shelves.home()
            if (addFiles.selectedFiles.length === 1 && /\.epub$/i.test(String(addFiles.selectedFiles[0]))) display.matchSingleEpub = isbnLookup.checked
            win.shelf.add(addFiles.selectedFiles, sectionName.text, display.matchSingleEpub)
        }
    }
    Prompt {
        id: error
        title: "Library"
        standardButtons: Dialog.Close
        width: 450
        Label { id: errorMessage; width: 418; wrapMode: Text.Wrap; textFormat: Text.PlainText }
    }
    Connections {
        target: win.shelf
        function onEdited() {
            if (win.moveDestination) {
                const destination = win.moveDestination
                win.moveDestination = ""
                actions.finish()
                if (win.finding) win.closeSearch()
                win.showSection(destination)
            }
        }
        function onProblem(message: string) {
            win.moveDestination = ""
            errorMessage.text = message
            error.open()
        }
    }
}
