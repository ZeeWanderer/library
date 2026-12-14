import QtQuick
import QtQuick.Controls.Basic

Button {
    id: action
    focusPolicy: Qt.NoFocus
    height: 45
    contentItem: Text {
        text: action.text
        color: action.enabled ? "#744723" : "#aa9986"
        font { pixelSize: 15; bold: true }
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: 5
        color: action.down ? "#f4eee7" : "#fdfcfa"
        Rectangle {
            anchors.fill: parent
            anchors.bottomMargin: 1
            radius: 5
            color: action.down ? "#dccaae" : action.hovered ? "#fffaf1" : "#f9f6f1"
            border.pixelAligned: false
            border.color: action.down ? "#ad9679" : action.hovered ? "#c5b8a9" : "#c0b5a8"
        }
    }
}
