pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

ShelfPopover {
    id: menu
    required property var choices
    property alias currentIndex: list.currentIndex
    signal optionPicked(string value)
    signal triggered(int index)
    signal adjust(string control, real points)
    height: topPadding + bottomPadding + 2 + choices.length * 45
    function choose(index: int) {
        if (index < 0 || index >= choices.length || choices[index].disabled || choices[index].control) return
        close()
        triggered(index)
    }
    onOpened: {
        list.currentIndex = -1
        list.forceActiveFocus()
    }
    component SizeButton: PopoverButton {
        id: button
        required property var choice
        required property bool increase
        objectName: choice.control + (increase ? "Increase" : "Decrease")
        Accessible.name: (increase ? "Increase " : "Decrease ") + choice.label
        Accessible.description: "Click for 5 percentage points, right-click for 2.5"
        width: 33; height: 31
        text: increase ? "+" : "−"
        enabled: increase ? choice.percent < 150 : choice.percent > 75
        down: pressed || fine.pressed
        onClicked: menu.adjust(choice.control, increase ? 5 : -5)
        TapHandler {
            id: fine
            acceptedButtons: Qt.RightButton
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: menu.adjust(button.choice.control, button.increase ? 2.5 : -2.5)
        }
    }
    contentItem: PopoverFrame {
        night: menu.night
        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 1
            clip: true
            interactive: false
            model: menu.choices
            Keys.onReturnPressed: menu.choose(currentIndex)
            Keys.onEnterPressed: menu.choose(currentIndex)
            Keys.onSpacePressed: menu.choose(currentIndex)
            delegate: ItemDelegate {
                id: option
                focusPolicy: Qt.NoFocus
                required property int index
                required property var modelData
                objectName: modelData.name || ""
                width: list.width
                height: 45
                enabled: !modelData.disabled
                padding: 0
                Accessible.name: modelData.label
                onClicked: menu.choose(index)
                onHoveredChanged: if (hovered) list.currentIndex = index
                contentItem: Item {
                    Text {
                        anchors { left: parent.left; right: sizes.active ? sizes.left : hint.left; leftMargin: 14; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        text: option.modelData.label
                        textFormat: Text.PlainText
                        color: menu.night ? (option.enabled ? "white" : "#999999")
                                          : (option.enabled ? "#633614" : "#b4a18e")
                        font { family: menu.face; pixelSize: 17 }
                        elide: Text.ElideRight
                    }
                    Text {
                        id: hint
                        anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                        text: option.modelData.hint || ""
                        textFormat: Text.PlainText
                        font.pixelSize: 13
                        color: menu.night ? "#d6d6d6" : "#86694e"
                    }
                    Component {
                        id: choices
                        Row {
                            spacing: 3
                            Repeater {
                                model: option.modelData.options
                                PopoverButton {
                                    required property var modelData
                                    objectName: option.modelData.control + "-" + modelData.name
                                    Accessible.name: modelData.fullName || modelData.label
                                    Accessible.checkable: true
                                    Accessible.checked: highlighted
                                    highlighted: option.modelData.selected === modelData.name
                                    down: highlighted || pressed
                                    width: 68; height: 31
                                    text: modelData.label
                                    onClicked: menu.optionPicked(modelData.name)
                                }
                            }
                        }
                    }
                    Loader {
                        id: sizes
                        anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        active: !!option.modelData.control
                        sourceComponent: option.modelData.options ? choices : stepper
                    }
                    Component {
                        id: stepper
                        Row {
                            spacing: 3
                            SizeButton { choice: option.modelData; increase: false }
                            PopoverButton {
                                objectName: option.modelData.control + "Reset"
                                Accessible.name: "Reset " + option.modelData.label + " to 100%"
                                width: 76; height: 31
                                text: option.modelData.percent + "%"
                                onClicked: menu.adjust(option.modelData.control, 100 - option.modelData.percent)
                            }
                            SizeButton { choice: option.modelData; increase: true }
                        }
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: option.down ? (menu.night ? "#636363" : "#e5cead")
                         : option.enabled && option.ListView.isCurrentItem
                           ? (menu.night ? "#464646" : "#f1e6d5") : "transparent"
                    Rectangle {
                        visible: option.index > 0
                        width: parent.width
                        height: option.modelData.group ? 2 : 1
                        color: menu.night ? "#4b4b4b" : option.modelData.group ? "#d1bdab" : "#ded8d0"
                    }
                }
            }
        }
    }
}
