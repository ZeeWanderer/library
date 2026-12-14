pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: ui
    objectName: "readerControls"
    required property var reader
    required property var document
    property bool shown: true
    property bool directory: false
    onDirectoryChanged: hints.clear()
    property int tab: 0
    property string panel
    property point at
    readonly property int notePage: editing ?
        marks.find(m => m.kind === "note" && m.location === editing)?.page || document.position : document.position
    property string editing
    readonly property bool night: reader.theme === 2
    readonly property color ink: night ? "#ecdabe" : "#60432d"
    readonly property color paper: night ? "#282622" : reader.theme === 1 ? "#faeccf" : "#fcfaf6"
    readonly property color rule: night ? "#63584c" : "#cabfb2"
    readonly property bool chrome: (shown || directory) && !reader.turning
    readonly property int margin: Math.max(21,Math.round(width*(reader.columns === 2 ? 0.04 : 0.089)))
    readonly property int topInset: Math.max(8,Math.round(height*0.042-15.5))
    readonly property int headSpace: margin + Math.max(leading.width,trailing.width) + 10
    readonly property var entries: document.contents
    readonly property var marks: document.marks
    readonly property var bookmark: marks.find(m => m.kind === "bookmark" &&
             m.page >= reader.first && m.page < reader.first + reader.columns)
    readonly property var chapters: entries.filter(e => e.page <= document.position)
    readonly property string chapter: chapters.length ? chapters[chapters.length-1].label : reader.bookTitle
    readonly property int chapterEnd: {
        const next = entries.find(e => e.page > document.position)
        return next ? next.page-1 : reader.total
    }
    function adjust(by: int) {
        if (!document.fixedLayout) reader.textSize = Math.max(13,Math.min(31,reader.textSize+by))
    }
    function context(x: real, y: real) {
        at = Qt.point(x,y)
        panel = "window"
    }
    function toggleDirectory() {
        if (reader.turning) return
        panel = ""
        directory = !directory
        if (directory) tab = 0
    }
    function find() {
        shown = true
        panel = "search"
        query.forceActiveFocus()
        query.selectAll()
    }
    function editNote(entry: var) {
        editing = entry ? entry.location : ""
        note.text = entry ? entry.label : ""
        panel = "note"
        note.forceActiveFocus()
    }
    function toggleBookmark() {
        if (bookmark) document.mark(bookmark.page,"bookmark","",bookmark.location)
        else document.mark(document.position,"bookmark",chapter,"")
    }
    function jump(page, location) {
        panel = ""
        directory = false
        document.jump(page,location || "")
    }
    ShelfHint {
        id: hints
        objectName: "readerHint"
        z: 20
        allowed: ui.reader.active && ui.chrome && !ui.panel && !track.pressed
    }
    component Key: Button {
        id: key
        property bool plain: false
        property string hint
        property string shortcutText
        hoverEnabled: true
        onHoveredChanged: {
            if (!hint) return
            if (hovered) hints.offer(key,hint,shortcutText,550)
            else hints.clear(key)
        }
        onPressed: hints.clear(key)
        property bool picked: false
        property bool serif: false
        property int pixels: 13
        focusPolicy: Qt.NoFocus
        height: 31
        width: Math.max(38,implicitContentWidth+21)
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            visible: !key.plain || key.down || key.hovered
            radius: 5
            border.color: key.plain ? "transparent" : ui.rule
            color: key.down || key.picked ? ui.night ? "#605347" : "#e6dccb"
                 : key.hovered ? "#24674320" : "transparent"
            Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                radius: 4
                color: "transparent"
                border.color: key.plain || ui.night ? "transparent" : "#dfffffff"
            }
        }
        contentItem: Text {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.family: key.serif ? "serif" : "sans-serif"
            font.bold: !key.serif
            font.pixelSize: key.pixels
            color: ui.ink
            text: key.text
            textFormat: Text.PlainText
        }
    }

    Key {
        id: leading
        x: ui.margin
        y: ui.topInset
        visible: ui.chrome
        objectName: "readerContents"
        Accessible.name: ui.directory ? "Resume" : "Contents"
        hint: ui.directory ? "Resume reading" : "Contents, bookmarks and notes"
        shortcutText: "Ctrl+T"
        text: ui.directory ? "Resume" : ""
        width: ui.directory ? 72 : 43
        Column {
            visible: !ui.directory
            anchors.centerIn: parent
            spacing: 3
            Repeater {
                model: 3
                Row {
                    spacing: 3
                    Rectangle { width: 3; height: 3; radius: 1.5; color: ui.ink }
                    Rectangle { width: 11; height: 2; color: ui.ink }
                }
            }
        }
        onClicked: ui.toggleDirectory()
    }
    Row {
        id: trailing
        anchors.right: parent.right
        anchors.rightMargin: ui.margin
        y: ui.topInset
        spacing: 5
        visible: ui.chrome
        Key {
            visible: !ui.directory
            objectName: "readerAppearance"
            Accessible.name: "Reading appearance"
            hint: ui.document.fixedLayout ? "Theme" : "Text size and theme"
            shortcutText: ui.document.fixedLayout ? "" : "Ctrl + plus or minus"
            plain: true
            width: 43
            Row {
                anchors.centerIn: parent
                Text { text: "A"; font.family: "serif"; font.pixelSize: 13; color: ui.ink; y: 8 }
                Text { text: "A"; font.family: "serif"; font.pixelSize: 22; color: ui.ink }
            }
            onClicked: ui.panel = "appearance"
        }
        Key {
            objectName: "readerSearch"
            visible: !ui.directory
            Accessible.name: "Search book"
            hint: "Search or go to a page"
            shortcutText: "Ctrl+F"
            plain: true
            Rectangle {
                x: 9; y: 6; width: 15; height: 15; radius: 8
                color: "transparent"; border.width: 2; border.color: ui.ink
                Rectangle {
                    x: 12; y: 12; width: 10; height: 2.5; radius: 1; color: ui.ink
                    transformOrigin: Item.Left
                    rotation: 45; antialiasing: true
                }
            }
            onClicked: ui.find()
        }
        Key {
            visible: !ui.directory
            objectName: "readerBookmark"
            plain: true
            Accessible.name: ui.bookmark ? "Remove bookmark" : "Add bookmark"
            hint: ui.bookmark ? "Remove bookmark" : "Add bookmark"
            shortcutText: "Ctrl+D"
            Canvas {
                id: ribbon
                property string stroke: ui.ink
                property bool saved: !!ui.bookmark
                onStrokeChanged: requestPaint()
                onSavedChanged: requestPaint()
                anchors.centerIn: parent
                width: 22; height: 26
                onPaint: {
                    const p = getContext("2d")
                    p.clearRect(0,0,width,height)
                    p.beginPath()
                    p.moveTo(5,4); p.lineTo(17,4); p.lineTo(17,22)
                    p.lineTo(11,18); p.lineTo(5,22); p.closePath()
                    p.fillStyle = saved ? "#b83e2c" : "#2060432d"
                    p.fill()
                    p.lineWidth = 1.6; p.strokeStyle = saved ? "#8a2b1c" : stroke; p.stroke()
                }
            }
            onClicked: ui.toggleBookmark()
        }
    }

    Item {
        id: scrub
        objectName: "pageScrubber"
        readonly property bool spread: ui.reader.columns === 2
        readonly property real unit: ui.width / (spread ? 1024 : 768)
        readonly property real pitch: (spread ? 14 : 15)*unit
        readonly property int half: Math.round(width/(2*pitch))
        readonly property int preview: track.pressed ? track.page : ui.document.position
        readonly property real fraction: preview <= 1 ? 0 : preview / Math.max(1,ui.reader.total)
        visible: ui.chrome && !ui.directory && ui.reader.total > 0
        enabled: ui.reader.ready
        opacity: enabled ? 1 : 0.2
        width: (spread ? 856 : 544)*unit
        height: Math.max(28,40*unit)
        anchors.horizontalCenter: parent.horizontalCenter
        y: parent.height - Math.max(49,(spread ? 66 : 70.5)*unit) - height/2

        // Two mirrored runs. The final dots on each leaf follow the fold,
        // while the thumb and the hit target travel on a straight line.
        Repeater {
            model: 2*scrub.half + (scrub.spread ? 0 : 1)
            Rectangle {
                required property int index
                readonly property real slot: index-scrub.half+(scrub.spread ? 0.5 : 0)
                readonly property int rise: !scrub.spread ? 0 : Math.abs(slot)<1 ? 4 : Math.abs(slot)<2 ? 1 : 0
                objectName: "readerDot"+index
                width: Math.max(2,3*scrub.unit)
                height: width
                radius: width/2
                x: (scrub.width-width)/2+slot*scrub.pitch+Math.sign(slot)*Math.sqrt(rise)*scrub.unit
                y: (scrub.height-height)/2-rise*scrub.unit
                color: ui.ink
                opacity: rise === 4 ? 0.55 : rise === 1 ? 0.75 : 1
            }
        }
        Rectangle {
            id: thumb
            readonly property real ratio: track.pressed ? track.fraction :
                                         ui.document.rightToLeft ? 1-scrub.fraction : scrub.fraction
            x: Math.round(ratio*(parent.width-width))
            anchors.verticalCenter: parent.verticalCenter
            width: Math.round(25*Math.max(0.8,scrub.unit))
            height: Math.round(width*0.84)
            radius: width*0.22
            color: ui.night ? "#59544f" : "#fffef9"
            border.color: ui.night ? "#100f0d" : "#b0a397"
            Rectangle {
                anchors.fill: parent
                anchors.margins: Math.max(2,Math.round(thumb.width*0.12))
                radius: thumb.radius*0.55
                gradient: Gradient {
                    GradientStop { position: 0; color: ui.night ? "#10100e" : "#967858" }
                    GradientStop { position: 0.48; color: ui.night ? "#252422" : "#61412a" }
                    GradientStop { position: 1; color: ui.night ? "#3b3836" : "#795638" }
                }
                Rectangle { anchors.centerIn: parent; width: 3*scrub.unit; height: width; radius: width/2; color: "white" }
            }
        }
        Rectangle {
            id: callout
            objectName: "pagePreview"
            visible: track.pressed
            readonly property int from: scrub.preview - (scrub.preview-1)%ui.reader.columns
            readonly property int to: Math.min(ui.reader.total,from+ui.reader.columns-1)
            readonly property var chapters: visible ? ui.entries.filter(e => e.page <= scrub.preview) : []
            x: Math.max(0,Math.min(scrub.width-width,thumb.x+(thumb.width-width)/2))
            y: -height-3
            height: 55
            width: Math.min(scrub.width, Math.max(146, Math.min(310,section.implicitWidth+32)))
            color: ui.paper; border.color: ui.rule; radius: 6
            Column {
                anchors.centerIn: parent
                spacing: 4
                Text {
                    id: section
                    width: callout.width-20
                    font.family: "serif"
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: ui.ink
                    text: callout.chapters.length ? callout.chapters[callout.chapters.length-1].label : ui.reader.bookTitle
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    color: ui.ink
                    text: callout.from === callout.to ? "Page "+callout.from :
                          "Pages "+callout.from+"–"+callout.to
                }
            }
        }
        MouseArea {
            id: track
            anchors.fill: parent
            readonly property real fraction: Math.min(1,Math.max(0,(mouseX-thumb.width/2)/(width-thumb.width)))
            readonly property int page: Math.max(1,Math.round((ui.document.rightToLeft ? 1-fraction : fraction)*ui.reader.total))
            hoverEnabled: true
            onEntered: hints.offer(track,"Drag to a page","",700)
            onExited: hints.clear(track)
            onReleased: if (page !== ui.document.position) ui.jump(page)
        }
        Text {
            readonly property int pagesLeft: ui.chapterEnd-Math.min(ui.reader.total,ui.reader.first+ui.reader.columns-1)
            visible: pagesLeft > 0 && ui.entries.length > 1 && width+40 < scrub.width/2-ui.width*(scrub.spread ? 0.25 : 0)
            anchors.right: parent.right
            y: ui.height-scrub.y-Math.round(5.5*ui.reader.paperScale+ui.height*0.027)-height
            color: ui.ink
            opacity: 0.68
            font.pixelSize: 11*ui.reader.paperScale
            text: pagesLeft + (pagesLeft === 1 ? " page" : " pages") + " left in chapter"
        }
    }

    component IndexList: ListView {
        id: indexList
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: ItemDelegate {
            id: row
            required property var modelData
            readonly property bool current: ui.directory && !ui.panel && (ui.tab === 0 ?
                modelData.page === ui.chapters[ui.chapters.length-1]?.page && modelData.label === ui.chapter : modelData.page === ui.document.position)
            width: indexList.width
            height: Math.max(48,caption.implicitHeight+22)
            focusPolicy: Qt.NoFocus
            background: Rectangle {
                color: row.down || row.hovered ? "#24745331" : row.current ? "#168c5c2a" : "transparent"
                Rectangle {
                    height: 1; width: parent.width; anchors.bottom: parent.bottom
                    color: ui.rule; opacity: 0.55
                }
            }
            Text {
                id: caption
                x: 12+Math.min(5,row.modelData.level || 0)*16
                width: parent.width-x-76
                anchors.verticalCenter: parent.verticalCenter
                text: row.modelData.label
                textFormat: Text.PlainText
                font.family: "serif"
                font.bold: row.current
                font.pixelSize: ui.panel === "search" ? 14 : 17
                color: ui.ink
                maximumLineCount: 3
                wrapMode: Text.WordWrap
                elide: Text.ElideRight
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: 16
                text: row.modelData.page
                font.family: "serif"
                font.pixelSize: 14
                color: ui.ink
                opacity: 0.75
            }
            onClicked: ui.jump(modelData.page,modelData.location)
            onPressAndHold: { if (modelData.kind === "note") ui.editNote(modelData) }
        }
    }
    Item {
        id: directoryPage
        objectName: "bookDirectory"
        visible: ui.directory
        readonly property int columns: ui.reader.columns
        readonly property real leafWidth: width/columns
        readonly property bool reverse: columns === 2 && ui.document.rightToLeft
        readonly property var rows: !visible ? [] : ui.tab === 0 ? ui.entries :
            ui.marks.filter(m => m.kind === (ui.tab === 1 ? "bookmark" : "note")).sort((a,b) => a.page-b.page)
        readonly property int split: Math.ceil(rows.length / columns)
        width: parent.width
        y: ui.topInset+48
        height: parent.height-y-33
        Row {
            id: tabs
            x: (directoryPage.reverse ? directoryPage.leafWidth : 0) + ui.margin
            width: directoryPage.leafWidth-2*ui.margin
            Repeater {
                model: ["Contents","Bookmarks","Notes"]
                Key {
                    required property int index
                    required property string modelData
                    width: tabs.width/3
                    text: modelData
                    pixels: Math.min(13,Math.max(9,Math.floor(tabs.width/23)))
                    picked: ui.tab === index
                    onClicked: ui.tab = index
                }
            }
        }
        Text {
            visible: directoryPage.columns === 2
            x: (directoryPage.reverse ? 0 : directoryPage.leafWidth)+ui.margin
            width: tabs.width
            height: tabs.height
            text: ui.reader.bookTitle
            textFormat: Text.PlainText
            color: ui.ink
            font.family: "serif"
            font.pixelSize: 17
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        Repeater {
            model: directoryPage.columns
            IndexList {
                required property int index
                objectName: "directoryLeaf"+index
                x: (directoryPage.reverse ? 1-index : index)*directoryPage.leafWidth+ui.margin
                y: 46
                width: tabs.width
                height: directoryPage.height-y
                model: directoryPage.rows.slice(index*directoryPage.split,(index+1)*directoryPage.split)
                onModelChanged: {
                    const here = ui.tab === 0 ? ui.chapters.length-1-index*directoryPage.split : -1
                    if (here >= 0 && here < model.length) positionViewAtIndex(here,ListView.Center)
                    else positionViewAtBeginning()
                }
            }
        }
        Text {
            x: tabs.x+(tabs.width-width)/2
            anchors.verticalCenter: parent.verticalCenter
            visible: !directoryPage.rows.length
            color: ui.ink
            font.family: "serif"
            text: ui.tab === 0 ? "No contents" : ui.tab === 1 ? "No bookmarks" : "No notes"
        }
    }

    MouseArea {
        anchors.fill: parent
        visible: !!ui.panel
        onPressed: ui.panel = ""
        onWheel: wheel => wheel.accepted = true
    }
    Rectangle {
        id: pop
        objectName: "readerPopover"
        visible: !!ui.panel
        width: Math.min(ui.width-56,ui.panel === "window" ? 196 : ui.panel === "appearance" ? 250 : 370)
        height: body.implicitHeight+24
        x: Math.round(Math.max(20,Math.min(ui.width-width-20,ui.panel === "window" ? ui.at.x : ui.width-width-ui.margin)))
        y: Math.round(Math.max(10, Math.min(ui.height-height-12,ui.panel === "window" ? ui.at.y : ui.topInset+37)))
        color: ui.paper
        radius: 9
        border.color: ui.rule
        Rectangle {
            anchors.fill: parent; anchors.margins: -2
            color: "transparent"; border.color: "#2f402407"; radius: 11; border.width: 2
        }
        MouseArea { anchors.fill: parent }
        Column {
            id: body
            anchors.centerIn: parent
            width: parent.width-24
            spacing: 8
            Repeater {
                model: ui.panel === "window" ?
                    [ui.reader.fullscreen ? "Leave fullscreen" : "Fullscreen",
                     ui.reader.full ? "Restore" : "Maximize","Minimize","Close book"] : []
                Key {
                    required property int index
                    required property string modelData
                    objectName: "readerWindowAction"+index
                    width: body.width
                    text: modelData
                    onClicked: {
                        ui.panel = ""
                        if (index === 0) ui.reader.toggleFullscreen()
                        if (index === 1) ui.reader.full ? ui.reader.showNormal() : ui.reader.showMaximized()
                        if (index === 2) ui.reader.showMinimized()
                        if (index === 3) ui.reader.close()
                    }
                }
            }
            Row {
                visible: ui.panel === "appearance"
                enabled: !ui.document.fixedLayout
                Key { text: "A"; serif: true; pixels: 14; width: body.width/2; onClicked: ui.adjust(-1) }
                Key { text: "A"; serif: true; pixels: 22; width: body.width/2; onClicked: ui.adjust(1) }
            }
            Row {
                visible: ui.panel === "appearance"
                Repeater {
                    model: ["White","Sepia","Night"]
                    Key {
                        required property int index
                        required property string modelData
                        width: body.width/3
                        text: modelData
                        picked: ui.reader.theme === index
                        onClicked: ui.reader.theme = index
                    }
                }
            }
            Key {
                visible: ui.panel === "appearance"
                objectName: "readerAddNote"
                width: body.width
                text: "Add note"
                onClicked: ui.editNote(null)
            }
            TextField {
                id: query
                visible: ui.panel === "search"
                width: body.width
                color: ui.ink
                placeholderText: "Search text or go to a page"
                placeholderTextColor: ui.rule
                background: Rectangle { radius: 12; color: "#10805840"; border.color: ui.rule }
                onAccepted: if (matches.count) ui.jump(matches.model[0].page,matches.model[0].location)
                onTextChanged: { matches.model = []; findDelay.restart() }
                Timer { id: findDelay; interval: 160; onTriggered: ui.document.search(query.text) }
            }
            IndexList {
                id: matches
                visible: ui.panel === "search"
                width: body.width
                height: Math.min(ui.height*0.48,310)
                Connections {
                    target: ui.document
                    function onIndexChanged() { if (matches.visible) findDelay.restart() }
                    function onFound(results) { if (!findDelay.running && matches.visible) matches.model = results }
                }
            }
            Text {
                visible: ui.panel === "note"
                text: "Page "+ui.notePage
                color: ui.ink
            }
            ScrollView {
                visible: ui.panel === "note"
                width: body.width
                height: 155
                TextArea {
                    id: note
                    objectName: "readerNoteText"
                    color: ui.ink
                    font.family: "serif"
                    wrapMode: TextEdit.Wrap
                    background: Rectangle { color: "#10805a30"; border.color: ui.rule; radius: 5 }
                }
            }
            Key {
                visible: ui.panel === "note"
                objectName: "readerSaveNote"
                enabled: ui.reader.ready
                width: body.width
                text: note.text.trim() ? "Save note" : ui.editing ? "Delete note" : "Cancel"
                onClicked: {
                    if (note.text.trim() || ui.editing) ui.document.mark(ui.notePage,"note",note.text.trim(),ui.editing)
                    ui.panel = ""
                }
            }
        }
    }
}
