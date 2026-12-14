pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: frame
    required property Window window
    required property int toolbarPadding
    required property int toolbarHeight
    visible: window.visibility === Window.Windowed
    z: 10

    readonly property int thickness: 6
    readonly property int inset: visible ? thickness : 0
    // The side walls leave room for a wider grip than the visible wood.
    readonly property int grip: 12

    component Handle: MouseArea {
        required property int modelData
        onPressed: frame.window.startSystemResize(modelData)
    }

    // Along the toolbar only the padding belongs to the resize grips.
    Repeater {
        model: [Qt.LeftEdge, Qt.RightEdge]
        Handle {
            width: frame.toolbarPadding
            height: frame.toolbarHeight - frame.toolbarPadding
            x: modelData === Qt.LeftEdge ? 0 : frame.width - width
            y: frame.toolbarPadding
            cursorShape: Qt.SizeHorCursor
        }
    }
    Repeater {
        model: [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
                Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
                Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge]
        Handle {
            readonly property bool isLeft: (modelData & Qt.LeftEdge) !== 0
            readonly property bool isTop: (modelData & Qt.TopEdge) !== 0
            readonly property bool isRight: (modelData & Qt.RightEdge) !== 0
            readonly property bool isBottom: (modelData & Qt.BottomEdge) !== 0
            readonly property bool corner: (isLeft || isRight) && (isTop || isBottom)
            width: isLeft || isRight ? frame.grip : frame.width - 2 * frame.grip
            height: isTop ? frame.toolbarPadding : isBottom ? frame.grip
                          : frame.height - frame.toolbarHeight - frame.grip
            x: isLeft ? 0 : isRight ? frame.width - width : frame.grip
            y: isTop ? 0 : isBottom ? frame.height - height : frame.toolbarHeight
            cursorShape: corner ? (isLeft === isTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                                : isLeft || isRight ? Qt.SizeHorCursor : Qt.SizeVerCursor
        }
    }
}
