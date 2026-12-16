pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

Dialog {
    id: finder
    objectName: "bookSearch"
    required property var lookup
    signal takeDetails(string title, string author)
    signal takeCover(string key, string image)
    modal: true
    anchors.centerIn: parent
    focus: true
    width: 566
    height: 366
    padding: 18
    header: null
    footer: null
    background: PopoverSurface {}
    Overlay.modal: Rectangle { color: "#482d1825" }

    property var hits: []
    property var selected
    property string art
    property string digest
    property string provider
    property string term
    property int offset
    property int nextOffset: -1
    property int pageSize: 6
    property bool searched: false

    function begin(text: string, automatic: bool) {
        query.text = text.slice(0,256)
        sources.currentIndex = 0
        hits = []
        selected = null
        art = ""
        digest = ""
        searched = false
        nextOffset = -1
        offset = 0
        open()
        query.forceActiveFocus()
        if (automatic) run("openlibrary", query.text, 0)
    }
    function run(source: string, text: string, start: int) {
        provider = source
        term = text
        offset = start
        selected = null
        art = ""
        digest = ""
        hits = []
        searched = true
        nextOffset = -1
        lookup.search(provider, term, offset)
    }
    function pick(row: var) {
        lookup.cancel()
        selected = row
        art = ""
        digest = ""
        if (row.cover_id) lookup.preview(row.cover_id)
    }
    onClosed: lookup.cancel()
    Connections {
        target: finder.lookup
        function onResults(page: var) {
            if (!finder.visible) return
            finder.hits = page.items
            finder.pageSize = page.page_size ?? 6
            finder.nextOffset = page.next_offset ?? -1
            if (finder.hits.length) finder.pick(finder.hits[0])
        }
        function onArtwork(key: string, thumbnail: string, local: bool) {
            if (!finder.visible || local) return
            finder.art = thumbnail
            finder.digest = key
        }
    }
    contentItem: Item {
        Row {
            spacing: 7
            ComboBox {
                id: sources
                objectName: "bookProvider"
                Accessible.name: "Metadata provider"
                width: 164; height: 34
                model: ["Open Library", "Crossref"]
                focusPolicy: Qt.ClickFocus
                font { family: "serif"; pixelSize: 15 }
                // The Basic style draws its double arrow using the dark role.
                palette.dark: "#744723"
                leftPadding: 12
                contentItem: Text {
                    text: sources.displayText
                    verticalAlignment: Text.AlignVCenter
                    color: "#542f14"
                    font: sources.font
                    elide: Text.ElideRight
                }
                background: Rectangle {
                    color: sources.down ? "#f1e6d5" : "#fffaf1"
                    radius: 5
                    border.color: "#b99c7b"
                }
                delegate: ItemDelegate {
                    id: choice
                    required property int index
                    required property string modelData
                    width: ListView.view.width
                    height: 36
                    padding: 0
                    text: modelData
                    highlighted: sources.highlightedIndex === index
                    contentItem: Text {
                        text: choice.text
                        leftPadding: 12
                        rightPadding: 30
                        verticalAlignment: Text.AlignVCenter
                        color: "#633614"
                        font: sources.font
                        elide: Text.ElideRight
                    }
                    background: Rectangle {
                        radius: 4
                        color: choice.down ? "#e5cead" : choice.highlighted ? "#f1e6d5" : "transparent"
                        Rectangle {
                            visible: choice.index > 0
                            width: parent.width; height: 1
                            color: "#ded8d0"
                        }
                        Text {
                            visible: sources.currentIndex === choice.index
                            anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                            text: "✓"
                            color: "#693914"
                            font.pixelSize: 17
                        }
                    }
                }
                popup: Popup {
                    popupType: Popup.Item
                    padding: 8
                    x: -leftPadding
                    y: sources.height + 4
                    width: sources.width + horizontalPadding * 2
                    height: contentItem.implicitHeight + topPadding + bottomPadding
                    modal: true
                    dim: false
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                    background: PopoverSurface {
                        PopoverFrame { anchors.fill: parent; anchors.margins: 6 }
                    }
                    contentItem: ListView {
                        implicitHeight: contentHeight
                        interactive: false
                        model: sources.delegateModel
                        currentIndex: sources.highlightedIndex
                        highlightMoveDuration: 0
                    }
                }
            }
            TextField {
                id: query
                objectName: "bookQuery"
                width: 260; height: 34
                placeholderText: "Title, author or ISBN"
                maximumLength: 256
                color: "#542f14"
                placeholderTextColor: "#88694e"
                selectionColor: "#905537"
                selectedTextColor: "#fffaf2"
                font { family: "serif"; pixelSize: 15 }
                selectByMouse: true
                focusPolicy: Qt.ClickFocus
                background: Rectangle { radius: 5; color: "#fffdfa"; border.color: "#c3af98" }
                onAccepted: if (go.enabled) go.clicked()
            }
            PopoverButton {
                id: go
                text: "Search"
                width: 92; height: 34
                enabled: !!query.text.trim()
                onClicked: finder.run(sources.currentIndex ? "crossref" : "openlibrary",query.text,0)
            }
        }
        Text {
            y: 41; width: parent.width
            textFormat: Text.PlainText
            color: finder.lookup.error ? "#9e3722" : "#815632"
            elide: Text.ElideRight
            text: finder.lookup.error || (finder.lookup.busy ? (finder.selected ? "Loading cover…" : "Looking up books…")
                : !finder.searched ? "Only the text above goes to the selected service."
                : finder.provider === "covers" && !finder.hits.length ? (finder.nextOffset >= 0
                    ? "No covers in this group of editions. Try Next." : "No more covers for this work.")
                : !finder.hits.length ? "No matches. Try a different title, ISBN or provider."
                : finder.provider === "covers" ? "Open Library · select an edition to preview its cover"
                : finder.provider === "crossref" ? "Crossref · publication records without covers"
                : "Open Library · select a title or browse its editions")
        }
        PopoverFrame {
            y: 67; width: 145; height: 176
            Image {
                anchors { fill: parent; margins: 6 }
                source: finder.art
                cache: false
                fillMode: Image.PreserveAspectFit
            }
            Text {
                anchors.centerIn: parent
                visible: !finder.art
                color: "#946b48"
                font { family: "serif"; pixelSize: 15 }
                text: finder.lookup.busy ? "…" : finder.selected ? "No cover" : "Cover"
            }
        }
        PopoverFrame {
            x: 156; y: 67; width: 374; height: 176
            ListView {
                id: list
                anchors { fill: parent; margins: 4 }
                clip: true
                model: finder.hits
                boundsBehavior: Flickable.StopAtBounds
                delegate: Rectangle {
                    required property var modelData
                    width: list.width; height: 56
                    color: finder.selected?.url === modelData.url && finder.selected?.cover_id === modelData.cover_id ? "#e9d6b5" : hit.containsMouse ? "#f7ecda" : "transparent"
                    Text {
                        x: 9; y: 7; width: parent.width - 18
                        text: parent.modelData.title
                        font { family: "serif"; pixelSize: 16; bold: true }
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: "#542f14"
                    }
                    Text {
                        x: 9; y: 31; width: parent.width - 18
                        text: [parent.modelData.author, parent.modelData.language, parent.modelData.published || parent.modelData.first_year,
                               parent.modelData.publisher, parent.modelData.isbn].filter(Boolean).join(" · ")
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        color: "#774c2a"
                    }
                    MouseArea {
                        id: hit
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: finder.pick(parent.modelData)
                    }
                }
            }
        }
        Row {
            y: 249; spacing: 6
            PopoverButton {
                width: 145; height: 30
                text: finder.provider === "covers" ? "Back to titles" : "Covers"
                enabled: finder.provider === "covers" || !!finder.selected?.work
                onClicked: finder.provider === "covers" ? finder.run("openlibrary",query.text,0)
                                                          : finder.run("covers",finder.selected.work,0)
            }
            PopoverButton {
                width: 103; height: 30; text: "Source"
                enabled: !!finder.selected?.url
                onClicked: Qt.openUrlExternally(finder.selected.url)
            }
            PopoverButton {
                width: 129; height: 30; text: "Previous"
                enabled: finder.offset > 0 && !finder.lookup.busy
                onClicked: finder.run(finder.provider,finder.term,Math.max(0,finder.offset - finder.pageSize))
            }
            PopoverButton {
                width: 135; height: 30; text: "Next"
                enabled: finder.nextOffset >= 0 && !finder.lookup.busy
                onClicked: finder.run(finder.provider,finder.term,finder.nextOffset)
            }
        }
        Row {
            anchors.bottom: parent.bottom
            spacing: 8
            PopoverButton { width: 86; height: 40; text: "Back"; onClicked: finder.reject() }
            PopoverButton {
                width: 190; height: 40; text: finder.selected?.author ? "Use title and author" : "Use title"
                enabled: !!finder.selected?.title
                onClicked: {
                    finder.takeDetails(finder.selected.title, finder.selected.author || "")
                    finder.close()
                }
            }
            PopoverButton {
                width: 120; height: 40; text: "Use cover"
                enabled: !!finder.digest
                onClicked: {
                    finder.lookup.choose()
                    finder.takeCover(finder.digest, finder.art)
                    finder.close()
                }
            }
            PopoverButton {
                width: 110; height: 40; text: "Use both"
                enabled: !!finder.digest && !!finder.selected?.title
                onClicked: {
                    finder.takeDetails(finder.selected.title, finder.selected.author || "")
                    finder.lookup.choose()
                    finder.takeCover(finder.digest, finder.art)
                    finder.close()
                }
            }
        }
    }
}
