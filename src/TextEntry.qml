import QtQuick

// Text that is handed over once it is finished, and then shows what came of it.
TextInput {
    id: field
    required property color ink
    required property color line
    required property color accentInk
    required property Item home // What has the keys once it is accepted.
    property string shown
    signal entered(string value)
    function submit() {
        if (text !== shown)
            entered(text)
        text = shown
    }
    text: shown
    onShownChanged: text = shown
    onEditingFinished: submit()
    onAccepted: home.forceActiveFocus()
    color: ink
    selectionColor: theme.accent
    selectedTextColor: theme.accentForeground
    selectByMouse: true
    clip: true
    font.pixelSize: theme.textSize
    font.features: ({ "tnum": 1 })
    bottomPadding: 2
    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        color: field.activeFocus ? field.accentInk : field.line
    }
}
