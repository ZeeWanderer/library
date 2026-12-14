import QtQuick

Rectangle {
    id: frame
    property bool night: false
    radius: 5
    color: night ? "#282828" : "#f9f6f1"
    border.width: night ? 1 : 0
    border.color: "#111111"
    BorderImage {
        visible: !frame.night
        anchors.fill: parent
        source: "qrc:/resources/popover/list-frame.svg"
        border { left: 5; right: 5; top: 5; bottom: 6 }
    }
}
