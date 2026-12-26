pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Bulk-imports symbols from pasted text into an existing or newly created group.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color line
    required property color paper
    required property color ink
    required property color accentInk
    required property color accentForeground
    required property var tags

    property string targetGroupId: ""
    property bool createNew: false
    property string newGroupName: ""

    function openForGroup(groupId) {
        previewTimer.stop()
        backend.clearImportPreview()
        targetGroupId = groupId || backend.watchlists.activeGroupId
        createNew = false
        newGroupName = ""
        newGroupInput.text = ""
        importEdit.text = ""
        open()
    }

    function runPreview() {
        previewTimer.stop()
        backend.previewImportText(importEdit.text, createNew ? "" : targetGroupId, createNew)
    }

    function statusText(status) {
        if (status === "ready") return qsTr("Ready")
        if (status === "duplicate") return qsTr("Already in group")
        if (status === "notFound") return qsTr("Not found")
        if (status === "unsupported") return qsTr("Unsupported")
        if (status === "overLimit") return qsTr("Limit reached")
        return ""
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.12)
    width: Math.min(480, parent.width - 32)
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
        if (targetGroupId === "" || !backend.watchlists.groups.some(g => g.id === targetGroupId))
            targetGroupId = backend.watchlists.activeGroupId
        importEdit.forceActiveFocus()
    }
    onClosed: {
        previewTimer.stop()
        backend.clearImportPreview()
    }

    Timer {
        id: previewTimer
        interval: 250
        onTriggered: popup.runPreview()
    }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            Layout.fillWidth: true
            text: qsTr("Import symbols")
            color: popup.ink
            font.pixelSize: theme.textSize + 1
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignLeft
        }

        Flow {
            Layout.fillWidth: true
            spacing: 12

            Repeater {
                model: backend.watchlists.groups
                delegate: Pick {
                    required property int index
                    required property var modelData
                    objectName: "importGroupPick-" + index
                    ink: popup.ink
                    faint: popup.faint
                    accentInk: popup.accentInk
                    gesturePolicy: TapHandler.DragThreshold
                    text: modelData.name
                    textFormat: Text.PlainText
                    chosen: !popup.createNew && popup.targetGroupId === modelData.id
                    onPicked: {
                        popup.createNew = false
                        popup.targetGroupId = modelData.id
                        if (importEdit.text.trim() !== "")
                            popup.runPreview()
                    }
                }
            }

            Pick {
                objectName: "importNewGroupPick"
                ink: popup.ink
                faint: popup.faint
                accentInk: popup.accentInk
                gesturePolicy: TapHandler.DragThreshold
                text: qsTr("+ New group")
                chosen: popup.createNew
                onPicked: {
                    popup.createNew = true
                    newGroupInput.forceActiveFocus()
                    if (importEdit.text.trim() !== "")
                        popup.runPreview()
                }
            }
        }

        TextInput {
            id: newGroupInput
            objectName: "importNewGroupInput"
            visible: popup.createNew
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
            onTextChanged: popup.newGroupName = text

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

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 96
            color: Qt.alpha(popup.ink, 0.03)
            border.color: importEdit.activeFocus ? popup.accentInk : popup.line
            radius: Math.min(4, theme.radius)

            Flickable {
                id: editFlick
                anchors.fill: parent
                anchors.margins: 8
                clip: true
                contentWidth: width
                contentHeight: Math.max(height, importEdit.paintedHeight)
                boundsBehavior: Flickable.StopAtBounds
                ScrollIndicator.vertical: ScrollIndicator {}

                function ensureVisible(rect) {
                    if (contentY >= rect.y)
                        contentY = rect.y
                    else if (contentY + height <= rect.y + rect.height)
                        contentY = rect.y + rect.height - height
                }

                TextEdit {
                    id: importEdit
                    objectName: "importTextEdit"
                    width: editFlick.width
                    height: Math.max(editFlick.height, paintedHeight)
                    color: popup.ink
                    selectionColor: theme.accent
                    selectedTextColor: theme.accentForeground
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    font.pixelSize: theme.textSize
                    horizontalAlignment: TextEdit.AlignLeft
                    Accessible.name: importPlaceholder.text
                    onCursorRectangleChanged: editFlick.ensureVisible(cursorRectangle)
                    onTextChanged: {
                        backend.clearImportPreview()
                        if (popup.visible && importEdit.text.trim() !== "")
                            previewTimer.restart()
                        else
                            previewTimer.stop()
                    }

                    Label {
                        id: importPlaceholder
                        anchors.fill: parent
                        visible: importEdit.text === "" && importEdit.preeditText === ""
                        text: qsTr("Paste codes, one per line or comma-separated (e.g. 700.HK, AAPL, 600519)")
                        color: popup.faint
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignLeft
                    }
                }
            }
        }

        Label {
            objectName: "importSummaryLabel"
            Layout.fillWidth: true
            visible: text !== ""
            text: backend.importSummary
            textFormat: Text.PlainText
            color: popup.faint
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }

        ListView {
            id: previewList
            objectName: "importPreviewList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 180)
            Layout.maximumHeight: Math.min(contentHeight, 180)
            Layout.minimumHeight: visible ? Math.min(contentHeight, 48) : 0
            Layout.fillHeight: true
            visible: backend.importPreview.length > 0
            clip: true
            spacing: 4
            boundsBehavior: Flickable.StopAtBounds
            ScrollIndicator.vertical: ScrollIndicator {}
            model: backend.importPreview.length

            delegate: RowLayout {
                id: previewRow
                required property int index
                readonly property var entry: backend.importPreview[index] ?? ({ raw: "", symbol: "", name: "", status: "", ambiguous: false, alternatives: [] })
                width: ListView.view.width
                height: Math.max(implicitHeight, theme.textSize + 14)
                spacing: 8

                Label {
                    visible: previewRow.entry.symbol !== ""
                    Layout.preferredWidth: theme.textSize * 2
                    text: popup.tags(previewRow.entry.symbol)
                    color: popup.faint
                    font.pixelSize: theme.textSize - 2
                    font.bold: true
                    horizontalAlignment: Text.AlignLeft
                }
                Label {
                    text: previewRow.entry.symbol !== ""
                          ? previewRow.entry.symbol.replace(/\.[A-Z]+$/, "")
                          : previewRow.entry.raw
                    textFormat: Text.PlainText
                    color: previewRow.entry.status === "ready" ? popup.ink : popup.faint
                    font.features: ({ "tnum": 1 })
                }
                Label {
                    Layout.fillWidth: true
                    text: previewRow.entry.name
                    textFormat: Text.PlainText
                    color: popup.faint
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Row {
                    visible: Boolean(previewRow.entry.ambiguous) && (previewRow.entry.alternatives?.length ?? 0) > 1
                    spacing: 6
                    Repeater {
                        model: previewRow.entry.alternatives ?? []
                        delegate: Pick {
                            required property int index
                            required property var modelData
                            objectName: "importAlt-" + previewRow.index + "-" + index
                            ink: popup.ink
                            faint: popup.faint
                            accentInk: popup.accentInk
                            gesturePolicy: TapHandler.DragThreshold
                            text: popup.tags(modelData.symbol)
                            chosen: previewRow.entry.symbol === modelData.symbol
                            onPicked: backend.chooseImportAlternative(previewRow.index, modelData.symbol)
                        }
                    }
                }
                Label {
                    text: popup.statusText(previewRow.entry.status)
                    color: previewRow.entry.status === "ready" ? popup.ink : popup.faint
                    font.pixelSize: theme.textSize - 1
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 14

            Item { Layout.fillWidth: true }

            Pick {
                objectName: "cancelImportButton"
                ink: popup.ink
                faint: popup.faint
                accentInk: popup.accentInk
                gesturePolicy: TapHandler.DragThreshold
                text: qsTr("Cancel")
                chosen: false
                onPicked: popup.close()
            }

            Rectangle {
                id: confirmBtn
                objectName: "confirmImportButton"
                enabled: !backend.importLoading && !previewTimer.running && backend.importReadyCount > 0
                         && (!popup.createNew || popup.newGroupName.trim() !== "")
                implicitWidth: confirmLabel.implicitWidth + 24
                implicitHeight: theme.textSize + 14
                radius: Math.min(4, theme.radius)
                color: enabled ? popup.accentInk : Qt.alpha(popup.ink, 0.08)
                opacity: enabled ? (confirmHover.hovered ? 0.9 : 1) : 0.5
                Accessible.role: Accessible.Button
                Accessible.name: confirmLabel.text
                Accessible.onPressAction: if (enabled) confirmBtn.commit()

                function commit() {
                    const added = backend.commitImport(popup.createNew ? "" : popup.targetGroupId,
                                                       popup.createNew ? popup.newGroupName.trim() : "")
                    if (added > 0)
                        popup.close()
                }

                Label {
                    id: confirmLabel
                    anchors.centerIn: parent
                    text: qsTr("Import")
                    color: confirmBtn.enabled ? popup.accentForeground : popup.faint
                }
                HoverHandler { id: confirmHover }
                TapHandler {
                    gesturePolicy: TapHandler.DragThreshold
                    onTapped: if (confirmBtn.enabled) confirmBtn.commit()
                }
            }
        }
    }
}
