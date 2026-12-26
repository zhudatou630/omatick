import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

MenuSeparator {
    id: separator
    required property color line
    property bool shown: true // As in ChoiceEntry.
    topPadding: 4
    bottomPadding: 4
    visible: shown
    height: shown ? implicitHeight : 0
    contentItem: Rectangle { implicitHeight: 1; color: separator.line }
}
