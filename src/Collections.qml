pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

ShelfPopover {
    id: picker
    required property var shelf
    required property real heightLimit
    required property bool moving
    required property string checkedName
    property bool renaming: false
    property bool composing: false
    property bool saving: false
    property string shifting
    property string original
    property double snapshot
    readonly property var names: shelf.collections
    readonly property int count: names.length
    readonly property int editIndex: original ? names.indexOf(original) : count
    readonly property bool adding: composing && !original
    property alias currentIndex: list.currentIndex
    signal picked(string name)
    signal saved(string name)
    // Include both one-point margins of the list in the unscrolled height.
    height: Math.min(heightLimit, 117 + Math.max(1, count + (adding ? 1 : 0)) * 45)
    closePolicy: saving ? Popup.NoAutoClose : Popup.CloseOnEscape
    function itemAt(index: int): Item { return list.itemAtIndex(index) }
    function reveal() {
        list.forceActiveFocus()
        list.currentIndex = Math.max(0, names.indexOf(checkedName))
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
    }
    function compose(name: string) {
        snapshot = shelf.version
        original = name
        input.text = name
        composing = true
        list.forceLayout()
        list.positionViewAtIndex(editIndex, ListView.Contain)
        input.forceActiveFocus()
        input.selectAll()
    }
    function accept() {
        const name = input.text.trim()
        if (!name || saving || shelf.busy) return
        saving = true
        shelf.saveCollection(original, name, snapshot)
    }
    function choose(index: int) {
        if (composing || index < 0 || index >= count || shelf.busy) return
        const name = names[index]
        if (moving && checkedName && name === checkedName && !renaming) return
        if (renaming) {
            if (index >= firstCustom) compose(name)
        } else {
            close()
            picked(name)
        }
    }
    property int grabbed: -1
    property real grabY
    property real grabInset
    readonly property int firstCustom: 1
    readonly property int dropIndex: Math.max(firstCustom, Math.min(count - 1,
        Math.floor((grabY - grabInset + 22.5 + list.contentY - list.originY) / 45)))
    function shift(index: int, by: int, version: double) {
        if (!by || shelf.busy || index < firstCustom || index + by < firstCustom
                || !names[index] || !names[index + by]) return
        shifting = names[index]
        shelf.shiftCollection(shifting, by, version)
    }
    function finishDrag() {
        const from = grabbed
        grabbed = -1
        if (from >= 0) shift(from, dropIndex - from, snapshot)
    }
    Timer {
        running: picker.grabbed >= 0 && (picker.grabY < 25 || picker.grabY > list.height - 25)
        interval: 16; repeat: true
        onTriggered: list.contentY = Math.max(list.originY,
            Math.min(list.originY + list.contentHeight - list.height,
                     list.contentY + (picker.grabY < 25 ? -5 : 5)))
    }
    onOpened: if (!composing) reveal()
    onHeightChanged: if (composing) Qt.callLater(() => {
        if (composing) list.positionViewAtIndex(editIndex, ListView.Contain)
    })
    onClosed: { grabbed = -1; composing = false; renaming = false }
    Connections {
        target: picker.shelf
        function onChanged() { picker.grabbed = -1 }
        function onEdited() {
            if (picker.shifting) {
                list.currentIndex = picker.names.indexOf(picker.shifting)
                picker.shifting = ""
                list.positionViewAtIndex(list.currentIndex, ListView.Contain)
                return
            }
            if (!picker.saving) return
            picker.saving = false
            picker.close()
            picker.saved(input.text.trim().normalize())
        }
        function onProblem() { picker.saving = false; picker.shifting = "" }
    }

    component Handle: Column {
        spacing: 2
        Repeater {
            model: 3
            Rectangle {
                width: 20; height: 3; radius: 1
                color: "#a18b77"
                Rectangle { y: 2; width: parent.width; height: 1; color: "#ffffff" }
            }
        }
    }
    contentItem: Item {
        PopoverFrame {
            clip: true
            anchors { top: parent.top; left: parent.left; right: parent.right; bottom: ornament.top }
            ListView {
                id: list
                objectName: "collectionList"
                interactive: !picker.composing && picker.grabbed < 0
                anchors.fill: parent
                anchors.margins: 1
                model: picker.adding ? picker.names.concat([""]) : picker.names
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                highlightMoveDuration: 90
                Keys.onPressed: event => {
                    if (picker.renaming && !picker.composing && event.modifiers & Qt.AltModifier &&
                            (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                        picker.shift(currentIndex, event.key === Qt.Key_Up ? -1 : 1, picker.shelf.version)
                        event.accepted = true
                    }
                }
                Keys.onReturnPressed: picker.choose(currentIndex)
                Keys.onEnterPressed: picker.choose(currentIndex)
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                delegate: ItemDelegate {
                    id: row
                    focusPolicy: Qt.NoFocus
                    text: modelData
                    required property int index
                    required property string modelData
                    readonly property bool active: modelData === picker.checkedName
                    width: list.width
                    height: 45
                    enabled: picker.renaming ? index >= picker.firstCustom : !(picker.moving && active)
                    opacity: index === picker.grabbed ? 0 : 1
                    transform: Translate {
                        y: picker.grabbed < 0 ? 0 :
                           row.index > picker.grabbed && row.index <= picker.dropIndex ? -45 :
                           row.index < picker.grabbed && row.index >= picker.dropIndex ? 45 : 0
                        Behavior on y { enabled: picker.grabbed >= 0; NumberAnimation { duration: 110 } }
                    }
                    visible: !picker.composing || index !== picker.editIndex
                    padding: 0
                    onClicked: picker.choose(index)
                    contentItem: Text {
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        leftPadding: picker.renaming ? 10 : 26
                        rightPadding: picker.renaming ? 44 : 26
                        text: row.text
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        font { family: picker.face; pixelSize: 18 }
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 13
                        color: row.enabled ? "#633614" : "#b4a18e"
                    }
                    background: Rectangle {
                        radius: 4
                        color: row.down ? "#e5cead" : row.hovered || row.ListView.isCurrentItem && !row.active
                               ? "#f1e6d5" : "transparent"
                        Rectangle {
                            visible: row.index > 0
                            width: parent.width; height: 1; color: "#ded8d0"
                        }
                        Text {
                            anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                            color: "#693914"
                            font.pixelSize: 17
                            text: row.active && !picker.renaming ? "✓" : ""
                        }
                    }
                    MouseArea {
                        id: grip
                        objectName: "collectionGrip"
                        visible: picker.renaming && !picker.composing && row.enabled
                        enabled: !picker.shelf.busy
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: 46; height: 45
                        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                        preventStealing: true
                        hoverEnabled: true
                        Accessible.name: "Drag to reorder " + row.text
                        Accessible.description: "Drag to reorder or use Alt+↑ / Alt+↓"
                        onPressed: mouse => {
                            list.cancelFlick()
                            list.currentIndex = row.index
                            list.forceActiveFocus()
                            picker.snapshot = picker.shelf.version
                            picker.grabInset = mouse.y
                            picker.grabY = mapToItem(list, mouse.x, mouse.y).y
                            picker.grabbed = row.index
                        }
                        onPositionChanged: mouse => {
                            if (pressed) picker.grabY = mapToItem(list, mouse.x, mouse.y).y
                        }
                        onReleased: picker.finishDrag()
                        onCanceled: picker.grabbed = -1
                        Handle { anchors.centerIn: parent }
                    }
                }
            }
            Rectangle {
                visible: picker.grabbed >= 0
                x: 2; y: Math.max(1, Math.min(list.height - 44, picker.grabY - picker.grabInset + 1))
                width: list.width - 2; height: 45
                radius: 4; color: "#fffaf0"; border.color: "#bea180"
                Text {
                    anchors.fill: parent
                    leftPadding: 10; rightPadding: 44
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: Text.AlignHCenter
                    text: picker.names[picker.grabbed] || ""
                    textFormat: Text.PlainText
                    font { family: picker.face; pixelSize: 18 }
                    elide: Text.ElideRight
                    color: "#633614"
                }
                Handle { anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter } }
            }
            TextField {
                id: input
                focusPolicy: Qt.ClickFocus
                objectName: "collectionName"
                parent: list.contentItem
                visible: picker.composing
                x: 5
                y: list.originY + picker.editIndex * 45 + 4
                z: 3
                width: list.width - 10
                height: 37
                horizontalAlignment: TextInput.AlignHCenter
                font { family: picker.face; pixelSize: 18 }
                color: "#643712"
                background: Rectangle { color: "#fffdfa"; radius: 5; border.color: "#b58b5a" }
                selectByMouse: true
                placeholderText: "Collection name"
                maximumLength: 256
                enabled: !picker.saving
                onAccepted: picker.accept()
                Keys.onEscapePressed: { picker.composing = false; picker.reveal() }
            }
        }
        Row {
            id: ornament
            anchors { horizontalCenter: parent.horizontalCenter; bottom: footer.top }
            spacing: 10
            height: 38
            readonly property bool guidance: picker.renaming && !picker.composing && picker.count > picker.firstCustom + 1
            Text {
                visible: ornament.guidance
                anchors.verticalCenter: parent.verticalCenter
                text: "Drag to reorder  ·  Alt+↑ / Alt+↓"
                color: "#744723"
                font.pixelSize: 13
            }
            component Rule: Rectangle { visible: !ornament.guidance; width: 84; height: 1; y: 19; color: "#d7cbbd" }
            Rule {}
            Image {
                visible: !ornament.guidance
                anchors.verticalCenter: parent.verticalCenter
                width: 42; height: 14
                sourceSize: Qt.size(84, 28)
                source: visible ? "qrc:/resources/popover/divider.svg" : ""
            }
            Rule {}
        }
        Row {
            id: footer
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            spacing: 16
            enabled: !picker.saving && !picker.shelf.busy
            PopoverButton {
                width: (footer.width - 16) / 2
                objectName: "newCollection"
                text: picker.composing ? "Cancel" : "New"
                onClicked: {
                    if (picker.composing) { picker.composing = false; picker.reveal() }
                    else picker.compose("")
                }
            }
            PopoverButton {
                width: (footer.width - 16) / 2
                objectName: "editCollection"
                enabled: picker.composing ? !!input.text.trim() : picker.count > picker.firstCustom
                text: picker.composing ? (picker.original ? "Save" : "Create") : picker.renaming ? "Done" : "Edit"
                onClicked: {
                    if (picker.composing) picker.accept()
                    else { picker.renaming = !picker.renaming; picker.reveal() }
                }
            }
        }
    }
}
