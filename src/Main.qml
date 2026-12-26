import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "format.js" as Format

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
    readonly property color accentButtonInk: isLight === theme.light ? theme.accentForeground : paper
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft // qmllint disable missing-property
    // Fading the foreground, unlike a theme's muted color, is sure to read on
    // both light and dark backgrounds.
    readonly property color faint: Qt.alpha(win.ink, 0.75)
    readonly property color line: Qt.alpha(win.ink, 0.12)
    readonly property color highlight: Qt.alpha(win.ink, 0.12)
    // What the indicators pick from by number.
    readonly property var chartPalette: isLight ? ["#C27D1A", "#2B7BB9", "#934B93", "#767E8A", "#2D8659", "#C25934"]
                                                : ["#E2B76A", "#7AB8D9", "#C48EC4", "#8E97A4", "#7BBF9A", "#D98A6C"]
    readonly property bool connected: backend.connectionState === 2
    // Being connected isn't the same as this symbol being live.
    readonly property bool flowing: connected && (backend.selectedSubscribed || !backend.selectedHasQuote)
    property bool sidebar: true
    // What the keys, the menu, the tools and the indicators are for.
    property var activeChart: chartPane

    readonly property var periods: [qsTr("Intraday"), "5m", "15m", "60m", qsTr("Day"), qsTr("Week"), qsTr("Month")]

    // Drawing on the candles: one of these tools, or "" for just looking.
    readonly property var tools: [
        { tool: "trend", name: qsTr("Trendline"), keys: "Alt+T", icon: "M5.2 12.8L12.8 5.2M2 14A2 2 0 1 0 6 14A2 2 0 1 0 2 14M12 4A2 2 0 1 0 16 4A2 2 0 1 0 12 4" },
        { tool: "ray", name: qsTr("Ray"), keys: "", icon: "M5.2 12.8L16.5 1.5M2 14A2 2 0 1 0 6 14A2 2 0 1 0 2 14" },
        { tool: "hline", name: qsTr("Horizontal line"), keys: "Alt+H", icon: "M1 9H7M11 9H17M7 9A2 2 0 1 0 11 9A2 2 0 1 0 7 9" },
        { tool: "vline", name: qsTr("Vertical line"), keys: "", icon: "M9 1V7M9 11V17M7 9A2 2 0 1 0 11 9A2 2 0 1 0 7 9" },
        { tool: "channel", name: qsTr("Parallel channel"), keys: "Alt+C", icon: "M2 10L12 2M6 16L16 8", apart: true },
        { tool: "rect", name: qsTr("Rectangle"), keys: "Alt+B", icon: "M3 4.5H15V13.5H3Z" },
        { tool: "fib", name: qsTr("Fibonacci retracement"), keys: "Alt+F", icon: "M2 3H16M2 8H16M2 11H16M2 15H16" },
        { tool: "ratio", name: qsTr("Risk and reward"), keys: "Alt+P", icon: "M3 2H15V16H3ZM3 11H15M9 8.5V4.5M7 6.5L9 4.5L11 6.5" }
    ]
    property string drawTool: ""
    property bool hideDrawings: false
    function cancelDrawing() {
        activeChart.clearTransient()
        drawTool = ""
    }
    function pickTool(tool) {
        const next = drawTool === tool ? "" : tool
        cancelDrawing()
        activeChart.measured = null
        hideDrawings = false
        drawTool = next
    }
    // Something else to look at. The chart sees to what is only its own.
    Connections {
        target: win.activeChart.controller
        function onSymbolChanged() { win.drawTool = "" }
        function onPeriodChanged() { win.drawTool = "" }
        function onAdjustTypeChanged() { win.drawTool = "" }
    }

    function move(offset) {
        backend.moveSelected(offset)
        watchlistPane.positionAtSelected()
    }

    // Formatted again on a language switch.
    function localeNow() { void translator.language; return Qt.locale() }
    function number(value, decimals) { return Format.number(value, decimals, localeNow()) }
    function signed(value, decimals) { return Format.signed(value, decimals, localeNow()) }
    function percent(value) { return Format.percent(value, localeNow()) }
    // A fall is quieter than a rise, as on the chart; the sign says the rest.
    function changeColor(change) { return change < 0 ? faint : win.ink }
    function tag(symbol) { return symbol.slice(symbol.lastIndexOf(".") + 1) }

    Component.onCompleted: backend.followWindow(win)

    // Hyprland sizes a new window only once it is on screen, so the content
    // waits for the size to settle rather than jumping.
    property bool settled: false
    Timer { id: settle; interval: 50; running: true; onTriggered: win.settled = true }
    onWidthChanged: if (!settled) settle.restart()
    onHeightChanged: if (!settled) settle.restart()

    // The shortcuts are off while a popup is up, and letters and digits are for
    // the search, so none of them is a shortcut by itself.
    readonly property bool busy: search.visible || help.visible || indicatorsPopup.visible
        || settingsPopup.visible || drawingPopup.visible || groupPopup.visible
        || importPopup.visible || chartMenu.visible || adjustMenu.visible
        || starMenu.visible || watchlistPane.menuOpen
    onBusyChanged: if (!busy) content.forceActiveFocus()
    readonly property bool charting: !busy && activeChart.charting
    Shortcut { sequence: "/"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "Ctrl+K"; enabled: !win.busy; onActivated: search.open() }
    Shortcut { sequence: "?"; enabled: !win.busy || help.visible; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Up"; enabled: !win.busy; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "Down"; enabled: !win.busy; onActivated: backend.selectNext() }
    Shortcut { sequence: "Space"; enabled: !win.busy; onActivated: win.activeChart.controller.toggleIntraday() }
    Shortcut { sequence: "Alt+Up"; enabled: !win.busy; onActivated: win.move(-1) }
    Shortcut { sequence: "Alt+Down"; enabled: !win.busy; onActivated: win.move(1) }
    Shortcut { sequence: "Alt+Backspace"; autoRepeat: false; enabled: !win.busy && (watchlistPane.selecting || backend.selectedInActiveGroup); onActivated: watchlistPane.selecting ? watchlistPane.removeChecked() : backend.removeSelectedFromActiveGroup() }
    // The chart's own Esc and Delete come first: with both on, neither would work.
    Shortcut { sequence: "Esc"; enabled: !win.busy && watchlistPane.selecting && win.drawTool === "" && !win.activeChart.hasTransient; onActivated: watchlistPane.stopSelecting() }
    Shortcut { sequences: ["Delete", "Backspace"]; autoRepeat: false; enabled: !win.busy && watchlistPane.selecting && win.activeChart.selectedDrawing < 0; onActivated: watchlistPane.removeChecked() }
    Shortcut { sequence: "Ctrl+A"; enabled: !win.busy && watchlistPane.selecting; onActivated: watchlistPane.checkAll() }
    Shortcut { sequence: "Alt+S"; autoRepeat: false; enabled: !win.busy && backend.selectedSymbol !== ""; onActivated: backend.toggleSelectedInActiveGroup() }
    Shortcut { sequence: "Alt+Left"; enabled: !win.busy && backend.watchlists.groupCount > 1; onActivated: backend.watchlists.selectGroupOffset(-1) }
    Shortcut { sequence: "Alt+Right"; enabled: !win.busy && backend.watchlists.groupCount > 1; onActivated: backend.watchlists.selectGroupOffset(1) }
    Shortcut { sequence: "["; enabled: !win.busy; onActivated: win.sidebar = !win.sidebar }
    Shortcut { sequence: "]"; enabled: !win.busy; onActivated: backend.toggleShowDrawingTools() }
    Shortcut { sequence: "Alt+1"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(0) }
    Shortcut { sequence: "Alt+2"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(1) }
    Shortcut { sequence: "Alt+3"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(2) }
    Shortcut { sequence: "Alt+4"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(3) }
    Shortcut { sequence: "Alt+5"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(4) }
    Shortcut { sequence: "Alt+6"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(5) }
    Shortcut { sequence: "Alt+7"; enabled: !win.busy; onActivated: win.activeChart.controller.setPeriod(6) }
    Shortcut { sequence: "Alt+L"; enabled: !win.busy; onActivated: win.activeChart.logScale = !win.activeChart.logScale }
    Shortcut { sequence: "Alt+R"; enabled: !win.busy; onActivated: win.activeChart.chart.resetView() }
    Shortcut { sequence: "Alt+V"; enabled: !win.busy; onActivated: backend.toggleShowVolume() }
    Shortcut { sequence: "Alt+O"; enabled: !win.busy; onActivated: backend.toggleShowOhlc() }
    Shortcut { sequence: "Alt+D"; enabled: !win.busy; onActivated: backend.toggleAppearance(theme.light) }
    Shortcut { sequence: "Shift+Alt+D"; enabled: !win.busy; onActivated: backend.resetAppearanceToAuto() }
    Shortcut { sequence: "Alt+I"; enabled: win.charting; onActivated: indicatorsPopup.open() }
    Shortcut { sequence: "Ctrl+,"; enabled: !win.busy; onActivated: settingsPopup.open() }
    Shortcut { sequence: "Alt+M"; enabled: win.charting; onActivated: backend.indicators.toggle("ma") }
    Shortcut { sequence: "Alt+H"; enabled: win.charting; onActivated: win.pickTool("hline") }
    Shortcut { sequence: "Alt+T"; enabled: win.charting; onActivated: win.pickTool("trend") }
    Shortcut { sequence: "Alt+B"; enabled: win.charting; onActivated: win.pickTool("rect") }
    Shortcut { sequence: "Alt+C"; enabled: win.charting; onActivated: win.pickTool("channel") }
    Shortcut { sequence: "Alt+F"; enabled: win.charting; onActivated: win.pickTool("fib") }
    Shortcut { sequence: "Alt+P"; enabled: win.charting; onActivated: win.pickTool("ratio") }
    Shortcut {
        sequence: "Esc"
        enabled: !win.busy && (win.drawTool !== "" || win.activeChart.hasTransient)
        onActivated: win.activeChart.measured !== null ? win.activeChart.measured = null : win.cancelDrawing()
    }
    Shortcut { sequences: ["Delete", "Backspace"]; autoRepeat: false; enabled: !win.busy && win.activeChart.selectedDrawing >= 0; onActivated: win.activeChart.deleteDrawing() }
    Shortcut {
        sequence: "Ctrl+Z"
        enabled: win.charting && win.activeChart.still && win.activeChart.controller.canUndoDrawing
        onActivated: { win.cancelDrawing(); win.activeChart.controller.undoDrawing() }
    }
    Shortcut { sequence: "Ctrl+R"; enabled: !win.busy; onActivated: backend.retryConnection() }
    Shortcut { sequence: "Ctrl+Q"; enabled: !win.busy; onActivated: Qt.quit() }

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
            WatchlistPane {
                id: watchlistPane
                objectName: "sidebar"
                visible: win.sidebar
                Layout.preferredWidth: 244
                Layout.fillHeight: true
                paper: win.paper
                ink: win.ink
                faint: win.faint
                line: win.line
                highlight: win.highlight
                accentInk: win.accentInk
                rightToLeft: win.rightToLeft
                connected: win.connected
                selectedSymbol: backend.selectedSymbol
                tagFn: win.tag
                numberFn: win.number
                percentFn: win.percent
                changeColorFn: win.changeColor
                onSelectingChanged: {
                    if (selecting) {
                        win.cancelDrawing()
                        win.activeChart.measured = null
                    }
                }
                onSearchRequested: search.open()
                onSymbolPicked: symbol => backend.selectSymbol(symbol)
                onManageGroupsRequested: groupPopup.open()
                onRenameGroupRequested: groupId => groupPopup.openForRename(groupId)
                onDeleteGroupRequested: groupId => groupPopup.openForDelete(groupId)
                onImportRequested: groupId => importPopup.openForGroup(groupId)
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
                        text: backend.selectedName === backend.selectedSymbol ? Format.code(backend.selectedSymbol) : backend.selectedName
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
                        id: watchlistStar
                        objectName: "watchlistStar"
                        visible: backend.selectedSymbol !== ""
                        Layout.alignment: Qt.AlignBaseline
                        text: backend.selectedInWatchlist ? "★" : "☆"
                        color: backend.selectedInActiveGroup ? win.accentInk : win.faint
                        font.pixelSize: theme.textSize + 2
                        Accessible.role: Accessible.Button
                        readonly property string action: (backend.selectedInActiveGroup ? qsTr("Remove from %1") : qsTr("Add to %1")).arg(backend.watchlists.activeGroupName)
                        Accessible.name: action
                        Accessible.checked: backend.selectedInActiveGroup
                        Accessible.onPressAction: backend.toggleSelectedInActiveGroup()

                        HoverHandler { id: starHover }
                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -4
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: mouse => {
                                if (mouse.button === Qt.RightButton)
                                    starMenu.popup(watchlistStar, Qt.point(0, watchlistStar.height + 4))
                                else
                                    backend.toggleSelectedInActiveGroup()
                            }
                        }
                        Tip {
                            visible: starHover.hovered && !starMenu.visible
                            text: watchlistStar.action + "  Alt+S"
                            paper: win.paper
                            line: win.line
                            ink: win.ink
                        }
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
                        ink: win.ink
                        faint: win.faint
                        accentInk: win.accentInk
                        objectName: "settingsPick"
                        Layout.alignment: Qt.AlignBaseline
                        text: qsTr("Settings")
                        chosen: settingsPopup.visible
                        onPicked: settingsPopup.open()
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

                ChartPane {
                    id: chartPane
                    objectName: "chartPane"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.fillHeight: true
                    originX: detail.x + x
                    originY: detail.y + y
                    chartInset: toolRail.visible ? toolRail.width : 0
                    controller: backend.primaryChart // qmllint disable missing-type
                    active: win.activeChart === chartPane
                    covered: win.busy
                    indicatorsOpen: indicatorsPopup.visible
                    paper: win.paper
                    ink: win.ink
                    faint: win.faint
                    line: win.line
                    accentInk: win.accentInk
                    isLight: win.isLight
                    rightToLeft: win.rightToLeft
                    chartPalette: win.chartPalette
                    connected: win.connected
                    connectionState: backend.connectionState
                    logScale: backend.logScale // To begin with: from then on it is the chart's own,
                    onLogScaleChanged: backend.logScale = logScale // and this chart's is remembered.
                    showOhlc: backend.showOhlc
                    showVolume: backend.showVolume
                    showCrosshair: backend.showCrosshair
                    showWatermark: backend.showWatermark
                    rightMargin: backend.rightMargin
                    verticalMargin: backend.verticalMargin
                    showLastPriceLine: backend.showLastPriceLine
                    drawingMagnet: backend.drawingMagnet
                    hideDrawings: win.hideDrawings
                    keepTool: backend.keepDrawingTool
                    drawTool: win.drawTool
                    periods: win.periods
                    tools: win.tools
                    onActivated: win.activeChart = chartPane
                    onToolCleared: win.drawTool = ""
                    onContextMenuRequested: (target, position) => {
                        win.activeChart = chartPane
                        chartMenu.popup(target, position)
                    }
                    onAdjustMenuRequested: target => {
                        win.activeChart = chartPane
                        adjustMenu.popup(target, Qt.point(0, target.height + 4))
                    }
                    onStyleRequested: {
                        win.activeChart = chartPane
                        drawingPopup.open()
                    }
                    onOpenIndicatorsRequested: indicatorId => {
                        win.activeChart = chartPane
                        if (indicatorId === "")
                            indicatorsPopup.open()
                        else
                            indicatorsPopup.openExpanded(indicatorId)
                    }
                }
            }
        }

        // Beside the chart only, under the rows about the security. It takes the
        // margin too, which puts its signs in line with their text.
        ToolRail {
            id: toolRail
            objectName: "toolRail"
            visible: backend.showDrawingTools
            // It stays for the day's chart, or that would jump sideways.
            enabled: win.activeChart.charting
            x: win.rightToLeft ? detail.x + detail.width + detail.Layout.margins - width : detail.x - detail.Layout.margins
            y: chartPane.chartAreaOriginY
            width: implicitWidth
            height: chartPane.chartAreaHeight
            rightToLeft: win.rightToLeft
            ink: win.ink
            faint: win.faint
            paper: win.paper
            line: win.line
            accentInk: win.accentInk
            tools: win.tools
            tool: win.drawTool
            magnet: backend.drawingMagnet
            staying: backend.keepDrawingTool
            hiding: win.hideDrawings
            holding: win.activeChart.picked !== null
            styling: drawingPopup.visible
            onPicked: tool => win.pickTool(tool)
            onMagnetToggled: backend.toggleDrawingMagnet()
            onStayingToggled: backend.toggleKeepDrawingTool()
            onHidingToggled: { win.cancelDrawing(); win.hideDrawings = !win.hideDrawings }
            onStyled: drawingPopup.open()
            onDeleted: win.activeChart.deleteDrawing()
        }
    }

    component Choices: ChoiceMenu { paper: win.paper; line: win.line }
    component Entry: ChoiceEntry { ink: win.ink; faint: win.faint; accentInk: win.accentInk; highlight: win.highlight; rightToLeft: win.rightToLeft }
    component Line: ChoiceLine { line: win.line }

    // The prices as they were, or as if there had been no splits and dividends.
    Choices {
        id: adjustMenu
        objectName: "adjustMenu"
        Entry {
            objectName: "adjustForwardItem"
            text: qsTr("Forward adjusted")
            choice: true
            chosen: win.activeChart.controller.adjustType === 0
            onTriggered: win.activeChart.controller.setAdjustType(0)
        }
        Entry {
            objectName: "adjustNoneItem"
            text: qsTr("Unadjusted")
            choice: true
            chosen: win.activeChart.controller.adjustType === 1
            onTriggered: win.activeChart.controller.setAdjustType(1)
        }
    }

    // What a right click on the chart offers: what can be done with it, and the
    // way to what can be set.
    Choices {
        id: chartMenu
        objectName: "chartMenu"
        Entry {
            objectName: "resetViewMenuItem"
            enabled: win.activeChart.charting
            text: qsTr("Reset the view")
            keys: "Alt+R"
            onTriggered: win.activeChart.chart.resetView()
        }
        Entry {
            objectName: "autoScaleMenuItem"
            enabled: win.activeChart.charting && !win.activeChart.chart.autoScale
            text: qsTr("Automatic price axis")
            onTriggered: win.activeChart.chart.resetAutoScale()
        }
        Entry {
            objectName: "clearMenuItem"
            enabled: win.activeChart.drawings.length > 0
            text: qsTr("Delete all drawings")
            onTriggered: { win.cancelDrawing(); win.activeChart.controller.clearDrawings() }
        }
        Line {}
        Entry {
            objectName: "indicatorsMenuItem"
            enabled: win.activeChart.charting
            text: qsTr("Indicators") + "…"
            keys: "Alt+I"
            onTriggered: indicatorsPopup.open()
        }
        Entry {
            objectName: "settingsMenuItem"
            text: qsTr("Settings") + "…"
            keys: "Ctrl+,"
            onTriggered: settingsPopup.open()
        }
    }

    Choices {
        id: starMenu
        objectName: "starGroupMenu"
        Instantiator {
            model: backend.watchlists.groups
            delegate: Entry {
                required property int index
                required property var modelData
                text: modelData.name
                choice: true
                chosen: backend.selectedGroups.includes(modelData.id)
                objectName: "starGroup-" + index
                // Later, as this replaces the entries, and the menu wouldn't close without the one pressed.
                onTriggered: Qt.callLater(backend.toggleSymbolInGroup, backend.selectedSymbol, modelData.id)
            }
            onObjectAdded: (index, object) => starMenu.insertItem(index, object as MenuItem)
            onObjectRemoved: (index, object) => starMenu.removeItem(object as MenuItem)
        }
        Line {}
        Entry {
            objectName: "starManageGroupsItem"
            text: qsTr("Manage groups…")
            onTriggered: groupPopup.open()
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
        accentInk: win.accentInk
        tags: win.tag
        periods: win.periods
        onPeriodPicked: period => win.activeChart.controller.setPeriod(period)
    }

    WatchlistGroupPopup {
        id: groupPopup
        objectName: "watchlistGroups"
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
    }

    WatchlistImportPopup {
        id: importPopup
        objectName: "watchlistImport"
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        line: win.line
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
        accentForeground: win.accentButtonInk
        tags: win.tag
    }

    IndicatorPopup {
        id: indicatorsPopup
        objectName: "indicators"
        // At the right of the chart, and scrolling where there is no room.
        parent: Overlay.overlay
        x: Math.max(16, win.activeChart.chartAreaOriginX + win.activeChart.chartAreaWidth - width)
        y: win.activeChart.chartAreaOriginY
        width: Math.min(320, win.width - 32)
        height: Math.min(implicitHeight, win.height - y - 16)
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
        chartPalette: win.chartPalette
        legend: win.activeChart.chart.indicatorLegend
    }

    SettingsPopup {
        id: settingsPopup
        objectName: "settings"
        // Where the indicators are too.
        parent: Overlay.overlay
        x: Math.max(16, win.activeChart.chartAreaOriginX + win.activeChart.chartAreaWidth - width)
        y: win.activeChart.chartAreaOriginY
        width: Math.min(320, win.width - 32)
        height: Math.min(implicitHeight, win.height - y - 16)
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
    }

    DrawingPopup {
        id: drawingPopup
        objectName: "drawingStyle"
        // Beside the tools, which it belongs to.
        parent: Overlay.overlay
        x: win.activeChart.chartAreaOriginX + (win.rightToLeft ? win.activeChart.chartAreaWidth - width : 0)
        y: win.activeChart.chartAreaOriginY
        width: Math.min(300, win.width - 32)
        height: Math.min(implicitHeight, win.height - y - 16)
        rightToLeft: win.rightToLeft
        faint: win.faint
        highlight: win.highlight
        paper: win.paper
        ink: win.ink
        accentInk: win.accentInk
        colors: win.activeChart.drawingPalette
        title: win.tools.find(each => each.tool === kind)?.name ?? ""
        controller: win.activeChart.controller
        picked: win.activeChart.picked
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
                        { keys: "/  Ctrl+K", action: qsTr("Search a symbol, or just type it (Ctrl+Enter to add)") },
                        { keys: "0  5  15  60", action: qsTr("Typed: intraday, 5m, 15m, 60m; also 1d, 1w and 1M") },
                        { keys: "Alt+1 – 7", action: qsTr("Intraday, 5m, 15m, 60m, day, week, month") },
                        { keys: "Space", action: qsTr("Switch between intraday and candles") },
                        { keys: "↑  ↓", action: qsTr("Previous or next symbol") },
                        { keys: "Alt+↑  Alt+↓", action: qsTr("Move the symbol up or down") },
                        { keys: "Alt+Backspace", action: qsTr("Remove the symbol from the list") },
                        { keys: "Alt+S", action: qsTr("Add or remove the symbol in the current group") },
                        { keys: "Alt+←  Alt+→", action: qsTr("Switch watchlist group") },
                        { keys: qsTr("Ctrl+click"), action: qsTr("Select several in the watchlist") },
                        { keys: "[", action: qsTr("Show or hide the watchlist") },
                        { keys: "]", action: qsTr("Show or hide the drawing tools") },
                        { keys: "Alt+H", action: qsTr("Draw a horizontal line") },
                        { keys: "Alt+T", action: qsTr("Draw a trendline") },
                        { keys: "Alt+B", action: qsTr("Draw a rectangle") },
                        { keys: "Alt+C", action: qsTr("Draw a parallel channel") },
                        { keys: "Alt+F", action: qsTr("Draw a Fibonacci retracement") },
                        { keys: "Alt+P", action: qsTr("Draw an entry, stop and target for their risk and reward") },
                        { keys: qsTr("Shift+click"), action: qsTr("Measure, up to the next click") },
                        { keys: qsTr("Shift+drag"), action: qsTr("Keep a trendline's end level") },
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
                        { keys: "Ctrl+,", action: qsTr("Settings") },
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
