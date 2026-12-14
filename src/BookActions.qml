pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: actions
    required property var shelf
    required property var entries
    property bool selecting: false
    property var chosen: ({})
    property int anchor: -1
    property var subject
    readonly property var ids: Object.keys(chosen)
    readonly property int count: ids.length
    readonly property alias menu: context
    readonly property bool blocked: context.visible || editor.visible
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
            { label: "Open in reader", disabled: !actions.subject || !actions.subject.available },
            { label: "Edit book details…" },
            { label: selected ? "Deselect" : "Select", group: true },
            { label: selected && actions.count > 1 ? "Move " + actions.count + " books…" : "Move to collection…" }
        ]
        onTriggered: index => {
            if (index === 0) actions.shelf.launch(actions.subject.fileId)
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
    Dialog {
        id: editor
        objectName: "bookEditor"
        modal: true
        anchors.centerIn: parent
        title: "Edit book details"
        focus: true
        width: 530
        height: 334
        padding: 18
        header: null
        footer: null
        readonly property bool valid: !!titleField.text.trim() && !actions.shelf.busy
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
            onAccepted: if (editor.valid) editor.accept()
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
                    anchors { fill: parent; margins: 10; bottomMargin: 32 }
                    source: editor.visible && actions.subject?.coverKey
                            ? "image://covers/" + actions.subject.coverKey + "-" + Math.min(600, Math.ceil(width * Screen.devicePixelRatio)) : ""
                    asynchronous: true
                    fillMode: Image.PreserveAspectFit
                }
                Rectangle {
                    visible: preview.status === Image.Null || preview.status === Image.Error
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
                Text {
                    anchors { bottom: parent.bottom; bottomMargin: 9; horizontalCenter: parent.horizontalCenter }
                    width: parent.width - 16
                    horizontalAlignment: Text.AlignHCenter
                    text: actions.subject?.section || ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font { family: "serif"; pixelSize: 14 }
                    color: "#774c2a"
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
            Row {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                spacing: 16
                PopoverButton {
                    width: (parent.width - 16) / 2
                    text: "Cancel"
                    onClicked: editor.reject()
                }
                PopoverButton {
                    objectName: "saveDetails"
                    width: (parent.width - 16) / 2
                    text: "Save"
                    enabled: editor.valid
                    onClicked: editor.accept()
                }
            }
        }
        onAccepted: {
            const fields = { title: titleField.text.trim(), author: author.text.trim(),
                             series: series.text.trim(), sequence: sequence.text.trim() }
            const patch = {}
            for (const key in fields)
                if (fields[key] !== actions.subject[key]) patch[key] = fields[key]
            if (Object.keys(patch).length)
                actions.shelf.editBook(actions.subject.workId, actions.subject.revision, patch)
        }
    }
}
