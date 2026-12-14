import QtQuick

Image {
    property bool fine: Screen.devicePixelRatio > 1
    width: 58
    height: 59
    source: fine ? "qrc:/resources/book/new-banner-fine.svg"
                 : "qrc:/resources/book/new-banner.svg"
    sourceSize: fine ? Qt.size(116, 118) : Qt.size(58, 59)
    Text {
        anchors.centerIn: parent
        anchors.horizontalCenterOffset: 7
        anchors.verticalCenterOffset: -7
        rotation: 45
        text: qsTr("New")
        font.pixelSize: 13
        font.bold: true
        color: "white"
        style: Text.Raised
        styleColor: "#80203070"
    }
}
