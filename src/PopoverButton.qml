import QtQuick
import QtQuick.Controls.Basic

Button {
    id: action
    property bool night: false
    font { pixelSize: 15; bold: true }
    focusPolicy: Qt.NoFocus
    height: 45
    contentItem: Text {
        text: action.text
        color: action.night ? (action.enabled ? "white" : "#bbbbbb")
                            : (action.enabled ? "#744723" : "#aa9986")
        font: action.font
        textFormat: Text.PlainText
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: 5
        color: action.night ? "#555555" : action.down ? "#f4eee7" : "#fdfcfa"
        Rectangle {
            anchors.fill: parent
            anchors.bottomMargin: 1
            radius: 5
            color: action.night ? (action.down ? "#515151" : action.hovered ? "#838383" : "#767676")
                                : action.down ? "#dccaae" : action.hovered ? "#fffaf1" : "#f9f6f1"
            border.pixelAligned: false
            border.color: action.night ? "#171717" : action.down ? "#ad9679" : action.hovered ? "#c5b8a9" : "#c0b5a8"
        }
    }
}
