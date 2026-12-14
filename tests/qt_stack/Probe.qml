pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

Window {
    width: 168
    height: 88
    color: "#493426"
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus | Qt.WindowTransparentForInput
    opacity: 0
    Rectangle {
        x: 8; y: 8; width: 24; height: 24
        color: "#38b27c"
    }
    Button {
        anchors.centerIn: parent
        text: "Collections"
    }
}
