import QtQuick

// A color to press, with a frame around it while it is on.
Rectangle {
    id: swatch
    required property color tone
    required property color ink
    required property bool chosen
    signal picked()
    implicitWidth: 18
    implicitHeight: 18
    radius: Math.min(5, theme.radius)
    color: "transparent"
    border.color: chosen ? ink : "transparent"
    Accessible.role: Accessible.RadioButton
    Accessible.checked: chosen
    Accessible.onPressAction: picked()
    Rectangle {
        anchors { fill: parent; margins: 3 }
        radius: Math.min(3, theme.radius)
        color: swatch.tone
    }
    TapHandler { margin: 2; onTapped: swatch.picked() }
}
