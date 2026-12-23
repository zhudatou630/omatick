import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omatick // qmllint disable import

ApplicationWindow {
    id: win
    width: 1080
    height: 680
    minimumWidth: 640
    minimumHeight: 420
    visible: true
    title: "Omatick"
    color: theme.background
    font.pixelSize: theme.textSize

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Fading the foreground, unlike a theme's muted color, is sure to read on
    // both light and dark backgrounds.
    readonly property color faint: Qt.alpha(theme.foreground, 0.75)
    readonly property color line: Qt.alpha(theme.foreground, 0.12)
    readonly property color highlight: Qt.alpha(theme.foreground, 0.12)
    // A binding `backend: backend` on the chart would refer to itself.
    readonly property QtObject source: backend
    readonly property bool connected: backend.connectionState === 2

    // The left-to-right mark keeps a sign in front of its number, and a percent
    // sign behind it, in a right-to-left window.
    function number(value, decimals) {
        void translator.language // Formatted again on a language switch.
        return "\u200e" + Number(value).toLocaleString(Qt.locale(), "f", decimals)
    }
    function signed(value, decimals) {
        return (value > 0 ? "\u200e+" : "") + number(value, decimals)
    }
    function percent(value) { return signed(value, 2) + "%" }
    function compact(value) {
        const units = translator.language.startsWith("zh") ? [[1e8, "亿"], [1e4, "万"]] : [[1e9, "B"], [1e6, "M"], [1e3, "K"]]
        for (const [size, unit] of units)
            if (value >= size)
                return number(value / size, 2) + unit
        return number(value, 0)
    }
    // A fall is quieter than a rise, as on the chart; the sign says the rest.
    function changeColor(change) { return change < 0 ? faint : theme.foreground }
    function tag(symbol) { return symbol.slice(symbol.lastIndexOf(".") + 1) }
    function code(symbol) { return symbol.slice(0, symbol.lastIndexOf(".")) }

    Component.onCompleted: backend.followWindow(win)

    // Hyprland sizes a new window only once it is on screen, so the content
    // waits for the size to settle rather than jumping.
    property bool settled: false
    Timer { id: settle; interval: 50; running: true; onTriggered: win.settled = true }
    onWidthChanged: if (!settled) settle.restart()
    onHeightChanged: if (!settled) settle.restart()

    // Single-key shortcuts are off while a popup is up, or typing an R in the
    // search would also connect again.
    readonly property bool busy: search.visible || help.visible
    Shortcut { sequence: "/"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "Ctrl+K"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "?"; enabled: !search.visible; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Up"; enabled: !win.busy; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "Down"; enabled: !win.busy; onActivated: backend.selectNext() }
    Shortcut { sequence: "Space"; enabled: !win.busy; onActivated: backend.toggleChartMode() }
    Shortcut { sequence: "R"; enabled: !win.busy; onActivated: backend.retryConnection() }
    Shortcut { sequence: "Delete"; enabled: !win.busy; onActivated: backend.removeSymbol(backend.selectedSymbol) }
    Shortcut { sequence: "Q"; enabled: !win.busy; onActivated: Qt.quit() }

    // A few words side by side, the current one underlined.
    component Choice: Row {
        id: choice
        required property var options
        required property int current
        signal picked(int index)
        spacing: 16

        Repeater {
            model: choice.options
            delegate: Label {
                id: option
                required property int index
                required property string modelData
                readonly property bool chosen: index === choice.current
                text: modelData
                color: chosen ? theme.foreground : win.faint
                bottomPadding: 4
                Accessible.role: Accessible.RadioButton
                Accessible.checked: chosen
                Accessible.onPressAction: choice.picked(index)

                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: 1
                    color: theme.accent
                    visible: option.chosen
                }
                TapHandler { margin: 6; onTapped: choice.picked(option.index) }
            }
        }
    }

    Item {
        anchors.fill: parent
        opacity: win.settled ? 1 : 0
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // The watchlist.
            Item {
                Layout.preferredWidth: 244
                Layout.fillHeight: true

                Rectangle {
                    id: searchButton
                    objectName: "searchButton"
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    height: theme.textSize + 20
                    radius: Math.min(4, theme.radius)
                    color: Qt.alpha(theme.foreground, searchHover.hovered ? 0.1 : 0.05)
                    Accessible.role: Accessible.Button
                    Accessible.name: searchCaption.text
                    Accessible.onPressAction: search.open()

                    HoverHandler { id: searchHover }
                    TapHandler { onTapped: search.open() }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        Label {
                            id: searchCaption
                            Layout.fillWidth: true
                            text: qsTr("Search or add")
                            color: win.faint
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignLeft
                        }
                        Label { text: "/"; color: win.faint }
                    }
                }

                ListView {
                    id: list
                    objectName: "watchlist"
                    anchors { left: parent.left; right: parent.right; top: searchButton.bottom; bottom: parent.bottom }
                    anchors { leftMargin: 12; rightMargin: 12; topMargin: 8; bottomMargin: 8 }
                    clip: true
                    spacing: 2
                    model: backend.watchlist
                    ScrollIndicator.vertical: ScrollIndicator {}

                    delegate: WatchlistRow {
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
                        tag: win.tag(symbol)
                        code: win.code(symbol)
                        title: name === symbol ? win.code(symbol) : name
                        price: hasValidQuote ? win.number(lastPrice, priceDecimals) : "—"
                        percent: hasChange ? win.percent(changePercent) : hasValidQuote ? "—" : ""
                        extended: win.connected && hasValidQuote && !subscribed ? qsTr("Not live") : hasExtended ? sessionLabel + " " + win.percent(extendedChangePercent) : ""
                        changeColor: win.changeColor(changePercent)
                        faint: win.faint
                        highlight: win.highlight
                        selected: symbol === backend.selectedSymbol
                        onPicked: backend.selectSymbol(symbol)
                        onRemoved: backend.removeSymbol(symbol)
                    }

                    Connections {
                        target: backend
                        function onSelectedSymbolChanged() {
                            const row = backend.watchlist.indexOf(backend.selectedSymbol)
                            if (row >= 0)
                                list.positionViewAtIndex(row, ListView.Contain)
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    width: parent.width - 32
                    visible: list.count === 0
                    text: qsTr("Press / to add a symbol")
                    color: win.faint
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.line
            }

            // The selected security.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 16
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Label {
                        objectName: "selectedName"
                        // Takes what it needs and gives way first; the spacer
                        // after the code takes the rest.
                        Layout.fillWidth: true
                        Layout.maximumWidth: Math.ceil(implicitWidth)
                        text: backend.selectedName === backend.selectedSymbol ? win.code(backend.selectedSymbol) : backend.selectedName
                        font.pixelSize: theme.textSize + 4
                        font.bold: true
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        text: backend.selectedSymbol
                        color: win.faint
                    }
                    Item { Layout.fillWidth: true; Layout.preferredWidth: 0 }
                    Choice {
                        objectName: "modeChoice"
                        options: [qsTr("Intraday"), qsTr("Daily")]
                        current: backend.chartMode
                        onPicked: index => backend.setChartMode(index)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Label {
                        id: bigPrice
                        objectName: "selectedPrice"
                        text: backend.selectedHasQuote ? win.number(backend.selectedPrice, backend.selectedPriceDecimals) : "—"
                        font.pixelSize: theme.textSize + 18
                        font.features: ({ "tnum": 1 })
                    }
                    Label {
                        Layout.alignment: Qt.AlignBaseline
                        objectName: "selectedChange"
                        visible: backend.selectedHasQuote
                        text: backend.selectedHasChange
                              ? win.signed(backend.selectedChange, backend.selectedPriceDecimals) + "  " + win.percent(backend.selectedChangePercent)
                              : "—"
                        color: win.changeColor(backend.selectedChange)
                        font.pixelSize: theme.textSize + 3
                        font.features: ({ "tnum": 1 })
                    }
                    Label {
                        objectName: "extendedQuote"
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignBaseline
                        text: backend.selectedHasExtended
                              ? backend.selectedSessionLabel + "  " + win.number(backend.selectedExtendedPrice, backend.selectedPriceDecimals)
                                + "  " + win.percent(backend.selectedExtendedChangePercent)
                              : ""
                        color: win.faint
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                        font.features: ({ "tnum": 1 })
                    }
                    Rectangle {
                        Layout.alignment: Qt.AlignVCenter
                        implicitWidth: 7
                        implicitHeight: 7
                        radius: 3.5
                        // Filled when quotes come in, and an empty ring otherwise.
                        color: status.flowing ? theme.accent : "transparent"
                        border.color: status.flowing ? theme.accent : win.faint
                    }
                    Label {
                        id: status
                        objectName: "status"
                        // Being connected isn't the same as this symbol being live.
                        readonly property bool flowing: win.connected && (backend.selectedSubscribed || !backend.selectedHasQuote)
                        // The banner has the long version.
                        text: win.connected && !flowing ? qsTr("Not live")
                            : win.connected || backend.connectionState === 1 ? backend.statusMessage : qsTr("Offline")
                        color: win.faint
                        HoverHandler { id: statusHover }

                        // What the account gets in real time. Material's own
                        // colors can't be read with a custom window color.
                        ToolTip {
                            id: packages
                            visible: statusHover.hovered && backend.quotePackages.length > 0
                            text: backend.quotePackages.join("\n")
                            y: status.height + 8
                            padding: 10
                            background: Rectangle {
                                color: theme.background
                                border.color: win.line
                                radius: Math.min(4, theme.radius)
                            }
                            contentItem: Label {
                                width: Math.min(implicitWidth, 420)
                                text: packages.text
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                lineHeight: 1.25
                            }
                        }
                    }
                }

                // What is wrong, and what to do about it.
                Rectangle {
                    objectName: "banner"
                    Layout.fillWidth: true
                    visible: backend.connectionState >= 3 || backend.errorMessage !== ""
                    implicitHeight: problem.implicitHeight + 20
                    color: Qt.alpha(theme.foreground, 0.05)
                    radius: Math.min(4, theme.radius)

                    RowLayout {
                        id: problem
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 12

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                visible: !win.connected
                                text: backend.statusMessage
                                wrapMode: Text.Wrap
                                horizontalAlignment: Text.AlignLeft
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: text !== ""
                                text: backend.connectionState === 4
                                      ? qsTr("It needs %1").arg("LONGBRIDGE_APP_KEY, LONGBRIDGE_APP_SECRET, LONGBRIDGE_ACCESS_TOKEN")
                                      : backend.errorMessage
                                textFormat: Text.PlainText
                                color: win.faint
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignLeft
                            }
                        }
                        Button {
                            objectName: "retryButton"
                            text: qsTr("Try again")
                            flat: true
                            focusPolicy: Qt.NoFocus
                            font.capitalization: Font.MixedCase
                            Material.roundedScale: theme.radius
                            onClicked: backend.retryConnection()
                        }
                    }
                }

                // Time runs left to right in every language.
                Item {
                    id: chartArea
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: true

                    // What is under the pointer, from the chart's inspectAt().
                    property var cursor: ({ valid: false })
                    function inspect() {
                        const found = hover.hovered ? chart.inspectAt(hover.point.position.x) : { valid: false }
                        if (found.valid || cursor.valid)
                            cursor = found
                    }

                    // Registered from C++, where qmllint can't see it.
                    // qmllint disable import unresolved-type
                    CandleChartItem {
                        id: chart
                        objectName: "chart"
                        anchors.fill: parent
                        backend: win.source
                        backgroundColor: theme.background
                        foregroundColor: theme.foreground
                        mutedColor: win.faint
                        accentColor: theme.accent
                        accentForegroundColor: theme.accentForeground
                        cornerRadius: Math.min(4, theme.radius)
                        fontFamily: win.font.family
                        labelPixelSize: theme.textSize - 1
                        onDataChanged: chartArea.inspect()
                    }
                    // qmllint enable import unresolved-type
                    Connections {
                        target: translator
                        function onChanged() { chart.update() }
                    }

                    HoverHandler {
                        id: hover
                        onPointChanged: chartArea.inspect()
                        onHoveredChanged: chartArea.inspect()
                    }

                    // The crosshair is its own items, so it never repaints the chart.
                    Rectangle {
                        objectName: "crosshair"
                        visible: chartArea.cursor.valid
                        x: visible ? Math.floor(chartArea.cursor.snapX) : 0
                        width: 1
                        height: visible ? chartArea.height - theme.textSize - 8 : 0
                        color: Qt.alpha(theme.foreground, 0.35)
                    }
                    Rectangle {
                        visible: chartArea.cursor.valid
                        y: visible ? Math.floor(chartArea.cursor.snapY) : 0
                        width: visible ? chartArea.cursor.plotRight : 0
                        height: 1
                        color: Qt.alpha(theme.foreground, 0.35)
                    }

                    Rectangle {
                        id: box
                        objectName: "readout"
                        readonly property var at: chartArea.cursor
                        function rows() {
                            if (!at.valid)
                                return []
                            const price = value => win.number(value, chart.priceDecimals)
                            const change = [qsTr("Change"), at.hasChange ? win.percent(at.changePercent) : "—", win.changeColor(at.changePercent)]
                            const volume = [qsTr("Volume"), win.compact(at.volume)]
                            if (chart.chartMode === 1)
                                return [[qsTr("Open"), price(at.open)], [qsTr("High"), price(at.high)], [qsTr("Low"), price(at.low)],
                                        [qsTr("Close"), price(at.close)], change, volume]
                            const average = at.avgPrice > 0 ? [[qsTr("Average"), price(at.avgPrice)]] : []
                            return [[qsTr("Price"), price(at.price)], change, ...average, volume]
                        }
                        visible: at.valid
                        // In the corner away from the pointer.
                        x: at.valid && at.snapX < chartArea.width / 2 ? at.plotRight - width - 8 : 8
                        y: 8
                        width: readout.implicitWidth + 20
                        height: readout.implicitHeight + 16
                        color: Qt.alpha(theme.background, 0.92)
                        border.color: win.line
                        radius: Math.min(4, theme.radius)

                        ColumnLayout {
                            id: readout
                            anchors.centerIn: parent
                            spacing: 3
                            Label {
                                text: chartArea.cursor.valid ? chartArea.cursor.timeText : ""
                                color: win.faint
                                font.features: ({ "tnum": 1 })
                            }
                            Repeater {
                                model: box.rows()
                                delegate: RowLayout {
                                    id: entry
                                    required property var modelData
                                    Layout.fillWidth: true
                                    spacing: 20
                                    Label { text: entry.modelData[0]; color: win.faint; Layout.fillWidth: true }
                                    Label {
                                        text: entry.modelData[1]
                                        color: entry.modelData[2] ?? theme.foreground
                                        font.features: ({ "tnum": 1 })
                                    }
                                }
                            }
                        }
                    }

                    Label {
                        anchors.centerIn: parent
                        visible: chart.empty && backend.selectedSymbol !== ""
                        text: win.connected || backend.connectionState === 1 ? qsTr("No chart data yet") : qsTr("No chart without a connection")
                        color: win.faint
                    }
                }
            }
        }
    }

    SearchPopup {
        id: search
        objectName: "search"
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        tags: win.tag
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        // Material dims a dark window with a light gray.
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }
        background: Rectangle {
            color: theme.background
            border.color: win.line
            radius: theme.radius
        }

        contentItem: ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "/  Ctrl+K", action: qsTr("Search or add a symbol") },
                    { keys: "↑  ↓", action: qsTr("Previous or next symbol") },
                    { keys: "Space", action: qsTr("Switch between intraday and daily") },
                    { keys: "Delete", action: qsTr("Remove the symbol from the list") },
                    { keys: "R", action: qsTr("Connect again") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    id: shortcutRow
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: theme.textSize * 6
                        text: shortcutRow.modelData.keys
                        color: theme.accent
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label { text: shortcutRow.modelData.action }
                }
            }
        }
    }
}
