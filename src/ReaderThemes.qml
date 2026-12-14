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
        required property color boardFoot
        required property color cloth
        property color lining: "#6e1914"
        // The gutter multiplies the page and its printing together.
        required property color gutter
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
            stock: "#f7f7f5"; board: "#eadcb7"; boardFoot: "#d7bc7f"
            cloth: "#986c32"; gutter: "#d6d6d6"
            accent: "#60432d"; rule: "#cabfb2"
        },
        Scheme {
            key: 1; label: "Sepia"
            paper: "#fcedcf"; ink: "black"
            stock: "#f6ecd0"; board: "#ead9ad"; boardFoot: "#d7bc7f"
            cloth: "#986c32"; gutter: "#ded8cd"
            accent: "#60432d"; rule: "#cabfb2"
        },
        Scheme {
            key: 3; label: "Sage"
            paper: "#e2eddb"; ink: "#1a2f25"
            stock: "#d5dfc9"; board: "#b7c4a9"; boardFoot: "#94a07a"
            cloth: "#526949"; lining: "#24372a"; gutter: "#d3dbd0"
            heading: "#435342"; folio: "#344235"
            accent: "#344f3b"; rule: "#a2b19d"; selection: "#c1d2bb"
        },
        Scheme {
            key: 2; label: "Night"; dark: true
            paper: "#1b1a17"; ink: "#f1e9dc"
            stock: "#383838"; board: "#242424"; boardFoot: "#1c1c1c"
            cloth: "#333333"; lining: "#2a1836"; gutter: "#d8d8d8"
            accent: "#ecdabe"; rule: "#63584c"
        },
        Scheme {
            key: 4; label: "Cocoa"; dark: true
            paper: "#32211b"; ink: "#f4cfa6"
            stock: "#594237"; board: "#51372b"; boardFoot: "#3c251e"
            cloth: "#79503a"; lining: "#491b14"; gutter: "#d8d1cd"
            accent: "#e9bd90"; rule: "#845e49"; selection: "#65432f"
        },
        Scheme {
            key: 5; label: "Slate"; dark: true
            paper: "#343e4b"; ink: "#e1e7ed"
            stock: "#525e6e"; board: "#303b4b"; boardFoot: "#232b36"
            cloth: "#495f75"; lining: "#17213a"; gutter: "#ced4dc"
            accent: "#d4e1ef"; rule: "#748598"; selection: "#536680"
        }
    ]
    readonly property Scheme current: choices.find(scheme => scheme.key === selected) || choices[0]
}
