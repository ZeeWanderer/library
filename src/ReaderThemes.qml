pragma ComponentBehavior: Bound
import QtQuick

QtObject {
    required property int selected

    component Scheme: QtObject {
        required property int key
        required property string label
        property bool dark: false
        // Endpoints for the page shader, including the lifted sheet.
        required property color paper
        required property color ink
        required property color stock
        required property color board
        required property color cloth
        property color lining: "#820609"
        // Printed in the source spread before the paper and ink transform.
        property color heading: dark ? "#565452" : "#71563e"
        property color folio: dark ? "#484744" : "#61492f"
        // The controls sit above the page and use their final colors.
        required property color accent
        required property color rule
        property color selection: dark ? "#605347" : "#e6dccb"
    }

    // Keys are persisted in reader/theme. Order the columns by warmth
    // (neutral, warm, cool) independently of the stored values.
    readonly property list<Scheme> choices: [
        Scheme {
            key: 0; label: "White"
            paper: "white"; ink: "black"
            stock: "#f7f7f5"; board: "#ebdab3"; cloth: "#7a572e"
            accent: "#60432d"; rule: "#cabfb2"
        },
        Scheme {
            key: 1; label: "Sepia"
            paper: "#fcedcf"; ink: "black"
            stock: "#f6ecd0"; board: "#ebdab3"; cloth: "#7a572e"
            accent: "#60432d"; rule: "#cabfb2"
        },
        Scheme {
            key: 3; label: "Sage"
            paper: "#e2eddb"; ink: "#1a2f25"
            stock: "#d5dfc9"; board: "#a9b398"; cloth: "#445642"; lining: "#213929"
            heading: "#435342"; folio: "#344235"
            accent: "#344f3b"; rule: "#a2b19d"; selection: "#c1d2bb"
        },
        Scheme {
            key: 2; label: "Night"; dark: true
            paper: "#1b1a17"; ink: "#f1e9dc"
            stock: "#383838"; board: "#252423"; cloth: "#2b2b2b"; lining: "#321c42"
            accent: "#ecdabe"; rule: "#63584c"
        },
        Scheme {
            key: 4; label: "Cocoa"; dark: true
            paper: "#32211b"; ink: "#f4cfa6"
            stock: "#594237"; board: "#472d23"; cloth: "#694534"; lining: "#531c12"
            accent: "#e9bd90"; rule: "#845e49"; selection: "#65432f"
        },
        Scheme {
            key: 5; label: "Slate"; dark: true
            paper: "#343e4b"; ink: "#e1e7ed"
            stock: "#525e6e"; board: "#27303a"; cloth: "#3e5167"; lining: "#17213a"
            accent: "#d4e1ef"; rule: "#748598"; selection: "#536680"
        }
    ]
    readonly property Scheme current: choices.find(scheme => scheme.key === selected) || choices[0]
}
