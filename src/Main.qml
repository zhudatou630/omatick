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
    color: paper
    font.pixelSize: theme.textSize

    Material.theme: isLight ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: paper
    Material.foreground: ink

    // Light or dark as the theme is, unless the user picked one here.
    readonly property bool isLight: backend.appearanceMode === 0 ? theme.light : backend.appearanceMode === 1
    // One surface for the whole window. This and the candles are the app's own.
    readonly property color paper: isLight ? "#FFFFFF" : "#131313"
    // The theme's text and accent are made for its own background, so on the
    // opposite one they give way to colors that read there.
    readonly property color ink: isLight === theme.light ? theme.foreground : isLight ? "#2F2F2F" : "#E5E5E5"
    readonly property color accentInk: isLight === theme.light ? theme.accent : ink
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Fading the foreground, unlike a theme's muted color, is sure to read on
    // both light and dark backgrounds.
    readonly property color faint: Qt.alpha(win.ink, 0.75)
    readonly property color line: Qt.alpha(win.ink, 0.12)
    readonly property color highlight: Qt.alpha(win.ink, 0.12)
    // A binding `backend: backend` on the chart would refer to itself.
    readonly property QtObject source: backend
    readonly property bool connected: backend.connectionState === 2
    // Being connected isn't the same as this symbol being live.
    readonly property bool flowing: connected && (backend.selectedSubscribed || !backend.selectedHasQuote)
    property bool sidebar: true
    property bool logScale: false

    // The fewest of QML's pixels that are a whole number of the screen's: 5 at
    // a scale of 1.6, 8 at 1.875.
    function pixelGrid(ratio) {
        for (let k = 1; k <= 20; ++k)
            if (Math.abs(k * ratio - Math.round(k * ratio)) < 1e-3)
                return k
        return 1
    }
    function move(offset) {
        backend.moveSelected(offset)
        list.positionViewAtIndex(backend.watchlist.indexOf(backend.selectedSymbol), ListView.Contain)
    }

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
    function changeColor(change) { return change < 0 ? faint : win.ink }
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
    Shortcut { sequence: "Space"; enabled: !win.busy; onActivated: backend.toggleIntraday() }
    Shortcut { sequence: "Alt+Up"; enabled: !win.busy; onActivated: win.move(-1) }
    Shortcut { sequence: "Alt+Down"; enabled: !win.busy; onActivated: win.move(1) }
    Shortcut { sequence: "["; enabled: !win.busy; onActivated: win.sidebar = !win.sidebar }
    Shortcut { sequence: "L"; enabled: !win.busy; onActivated: win.logScale = !win.logScale }
    Shortcut { sequence: "0"; enabled: !win.busy; onActivated: chart.resetView() }
    Shortcut { sequence: "1"; enabled: !win.busy; onActivated: backend.setChartPeriod(0) }
    Shortcut { sequence: "2"; enabled: !win.busy; onActivated: backend.setChartPeriod(1) }
    Shortcut { sequence: "3"; enabled: !win.busy; onActivated: backend.setChartPeriod(2) }
    Shortcut { sequence: "4"; enabled: !win.busy; onActivated: backend.setChartPeriod(3) }
    Shortcut { sequence: "5"; enabled: !win.busy; onActivated: backend.setChartPeriod(4) }
    Shortcut { sequence: "6"; enabled: !win.busy; onActivated: backend.setChartPeriod(5) }
    Shortcut { sequence: "7"; enabled: !win.busy; onActivated: backend.setChartPeriod(6) }
    Shortcut { sequence: "T"; enabled: !win.busy; onActivated: backend.toggleAppearance(theme.light) }
    Shortcut { sequence: "Shift+T"; enabled: !win.busy; onActivated: backend.resetAppearanceToAuto() }
    Shortcut { sequence: "R"; enabled: !win.busy; onActivated: backend.retryConnection() }
    Shortcut { sequence: "Delete"; enabled: !win.busy; onActivated: backend.removeSymbol(backend.selectedSymbol) }
    Shortcut { sequence: "Q"; enabled: !win.busy; onActivated: Qt.quit() }

    // A word to pick, underlined while it is on.
    component Pick: Label {
        id: pick
        required property bool chosen
        signal picked()
        color: chosen ? win.ink : win.faint
        bottomPadding: 4
        Accessible.role: Accessible.Button
        Accessible.checked: chosen
        Accessible.onPressAction: picked()

        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: 1
            color: win.accentInk
            visible: pick.chosen
        }
        TapHandler { margin: 5; onTapped: pick.picked() }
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
                objectName: "sidebar"
                visible: win.sidebar
                Layout.preferredWidth: 244
                Layout.fillHeight: true

                Rectangle {
                    id: searchButton
                    objectName: "searchButton"
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    height: theme.textSize + 20
                    radius: Math.min(4, theme.radius)
                    color: Qt.alpha(win.ink, searchHover.hovered ? 0.1 : 0.05)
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
                visible: win.sidebar
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.line
            }

            // The selected security.
            ColumnLayout {
                id: detail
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
                    Row {
                        objectName: "periods"
                        spacing: 13
                        Repeater {
                            model: [qsTr("Intraday"), "5m", "15m", "60m", qsTr("Day"), qsTr("Week"), qsTr("Month")]
                            delegate: Pick {
                                required property int index
                                required property string modelData
                                text: modelData
                                chosen: index === backend.chartPeriod
                                onPicked: backend.setChartPeriod(index)
                            }
                        }
                        Pick {
                            objectName: "logScale"
                            // The intraday chart has no use for it.
                            opacity: backend.chartPeriod > 0 ? 1 : 0.5
                            text: "Log"
                            chosen: win.logScale && backend.chartPeriod > 0
                            onPicked: win.logScale = !win.logScale
                        }
                        Pick {
                            id: appearance
                            objectName: "appearance"
                            // What it switches to.
                            text: win.isLight ? qsTr("Dark") : qsTr("Light")
                            chosen: false
                            onPicked: backend.toggleAppearance(theme.light)
                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                margin: 5
                                onTapped: backend.resetAppearanceToAuto()
                            }
                            HoverHandler { id: appearanceHover }

                            // Material's own colors can't be read with a custom window color.
                            ToolTip {
                                id: appearanceTip
                                visible: appearanceHover.hovered
                                delay: 600
                                text: qsTr("Click to switch, right-click to follow the system")
                                y: appearance.height + 6
                                padding: 8
                                background: Rectangle {
                                    color: win.paper
                                    border.color: win.line
                                    radius: Math.min(4, theme.radius)
                                }
                                contentItem: Label { text: appearanceTip.text; color: win.ink }
                            }
                        }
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
                    // Nothing to say while quotes come in.
                    Label {
                        objectName: "status"
                        visible: !win.flowing
                        // The banner has the long version.
                        text: win.connected ? qsTr("Not live")
                            : backend.connectionState === 1 ? backend.statusMessage : qsTr("Offline")
                        color: win.faint
                    }
                }

                // What is wrong, and what to do about it.
                Rectangle {
                    objectName: "banner"
                    Layout.fillWidth: true
                    visible: backend.connectionState >= 3 || backend.errorMessage !== ""
                    implicitHeight: problem.implicitHeight + 20
                    color: Qt.alpha(win.ink, 0.05)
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
                        const found = hover.hovered && !drag.active ? chart.inspectAt(hover.point.position.x) : { valid: false }
                        // Most moves stay on the same candle, and rebuild nothing.
                        if (JSON.stringify(found) !== JSON.stringify(cursor))
                            cursor = found
                    }

                    // Starts and ends on whole pixels of the screen, for which
                    // it gives up less than one step of the grid on each side.
                    readonly property int grid: win.pixelGrid(chart.pixelRatio)
                    readonly property real originX: detail.x + x
                    readonly property real originY: detail.y + y

                    // Registered from C++, where qmllint can't see it.
                    // qmllint disable import unresolved-type
                    CandleChartItem {
                        id: chart
                        objectName: "chart"
                        x: Math.ceil(chartArea.originX / chartArea.grid) * chartArea.grid - chartArea.originX
                        y: Math.ceil(chartArea.originY / chartArea.grid) * chartArea.grid - chartArea.originY
                        width: Math.floor((chartArea.width - x) / chartArea.grid) * chartArea.grid
                        height: Math.floor((chartArea.height - y) / chartArea.grid) * chartArea.grid
                        backend: win.source
                        logScale: win.logScale
                        backgroundColor: win.paper
                        foregroundColor: win.ink
                        mutedColor: win.faint
                        upColor: win.isLight ? "#2F2F2F" : "#B5B5B5"
                        downColor: win.isLight ? "#2F2F2F" : "#28579C"
                        hollowRises: win.isLight
                        accentColor: theme.accent
                        accentForegroundColor: theme.accentForeground
                        cornerRadius: Math.min(4, theme.radius)
                        fontFamily: win.font.family
                        labelPixelSize: theme.textSize - 1
                        onDataChanged: chartArea.inspect()

                        HoverHandler {
                            id: hover
                            onPointChanged: chartArea.inspect()
                            onHoveredChanged: chartArea.inspect()
                        }
                        WheelHandler {
                            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                            onWheel: event => chart.zoomAt(event.x, event.angleDelta.y / 120)
                        }
                        DragHandler {
                            id: drag
                            enabled: backend.chartPeriod > 0
                            target: null
                            yAxis.enabled: false
                            property real moved: 0
                            onActiveChanged: { moved = 0; chartArea.inspect() }
                            onActiveTranslationChanged: {
                                chart.pan(activeTranslation.x - moved)
                                moved = activeTranslation.x
                            }
                        }
                        TapHandler { onDoubleTapped: chart.resetView() }
                    }
                    // qmllint enable import unresolved-type
                    Connections {
                        target: translator
                        function onChanged() { chart.update() }
                    }

                    // The crosshair is its own items, so it never repaints the chart.
                    Rectangle {
                        objectName: "crosshair"
                        visible: chartArea.cursor.valid
                        x: visible ? chart.x + Math.floor(chartArea.cursor.snapX * chart.pixelRatio) / chart.pixelRatio : 0
                        y: chart.y
                        width: 1 / chart.pixelRatio
                        height: visible ? chart.height - theme.textSize - 8 : 0
                        color: Qt.alpha(win.ink, 0.45)
                    }
                    Rectangle {
                        visible: chartArea.cursor.valid
                        x: chart.x
                        y: visible ? chart.y + Math.floor(chartArea.cursor.snapY * chart.pixelRatio) / chart.pixelRatio : 0
                        width: visible ? chartArea.cursor.plotRight : 0
                        height: 1 / chart.pixelRatio
                        color: Qt.alpha(win.ink, 0.45)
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
                            if (chart.period > 0)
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
                        color: Qt.alpha(win.paper, 0.92)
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
                                        color: entry.modelData[2] ?? win.ink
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
        paper: win.paper
        ink: win.ink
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
            color: win.paper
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
                    { keys: "Space", action: qsTr("Switch between intraday and candles") },
                    { keys: "1 – 7", action: qsTr("Intraday, 5m, 15m, 60m, day, week, month") },
                    { keys: "L", action: qsTr("Logarithmic price axis") },
                    { keys: "0", action: qsTr("Back to the latest candles") },
                    { keys: "[", action: qsTr("Show or hide the watchlist") },
                    { keys: "Alt+↑  Alt+↓", action: qsTr("Move the symbol up or down") },
                    { keys: "Delete", action: qsTr("Remove the symbol from the list") },
                    { keys: "T", action: qsTr("Switch between light and dark") },
                    { keys: "Shift+T", action: qsTr("Follow the system's light or dark") },
                    { keys: "R", action: qsTr("Connect again") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    id: shortcutRow
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: theme.textSize * 8
                        text: shortcutRow.modelData.keys
                        color: win.accentInk
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label { text: shortcutRow.modelData.action }
                }
            }

            // What the account gets in real time, in Longbridge's words.
            Label {
                Layout.topMargin: 12
                visible: backend.quotePackages.length > 0
                text: qsTr("Realtime quotes")
                color: win.faint
                font.bold: true
                horizontalAlignment: Text.AlignLeft
            }
            Label {
                objectName: "quotePackages"
                Layout.fillWidth: true
                Layout.preferredWidth: theme.textSize * 32
                visible: backend.quotePackages.length > 0
                text: backend.quotePackages.join("\n")
                textFormat: Text.PlainText
                color: win.faint
                wrapMode: Text.Wrap
                lineHeight: 1.25
                horizontalAlignment: Text.AlignLeft
            }
        }
    }
}
