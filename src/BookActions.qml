pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs as Dialogs

Item {
    id: actions
    required property var shelf
    required property var entries
    required property real interfaceScale
    property bool selecting: false
    property var chosen: ({})
    property int anchor: -1
    property var subject
    readonly property var ids: Object.keys(chosen)
    readonly property int count: ids.length
    readonly property alias menu: context
    readonly property bool blocked: context.visible || editor.visible || finder.visible || files.visible || exportBook.visible
    readonly property string commonSection: {
        if (!count) return ""
        const name = chosen[ids[0]].section
        return ids.every(id => chosen[id].section === name) ? name : ""
    }
    signal requestMove()

    function finish() {
        selecting = false
        chosen = ({})
        anchor = -1
    }
    function selectAll() {
        const next = {}
        for (const entry of entries)
            next[entry.workId] = entry
        selecting = true
        chosen = next
    }
    function toggle(entry: var, index: int, range: bool) {
        selecting = true
        const next = Object.assign({}, chosen)
        if (range && anchor >= 0 && anchor < entries.length) {
            for (let i = Math.min(index, anchor); i <= Math.max(index, anchor); ++i)
                next[entries[i].workId] = entries[i]
        } else {
            if (next[entry.workId]) delete next[entry.workId]
            else next[entry.workId] = entry
            anchor = index
        }
        chosen = next
    }
    function activate(entry: var, index: int, modifiers: int) {
        if (shelf.busy) return
        if (selecting || modifiers & (Qt.ControlModifier | Qt.ShiftModifier))
            toggle(entry, index, !!(modifiers & Qt.ShiftModifier))
        else
            shelf.launch(entry.fileId)
    }
    function showMenu(entry: var, position: point) {
        if (shelf.busy) return
        subject = entry
        context.location = position
        context.open()
    }
    function edit(entry: var) {
        shelf.lookup.clear()
        editor.cover = ""
        editor.picture = ""
        editor.saving = false
        subject = entry
        titleField.text = entry.title
        author.text = entry.author
        series.text = entry.series
        sequence.text = entry.sequence
        editor.open()
        titleField.forceActiveFocus()
        titleField.selectAll()
    }
    // Follow stable work IDs across refreshed snapshots. Drop hidden
    // selections so a filter change can't move books the user can't see.
    onEntriesChanged: {
        if (entries && editor.visible && !editor.saving && subject) {
            const current = entries.find(row => row.workId === subject.workId)
            if (current && current.revision !== subject.revision) editor.refresh(current)
        }
        if (!selecting || !entries) return
        anchor = -1
        const next = {}
        for (const entry of entries)
            if (chosen[entry.workId]) next[entry.workId] = entry
        chosen = next
    }
    ActionPopover {
        id: context
        objectName: "bookMenu"
        property point location
        pointer: location.x
        above: location.y + 23 + height > actions.height
        y: Math.max(5, Math.round(above ? location.y - height - 19 : location.y + 19))
        readonly property bool selected: !!actions.subject && !!actions.chosen[actions.subject.workId]
        choices: [
            { label: "Open in…", disabled: !actions.subject || !actions.subject.available },
            { label: "Edit book details…" },
            { label: selected ? "Deselect" : "Select", group: true },
            { label: selected && actions.count > 1 ? "Move " + actions.count + " books…" : "Move to collection…" }
        ].concat(actions.subject && actions.subject.epub ?
                 [{ label: "Open in Calibre", disabled: !actions.subject.available, group: true },
                  { label: "Export EPUB…", disabled: !actions.subject.available }] : [])
        onTriggered: index => {
            if (index === 0) actions.shelf.openIn(actions.subject.fileId)
            else if (index === 4) actions.shelf.openCalibre(actions.subject.fileId)
            else if (index === 5) exportBook.open()
            else if (index === 1) actions.edit(actions.subject)
            else if (index === 2) actions.toggle(actions.subject, -1, false)
            else {
                if (!selected) {
                    actions.finish()
                    actions.toggle(actions.subject, -1, false)
                }
                actions.requestMove()
            }
        }
    }
    Dialogs.FileDialog {
        id: exportBook
        objectName: "exportBook"
        title: "Export EPUB with reading position"
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["EPUB books (*.epub)"]
        defaultSuffix: "epub"
        options: Dialogs.FileDialog.DontConfirmOverwrite
        onAccepted: actions.shelf.exportEpub(actions.subject.fileId,selectedFile)
    }
    Dialogs.FileDialog {
        id: files
        title: "Choose cover"
        nameFilters: ["Cover images (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"]
        onAccepted: actions.shelf.lookup.local(selectedFile)
    }
    Connections {
        target: actions.shelf.lookup
        function onArtwork(key: string, thumbnail: string, local: bool) {
            if (editor.visible && local) editor.selectCover(key,thumbnail)
        }
    }
    Connections {
        target: actions.shelf
        function onImported(entry: var, isbn: string) {
            actions.edit(entry)
            finder.begin(isbn,true)
        }
        function onEdited() { if (editor.saving) editor.close() }
        function onProblem() { editor.saving = false }
    }
    BookSearch {
        id: finder
        lookup: actions.shelf.lookup
        onTakeDetails: (name, writer) => {
            titleField.text = name
            if (writer) author.text = writer
        }
        onTakeCover: (key, image) => editor.selectCover(key,image)
    }
    Dialog {
        id: editor
        objectName: "bookEditor"
        modal: true
        anchors.centerIn: parent
        title: "Edit book details"
        focus: true
        width: 566
        height: 366
        padding: 18
        header: null
        footer: null
        property string cover
        property string picture
        property bool saving: false
        readonly property bool valid: !!titleField.text.trim() && !actions.shelf.busy
                                      && !actions.shelf.lookup.busy && !saving
        function selectCover(key: string, image: string) {
            cover = key
            picture = image
        }
        // Carry the draft to a newer revision only if no field has two
        // different edits. The catalog still checks that revision at commit.
        function refresh(current: var) {
            const before = actions.subject
            // Two editions can share a jacket. A draft belongs to the file
            // the user chose, even when its replacement looks identical.
            if (cover && (before.fileId !== current.fileId || before.coverKey !== current.coverKey)) return
            const fields = { title: titleField, author, series, sequence }
            for (const key in fields) {
                const draft = fields[key].text
                if (draft !== before[key] && draft !== current[key] && before[key] !== current[key])
                    return
            }
            for (const key in fields) {
                if (fields[key].text === before[key] && before[key] !== current[key])
                    fields[key].text = current[key]
            }
            actions.subject = current
        }
        onClosed: {
            saving = false
            actions.shelf.lookup.clear()
            picture = ""
        }
        background: PopoverSurface {}
        Overlay.modal: Rectangle { color: "#482d180a" }
        component Field: TextField {
            id: field
            required property string caption
            focusPolicy: Qt.ClickFocus
            width: parent.width
            height: 36
            topPadding: 6; bottomPadding: 6; leftPadding: 10; rightPadding: 10
            selectByMouse: true
            maximumLength: 1024
            font { family: "serif"; pixelSize: 16 }
            color: "#542f14"
            selectedTextColor: "#fffaf2"
            selectionColor: "#905537"
            Accessible.name: caption
            onAccepted: if (editor.valid) editor.save()
            background: Rectangle {
                radius: 5; color: "#fffdfa"
                border.color: "#c3af98"
            }
            Text {
                y: -20
                text: field.caption
                color: "#774c2a"
                font { pixelSize: 13; bold: true }
            }
        }
        contentItem: Item {
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Book details"
                color: "#643712"
                font { family: "serif"; pixelSize: 22; bold: true }
                style: Text.Raised
                styleColor: "white"
            }
            PopoverFrame {
                id: jacket
                y: 40; width: 142; height: 194
                Image {
                    id: preview
                    objectName: "detailCover"
                    readonly property real density: actions.interfaceScale * Screen.devicePixelRatio
                    readonly property rect box: Qt.rect(7, 7, jacket.width - 14, jacket.height - 48)
                    readonly property real factor: Math.min(density, 600 / box.width)
                    readonly property int boxWidth: Math.round(box.width * factor)
                    readonly property int boxHeight: Math.round(box.height * factor)
                    readonly property bool fitted: !editor.picture
                    width: (fitted ? sourceSize.width : boxWidth) / factor
                    height: (fitted ? sourceSize.height : boxHeight) / factor
                    function snap(origin: real, offset: real): real {
                        return Math.round((origin + offset) * density) / density - origin
                    }
                    x: snap(editor.contentItem.parent.x + editor.contentItem.x + jacket.x, box.x + (box.width - width) / 2)
                    y: snap(editor.contentItem.parent.y + editor.contentItem.y + jacket.y, box.y + (box.height - height) / 2)
                    readonly property string key: actions.subject?.coverKey || ""
                    source: editor.visible ? editor.picture || (key
                            ? "image://covers/" + key + "-" + boxWidth + "x" + boxHeight : "") : ""
                    mipmap: !!editor.picture
                    smooth: !fitted || factor < density
                    cache: !editor.picture
                    asynchronous: true
                    fillMode: fitted ? Image.Stretch : Image.PreserveAspectFit
                }
                Rectangle {
                    visible: preview.status === Image.Null || preview.status === Image.Error || preview.sourceSize.width === 1
                    anchors.centerIn: preview
                    width: 98; height: 142; radius: 2; color: "#835235"
                    border.color: "#5b3114"
                    Rectangle { x: 6; width: 1; height: parent.height; color: "#cca56c" }
                    Text {
                        anchors { fill: parent; margins: 13 }
                        text: actions.subject?.title || ""
                        textFormat: Text.PlainText
                        font { family: "serif"; pixelSize: 14 }
                        wrapMode: Text.Wrap
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: "#fff2d5"
                    }
                }
                PopoverButton {
                    objectName: "chooseCover"
                    anchors { bottom: parent.bottom; bottomMargin: 5; horizontalCenter: parent.horizontalCenter }
                    width: parent.width - 10; height: 32
                    text: "Choose cover…"
                    enabled: !actions.shelf.lookup.busy && !editor.saving
                    onClicked: files.open()
                }
            }
            Column {
                anchors { left: jacket.right; leftMargin: 18; right: parent.right; bottom: jacket.bottom }
                spacing: 33
                Field { id: titleField; objectName: "bookTitle"; caption: "Title" }
                Field { id: author; caption: "Author" }
                Row {
                    spacing: 10
                    width: parent.width
                    Field { id: series; width: parent.width - 100; caption: "Series"; maximumLength: 512 }
                    Field { id: sequence; width: 90; caption: "Number"; maximumLength: 64 }
                }
            }
            PopoverButton {
                objectName: "findBook"
                y: 243; width: 142; height: 34
                text: "Find online…"
                enabled: !editor.saving && !actions.shelf.lookup.busy
                onClicked: finder.begin(actions.subject?.lookupId || (titleField.text + " " + author.text).trim(),false)
            }
            Text {
                x: 160; y: 243; height: 34
                width: parent.width - x - (reset.visible ? 143 : 0)
                verticalAlignment: Text.AlignVCenter
                text: actions.shelf.lookup.error || (editor.cover
                      ? (actions.subject?.epub ? "Update EPUB if safe" : "Shelf cover only")
                      : "Collection · " + (actions.subject?.section || ""))
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: actions.shelf.lookup.error ? "#9e3722" : "#774c2a"
                font { family: "serif"; pixelSize: 15 }
            }
            PopoverButton {
                id: reset
                objectName: "resetCover"
                anchors.right: parent.right
                y: 243; width: 135; height: 34
                visible: !!editor.cover
                enabled: !editor.saving && !actions.shelf.lookup.busy
                text: "Undo cover"
                onClicked: {
                    actions.shelf.lookup.clear()
                    editor.selectCover("","")
                }
            }
            Row {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                spacing: 16
                PopoverButton {
                    width: (parent.width - 16) / 2
                    text: "Cancel"
                    enabled: !editor.saving
                    onClicked: editor.reject()
                }
                PopoverButton {
                    objectName: "saveDetails"
                    width: (parent.width - 16) / 2
                    text: "Save"
                    enabled: editor.valid
                    onClicked: editor.save()
                }
            }
        }
        function save() {
            const fields = { title: titleField.text.trim(), author: author.text.trim(),
                             series: series.text.trim(), sequence: sequence.text.trim() }
            const patch = {}
            for (const key in fields)
                if (fields[key] !== actions.subject[key]) patch[key] = fields[key]
            if (cover) patch.cover = cover
            if (!Object.keys(patch).length) { close(); return }
            saving = true
            actions.shelf.editBook(actions.subject.workId, actions.subject.revision, patch)
        }
    }
}
