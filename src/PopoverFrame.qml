import QtQuick

Rectangle {
    radius: 5; color: "#f9f6f1"
    BorderImage {
        anchors.fill: parent
        source: "qrc:/resources/popover/list-frame.svg"
        border { left: 5; right: 5; top: 5; bottom: 6 }
    }
}
