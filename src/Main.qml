import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Shapes as Shapes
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
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft // qmllint disable missing-property
    // Fading the foreground, unlike a theme's muted color, is sure to read on
    // both light and dark backgrounds.
    readonly property color faint: Qt.alpha(win.ink, 0.75)
    readonly property color line: Qt.alpha(win.ink, 0.12)
    readonly property color highlight: Qt.alpha(win.ink, 0.12)
    // What the indicators pick from by number.
    readonly property var chartPalette: isLight ? ["#C27D1A", "#2B7BB9", "#934B93", "#767E8A", "#2D8659", "#C25934"]
                                                : ["#E2B76A", "#7AB8D9", "#C48EC4", "#8E97A4", "#7BBF9A", "#D98A6C"]
    // A binding `backend: backend` on the chart would refer to itself.
    readonly property QtObject source: backend
    readonly property bool connected: backend.connectionState === 2
    // Being connected isn't the same as this symbol being live.
    readonly property bool flowing: connected && (backend.selectedSubscribed || !backend.selectedHasQuote)
    property bool sidebar: true
    property bool logScale: false

    readonly property var periods: [qsTr("Intraday"), "5m", "15m", "60m", qsTr("Day"), qsTr("Week"), qsTr("Month")]

    // Drawing on the candles: one of these tools, or "" for just looking.
    readonly property var tools: [
        { tool: "trend", name: qsTr("Trendline"), keys: "Alt+T", icon: "M5.2 12.8L12.8 5.2M2 14A2 2 0 1 0 6 14A2 2 0 1 0 2 14M12 4A2 2 0 1 0 16 4A2 2 0 1 0 12 4" },
        { tool: "ray", name: qsTr("Ray"), keys: "", icon: "M5.2 12.8L16.5 1.5M2 14A2 2 0 1 0 6 14A2 2 0 1 0 2 14" },
        { tool: "hline", name: qsTr("Horizontal line"), keys: "Alt+H", icon: "M1 9H7M11 9H17M7 9A2 2 0 1 0 11 9A2 2 0 1 0 7 9" },
        { tool: "vline", name: qsTr("Vertical line"), keys: "", icon: "M9 1V7M9 11V17M7 9A2 2 0 1 0 11 9A2 2 0 1 0 7 9" },
        { tool: "channel", name: qsTr("Parallel channel"), keys: "Alt+C", icon: "M2 10L12 2M6 16L16 8", apart: true },
        { tool: "rect", name: qsTr("Rectangle"), keys: "Alt+B", icon: "M3 4.5H15V13.5H3Z" },
        { tool: "fib", name: qsTr("Fibonacci retracement"), keys: "Alt+F", icon: "M2 3H16M2 8H16M2 11H16M2 15H16" }
    ]
    property string drawTool: ""
    property var drawAnchor: null // The first point of what takes more than one,
    property var drawEnd: null // and the second of a channel.
    property bool keepTool: false
    property bool hideDrawings: false
    // Ctrl is for the opposite of what the magnet is set to.
    function snaps(modifiers) { return ((modifiers & Qt.ControlModifier) !== 0) !== backend.drawingMagnet }
    property int selectedDrawing: -1 // The index the backend gives it.
    readonly property var picked: backend.currentDrawings.find(d => d.index === selectedDrawing) ?? null
    // The selected drawing as it is being dragged, or the copy a drag makes of
    // it, with `copy` set. Saved on release.
    property var dragged: null
    // What was measured last, from {time1, price1} to {time2, price2}. Never saved.
    property var measured: null
    function cancelDrawing() {
        dragged = null // First, or the drag would be saved as it ends.
        drawTool = ""
        drawAnchor = null
        drawEnd = null
        selectedDrawing = -1
    }
    function pickTool(tool) {
        const next = drawTool === tool ? "" : tool
        cancelDrawing()
        measured = null
        hideDrawings = false
        drawTool = next
    }
    function deleteDrawing() {
        const index = selectedDrawing
        cancelDrawing()
        backend.removeDrawing(index)
    }
    Connections {
        target: backend
        function onSelectedSymbolChanged() { win.measured = null; win.cancelDrawing() }
        function onChartPeriodChanged() { win.measured = null; win.cancelDrawing() }
        function onAdjustTypeChanged() { win.measured = null; win.cancelDrawing() }
    }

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

    // The shortcuts are off while a popup is up, and letters and digits are for
    // the search, so none of them is a shortcut by itself.
    readonly property bool busy: search.visible || help.visible || indicatorsPopup.visible || chartMenu.visible
    onBusyChanged: if (!busy) content.forceActiveFocus()
    readonly property bool charting: !busy && backend.chartPeriod > 0
    Shortcut { sequence: "/"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "Ctrl+K"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "?"; enabled: !win.busy || help.visible; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Up"; enabled: !win.busy; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "Down"; enabled: !win.busy; onActivated: backend.selectNext() }
    Shortcut { sequence: "Space"; enabled: !win.busy; onActivated: backend.toggleIntraday() }
    Shortcut { sequence: "Alt+Up"; enabled: !win.busy; onActivated: win.move(-1) }
    Shortcut { sequence: "Alt+Down"; enabled: !win.busy; onActivated: win.move(1) }
    Shortcut { sequence: "Alt+Backspace"; autoRepeat: false; enabled: !win.busy; onActivated: backend.removeSymbol(backend.selectedSymbol) }
    Shortcut { sequence: "["; enabled: !win.busy; onActivated: win.sidebar = !win.sidebar }
    Shortcut { sequence: "]"; enabled: !win.busy; onActivated: backend.toggleShowDrawingTools() }
    Shortcut { sequence: "Alt+1"; enabled: !win.busy; onActivated: backend.setChartPeriod(0) }
    Shortcut { sequence: "Alt+2"; enabled: !win.busy; onActivated: backend.setChartPeriod(1) }
    Shortcut { sequence: "Alt+3"; enabled: !win.busy; onActivated: backend.setChartPeriod(2) }
    Shortcut { sequence: "Alt+4"; enabled: !win.busy; onActivated: backend.setChartPeriod(3) }
    Shortcut { sequence: "Alt+5"; enabled: !win.busy; onActivated: backend.setChartPeriod(4) }
    Shortcut { sequence: "Alt+6"; enabled: !win.busy; onActivated: backend.setChartPeriod(5) }
    Shortcut { sequence: "Alt+7"; enabled: !win.busy; onActivated: backend.setChartPeriod(6) }
    Shortcut { sequence: "Alt+L"; enabled: !win.busy; onActivated: win.logScale = !win.logScale }
    Shortcut { sequence: "Alt+R"; enabled: !win.busy; onActivated: chart.resetView() }
    Shortcut { sequence: "Alt+V"; enabled: !win.busy; onActivated: backend.toggleShowVolume() }
    Shortcut { sequence: "Alt+O"; enabled: !win.busy; onActivated: backend.toggleShowOhlc() }
    Shortcut { sequence: "Alt+D"; enabled: !win.busy; onActivated: backend.toggleAppearance(theme.light) }
    Shortcut { sequence: "Shift+Alt+D"; enabled: !win.busy; onActivated: backend.resetAppearanceToAuto() }
    Shortcut { sequence: "Alt+I"; enabled: win.charting; onActivated: indicatorsPopup.open() }
    Shortcut { sequence: "Alt+M"; enabled: win.charting; onActivated: backend.indicators.toggle("ma") }
    Shortcut { sequence: "Alt+H"; enabled: win.charting; onActivated: win.pickTool("hline") }
    Shortcut { sequence: "Alt+T"; enabled: win.charting; onActivated: win.pickTool("trend") }
    Shortcut { sequence: "Alt+B"; enabled: win.charting; onActivated: win.pickTool("rect") }
    Shortcut { sequence: "Alt+C"; enabled: win.charting; onActivated: win.pickTool("channel") }
    Shortcut { sequence: "Alt+F"; enabled: win.charting; onActivated: win.pickTool("fib") }
    Shortcut {
        sequence: "Esc"
        enabled: !win.busy && (win.measured !== null || win.drawTool !== "" || win.selectedDrawing >= 0)
        onActivated: win.measured !== null ? win.measured = null : win.cancelDrawing()
    }
    Shortcut { sequences: ["Delete", "Backspace"]; autoRepeat: false; enabled: !win.busy && win.selectedDrawing >= 0; onActivated: win.deleteDrawing() }
    Shortcut {
        sequence: "Ctrl+Z"
        enabled: win.charting && chartArea.still && backend.canUndoDrawing
        onActivated: { win.cancelDrawing(); backend.undoDrawing() }
    }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.busy; onActivated: backend.retryConnection() }
    Shortcut { sequence: "Ctrl+Q"; enabled: !win.busy; onActivated: Qt.quit() }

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
        // Its own from the press on, or what is under it would be told as well.
        TapHandler { margin: 5; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: pick.picked() }
    }

    // Material's own colors can't be read with a custom window color.
    component Tip: ToolTip {
        id: tip
        delay: 600
        y: parent.height + 6
        padding: 8
        background: Rectangle {
            color: win.paper
            border.color: win.line
            radius: Math.min(4, theme.radius)
        }
        contentItem: Label { text: tip.text; color: win.ink }
    }

    // From (x1, y1) to (endX, endY) of what the chart's map functions answer.
    component Stroke: Rectangle {
        required property var at
        visible: at.valid
        x: at.valid ? at.x1 : 0
        y: at.valid ? at.y1 : 0
        width: at.valid ? Math.hypot(at.endX - at.x1, at.endY - at.y1) : 0
        height: 1
        transformOrigin: Item.TopLeft
        rotation: at.valid ? Math.atan2(at.endY - at.y1, at.endX - at.x1) * 180 / Math.PI : 0
        antialiasing: rotation !== 0
    }

    // One of the crosshair's two, along its longer side and as thick as the other.
    // It only ever moves, so its path stays as it is.
    component DashedLine: Shapes.Shape {
        id: dashed
        readonly property bool flat: width > height
        Shapes.ShapePath {
            strokeColor: Qt.alpha(win.ink, 0.45)
            strokeWidth: Math.min(dashed.width, dashed.height)
            strokeStyle: Shapes.ShapePath.DashLine
            dashPattern: [4, 4]
            capStyle: Shapes.ShapePath.FlatCap
            fillColor: "transparent"
            startX: dashed.flat ? 0 : dashed.width / 2
            startY: dashed.flat ? dashed.height / 2 : 0
            PathLine {
                x: dashed.flat ? dashed.width : dashed.width / 2
                y: dashed.flat ? dashed.height / 2 : dashed.height
            }
        }
    }

    // A drawing, or one in the making, at what overlay.place() answers.
    component Shape: Item {
        id: shape
        required property var at
        property color tone: win.accentInk
        readonly property string kind: at.valid ? at.kind : ""
        Stroke {
            at: ["hline", "trend", "channel"].includes(shape.kind) ? shape.at : { valid: false }
            color: shape.tone
            height: shape.kind === "hline" ? 1 / chart.pixelRatio : 1 // qmllint disable unresolved-type
        }
        Rectangle {
            visible: shape.kind === "vline"
            x: visible ? Math.floor(shape.at.x1 * chart.pixelRatio) / chart.pixelRatio : 0 // qmllint disable unresolved-type
            width: 1 / chart.pixelRatio // qmllint disable unresolved-type
            height: overlay.plot.height
            color: shape.tone
        }
        Loader {
            active: shape.kind === "channel"
            sourceComponent: Item {
                readonly property var at: shape.kind === "channel" ? shape.at : { x1: 0, y1: 0, endX: 0, endY: 0, other: { valid: false, y1: 0, endY: 0 } }
                Shapes.Shape {
                    Shapes.ShapePath {
                        strokeColor: "transparent"
                        fillColor: Qt.alpha(shape.tone, 0.08)
                        startX: at.x1
                        startY: at.y1
                        PathLine { x: at.endX; y: at.endY }
                        PathLine { x: at.endX; y: at.other.endY }
                        PathLine { x: at.x1; y: at.other.y1 }
                    }
                }
                Stroke { at: parent.at.other; color: shape.tone }
            }
        }
        Loader {
            active: shape.kind === "fib"
            sourceComponent: Item {
                Stroke { at: shape.at; color: Qt.alpha(shape.tone, shape.tone.a * 0.4) }
                Repeater {
                    model: 7
                    delegate: Rectangle {
                        required property int index
                        readonly property var level: shape.at.levels?.[index] ?? { ratio: 0, price: 0, y: 0, named: false }
                        x: shape.at.x1 ?? 0
                        y: Math.floor(level.y * chart.pixelRatio) / chart.pixelRatio // qmllint disable unresolved-type
                        width: Math.max(0, (shape.at.reach ?? 0) - x)
                        height: 1 / chart.pixelRatio // qmllint disable unresolved-type
                        color: shape.tone
                        Label {
                            visible: parent.level.named
                            anchors { right: parent.right; bottom: parent.top; rightMargin: 4 }
                            text: parent.level.ratio + "  " + win.number(parent.level.price, chart.priceDecimals) // qmllint disable unresolved-type
                            color: shape.tone
                            font.pixelSize: theme.textSize - 2
                            font.features: ({ "tnum": 1 })
                        }
                    }
                }
            }
        }
        Rectangle {
            visible: shape.kind === "rect"
            x: visible ? Math.min(shape.at.x1, shape.at.x2) : 0
            y: visible ? Math.min(shape.at.y1, shape.at.y2) : 0
            width: visible ? Math.abs(shape.at.x2 - shape.at.x1) : 0
            height: visible ? Math.abs(shape.at.y2 - shape.at.y1) : 0
            color: Qt.alpha(shape.tone, 0.08)
            border.color: shape.tone
        }
    }

    // A price on the right axis or a time on the bottom one, as wide or high as
    // the chart's own there. Hidden where its place is out of sight.
    component AxisTag: Rectangle {
        property bool shown: true
        property alias text: tagText.text
        property color tone: win.ink
        property bool filled: true
        color: filled ? tone : win.paper
        border.color: tone
        radius: Math.min(4, theme.radius)
        Label {
            id: tagText
            anchors.centerIn: parent
            color: parent.filled ? win.paper : parent.tone
            font.pixelSize: theme.textSize - 1
            font.features: ({ "tnum": 1 })
        }
        implicitWidth: tagText.implicitWidth + 10
        implicitHeight: tagText.implicitHeight + 4
    }
    // With another tag beside it, both make room for each other.
    component PriceTag: AxisTag {
        property real lineY: 0
        property real otherY: lineY
        readonly property real nearest: (lineY + otherY) / 2 + (lineY < otherY ? -1 : 1) * (height + 1) / 2
        visible: shown && lineY >= overlay.plot.top && lineY <= overlay.plot.bottom
        x: overlay.plot.right + 4
        y: Math.round((lineY === otherY ? lineY : lineY < otherY ? Math.min(lineY, nearest) : Math.max(lineY, nearest)) - height / 2)
        width: overlay.width - overlay.plot.right - 6
    }
    component TimeTag: AxisTag {
        property real lineX: 0
        property real otherX: lineX
        readonly property real nearest: (lineX + otherX) / 2 + (lineX < otherX ? -1 : 1) * (width + 1) / 2
        readonly property real center: lineX === otherX ? lineX : lineX < otherX ? Math.min(lineX, nearest) : Math.max(lineX, nearest)
        visible: shown && lineX >= overlay.plot.left && lineX <= overlay.plot.right
        x: Math.round(Math.max(overlay.plot.left, Math.min(overlay.plot.right - width, center - width / 2)))
        y: overlay.plot.bottom + Math.round((overlay.height - overlay.plot.bottom - height) / 2)
    }

    component Dot: Rectangle {
        width: 8
        height: 8
        radius: 4
        color: win.accentInk
    }

    Item {
        id: content
        objectName: "content"
        anchors.fill: parent
        focus: true
        // Typing is searching, or picking a period.
        Keys.onPressed: event => {
            if (win.busy || event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier) || !/^[A-Za-z0-9]$/.test(event.text))
                return
            search.openWith(event.text)
            event.accepted = true
        }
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

            ToolRail {
                objectName: "toolRail"
                visible: backend.showDrawingTools
                // It stays for the day's chart, or that would jump sideways.
                enabled: backend.chartPeriod > 0
                Layout.preferredWidth: implicitWidth
                Layout.fillHeight: true
                rightToLeft: win.rightToLeft
                ink: win.ink
                faint: win.faint
                paper: win.paper
                line: win.line
                accentInk: win.accentInk
                tools: win.tools
                tool: win.drawTool
                magnet: backend.drawingMagnet
                staying: win.keepTool
                hiding: win.hideDrawings
                clearable: backend.currentDrawings.length > 0
                onPicked: tool => win.pickTool(tool)
                onMagnetToggled: backend.toggleDrawingMagnet()
                onStayingToggled: win.keepTool = !win.keepTool
                onHidingToggled: { win.cancelDrawing(); win.hideDrawings = !win.hideDrawings }
                onCleared: { win.cancelDrawing(); backend.clearDrawings() }
            }

            // The selected security.
            ColumnLayout {
                id: detail
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.fillHeight: true
                Layout.margins: 10
                Layout.bottomMargin: 8
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    // In a narrow window its end is cut off, rather than the
                    // price axis with everything else pushed out.
                    Layout.minimumWidth: 0
                    clip: implicitWidth > width
                    spacing: 10

                    Label {
                        id: selectedName
                        objectName: "selectedName"
                        // Takes what it needs and gives way first; the extended
                        // hours' quote takes the rest.
                        Layout.fillWidth: true
                        Layout.maximumWidth: Math.ceil(implicitWidth)
                        text: backend.selectedName === backend.selectedSymbol ? win.code(backend.selectedSymbol) : backend.selectedName
                        Layout.alignment: Qt.AlignBaseline
                        font.pixelSize: theme.textSize + 1
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        Layout.alignment: Qt.AlignBaseline
                        text: backend.selectedSymbol
                        color: win.faint
                        font.pixelSize: theme.textSize + 1
                    }
                    Label {
                        Layout.alignment: Qt.AlignBaseline
                        objectName: "selectedPrice"
                        text: backend.selectedHasQuote ? win.number(backend.selectedPrice, backend.selectedPriceDecimals) : "—"
                        font.pixelSize: theme.textSize + 1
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
                        font.pixelSize: theme.textSize + 1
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
                        Layout.alignment: Qt.AlignBaseline
                        objectName: "status"
                        visible: !win.flowing
                        // The banner has the long version.
                        text: win.connected ? qsTr("Not live")
                            : backend.connectionState === 1 ? backend.statusMessage : qsTr("Offline")
                        color: win.faint
                    }
                    Pick {
                        objectName: "logScale"
                        Layout.alignment: Qt.AlignBaseline
                        // The intraday chart has no use for it.
                        opacity: backend.chartPeriod > 0 ? 1 : 0.5
                        text: "Log"
                        chosen: win.logScale && backend.chartPeriod > 0
                        onPicked: win.logScale = !win.logScale
                    }
                    Pick {
                        objectName: "appearance"
                        Layout.alignment: Qt.AlignBaseline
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

                        Tip {
                            visible: appearanceHover.hovered
                            text: qsTr("Click to switch, right-click to follow the system")
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: false // Or the spacer in it would share the chart's room.
                    Layout.minimumWidth: 0
                    clip: implicitWidth > width
                    spacing: 10

                    Row {
                        objectName: "periods"
                        spacing: 10
                        Repeater {
                            model: win.periods
                            delegate: Pick {
                                required property int index
                                required property string modelData
                                text: modelData
                                chosen: index === backend.chartPeriod
                                onPicked: backend.setChartPeriod(index)
                            }
                        }
                    }
                    Item { Layout.fillWidth: true }
                    // What can be done with the selected drawing, and the indicators.
                    Row {
                        layoutDirection: Qt.RightToLeft
                        objectName: "tools"
                        visible: backend.chartPeriod > 0
                        spacing: 10

                        Pick {
                            objectName: "indicatorsPick"
                            text: "fx"
                            Accessible.name: qsTr("Indicators")
                            chosen: backend.indicators.anyEnabled || indicatorsPopup.visible
                            onPicked: indicatorsPopup.open()
                            HoverHandler { id: indicatorsHover }
                            Tip { visible: indicatorsHover.hovered; text: qsTr("Indicators") + "  Alt+I" }
                        }
                        Pick {
                            objectName: "deletePick"
                            visible: win.picked !== null
                            text: "×"
                            Accessible.name: qsTr("Delete selected drawing")
                            chosen: false
                            onPicked: win.deleteDrawing()
                            HoverHandler { id: deleteHover }
                            Tip { visible: deleteHover.hovered; text: qsTr("Delete selected drawing") + "  Delete" }
                        }
                        Pick {
                            objectName: "extendPick"
                            visible: ["trend", "channel", "fib"].includes(win.picked?.kind)
                            text: qsTr("Extend")
                            chosen: win.picked?.extendRight ?? false
                            onPicked: backend.toggleDrawingExtend(win.selectedDrawing)
                            HoverHandler { id: rayHover }
                            Tip { visible: rayHover.hovered; text: qsTr("Go on to the right edge") }
                        }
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
                    function sameCursor(a, b) {
                        if (!a.valid || !b.valid)
                            return a.valid === b.valid
                        if (a.index !== b.index || a.timestamp !== b.timestamp || a.timeText !== b.timeText
                                || a.open !== b.open || a.high !== b.high || a.low !== b.low || a.close !== b.close
                                || a.volume !== b.volume || a.turnover !== b.turnover || a.avgPrice !== b.avgPrice
                                || a.snapX !== b.snapX || a.snapY !== b.snapY || a.plotRight !== b.plotRight || a.plotBottom !== b.plotBottom
                                || a.hasChange !== b.hasChange || a.changePercent !== b.changePercent)
                            return false
                        const mine = a.indicatorValues
                        const other = b.indicatorValues
                        if (mine?.length !== other?.length)
                            return false
                        for (let i = 0; i < (mine?.length ?? 0); ++i)
                            if (mine[i] !== other[i])
                                return false
                        return true
                    }
                    // The pointer. The hover handler loses sight of it during a pan and for
                    // a moment after, so it is where the last of the two saw it move, which
                    // may be outside the chart.
                    readonly property bool over: drag.active || hover.hovered && chart.contains(at)
                    property point at
                    onOverChanged: inspect()
                    onAtChanged: inspect()
                    function inspect() {
                        const found = over ? chart.inspectAt(at.x) : { valid: false }
                        // Most moves stay on the same candle, and rebuild nothing.
                        if (!sameCursor(found, cursor))
                            cursor = found
                    }
                    // Not while something is being dragged.
                    readonly property bool still: !drag.active && !measure.active && !axisDrag.active && !timeAxisDrag.active && win.dragged === null
                    // The very place of the pointer, or while drawing where a click would
                    // put a point: with Ctrl on the candle's nearest price.
                    readonly property var aim: {
                        void chart.layoutRevision
                        return over ? chart.pointAt(at.x, at.y, win.drawTool !== "" && win.snaps(hover.point.modifiers)) : { valid: false }
                    }
                    // Of the drags only a pan keeps the crosshair, and drawing always has it.
                    readonly property bool aiming: (still || drag.active) && over && (backend.showCrosshair || win.drawTool !== "") && (aim.inPlot ?? false)
                    // Under the pointer, or else of the last visible candle.
                    readonly property var read: {
                        void chart.layoutRevision
                        return cursor.valid ? cursor : chart.inspectAt(chart.width)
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
                        showVolume: backend.showVolume
                        showLastPriceLine: backend.showLastPriceLine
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
                        palette: win.chartPalette
                        onDataChanged: chartArea.inspect()

                        HoverHandler {
                            id: hover
                            onPointChanged: if (!drag.active) chartArea.at = point.position
                        }
                        WheelHandler {
                            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                            onWheel: event => chart.zoomAt(event.x, event.angleDelta.y / 120)
                        }
                        DragHandler {
                            id: drag
                            enabled: backend.chartPeriod > 0 && win.drawTool === "" && win.dragged === null
                            target: null
                            // Once it is on its way, no key ends it.
                            acceptedModifiers: active ? Qt.KeyboardModifierMask : Qt.NoModifier
                            yAxis.enabled: !chart.autoScale
                            property point moved
                            onActiveChanged: {
                                moved = Qt.point(0, 0)
                                if (active)
                                    chartArea.at = centroid.position
                            }
                            onCentroidChanged: if (active) chartArea.at = centroid.position
                            onActiveTranslationChanged: {
                                chart.pan(activeTranslation.x - moved.x, activeTranslation.y - moved.y)
                                moved = Qt.point(activeTranslation.x, activeTranslation.y)
                            }
                        }
                        DragHandler {
                            id: measure
                            enabled: backend.chartPeriod > 0 && win.drawTool === "" && win.dragged === null
                            target: null
                            acceptedModifiers: active ? Qt.KeyboardModifierMask : Qt.ShiftModifier
                            onActiveChanged: if (active) overlay.measure(centroid)
                            onActiveTranslationChanged: if (active) overlay.measure(centroid)
                        }
                        TapHandler {
                            enabled: win.drawTool === ""
                            onTapped: eventPoint => overlay.select(eventPoint.position)
                            onDoubleTapped: chart.resetView()
                        }
                        TapHandler {
                            // While drawing it gives that up instead.
                            enabled: win.drawTool === ""
                            acceptedButtons: Qt.RightButton
                            onTapped: eventPoint => chartMenu.popup(chart, eventPoint.position)
                        }
                    }
                    // qmllint enable import unresolved-type
                    Connections {
                        target: translator
                        function onChanged() { chart.update() }
                    }

                    Label {
                        objectName: "watermark"
                        visible: backend.showWatermark && !chart.empty
                        x: chart.x + 16
                        y: chart.y
                        width: overlay.plot.width - 32
                        height: overlay.plot.height
                        text: selectedName.text + ", " + win.periods[backend.chartPeriod]
                        textFormat: Text.PlainText
                        color: Qt.alpha(win.ink, 0.06)
                        font.pixelSize: 72
                        fontSizeMode: Text.HorizontalFit
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    // The crosshair is its own items, so it never repaints the chart.
                    DashedLine {
                        objectName: "crosshair"
                        visible: chartArea.cursor.valid && chartArea.aiming
                        x: visible ? chart.x + Math.floor(chartArea.cursor.snapX * chart.pixelRatio) / chart.pixelRatio : 0
                        y: chart.y
                        width: 1 / chart.pixelRatio
                        height: overlay.plot.height
                    }
                    DashedLine {
                        objectName: "cursorLine"
                        visible: chartArea.aiming
                        x: chart.x
                        y: visible ? chart.y + Math.floor(chartArea.aim.y * chart.pixelRatio) / chart.pixelRatio : 0
                        width: overlay.plot.width
                        height: 1 / chart.pixelRatio
                    }

                    // So are the drawings. Nothing here takes a press but the
                    // selected line's handles and, while drawing, the whole
                    // of it, so the chart below still pans, zooms and is read.
                    Item {
                        id: overlay
                        objectName: "overlay"
                        x: chart.x
                        y: chart.y
                        width: chart.width
                        height: chart.height

                        readonly property var plot: {
                            void chart.layoutRevision
                            return chart.plotGeometry()
                        }
                        readonly property var aim: chartArea.aim
                        // What a click at the pointer would make, or null.
                        readonly property var sketch: {
                            const kind = win.drawTool
                            const from = win.drawAnchor
                            if (kind === "" || !aim.valid)
                                return null
                            if (!from)
                                return chartArea.aiming && (kind === "hline" || kind === "vline") ? { kind: kind, time1: aim.timestamp, price1: aim.price } : null
                            const to = win.drawEnd ?? aim
                            const line = { kind: kind === "ray" || (kind === "channel" && !win.drawEnd) ? "trend" : kind, extendRight: kind === "ray" || kind === "fib",
                                           time1: from.timestamp, price1: from.price, time2: to.timestamp, price2: to.price, offset: 0 }
                            if (win.drawEnd)
                                line.offset = apart(line, aim)
                            return line
                        }
                        // From its first point to the second.
                        readonly property var stretch: win.drawAnchor && sketch ? Object.assign({ kind: "trend" }, range(sketch)) : { valid: false }
                        // What the axes show the reach of.
                        readonly property var marked: {
                            const line = win.measured ?? win.dragged ?? win.picked
                            return !line ? stretch : line.kind === "hline" || line.kind === "vline" ? { valid: false } : range(line)
                        }
                        // Where a dragged end has snapped to, or null.
                        property var snap: null

                        // Of anything between two points, even on one candle.
                        function range(line) {
                            void chart.layoutRevision
                            const at = chart.mapRange(line.time1, line.price1, line.time2, line.price2)
                            return at.valid ? Object.assign(at, { price1: line.price1, price2: line.price2, endX: at.x2, endY: at.y2 }) : at
                        }
                        function place(line) {
                            void chart.layoutRevision
                            if (!line)
                                return { valid: false }
                            const kind = line.kind
                            if (kind === "hline") {
                                const y = chart.mapHorizontal(line.price1).y
                                return y === undefined ? { valid: false } : { valid: true, kind: kind, x1: 0, y1: y, endX: plot.width, endY: y, strokes: [[0, y, plot.width, y]] }
                            }
                            const at = kind === "vline" ? chart.mapRange(line.time1, line.price1, line.time1, line.price1)
                                                        : chart.mapTrend(line.time1, line.price1, line.time2, line.price2)
                            if (!at.valid)
                                return at
                            at.kind = kind
                            if (kind === "vline") {
                                at.strokes = [[at.x1, 0, at.x1, plot.height]]
                                return at
                            }
                            if (kind === "rect") {
                                at.strokes = [[at.x1, at.y1, at.x2, at.y1], [at.x1, at.y2, at.x2, at.y2], [at.x1, at.y1, at.x1, at.y2], [at.x2, at.y1, at.x2, at.y2]]
                                return at
                            }
                            const end = to => { if (!line.extendRight || kind === "fib") Object.assign(to, { endX: to.x2, endY: to.y2 }) }
                            end(at)
                            at.strokes = [[at.x1, at.y1, at.endX, at.endY]]
                            if (kind === "channel") {
                                const other = chart.mapTrend(line.time1, line.price1 + line.offset, line.time2, line.price2 + line.offset)
                                if (!other.valid)
                                    return other
                                end(other)
                                at.other = other
                                at.strokes.push([other.x1, other.y1, other.endX, other.endY])
                            } else if (kind === "fib") {
                                // Back from the later end, to the earlier one.
                                const [from, to] = line.time1 < line.time2 ? [line.price1, line.price2] : [line.price2, line.price1]
                                at.reach = line.extendRight ? Math.max(at.x2, plot.width) : at.x2
                                let last = -Infinity
                                at.levels = [0, 0.236, 0.382, 0.5, 0.618, 0.786, 1].map(ratio => {
                                    const price = to + (from - to) * ratio
                                    const y = chart.mapHorizontal(price).y ?? 0
                                    const named = Math.abs(y - last) >= theme.textSize + 2 // Room for what it is.
                                    if (named)
                                        last = y
                                    at.strokes.push([at.x1, y, at.reach, y])
                                    return { ratio: ratio, price: price, y: y, named: named }
                                })
                            }
                            return at
                        }
                        // Whether a place is on one of its lines, or nearly.
                        function near(at, point) {
                            return at.valid && at.strokes.some(([x1, y1, x2, y2]) => {
                                const dx = x2 - x1
                                const dy = y2 - y1
                                const along = Math.max(0, Math.min(1, ((point.x - x1) * dx + (point.y - y1) * dy) / (dx * dx + dy * dy || 1)))
                                return Math.hypot(point.x - x1 - along * dx, point.y - y1 - along * dy) <= 6
                            })
                        }
                        // How far above the line between the two ends a point is, in price.
                        function apart(line, point) {
                            const at = chart.mapTrend(line.time1, line.price1, line.time2, line.price2)
                            if (!at.valid)
                                return 0
                            const under = chart.pointAt(point.snapX, at.y1 + (at.y2 - at.y1) * (point.snapX - at.x1) / (at.x2 - at.x1))
                            return under.valid ? point.price - under.price : 0
                        }
                        function draw(position, modifiers) {
                            const at = chart.pointAt(position.x, position.y, win.snaps(modifiers))
                            if (!at.valid || !at.inPlot)
                                return
                            const from = win.drawAnchor
                            const tool = win.drawTool
                            const point = { timestamp: at.timestamp, price: at.price }
                            if (tool === "hline" || tool === "vline") {
                                finish({ kind: tool, time1: at.timestamp, price1: at.price })
                            } else if (!from) {
                                win.drawAnchor = point
                            } else if (win.drawEnd) {
                                const line = { kind: tool, time1: from.timestamp, price1: from.price, time2: win.drawEnd.timestamp, price2: win.drawEnd.price, extendRight: false }
                                line.offset = apart(line, at)
                                if (line.offset !== 0)
                                    finish(line)
                            } else if (at.timestamp !== from.timestamp && (!["rect", "fib"].includes(tool) || at.price !== from.price)) {
                                if (tool === "channel")
                                    win.drawEnd = point
                                else
                                    finish({ kind: tool === "ray" ? "trend" : tool, time1: from.timestamp, price1: from.price, time2: at.timestamp, price2: at.price,
                                             offset: 0, extendRight: tool === "ray" || tool === "fib" })
                            }
                        }
                        function finish(line) {
                            const tool = win.drawTool
                            win.cancelDrawing()
                            add(line)
                            if (win.keepTool)
                                win.drawTool = tool
                        }
                        // The drawing at a place on the chart, or none. One handler for all
                        // of them, as a drawing's own and the chart's would both be told.
                        function select(position) {
                            if (win.measured) {
                                win.measured = null
                                return
                            }
                            if (!chart.pointAt(position.x, position.y).inPlot)
                                return
                            win.selectedDrawing = -1
                            if (win.hideDrawings)
                                return
                            // An item of the Repeater is just an Item to qmllint.
                            // qmllint disable missing-property
                            for (let i = lines.count - 1; i >= 0 && win.selectedDrawing < 0; --i) {
                                const line = lines.itemAt(i)
                                if (near(line.at, position))
                                    win.selectedDrawing = line.saved.index
                            }
                            // qmllint enable missing-property
                        }
                        // Within the plot, or what is dragged would be lost from sight.
                        function within(y) { return Math.max(plot.top, Math.min(plot.bottom - 1, y)) }
                        // From where the pointer went down to where it is.
                        function measure(centroid) {
                            const from = chart.pointAt(centroid.pressPosition.x, centroid.pressPosition.y)
                            const to = chart.pointAt(centroid.position.x, within(centroid.position.y))
                            if (from.valid && from.inPlot && to.valid)
                                win.measured = { time1: from.timestamp, price1: from.price, time2: to.timestamp, price2: to.price }
                        }
                        // Moves the first or second end of the selected drawing to the
                        // pointer, with 3 a channel's other line, or with 0 all of it as
                        // far as the pointer went.
                        function drag(line, end, centroid) {
                            if (!win.dragged)
                                return // Cancelled, with the button still down.
                            const position = chart.mapFromItem(null, centroid.scenePosition)
                            const next = Object.assign({}, win.dragged)
                            snap = null
                            if (end === 3) {
                                const to = chart.pointAt(position.x, within(position.y), win.snaps(centroid.modifiers))
                                if (!to.valid)
                                    return
                                next.offset = apart(next, to)
                            } else if (end === 0) {
                                const horizontal = line.kind === "hline"
                                const press = chart.mapFromItem(null, centroid.scenePressPosition)
                                const start = horizontal ? place(line).y1 : press.y
                                const to = horizontal ? within(start + position.y - press.y) : within(position.y)
                                const moved = chart.translateDrawing(horizontal, line.time1, line.price1, line.time2, line.price2,
                                                                     position.x - press.x, line.kind === "vline" ? 0 : to - start)
                                if (!moved.valid)
                                    return
                                Object.assign(next, moved)
                                if (win.logScale && line.offset) // Which keeps its place there as a share of the price.
                                    next.offset = line.offset * moved.price1 / line.price1
                            } else {
                                const level = (line.kind === "trend" || line.kind === "channel") && (centroid.modifiers & Qt.ShiftModifier) !== 0
                                const to = chart.pointAt(position.x, within(position.y), !level && win.snaps(centroid.modifiers))
                                if (!to.valid)
                                    return
                                next["price" + end] = level ? line["price" + (3 - end)] : to.price
                                next["time" + end] = to.timestamp
                                if (to.snapped)
                                    snap = { x: to.snapX, y: to.y }
                            }
                            if (place(next).valid) // Not with both ends on one candle.
                                win.dragged = next
                        }
                        function drop() {
                            const line = win.dragged
                            snap = null
                            if (!line)
                                return
                            if (line.copy)
                                // Once the drag is over, as one drawing more replaces the item it is on.
                                Qt.callLater(add, line)
                            else if (line.kind === "hline")
                                backend.updateHorizontalLine(line.index, line.price1)
                            else if (line.kind === "trend")
                                backend.updateTrendLine(line.index, line.time1, line.price1, line.time2, line.price2)
                            else
                                backend.updateShape(line.index, line.kind, line.time1, line.price1, line.time2, line.price2, line.offset)
                            win.dragged = null
                        }
                        function add(line) {
                            if (line.kind === "hline")
                                backend.addHorizontalLine(line.price1)
                            else if (line.kind === "trend")
                                backend.addTrendLine(line.time1, line.price1, line.time2, line.price2, line.extendRight)
                            else if (line.kind === "vline")
                                backend.addShape(line.kind, line.time1, line.price1, line.time1, line.price1)
                            else
                                backend.addShape(line.kind, line.time1, line.price1, line.time2, line.price2, line.offset, line.extendRight)
                        }

                        // What takes a drag of the selected drawing: one of its ends or
                        // a channel's other line, or with 0 its body, which Ctrl makes a
                        // copy of.
                        component Handle: DragHandler {
                            id: handle
                            required property var line
                            required property int end
                            target: null
                            onActiveChanged: {
                                if (active) {
                                    win.measured = null
                                    win.dragged = Object.assign({ copy: end === 0 && (centroid.modifiers & Qt.ControlModifier) !== 0 }, line)
                                    overlay.drag(line, end, centroid)
                                } else {
                                    overlay.drop()
                                }
                            }
                            onActiveTranslationChanged: if (active) overlay.drag(line, end, centroid)
                        }

                        Item {
                            x: overlay.plot.left
                            y: overlay.plot.top
                            width: overlay.plot.width
                            height: overlay.plot.height
                            clip: true

                            Repeater {
                                id: lines
                                // Just how many, so a drag's end doesn't replace
                                // the item it is on.
                                model: backend.currentDrawings.length
                                onCountChanged: win.cancelDrawing()
                                delegate: Item {
                                    id: drawing
                                    objectName: "drawing" + index
                                    width: overlay.plot.width
                                    height: overlay.plot.height
                                    visible: !win.hideDrawings
                                    required property int index
                                    readonly property var saved: backend.currentDrawings[index] ?? null
                                    readonly property string kind: saved?.kind ?? ""
                                    readonly property bool selected: saved !== null && saved.index === win.selectedDrawing
                                    readonly property var shown: selected && win.dragged && !win.dragged.copy ? win.dragged : saved
                                    readonly property var at: overlay.place(shown)
                                    readonly property color tone: selected ? win.accentInk : Qt.alpha(win.ink, 0.65)

                                    Shape { at: drawing.at; tone: drawing.tone }
                                    // Only its lines: what is between them is the chart's.
                                    Item {
                                        anchors.fill: parent
                                        containmentMask: QtObject {
                                            function contains(point: point) : bool { return overlay.near(drawing.at, point) }
                                        }
                                        Handle { line: drawing.saved; end: 0; enabled: drawing.selected }
                                    }
                                    Repeater {
                                        model: 3
                                        delegate: Item {
                                            id: anchor
                                            objectName: "anchor" + (index + 1)
                                            required property int index
                                            // The ends change places when one is dragged past the other.
                                            readonly property bool swapped: drawing.shown !== null && drawing.shown.time1 > drawing.shown.time2
                                            readonly property bool first: (index === 0) !== swapped
                                            // The third is in the middle of a channel's other line.
                                            readonly property var other: drawing.at.other ?? null
                                            visible: drawing.selected && drawing.at.valid && (index === 2 ? other !== null : drawing.kind !== "hline" && drawing.kind !== "vline")
                                            x: (!visible ? 0 : index === 2 ? (other.x1 + other.x2) / 2 : first ? drawing.at.x1 : drawing.at.x2) - 8
                                            y: (!visible ? 0 : index === 2 ? (other.y1 + other.y2) / 2 : first ? drawing.at.y1 : drawing.at.y2) - 8
                                            width: 16
                                            height: 16
                                            Dot { anchors.centerIn: parent }
                                            Handle { line: drawing.saved; end: anchor.index + 1; enabled: anchor.visible }
                                        }
                                    }
                                }
                            }

                            // What letting go would add,
                            Shape {
                                objectName: "copy"
                                visible: win.dragged?.copy ?? false
                                at: visible ? overlay.place(win.dragged) : { valid: false }
                                tone: Qt.alpha(win.accentInk, 0.6)
                            }
                            // and what a click would, or at least how far that is.
                            Shape {
                                objectName: "preview"
                                visible: at.valid
                                readonly property var placed: overlay.place(overlay.sketch)
                                at: placed.valid ? placed : overlay.stretch
                                tone: Qt.alpha(win.accentInk, 0.6)
                            }
                            Dot {
                                visible: overlay.stretch.valid
                                x: visible ? overlay.stretch.x1 - 4 : 0
                                y: visible ? overlay.stretch.y1 - 4 : 0
                            }
                            Rectangle {
                                objectName: "snapRing"
                                readonly property var at: overlay.snap ?? (win.drawTool !== "" && overlay.aim.snapped ? { x: overlay.aim.snapX, y: overlay.aim.y } : null)
                                visible: at !== null
                                x: at ? at.x - width / 2 : 0
                                y: at ? at.y - height / 2 : 0
                                width: 12
                                height: 12
                                radius: 6
                                color: "transparent"
                                border.color: win.accentInk
                                border.width: 1.5
                            }

                            Rectangle {
                                id: ruler
                                objectName: "ruler"
                                readonly property var at: win.measured ? overlay.range(win.measured) : { valid: false }
                                visible: at.valid
                                // On one candle there is only a height to see.
                                width: visible ? Math.max(8, Math.abs(at.x2 - at.x1)) : 0
                                height: visible ? Math.max(1, Math.abs(at.y2 - at.y1)) : 0
                                x: visible ? (at.x1 + at.x2 - width) / 2 : 0
                                y: visible ? Math.min(at.y1, at.y2) : 0
                                color: Qt.alpha(win.accentInk, 0.12)
                                border.color: Qt.alpha(win.accentInk, 0.5)
                            }
                            Rectangle {
                                visible: ruler.visible
                                // Beyond the end of the measure, or before it where there is no room.
                                readonly property bool down: visible && ruler.at.y2 > ruler.at.y1
                                x: Math.max(4, Math.min(parent.width - width - 4, ruler.x + (ruler.width - width) / 2))
                                y: Math.max(4, Math.min(parent.height - height - 4, down ? ruler.y + ruler.height + 6 : ruler.y - height - 6))
                                width: rulerText.implicitWidth + 12
                                height: rulerText.implicitHeight + 6
                                color: Qt.alpha(win.paper, 0.92)
                                border.color: win.line
                                radius: Math.min(4, theme.radius)
                                Label {
                                    id: rulerText
                                    objectName: "rulerText"
                                    anchors.centerIn: parent
                                    text: ruler.visible ? [win.signed(ruler.at.priceDiff, chart.priceDecimals) + "  " + win.percent(ruler.at.percent),
                                                           qsTr("%n candles", "", ruler.at.bars), qsTr("%n days", "", ruler.at.days)].join(" · ") : ""
                                    font.pixelSize: theme.textSize - 1
                                    font.features: ({ "tnum": 1 })
                                }
                            }
                        }

                        // On the axes: the horizontal and vertical lines, then how far what is
                        // being drawn, measured or held reaches, then the pointer.
                        Repeater {
                            model: backend.currentDrawings.length
                            delegate: Item {
                                id: lineTags
                                required property int index
                                // qmllint disable missing-property
                                readonly property var drawing: lines.count > index ? lines.itemAt(index) : null
                                readonly property string kind: drawing !== null && drawing.at.valid && !win.hideDrawings ? drawing.kind : ""
                                readonly property color tone: drawing?.tone ?? win.ink
                                readonly property bool filled: drawing?.selected ?? false
                                PriceTag {
                                    objectName: "lineTag" + lineTags.index
                                    shown: lineTags.kind === "hline"
                                    lineY: shown ? lineTags.drawing.at.y1 : 0
                                    text: shown ? win.number(lineTags.drawing.shown.price1, chart.priceDecimals) : ""
                                    tone: lineTags.tone
                                    filled: lineTags.filled
                                }
                                TimeTag {
                                    objectName: "timeTag" + lineTags.index
                                    shown: lineTags.kind === "vline"
                                    lineX: shown ? lineTags.drawing.at.x1 : 0
                                    text: shown ? lineTags.drawing.at.timeText1 : ""
                                    tone: lineTags.tone
                                    filled: lineTags.filled
                                }
                                // qmllint enable missing-property
                            }
                        }
                        Rectangle {
                            objectName: "priceSpan"
                            readonly property real from: overlay.marked.valid ? overlay.within(Math.min(overlay.marked.y1, overlay.marked.y2)) : 0
                            visible: overlay.marked.valid
                            x: overlay.plot.right
                            y: from
                            width: overlay.width - overlay.plot.right
                            height: visible ? overlay.within(Math.max(overlay.marked.y1, overlay.marked.y2)) - from : 0
                            color: Qt.alpha(win.accentInk, 0.18)
                        }
                        Rectangle {
                            objectName: "timeSpan"
                            readonly property real from: overlay.marked.valid ? Math.max(overlay.plot.left, Math.min(overlay.marked.x1, overlay.marked.x2)) : 0
                            visible: overlay.marked.valid
                            x: from
                            y: overlay.plot.bottom
                            width: visible ? Math.max(0, Math.min(overlay.plot.right, Math.max(overlay.marked.x1, overlay.marked.x2)) - from) : 0
                            height: overlay.height - overlay.plot.bottom
                            color: Qt.alpha(win.accentInk, 0.18)
                        }
                        Repeater {
                            model: 2
                            delegate: Item {
                                id: endTags
                                required property int index
                                readonly property var at: overlay.marked
                                PriceTag {
                                    shown: endTags.at.valid
                                    lineY: shown ? endTags.at["y" + (endTags.index + 1)] : 0
                                    otherY: shown ? endTags.at["y" + (2 - endTags.index)] : 0
                                    text: shown ? win.number(endTags.at["price" + (endTags.index + 1)], chart.priceDecimals) : ""
                                    tone: win.accentInk
                                }
                                TimeTag {
                                    shown: endTags.at.valid
                                    lineX: shown ? endTags.at["x" + (endTags.index + 1)] : 0
                                    otherX: shown ? endTags.at["x" + (2 - endTags.index)] : 0
                                    text: shown ? endTags.at["timeText" + (endTags.index + 1)] : ""
                                    tone: win.accentInk
                                }
                            }
                        }
                        PriceTag {
                            objectName: "cursorPriceTag"
                            shown: chartArea.aiming
                            lineY: overlay.aim.y ?? 0
                            text: shown ? win.number(overlay.aim.price, chart.priceDecimals) : ""
                        }
                        TimeTag {
                            objectName: "cursorTimeTag"
                            shown: chartArea.aiming && chartArea.cursor.valid
                            lineX: chartArea.cursor.snapX ?? 0
                            text: shown ? chartArea.cursor.timeText : ""
                        }

                        TapHandler {
                            id: drawTap
                            enabled: win.drawTool !== ""
                            // Its own from the press on, for as long as that takes.
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            longPressThreshold: 0
                            onTapped: eventPoint => overlay.draw(eventPoint.position, drawTap.point.modifiers)
                        }
                        TapHandler {
                            enabled: win.drawTool !== ""
                            acceptedButtons: Qt.RightButton
                            onTapped: win.cancelDrawing()
                        }
                    }

                    // The price axis: a drag makes it the user's own, a double click automatic again.
                    Item {
                        objectName: "priceAxis"
                        x: chart.x + overlay.plot.right
                        y: chart.y
                        width: chart.width - overlay.plot.right
                        height: overlay.plot.height
                        HoverHandler { enabled: backend.chartPeriod > 0; cursorShape: Qt.SizeVerCursor }
                        WheelHandler {
                            enabled: backend.chartPeriod > 0
                            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                            onWheel: event => chart.scalePriceAxis(-event.angleDelta.y / 120 * 28)
                        }
                        DragHandler {
                            id: axisDrag
                            enabled: backend.chartPeriod > 0
                            // Going sideways it is still the axis's, and the chart can't take it over.
                            grabPermissions: PointerHandler.CanTakeOverFromAnything
                            target: null
                            property real moved: 0
                            onActiveChanged: moved = 0
                            onActiveTranslationChanged: {
                                chart.scalePriceAxis(activeTranslation.y - moved)
                                moved = activeTranslation.y
                            }
                        }
                        TapHandler {
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onDoubleTapped: chart.resetAutoScale()
                        }
                    }

                    // The time axis: a drag to the left widens the candles, from the right
                    // edge on, and a double click gives them their usual width.
                    Item {
                        objectName: "timeAxis"
                        x: chart.x
                        y: chart.y + overlay.plot.bottom
                        width: overlay.plot.width
                        height: chart.height - overlay.plot.bottom
                        HoverHandler { enabled: backend.chartPeriod > 0; cursorShape: Qt.SizeHorCursor }
                        DragHandler {
                            id: timeAxisDrag
                            enabled: backend.chartPeriod > 0
                            grabPermissions: PointerHandler.CanTakeOverFromAnything
                            target: null
                            property real moved: 0
                            onActiveChanged: moved = 0
                            onActiveTranslationChanged: {
                                chart.zoomAt(overlay.plot.width, (moved - activeTranslation.x) / 28)
                                moved = activeTranslation.x
                            }
                        }
                        TapHandler {
                            enabled: backend.chartPeriod > 0
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onDoubleTapped: chart.resetTimeAxis()
                        }
                    }

                    // Over the candles, in the room the chart leaves above them.
                    Column {
                        x: chart.x + 6
                        y: chart.y + 4
                        width: overlay.plot.width - 12
                        spacing: 2

                        Label {
                            objectName: "drawPrompt"
                            width: parent.width
                            visible: win.drawTool !== ""
                            text: [win.tools.find(each => each.tool === win.drawTool)?.name ?? "",
                                   ...(win.drawTool === "hline" || win.drawTool === "vline" ? [] : [win.drawEnd ? qsTr("Width") : win.drawAnchor ? qsTr("Second point") : qsTr("First point")]),
                                   qsTr("Esc to cancel")].join(" · ")
                            color: win.faint
                            elide: Text.ElideRight
                        }
                        RowLayout {
                            width: parent.width
                            visible: backend.showOhlc && win.drawTool === "" && chartArea.read.valid
                            spacing: 8
                            Label {
                                objectName: "readout"
                                readonly property var at: chartArea.read
                                function describe() {
                                    const price = value => win.number(value, chart.priceDecimals)
                                    const change = at.hasChange ? [win.percent(at.changePercent)] : []
                                    const volume = qsTr("Vol") + " " + win.compact(at.volume)
                                    if (chart.period > 0)
                                        return [qsTr("O") + " " + price(at.open), qsTr("H") + " " + price(at.high), qsTr("L") + " " + price(at.low),
                                                qsTr("C") + " " + price(at.close), ...change, volume].join("  ")
                                    return [price(at.price), ...change, ...(at.avgPrice > 0 ? [qsTr("Avg") + " " + price(at.avgPrice)] : []), volume].join("  ")
                                }
                                Layout.fillWidth: true
                                Layout.maximumWidth: Math.ceil(implicitWidth)
                                text: at.valid ? describe() : ""
                                color: win.faint
                                elide: Text.ElideRight
                                font.pixelSize: theme.textSize - 1
                                font.features: ({ "tnum": 1 })
                            }
                            // Beside it, so that a narrow window doesn't cut off what the prices are.
                            Label {
                                objectName: "adjustNote"
                                visible: backend.chartPeriod > 0 && backend.adjustType === 1
                                text: qsTr("Unadjusted")
                                color: win.faint
                                font.pixelSize: theme.textSize - 1
                            }
                        }
                        // The scripts that fail, and then what the others draw. The models
                        // are just how many there are, so that a change, such as one of them
                        // being hidden, doesn't replace what is under the pointer.
                        Flow {
                            id: legend
                            objectName: "legend"
                            readonly property var values: visible ? chartArea.read.indicatorValues ?? [] : []
                            width: parent.width
                            visible: win.drawTool === "" && backend.chartPeriod > 0
                            clip: true
                            spacing: 12

                            component Opener: TapHandler {
                                required property string of
                                // Its own from the press on, or the chart would be told as well.
                                gesturePolicy: TapHandler.ReleaseWithinBounds
                                onTapped: indicatorsPopup.openExpanded(of)
                            }
                            component Hand: HoverHandler { cursorShape: Qt.PointingHandCursor }
                            Repeater {
                                model: chart.indicatorLegend.length
                                delegate: Label {
                                    id: failure
                                    required property int index
                                    readonly property var entry: chart.indicatorLegend[index] ?? ({ id: "", name: "", error: "" })
                                    objectName: "error-" + entry.id
                                    width: Math.min(implicitWidth, legend.width)
                                    visible: entry.error !== ""
                                    text: entry.name + ": " + entry.error
                                    textFormat: Text.PlainText
                                    color: win.faint
                                    elide: Text.ElideRight
                                    font.pixelSize: theme.textSize - 1
                                    Hand {}
                                    Opener { of: failure.entry.id }
                                }
                            }
                            Repeater {
                                model: chart.indicatorLegend.length
                                delegate: Flow {
                                    id: indicator
                                    required property int index
                                    readonly property var entry: chart.indicatorLegend[index] ?? ({ id: "", name: "", series: [] })
                                    // Where its values begin among those of them all.
                                    readonly property int first: chart.indicatorLegend.slice(0, index).reduce((sum, each) => sum + each.series.length, 0)
                                    // All in one line where there is room. A Flow's implicit width is
                                    // of the lines it has, and would never let it widen again.
                                    readonly property real oneLine: Array.from(children).reduce((sum, each) => each.width > 0 ? sum + each.width + spacing : sum, -spacing)
                                    width: Math.min(oneLine, legend.width)
                                    objectName: "legend-" + entry.id
                                    visible: entry.series.length > 0
                                    spacing: 8
                                    // Its name opens it, and each of its lines is hidden or shown.
                                    Label {
                                        text: indicator.entry.name
                                        textFormat: Text.PlainText
                                        color: win.faint
                                        font.pixelSize: theme.textSize - 1
                                        Accessible.role: Accessible.Button
                                        Accessible.onPressAction: indicatorsPopup.openExpanded(indicator.entry.id)
                                        Hand {}
                                        Opener { of: indicator.entry.id }
                                    }
                                    Repeater {
                                        model: indicator.entry.series.length
                                        delegate: Row {
                                            id: series
                                            required property int index
                                            readonly property var entry: indicator.entry.series[index] ?? ({ label: "", colorIndex: 0, hidden: false })
                                            readonly property var value: legend.values[indicator.first + index]
                                            function toggle() { backend.indicators.toggleSeries(indicator.entry.id, entry.label) }
                                            objectName: "series-" + indicator.entry.id + "-" + entry.label
                                            spacing: 4
                                            Accessible.role: Accessible.CheckBox
                                            Accessible.name: entry.label
                                            Accessible.checked: !entry.hidden
                                            Accessible.onPressAction: toggle()
                                            Hand {}
                                            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: series.toggle() }
                                            Label {
                                                objectName: "label"
                                                text: series.entry.label
                                                textFormat: Text.PlainText
                                                color: series.entry.hidden ? win.faint : series.entry.color ?? win.chartPalette[series.entry.colorIndex]
                                                opacity: series.entry.hidden ? 0.75 : 1
                                                font.strikeout: series.entry.hidden
                                                font.pixelSize: theme.textSize - 1
                                            }
                                            Label {
                                                objectName: "value"
                                                visible: !series.entry.hidden
                                                text: series.value === undefined ? "—" : win.number(series.value, chart.priceDecimals)
                                                color: series.value === undefined ? win.faint : win.ink
                                                font.pixelSize: theme.textSize - 1
                                                font.features: ({ "tnum": 1 })
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // The ways back, each only when there is one to go.
                    Row {
                        x: chart.x + overlay.plot.right - width - 6
                        y: chart.y + overlay.plot.bottom - height - 6
                        spacing: 6
                        component Way: Pick {
                            id: way
                            property string hint
                            chosen: false
                            leftPadding: 6
                            rightPadding: 6
                            topPadding: 2
                            bottomPadding: 2
                            Accessible.name: hint
                            background: Rectangle {
                                color: Qt.alpha(win.paper, 0.85)
                                border.color: win.line
                                radius: Math.min(4, theme.radius)
                            }
                            HoverHandler { id: wayHover }
                            Tip { visible: wayHover.hovered; text: way.hint; y: -height - 6 }
                        }
                        Way {
                            objectName: "autoScalePick"
                            visible: backend.chartPeriod > 0 && !chart.autoScale
                            text: qsTr("Auto")
                            hint: qsTr("Automatic price axis")
                            onPicked: chart.resetAutoScale()
                        }
                        Way {
                            objectName: "latestPick"
                            visible: chart.awayFromLatest
                            text: "»"
                            hint: qsTr("Back to the latest candles")
                            onPicked: chart.jumpToLatest()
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

    // What a right click on the chart offers.
    Menu {
        id: chartMenu
        objectName: "chartMenu"
        width: theme.textSize * 19
        topPadding: 4
        bottomPadding: 4
        background: Rectangle {
            color: win.paper
            border.color: win.line
            radius: Math.min(8, theme.radius)
        }

        // The sign says what is chosen, and a click sets that: a checkable item
        // would lose its own at the second click.
        component Entry: MenuItem {
            id: entry
            property bool chosen: false
            property string keys: ""
            implicitHeight: theme.textSize + 18
            topPadding: 0
            bottomPadding: 0
            leftPadding: 10
            rightPadding: 12
            indicator: null
            arrow: null
            Accessible.checked: chosen
            contentItem: RowLayout {
                spacing: 6
                opacity: entry.enabled ? 1 : 0.4
                Label {
                    Layout.preferredWidth: theme.textSize
                    text: entry.chosen ? "✓" : ""
                    color: win.accentInk
                }
                Label {
                    Layout.fillWidth: true
                    text: entry.text
                    color: win.ink
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Label {
                    text: entry.keys
                    color: win.faint
                    font.pixelSize: theme.textSize - 2
                }
            }
            background: Rectangle { color: entry.highlighted && entry.enabled ? win.highlight : "transparent" }
        }
        component Line: MenuSeparator {
            topPadding: 4
            bottomPadding: 4
            contentItem: Rectangle { implicitHeight: 1; color: win.line }
        }

        Entry {
            objectName: "adjustForwardItem"
            enabled: backend.chartPeriod > 0
            text: qsTr("Forward adjusted")
            chosen: backend.adjustType === 0
            onTriggered: backend.setAdjustType(0)
        }
        Entry {
            objectName: "adjustNoneItem"
            enabled: backend.chartPeriod > 0
            text: qsTr("Unadjusted")
            chosen: backend.adjustType === 1
            onTriggered: backend.setAdjustType(1)
        }
        Line {}
        Entry {
            objectName: "volumeMenuItem"
            text: qsTr("Show the volume")
            keys: "Alt+V"
            chosen: backend.showVolume
            onTriggered: backend.toggleShowVolume()
        }
        Entry {
            objectName: "ohlcMenuItem"
            text: qsTr("Show the candle's prices")
            keys: "Alt+O"
            chosen: backend.showOhlc
            onTriggered: backend.toggleShowOhlc()
        }
        Entry {
            objectName: "lastPriceLineMenuItem"
            enabled: backend.chartPeriod > 0
            text: qsTr("Show the last price line")
            chosen: backend.showLastPriceLine
            onTriggered: backend.toggleShowLastPriceLine()
        }
        Entry {
            objectName: "crosshairMenuItem"
            text: qsTr("Show the crosshair")
            chosen: backend.showCrosshair
            onTriggered: backend.toggleShowCrosshair()
        }
        Entry {
            objectName: "watermarkMenuItem"
            text: qsTr("Show the watermark")
            chosen: backend.showWatermark
            onTriggered: backend.toggleShowWatermark()
        }
        Entry {
            objectName: "toolsMenuItem"
            text: qsTr("Show the drawing tools")
            keys: "]"
            chosen: backend.showDrawingTools
            onTriggered: backend.toggleShowDrawingTools()
        }
        Entry {
            objectName: "logMenuItem"
            enabled: backend.chartPeriod > 0
            text: qsTr("Logarithmic price axis")
            keys: "Alt+L"
            chosen: win.logScale
            onTriggered: win.logScale = !win.logScale
        }
        Line {}
        Entry {
            objectName: "autoScaleMenuItem"
            enabled: backend.chartPeriod > 0 && !chart.autoScale
            text: qsTr("Automatic price axis")
            onTriggered: chart.resetAutoScale()
        }
        Entry {
            objectName: "resetViewMenuItem"
            enabled: backend.chartPeriod > 0
            text: qsTr("Reset the view")
            keys: "Alt+R"
            onTriggered: chart.resetView()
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
        periods: win.periods
    }

    IndicatorPopup {
        id: indicatorsPopup
        objectName: "indicators"
        // At the right of the chart, and scrolling where there is no room.
        parent: Overlay.overlay
        x: Math.max(16, chartArea.originX + chartArea.width - width)
        y: chartArea.originY
        width: Math.min(320, win.width - 32)
        height: Math.min(implicitHeight, win.height - y - 16)
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
        chartPalette: win.chartPalette
        legend: chart.indicatorLegend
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

        // On a small window it scrolls.
        width: Math.min(implicitWidth, win.width - 32)
        height: Math.min(implicitHeight, win.height - 32)
        contentItem: Flickable {
            implicitWidth: shortcuts.implicitWidth
            implicitHeight: shortcuts.implicitHeight
            contentWidth: width
            contentHeight: shortcuts.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollIndicator.vertical: ScrollIndicator {}
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            // The window's own doesn't reach it past a modal popup.
            Shortcut { sequence: "?"; enabled: help.opened; onActivated: help.close() }

            ColumnLayout {
                id: shortcuts
                width: parent.width
                spacing: 8

                // Measures the longest keys. TextMetrics comes out a pixel short
                // of what a Label takes.
                Label {
                    id: longestKeys
                    visible: false
                    font.bold: true
                    text: "Delete  Backspace"
                }

                Repeater {
                    model: [
                        { keys: "/  Ctrl+K", action: qsTr("Search or add a symbol, or just type it") },
                        { keys: "0  5  15  60", action: qsTr("Typed: intraday, 5m, 15m, 60m; also 1d, 1w and 1M") },
                        { keys: "Alt+1 – 7", action: qsTr("Intraday, 5m, 15m, 60m, day, week, month") },
                        { keys: "Space", action: qsTr("Switch between intraday and candles") },
                        { keys: "↑  ↓", action: qsTr("Previous or next symbol") },
                        { keys: "Alt+↑  Alt+↓", action: qsTr("Move the symbol up or down") },
                        { keys: "Alt+Backspace", action: qsTr("Remove the symbol from the list") },
                        { keys: "[", action: qsTr("Show or hide the watchlist") },
                        { keys: "]", action: qsTr("Show or hide the drawing tools") },
                        { keys: "Alt+H", action: qsTr("Draw a horizontal line") },
                        { keys: "Alt+T", action: qsTr("Draw a trendline") },
                        { keys: "Alt+B", action: qsTr("Draw a rectangle") },
                        { keys: "Alt+C", action: qsTr("Draw a parallel channel") },
                        { keys: "Alt+F", action: qsTr("Draw a Fibonacci retracement") },
                        { keys: qsTr("Shift+drag"), action: qsTr("Measure; on a trendline's end, keep it level") },
                        { keys: qsTr("Ctrl+drag"), action: qsTr("Copy the selected drawing; on its ends or while drawing, snap to a candle's prices") },
                        { keys: "Delete  Backspace", action: qsTr("Delete selected drawing") },
                        { keys: "Ctrl+Z", action: qsTr("Undo the last change to the drawings") },
                        { keys: "Esc", action: qsTr("Clear the measurement, cancel drawing or deselect") },
                        { keys: "Alt+R", action: qsTr("Reset the view") },
                        { keys: "Alt+L", action: qsTr("Logarithmic price axis") },
                        { keys: "Alt+I", action: qsTr("Indicators and their parameters") },
                        { keys: "Alt+M", action: qsTr("Show or hide the moving averages") },
                        { keys: "Alt+V", action: qsTr("Show or hide the volume") },
                        { keys: "Alt+O", action: qsTr("Show or hide the candle's prices") },
                        { keys: "Alt+D", action: qsTr("Switch between light and dark") },
                        { keys: "Shift+Alt+D", action: qsTr("Follow the system's light or dark") },
                        { keys: "Ctrl+R", action: qsTr("Connect again") },
                        { keys: "Ctrl+Q", action: qsTr("Quit") },
                        { keys: "?", action: qsTr("Show or hide the shortcuts") }
                    ]
                    delegate: RowLayout {
                        id: shortcutRow
                        required property var modelData
                        spacing: 24

                        Label {
                            objectName: "shortcutKeys"
                            Layout.preferredWidth: Math.max(theme.textSize * 8, Math.ceil(longestKeys.implicitWidth))
                            Layout.minimumWidth: Layout.preferredWidth
                            text: shortcutRow.modelData.keys
                            color: win.accentInk
                            font.bold: true
                            horizontalAlignment: Text.AlignLeft
                        }
                        Label {
                            objectName: "shortcutAction"
                            Layout.fillWidth: true
                            text: shortcutRow.modelData.action
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignLeft
                        }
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
}
