import QtQuick
import QtQuick.Controls.Basic

Button {
    id: button
    focusPolicy: Qt.NoFocus
    property bool working: false
    implicitHeight: 30
    implicitWidth: Math.max(30, Math.ceil(label.implicitWidth) + 22)
    padding: 0
    font.bold: true
    font.pixelSize: 12
    opacity: enabled || working ? 1 : 0.6
    Accessible.name: working ? "Loading library" : text
    contentItem: Text {
        id: label
        opacity: button.working ? 0 : 1
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        text: button.text
        textFormat: Text.PlainText
        font: button.font
        color: "#fffaf0"
        style: Text.Raised
        styleColor: "#80401805"
    }
    // Keep the Edit button footprint while the catalog is being read.
    Loader {
        active: button.working
        anchors.centerIn: parent
        sourceComponent: Item {
            id: spinner
            width: 20; height: 20
            property int step: 0
            Timer {
                interval: 80; repeat: true; running: spinner.visible
                onTriggered: spinner.step = (spinner.step + 1) % 12
            }
            Repeater {
                model: 12
                Item {
                    required property int index
                    anchors.fill: parent
                    rotation: index * 30
                    opacity: 1 - ((spinner.step - index + 12) % 12) / 15
                    Rectangle {
                        x: 9; width: 2; height: 6; radius: 1; color: "#60412100"
                        Rectangle { y: 1; width: 2; height: 5; radius: 1; color: "white" }
                    }
                }
            }
        }
    }
    background: Item {
        // Stretch the centre of the 11-point face, preserving both 5-point caps.
        BorderImage {
            anchors.fill: parent
            source: button.down ? "qrc:/resources/toolbar/button-pressed.svg"
                                : "qrc:/resources/toolbar/button.svg"
            border { left: 5; right: 5; top: 5; bottom: 5 }
            smooth: Window.window?.fractionalScale ?? true
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            radius: 4
            color: button.hovered && !button.down ? "#18ffffff" : "transparent"
        }
    }
}
