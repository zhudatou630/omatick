pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Manages watchlist groups: create, rename, reorder, and delete.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property color accentInk

    property string editingGroupId: ""
    property string pendingRenameId: ""
    property string confirmingDeleteId: ""
    property string pendingDeleteId: ""

    function openForRename(groupId) {
        pendingRenameId = groupId
        open()
    }

    function openForDelete(groupId) {
        pendingDeleteId = groupId
        open()
    }

    function createNewGroup() {
        const trimmed = newGroupInput.text.trim()
        if (trimmed === "")
            return
        backend.watchlists.createGroup(trimmed, true)
        newGroupInput.text = ""
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.14)
    width: Math.min(400, parent.width - 32)
    height: Math.min(implicitHeight, parent.height - y - 16)
    modal: true
    focus: true
    padding: 16
    Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }

    background: Rectangle {
        color: popup.paper
        border.color: popup.highlight
        radius: theme.radius
    }

    onAboutToShow: {
        confirmingDeleteId = pendingDeleteId
        pendingDeleteId = ""
        editingGroupId = pendingRenameId
        pendingRenameId = ""
        newGroupInput.text = ""
    }
    onClosed: {
        editingGroupId = ""
        confirmingDeleteId = ""
    }

    component IconAction: Item {
        id: action
        required property string hint
        required property string icon
        property bool active: false
        signal picked()
        implicitWidth: theme.textSize + 8
        implicitHeight: theme.textSize + 8
        opacity: enabled ? 1 : 0.3
        Accessible.role: Accessible.Button
        Accessible.name: hint
        Accessible.onPressAction: if (enabled) picked()

        Sign {
            anchors.centerIn: parent
            scale: theme.textSize / 14
            icon: action.icon
            tone: action.active || actionHover.hovered ? popup.ink : popup.faint
        }
        HoverHandler { id: actionHover }
        TapHandler {
            gesturePolicy: TapHandler.DragThreshold
            onTapped: if (action.enabled) action.picked()
        }
        Tip {
            visible: action.enabled && actionHover.hovered
            text: action.hint
            paper: popup.paper
            line: popup.highlight
            ink: popup.ink
        }
    }

    contentItem: Flickable {
        id: scroller
        implicitHeight: column.implicitHeight
        contentWidth: width
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollIndicator.vertical: ScrollIndicator {}
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        PointHandler { onActiveChanged: if (active) popup.contentItem.forceActiveFocus() }

        ColumnLayout {
            id: column
            width: parent.width
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Watchlist groups")
                    color: popup.ink
                    font.pixelSize: theme.textSize + 1
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Label {
                    objectName: "groupQuotaLabel"
                    text: backend.watchlists.uniqueSymbolCount + " / " + backend.watchlists.maxSymbolCount
                    color: popup.faint
                    font.features: ({ "tnum": 1 })
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: popup.highlight
            }

            // Use count as model so inline editing does not recreate rows on updates.
            Repeater {
                model: backend.watchlists.groups.length
                delegate: ColumnLayout {
                    id: groupRow
                    required property int index
                    readonly property var group: backend.watchlists.groups[index] ?? ({ id: "", name: "", count: 0, active: false })
                    readonly property bool editing: popup.editingGroupId === group.id && group.id !== ""
                    readonly property bool confirming: popup.confirmingDeleteId === group.id && group.id !== ""
                    objectName: "groupRow-" + index
                    Layout.fillWidth: true
                    spacing: 6

                    function focusRename() {
                        if (editing && popup.visible) {
                            renameField.text = group.name
                            renameField.forceActiveFocus()
                            renameField.selectAll()
                        }
                    }

                    onEditingChanged: Qt.callLater(focusRename)
                    Connections {
                        target: popup
                        function onOpened() { groupRow.focusRename() }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: 3
                            color: groupRow.group.active ? popup.accentInk : "transparent"
                        }

                        Label {
                            visible: !groupRow.editing
                            Layout.fillWidth: true
                            text: groupRow.group.name
                            textFormat: Text.PlainText
                            color: groupRow.group.active || nameHover.hovered ? popup.ink : popup.faint
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignLeft
                            Accessible.role: Accessible.Button
                            Accessible.name: groupRow.group.name
                            Accessible.onPressAction: backend.watchlists.setActiveGroup(groupRow.group.id)

                            HoverHandler { id: nameHover }
                            TapHandler {
                                gesturePolicy: TapHandler.DragThreshold
                                onTapped: backend.watchlists.setActiveGroup(groupRow.group.id)
                            }
                        }

                        TextEntry {
                            id: renameField
                            objectName: "renameGroupInput"
                            visible: groupRow.editing
                            Layout.fillWidth: true
                            ink: popup.ink
                            line: popup.highlight
                            accentInk: popup.accentInk
                            home: scroller
                            shown: groupRow.group.name
                            maximumLength: 40
                            Accessible.name: qsTr("Rename")
                            onEntered: value => {
                                const trimmed = value.trim()
                                if (trimmed !== "")
                                    backend.watchlists.renameGroup(groupRow.group.id, trimmed)
                                popup.editingGroupId = ""
                            }
                            onEditingFinished: popup.editingGroupId = ""
                            Keys.onEscapePressed: event => {
                                text = shown
                                popup.editingGroupId = ""
                                scroller.forceActiveFocus()
                                event.accepted = true
                            }
                        }

                        Label {
                            text: String(groupRow.group.count)
                            color: popup.faint
                            font.features: ({ "tnum": 1 })
                        }

                        IconAction {
                            objectName: "renameGroupButton-" + groupRow.index
                            icon: "M3 15L4 11L12 3L15 6L7 14ZM10 5L13 8"
                            hint: qsTr("Rename")
                            active: groupRow.editing
                            onPicked: {
                                popup.confirmingDeleteId = ""
                                popup.editingGroupId = groupRow.editing ? "" : groupRow.group.id
                            }
                        }
                        IconAction {
                            objectName: "moveGroupUpButton-" + groupRow.index
                            enabled: groupRow.index > 0
                            icon: "M9 14V4M5 8L9 4L13 8"
                            hint: qsTr("Move up")
                            onPicked: backend.watchlists.moveGroup(groupRow.group.id, groupRow.index - 1)
                        }
                        IconAction {
                            objectName: "moveGroupDownButton-" + groupRow.index
                            enabled: groupRow.index < backend.watchlists.groupCount - 1
                            icon: "M9 4V14M5 10L9 14L13 10"
                            hint: qsTr("Move down")
                            onPicked: backend.watchlists.moveGroup(groupRow.group.id, groupRow.index + 1)
                        }
                        IconAction {
                            objectName: "deleteGroupButton-" + groupRow.index
                            enabled: backend.watchlists.groupCount > 1
                            icon: "M5 5L13 13M13 5L5 13"
                            hint: qsTr("Delete")
                            active: groupRow.confirming
                            onPicked: {
                                popup.editingGroupId = ""
                                if (groupRow.group.count === 0) {
                                    popup.confirmingDeleteId = ""
                                    backend.watchlists.deleteGroup(groupRow.group.id)
                                } else {
                                    popup.confirmingDeleteId = groupRow.confirming ? "" : groupRow.group.id
                                }
                            }
                        }
                    }

                    RowLayout {
                        visible: groupRow.confirming
                        Layout.fillWidth: true
                        Layout.leftMargin: 14
                        spacing: 12

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Delete this group?")
                            color: popup.faint
                            horizontalAlignment: Text.AlignLeft
                        }
                        Pick {
                            objectName: "confirmDeleteGroupButton-" + groupRow.index
                            ink: popup.ink
                            faint: popup.faint
                            accentInk: popup.accentInk
                            gesturePolicy: TapHandler.DragThreshold
                            text: qsTr("Delete")
                            chosen: true
                            onPicked: {
                                popup.confirmingDeleteId = ""
                                backend.watchlists.deleteGroup(groupRow.group.id)
                            }
                        }
                        Pick {
                            objectName: "cancelDeleteGroupButton-" + groupRow.index
                            ink: popup.ink
                            faint: popup.faint
                            accentInk: popup.accentInk
                            gesturePolicy: TapHandler.DragThreshold
                            text: qsTr("Cancel")
                            chosen: false
                            onPicked: popup.confirmingDeleteId = ""
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: popup.highlight
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                TextInput {
                    id: newGroupInput
                    objectName: "newGroupInput"
                    Layout.fillWidth: true
                    color: popup.ink
                    selectionColor: theme.accent
                    selectedTextColor: theme.accentForeground
                    selectByMouse: true
                    clip: true
                    maximumLength: 40
                    font.pixelSize: theme.textSize
                    bottomPadding: 4
                    horizontalAlignment: TextInput.AlignLeft
                    Accessible.name: newGroupPlaceholder.text
                    onAccepted: popup.createNewGroup()

                    Label {
                        id: newGroupPlaceholder
                        anchors.fill: parent
                        anchors.bottomMargin: 4
                        visible: newGroupInput.text === "" && newGroupInput.preeditText === ""
                        text: qsTr("New group name")
                        color: popup.faint
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                    }
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: 1
                        color: newGroupInput.activeFocus ? popup.accentInk : popup.highlight
                    }
                }

                Pick {
                    objectName: "createGroupButton"
                    ink: popup.ink
                    faint: popup.faint
                    accentInk: popup.accentInk
                    gesturePolicy: TapHandler.DragThreshold
                    text: qsTr("Add")
                    chosen: newGroupInput.text.trim() !== ""
                    enabled: newGroupInput.text.trim() !== ""
                    opacity: enabled ? 1 : 0.4
                    onPicked: popup.createNewGroup()
                }
            }
        }
    }
}
