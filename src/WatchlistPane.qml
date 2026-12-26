pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "format.js" as Format

// The sidebar watchlist: search trigger, group tabs, actions menu, and the
// active group's list of securities.
Item {
    id: pane
    required property color paper
    required property color ink
    required property color faint
    required property color line
    required property color highlight
    required property color accentInk
    required property bool rightToLeft
    required property bool connected
    required property string selectedSymbol
    required property var tagFn
    required property var numberFn
    required property var percentFn
    required property var changeColorFn

    signal searchRequested()
    signal symbolPicked(string symbol)
    signal manageGroupsRequested()
    signal renameGroupRequested(string groupId)
    signal deleteGroupRequested(string groupId)
    signal importRequested(string groupId)

    // Naming a group counts, as its keys are for the field.
    readonly property bool menuOpen: groupMenu.visible || rowMenu.visible || actionsMenu.visible || targetMenu.visible || naming

    // Picking several rows to do something to all of them.
    property bool selecting: false
    property var checkedSymbols: []
    property string anchorSymbol: "" // Where Shift+click goes on from.
    property string outcome: ""      // Of what was done last, until more are picked or it can't be taken back.
    property bool outcomeUndoable: false
    property bool copying: false     // Rather than moving, to the group that is being chosen.
    property bool naming: false      // A new group to put them in.

    function startSelecting() {
        clearDrag()
        selecting = true
    }
    function stopSelecting() {
        selecting = false
        checkedSymbols = []
        anchorSymbol = ""
        outcome = ""
        naming = false
    }
    function check(symbols) {
        checkedSymbols = symbols
        if (symbols.length > 0)
            outcome = ""
    }
    function pickRow(symbol, modifiers) {
        const range = (modifiers & Qt.ShiftModifier) !== 0
        if (!selecting && !range && !(modifiers & Qt.ControlModifier)) {
            symbolPicked(symbol)
            return
        }
        startSelecting()
        naming = false
        const from = range ? backend.watchlist.indexOf(anchorSymbol || selectedSymbol) : -1
        if (from >= 0) {
            const to = backend.watchlist.indexOf(symbol)
            const span = backend.watchlists.symbolsInGroup(backend.watchlists.activeGroupId).slice(Math.min(from, to), Math.max(from, to) + 1)
            check(checkedSymbols.concat(span.filter(s => !checkedSymbols.includes(s))))
            return
        }
        anchorSymbol = symbol
        check(checkedSymbols.includes(symbol) ? checkedSymbols.filter(s => s !== symbol) : checkedSymbols.concat([symbol]))
    }
    function report(count, text) {
        check([])
        outcome = text
        outcomeUndoable = count > 0
    }
    function checkAll() {
        const all = backend.watchlists.symbolsInGroup(backend.watchlists.activeGroupId)
        check(checkedSymbols.length === all.length ? [] : all)
    }
    // The list starts over at its top when several rows change.
    function keepingPlace(change) {
        const y = list.contentY
        const result = change()
        list.forceLayout()
        list.contentY = list.originY + Math.max(0, Math.min(y - list.originY, list.contentHeight - list.height))
        return result
    }
    function removeChecked() {
        if (checkedSymbols.length === 0)
            return
        const count = keepingPlace(() => backend.removeFromActiveGroup(checkedSymbols))
        report(count, qsTr("%n removed", "", count))
    }
    function putInGroup(groupId) {
        const count = keepingPlace(() => copying ? backend.copyToGroup(checkedSymbols, groupId) : backend.moveToGroup(checkedSymbols, groupId))
        report(count, count === 0 ? qsTr("Already in that group") : copying ? qsTr("%n copied", "", count) : qsTr("%n moved", "", count))
    }
    function putInNewGroup(name) {
        naming = false
        if (name.trim() !== "" && checkedSymbols.length > 0)
            putInGroup(backend.watchlists.createGroup(name, false))
    }
    function undoEdit() {
        keepingPlace(() => backend.undoGroupEdit())
    }
    function chooseTarget(from, copy) {
        copying = copy
        targetMenu.parent = from
        targetMenu.open()
    }
    onVisibleChanged: if (!visible) stopSelecting()

    // Context-menu state; membership is refreshed imperatively rather than via Q_INVOKABLE bindings.
    property string tabMenuGroupId: ""
    property int tabMenuGroupIndex: -1
    property string menuSymbol: ""
    property int menuRowIndex: -1
    property var menuGroups: []

    // Drag-to-reorder state for the active group's list.
    property string dragSymbol: ""
    property int dragFromIndex: -1
    property int dropIndex: -1
    property real dropLineY: 0

    // The signal for another group comes for a new name or language as well.
    property string shownGroupId: ""
    Component.onCompleted: shownGroupId = backend.watchlists.activeGroupId

    function positionAtSelected() {
        const row = backend.watchlist.indexOf(pane.selectedSymbol)
        if (row >= 0)
            list.positionViewAtIndex(row, ListView.Contain)
    }

    function refreshMenuGroups() {
        menuGroups = menuSymbol !== "" ? backend.watchlists.groupsForSymbol(menuSymbol) : []
    }

    function clearDrag() {
        dragSymbol = ""
        dragFromIndex = -1
        dropIndex = -1
    }

    function updateDrop(sceneY) {
        const localY = list.mapFromItem(null, 0, sceneY).y
        const contentY = localY + list.contentY
        const count = list.count
        if (count === 0) {
            dropIndex = -1
            return
        }
        let target = -1
        let lineY = 0
        let lastIdx = -1
        for (let i = 0; i < count; ++i) {
            const item = list.itemAtIndex(i)
            if (!item)
                continue
            lastIdx = i
            const mid = item.y + item.height / 2
            if (contentY < mid) {
                target = i
                lineY = item.y - list.contentY - (i > 0 ? list.spacing / 2 : 0)
                break
            }
            lineY = item.y + item.height - list.contentY
        }
        if (target < 0)
            target = lastIdx >= 0 ? lastIdx + 1 : count
        dropIndex = target
        dropLineY = Math.max(0, Math.min(list.height - 2, lineY))
    }

    function finishDrag() {
        const symbol = dragSymbol
        const from = dragFromIndex
        const drop = dropIndex
        clearDrag()
        if (symbol === "" || from < 0 || drop < 0)
            return
        const targetIndex = drop > from ? drop - 1 : drop
        if (targetIndex >= 0 && targetIndex < list.count && targetIndex !== from)
            backend.watchlists.moveSymbol(symbol, targetIndex)
    }

    Connections {
        target: backend.watchlists
        function onGroupsChanged() {
            if (rowMenu.visible)
                pane.refreshMenuGroups()
            if (pane.checkedSymbols.length > 0) {
                const left = backend.watchlists.symbolsInGroup(backend.watchlists.activeGroupId)
                pane.checkedSymbols = pane.checkedSymbols.filter(symbol => left.includes(symbol))
            }
        }
        function onActiveGroupChanged() {
            pane.clearDrag()
            if (backend.watchlists.activeGroupId !== pane.shownGroupId)
                pane.stopSelecting()
            pane.shownGroupId = backend.watchlists.activeGroupId
            const idx = backend.watchlists.groups.findIndex(g => g.active)
            if (idx >= 0)
                groupTabs.positionViewAtIndex(idx, ListView.Contain)
        }
    }

    Rectangle {
        id: searchButton
        objectName: "searchButton"
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
        height: theme.textSize + 20
        radius: Math.min(4, theme.radius)
        color: Qt.alpha(pane.ink, searchHover.hovered ? 0.1 : 0.05)
        Accessible.role: Accessible.Button
        Accessible.name: searchCaption.text
        Accessible.onPressAction: pane.searchRequested()

        HoverHandler { id: searchHover }
        TapHandler { onTapped: pane.searchRequested() }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            Label {
                id: searchCaption
                Layout.fillWidth: true
                text: qsTr("Search")
                color: pane.faint
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
            }
            Label { text: "/"; color: pane.faint }
        }
    }

    RowLayout {
        id: tabBar
        anchors { left: parent.left; right: parent.right; top: searchButton.bottom }
        anchors { leftMargin: 12; rightMargin: 12; topMargin: 10 }
        spacing: 6

        ListView {
            id: groupTabs
            objectName: "groupTabs"
            Layout.fillWidth: true
            Layout.preferredHeight: theme.textSize + 10
            orientation: ListView.Horizontal
            layoutDirection: pane.rightToLeft ? Qt.RightToLeft : Qt.LeftToRight
            spacing: 12
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: backend.watchlists.groups

            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: event => {
                    const delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
                    const maxX = Math.max(0, groupTabs.contentWidth - groupTabs.width)
                    groupTabs.contentX = Math.max(0, Math.min(maxX, groupTabs.contentX - delta * 0.5))
                }
            }

            delegate: Label {
                id: tab
                required property int index
                required property var modelData
                objectName: "groupTab-" + index
                height: groupTabs.height
                text: modelData.name
                textFormat: Text.PlainText
                color: modelData.active || tabHover.hovered ? pane.ink : pane.faint
                verticalAlignment: Text.AlignVCenter
                bottomPadding: 4
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.name
                Accessible.selected: Boolean(modelData.active)
                Accessible.onPressAction: backend.watchlists.setActiveGroup(modelData.id)

                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: 2
                    color: pane.accentInk
                    visible: Boolean(tab.modelData.active)
                }
                HoverHandler { id: tabHover }
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: mouse => {
                        if (mouse.button === Qt.RightButton) {
                            pane.tabMenuGroupId = tab.modelData.id
                            pane.tabMenuGroupIndex = tab.index
                            groupMenu.popup(tab, Qt.point(mouse.x, mouse.y))
                        } else {
                            backend.watchlists.setActiveGroup(tab.modelData.id)
                        }
                    }
                }
            }
        }

        Label {
            id: menuButton
            objectName: "watchlistMenuButton"
            Layout.preferredHeight: groupTabs.Layout.preferredHeight
            Layout.preferredWidth: theme.textSize + 10
            text: "⋯"
            color: menuHover.hovered || actionsMenu.visible ? pane.ink : pane.faint
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            bottomPadding: 4
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Watchlist actions")
            Accessible.onPressAction: actionsMenu.popup(menuButton, Qt.point(0, menuButton.height + 2))

            HoverHandler { id: menuHover }
            TapHandler { onTapped: actionsMenu.popup(menuButton, Qt.point(0, menuButton.height + 2)) }
            Tip {
                visible: menuHover.hovered && !actionsMenu.visible
                text: qsTr("Watchlist actions")
                paper: pane.paper
                line: pane.line
                ink: pane.ink
            }
        }
    }

    Rectangle {
        id: tabDivider
        anchors { left: parent.left; right: parent.right; top: tabBar.bottom }
        anchors { leftMargin: 12; rightMargin: 12 }
        height: 1
        color: pane.line
    }

    ListView {
        id: list
        objectName: "watchlist"
        anchors { left: parent.left; right: parent.right; top: tabDivider.bottom; bottom: selectionBar.visible ? selectionBar.top : parent.bottom }
        anchors { leftMargin: 12; rightMargin: 12; topMargin: 8; bottomMargin: 8 }
        clip: true
        spacing: 2
        interactive: pane.dragFromIndex < 0
        model: backend.watchlist
        ScrollIndicator.vertical: ScrollIndicator {}

        delegate: WatchlistRow {
            id: rowItem
            required property int index
            required property string symbol
            required property string name
            required property double lastPrice
            required property double changePercent
            required property bool hasValidQuote
            required property bool hasExtended
            required property double extendedChangePercent
            required property string sessionLabel
            required property int priceDecimals
            required property bool hasChange
            required property bool subscribed

            width: ListView.view.width
            tag: pane.tagFn(symbol)
            code: Format.code(symbol)
            title: name === symbol ? Format.code(symbol) : name
            price: hasValidQuote ? pane.numberFn(lastPrice, priceDecimals) : "—"
            percent: hasChange ? pane.percentFn(changePercent) : hasValidQuote ? "—" : ""
            extended: pane.connected && hasValidQuote && !subscribed ? qsTr("Not live")
                    : hasExtended ? sessionLabel + " " + pane.percentFn(extendedChangePercent) : ""
            changeColor: pane.changeColorFn(changePercent)
            faint: pane.faint
            highlight: pane.highlight
            accentInk: pane.accentInk
            paper: pane.paper
            selected: symbol === pane.selectedSymbol
            selecting: pane.selecting
            checked: pane.checkedSymbols.includes(symbol)
            onPicked: modifiers => pane.pickRow(symbol, modifiers)
            onContextMenuRequested: position => {
                pane.menuSymbol = symbol
                pane.menuRowIndex = index
                pane.refreshMenuGroups()
                rowMenu.popup(rowItem, position)
            }
            onDragStarted: {
                pane.dragSymbol = symbol
                pane.dragFromIndex = index
                pane.dropIndex = index
            }
            onDragMoved: sceneY => pane.updateDrop(sceneY)
            onDragFinished: pane.finishDrag()
            onDragCanceled: pane.clearDrag()
        }

        Connections {
            target: backend
            function onSelectedSymbolChanged() { pane.positionAtSelected() }
            // By sorting, say. What makes it so here reports only after.
            function onGroupUndoChanged() { pane.outcome = "" }
        }
    }

    Rectangle {
        objectName: "dropIndicator"
        z: 10
        visible: pane.dragFromIndex >= 0 && pane.dropIndex >= 0
                 && pane.dropIndex !== pane.dragFromIndex
                 && pane.dropIndex !== pane.dragFromIndex + 1
        x: list.x + 4
        width: list.width - 8
        y: list.y + pane.dropLineY
        height: 2
        radius: 1
        color: pane.accentInk
    }

    ColumnLayout {
        anchors.centerIn: list
        width: list.width - 16
        visible: list.count === 0
        spacing: 10

        Label {
            Layout.fillWidth: true
            text: qsTr("No symbols yet")
            color: pane.faint
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
        Row {
            Layout.alignment: Qt.AlignHCenter
            spacing: 16

            Pick {
                objectName: "emptySearchPick"
                ink: pane.ink
                faint: pane.faint
                accentInk: pane.accentInk
                text: qsTr("Search")
                chosen: false
                onPicked: pane.searchRequested()
            }
            Pick {
                objectName: "emptyImportPick"
                ink: pane.ink
                faint: pane.faint
                accentInk: pane.accentInk
                text: qsTr("Import")
                chosen: false
                onPicked: pane.importRequested(backend.watchlists.activeGroupId)
            }
        }
    }

    // What to do to the checked rows.
    ColumnLayout {
        id: selectionBar
        objectName: "selectionBar"
        visible: pane.selecting
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        anchors { leftMargin: 12; rightMargin: 12; bottomMargin: 10 }
        spacing: 8

        component Press: Pick {
            ink: pane.ink
            faint: pane.ink
            accentInk: pane.accentInk
            chosen: false
            opacity: enabled ? 1 : 0.4
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: pane.line
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 14
            Label {
                objectName: "selectionStatus"
                Layout.fillWidth: true
                text: pane.outcome !== "" ? pane.outcome : qsTr("%n selected", "", pane.checkedSymbols.length)
                color: pane.faint
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
                bottomPadding: 4
            }
            Press {
                objectName: "selectionUndo"
                visible: pane.outcome !== "" && pane.outcomeUndoable && backend.canUndoGroupEdit
                text: qsTr("Undo")
                onPicked: pane.undoEdit()
            }
            Press {
                objectName: "selectAll"
                enabled: list.count > 0
                text: list.count > 0 && pane.checkedSymbols.length === list.count ? qsTr("Select none") : qsTr("Select all")
                onPicked: pane.checkAll()
            }
            Press {
                objectName: "selectionDone"
                text: qsTr("Done")
                onPicked: pane.stopSelecting()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !pane.naming
            enabled: pane.checkedSymbols.length > 0
            spacing: 14
            Press { id: moveAction; objectName: "selectionMove"; text: qsTr("Move to…"); onPicked: pane.chooseTarget(moveAction, false) }
            Press { id: copyAction; objectName: "selectionCopy"; text: qsTr("Copy to…"); onPicked: pane.chooseTarget(copyAction, true) }
            Item { Layout.fillWidth: true }
            Press { objectName: "selectionRemove"; text: qsTr("Remove"); onPicked: pane.removeChecked() }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: pane.naming
            spacing: 14
            TextInput {
                id: nameField
                objectName: "selectionGroupName"
                Layout.fillWidth: true
                color: pane.ink
                selectionColor: theme.accent
                selectedTextColor: theme.accentForeground
                selectByMouse: true
                clip: true
                maximumLength: 40
                font.pixelSize: theme.textSize
                bottomPadding: 4
                horizontalAlignment: TextInput.AlignLeft
                Accessible.name: namePlaceholder.text
                onAccepted: pane.putInNewGroup(text)
                Keys.onEscapePressed: pane.naming = false

                Label {
                    id: namePlaceholder
                    anchors.fill: parent
                    visible: nameField.text === "" && nameField.preeditText === ""
                    text: qsTr("New group name")
                    color: pane.faint
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: 1
                    color: pane.accentInk
                }
            }
            Press { objectName: "selectionNameCancel"; text: qsTr("Cancel"); onPicked: pane.naming = false }
        }
    }

    component Choices: ChoiceMenu { paper: pane.paper; line: pane.line }
    component Entry: ChoiceEntry { ink: pane.ink; faint: pane.faint; accentInk: pane.accentInk; highlight: pane.highlight; rightToLeft: pane.rightToLeft }
    component Line: ChoiceLine { line: pane.line }

    Choices {
        id: groupMenu
        objectName: "watchlistGroupMenu"
        Entry {
            objectName: "groupRenameMenuItem"
            text: qsTr("Rename…")
            onTriggered: pane.renameGroupRequested(pane.tabMenuGroupId)
        }
        Entry {
            objectName: "groupMoveLeftMenuItem"
            enabled: pane.tabMenuGroupIndex > 0
            text: qsTr("Move left")
            onTriggered: backend.watchlists.moveGroup(pane.tabMenuGroupId, pane.tabMenuGroupIndex - 1)
        }
        Entry {
            objectName: "groupMoveRightMenuItem"
            enabled: pane.tabMenuGroupIndex >= 0 && pane.tabMenuGroupIndex < backend.watchlists.groupCount - 1
            text: qsTr("Move right")
            onTriggered: backend.watchlists.moveGroup(pane.tabMenuGroupId, pane.tabMenuGroupIndex + 1)
        }
        Line {}
        Entry {
            objectName: "groupImportMenuItem"
            text: qsTr("Import…")
            onTriggered: pane.importRequested(pane.tabMenuGroupId)
        }
        Entry {
            objectName: "groupDeleteMenuItem"
            enabled: backend.watchlists.groupCount > 1
            text: qsTr("Delete")
            onTriggered: {
                const group = backend.watchlists.groups.find(g => g.id === pane.tabMenuGroupId)
                if (group && group.count === 0)
                    backend.watchlists.deleteGroup(pane.tabMenuGroupId)
                else
                    pane.deleteGroupRequested(pane.tabMenuGroupId)
            }
        }
    }

    Choices {
        id: actionsMenu
        objectName: "watchlistActionsMenu"
        Entry {
            objectName: "selectMenuItem"
            enabled: list.count > 0
            text: qsTr("Select")
            keys: qsTr("Ctrl+click")
            onTriggered: pane.startSelecting()
        }
        Entry {
            objectName: "importSymbolsMenuItem"
            text: qsTr("Import…")
            onTriggered: pane.importRequested(backend.watchlists.activeGroupId)
        }
        Entry {
            objectName: "manageGroupsMenuItem"
            text: qsTr("Manage groups…")
            onTriggered: pane.manageGroupsRequested()
        }
        Line {}
        Entry {
            objectName: "sortSymbolMenuItem"
            text: qsTr("Sort by code")
            onTriggered: backend.sortActiveGroup("symbol", true)
        }
        Entry {
            objectName: "sortChangeDescMenuItem"
            text: qsTr("Sort by gain")
            onTriggered: backend.sortActiveGroup("changePercent", false)
        }
        Entry {
            objectName: "sortChangeAscMenuItem"
            text: qsTr("Sort by loss")
            onTriggered: backend.sortActiveGroup("changePercent", true)
        }
        Entry {
            objectName: "undoGroupEditMenuItem"
            shown: backend.canUndoGroupEdit
            text: qsTr("Undo")
            onTriggered: pane.undoEdit()
        }
    }

    // Where the checked rows go.
    Choices {
        id: targetMenu
        objectName: "selectionTargetMenu"
        y: -height - 4 // Above what it is for.
        // Only now, as the closing menu hands the keys back to the window.
        onClosed: if (pane.naming) nameField.forceActiveFocus()
        Entry {
            objectName: "targetTopItem"
            shown: !pane.copying
            text: qsTr("Top")
            onTriggered: {
                const count = backend.moveToTop(pane.checkedSymbols)
                pane.report(count, count > 0 ? qsTr("%n moved", "", count) : "")
            }
        }
        Line { shown: !pane.copying }
        Instantiator {
            model: backend.watchlists.groups.filter(group => !group.active)
            delegate: Entry {
                required property int index
                required property var modelData
                objectName: "targetGroup-" + index
                text: modelData.name
                // Later, as this replaces the entries, and the menu wouldn't close without the one pressed.
                onTriggered: Qt.callLater(pane.putInGroup, modelData.id)
            }
            onObjectAdded: (index, object) => targetMenu.insertItem(2 + index, object as MenuItem)
            onObjectRemoved: (index, object) => targetMenu.removeItem(object as MenuItem)
        }
        Line { shown: backend.watchlists.groupCount > 1 }
        Entry {
            objectName: "targetNewGroupItem"
            text: qsTr("New group…")
            onTriggered: {
                nameField.text = ""
                pane.naming = true
            }
        }
    }

    Choices {
        id: rowMenu
        objectName: "watchlistRowMenu"
        Entry {
            objectName: "rowMoveTopItem"
            enabled: pane.menuRowIndex > 0
            text: qsTr("Move to top")
            onTriggered: backend.watchlists.moveSymbol(pane.menuSymbol, 0)
        }
        Line {}
        Instantiator {
            active: backend.watchlists.groupCount > 1
            model: backend.watchlists.groups
            delegate: Entry {
                required property var modelData
                choice: true
                chosen: pane.menuGroups.includes(modelData.id)
                text: modelData.name
                onTriggered: Qt.callLater(backend.toggleSymbolInGroup, pane.menuSymbol, modelData.id) // As in targetMenu.
            }
            onObjectAdded: (index, object) => rowMenu.insertItem(2 + index, object as MenuItem)
            onObjectRemoved: (index, object) => rowMenu.removeItem(object as MenuItem)
        }
        Line { shown: backend.watchlists.groupCount > 1 }
        Entry {
            objectName: "rowRemoveItem"
            text: qsTr("Remove")
            onTriggered: backend.removeSymbol(pane.menuSymbol)
        }
    }
}
