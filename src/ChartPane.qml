pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omatick // qmllint disable import
import "format.js" as Format

// One chart with its periods, drawings and indicators, and all that is only about
// it. What several charts share, such as the tool that draws, is the container's:
// it comes in as a property, and a signal asks for a change.
Item {
    id: pane
    // This and the CandleChartItem are registered from C++, where qmllint can't see them.
    // qmllint disable import unresolved-type
    required property ChartController controller

    required property color paper
    required property color ink
    required property color faint
    required property color line
    required property color accentInk
    required property bool isLight
    required property bool rightToLeft
    required property var chartPalette // What the indicators pick from by number.

    required property bool connected
    required property int connectionState
    required property bool showOhlc
    required property bool showVolume
    required property bool showCrosshair
    required property bool showWatermark
    required property int rightMargin // In percent, as the next.
    required property int verticalMargin
    required property bool showLastPriceLine
    required property bool drawingMagnet
    required property bool hideDrawings
    required property bool keepTool
    required property string drawTool // One of the tools, or "" for just looking.
    required property var periods // Their names, by omatick::ChartPeriod.
    required property var tools // {tool, name}

    // What the drawings pick from by number: the same and a red. What is above
    // an entry is the fifth, green, and what is under it the red, as for all that
    // rises and falls.
    readonly property var drawingPalette: chartPalette.concat(isLight ? "#C93A3A" : "#E06C6C")

    // Where the pane is in the window, for the chart to start on a whole pixel of
    // the screen. For the container to bind: mapToItem() wouldn't follow a move.
    property real originX: x
    property real originY: y
    property real chartInset: 0 // Room before the chart, but not before the periods above it.
    property bool indicatorsOpen: false
    // By a popup, whose own handlers don't keep a click from those of the chart.
    property bool covered: false
    // Whether the keys are for this chart. What is half done ends with that.
    property bool active: true
    onActiveChanged: {
        if (active)
            return
        measured = null
        clearTransient()
    }

    signal activated() // Before what a press anywhere, or an accessible action, does.
    signal toolCleared()
    signal contextMenuRequested(Item target, point position)
    signal adjustMenuRequested(Item target)
    signal styleRequested() // For the selected drawing.
    signal openIndicatorsRequested(string indicatorId) // "" for all of them.

    property bool logScale: false
    property int selectedDrawing: -1 // The index the controller gives it.
    readonly property var drawings: controller.drawings // Read once for all, as each time makes them anew.
    readonly property var picked: drawings.find(d => d.index === selectedDrawing) ?? null
    readonly property var drawingDefaults: controller.drawingDefaults
    property var drawAnchor: null // The first point of what takes more than one,
    property var drawEnd: null // and the second of what takes three.
    // The selected drawing as it is being dragged, or the copy a drag makes of
    // it, with `copy` set. Saved on release.
    property var dragged: null
    // What was measured last, from {time1, price1} to {time2, price2}, which follows
    // the pointer while `open`. Never saved.
    property var measured: null
    readonly property bool measuring: measured?.open ?? false

    readonly property bool charting: controller.period > 0
    // The intraday chart takes no drawings, and leaves the tool for the others.
    readonly property bool drawing: charting && drawTool !== ""
    readonly property bool still: chartArea.still // Nothing is being dragged.
    readonly property bool hasTransient: measured !== null || drawAnchor !== null || selectedDrawing >= 0
    readonly property alias chart: chart
    readonly property real chartAreaOriginX: chartArea.originX
    readonly property real chartAreaOriginY: chartArea.originY
    readonly property real chartAreaWidth: chartArea.width
    readonly property real chartAreaHeight: chartArea.height

    // Ctrl is for the opposite of what the magnet is set to.
    function snaps(modifiers) { return ((modifiers & Qt.ControlModifier) !== 0) !== drawingMagnet }
    function clearTransient() {
        dragged = null // First, or the drag would be saved as it ends.
        drawAnchor = null
        drawEnd = null
        selectedDrawing = -1
    }
    function openIndicators(id) {
        activated()
        openIndicatorsRequested(id)
    }
    function deleteDrawing() {
        const index = selectedDrawing
        clearTransient()
        controller.removeDrawing(index)
    }
    Connections {
        target: pane.controller
        function onSymbolChanged() { pane.measured = null; pane.clearTransient() }
        function onPeriodChanged() { pane.measured = null; pane.clearTransient() }
        function onAdjustTypeChanged() { pane.measured = null; pane.clearTransient() }
    }

    // Formatted again on a language switch.
    function locale() { void translator.language; return Qt.locale() }
    function number(value, decimals) { return Format.number(value, decimals, locale()) }
    function signed(value, decimals) { return Format.signed(value, decimals, locale()) }
    function percent(value) { return Format.percent(value, locale()) }
    function compact(value) { return Format.compact(value, translator.language, locale()) }

    // An accessible action comes without a press. This runs before a Word's own onPicked.
    component Word: Pick { ink: pane.ink; faint: pane.faint; accentInk: pane.accentInk; onPicked: pane.activated() }
    component Hint: Tip { paper: pane.paper; line: pane.line; ink: pane.ink }

    LayoutMirroring.enabled: rightToLeft
    LayoutMirroring.childrenInherit: true

    ColumnLayout {
        anchors.fill: parent
        spacing: 6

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
                    model: pane.periods
                    delegate: Word {
                        required property int index
                        required property string modelData
                        text: modelData
                        chosen: index === pane.controller.period
                        onPicked: pane.controller.setPeriod(index)
                    }
                }
            }
            Item { Layout.fillWidth: true }
            // The indicators, and how the prices are shown.
            Row {
                layoutDirection: Qt.RightToLeft
                objectName: "tools"
                visible: pane.charting
                spacing: 10

                Word {
                    objectName: "indicatorsPick"
                    text: "fx"
                    Accessible.name: qsTr("Indicators")
                    chosen: pane.controller.indicators.anyEnabled || pane.indicatorsOpen
                    onPicked: pane.openIndicators("")
                    HoverHandler { id: indicatorsHover }
                    Hint { visible: indicatorsHover.hovered; text: qsTr("Indicators") + "  Alt+I" }
                }
                Word {
                    objectName: "paneLogScale"
                    text: "Log"
                    Accessible.name: qsTr("Logarithmic price axis")
                    chosen: pane.logScale
                    onPicked: pane.logScale = !pane.logScale
                    HoverHandler { id: logHover }
                    Hint { visible: logHover.hovered; text: qsTr("Logarithmic price axis") + "  Alt+L" }
                }
                Word {
                    id: adjustPick
                    objectName: "adjustPick"
                    readonly property bool raw: pane.controller.adjustType === 1
                    text: raw ? qsTr("Unadj.") : qsTr("Adj.")
                    Accessible.name: raw ? qsTr("Unadjusted") : qsTr("Forward adjusted")
                    chosen: false
                    onPicked: pane.adjustMenuRequested(adjustPick)
                    HoverHandler { id: adjustHover }
                    Hint { visible: adjustHover.hovered; text: adjustPick.Accessible.name }
                }
            }
        }

        // Time runs left to right in every language.
        Item {
            id: chartArea
            Layout.leftMargin: pane.chartInset // On the right when mirrored.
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
            // Not while something is being dragged or measured.
            readonly property bool still: !drag.active && !measure.active && !pane.measuring && !axisDrag.active && !timeAxisDrag.active && pane.dragged === null
            // The very place of the pointer, or while drawing where a click would
            // put a point: with Ctrl on the candle's nearest price.
            readonly property var aim: {
                void chart.layoutRevision
                return over ? chart.pointAt(at.x, at.y, pane.drawing && pane.snaps(hover.point.modifiers)) : { valid: false }
            }
            // As the pointer moves, or the chart under it.
            onAimChanged: if (pane.measuring && over) overlay.measureTo(at)
            // Of the drags only a pan keeps the crosshair, and drawing always has it.
            readonly property bool aiming: (still || drag.active) && over && (pane.showCrosshair || pane.drawing) && (aim.inPlot ?? false)
            // Under the pointer, or else of the last visible candle.
            readonly property var read: {
                void chart.layoutRevision
                return cursor.valid ? cursor : chart.inspectAt(chart.width)
            }

            // Starts and ends on whole pixels of the screen, for which
            // it gives up less than one step of the grid on each side.
            readonly property int grid: Format.pixelGrid(chart.pixelRatio)
            readonly property real originX: pane.originX + x
            readonly property real originY: pane.originY + y

            CandleChartItem {
                id: chart
                objectName: "chart"
                x: Math.ceil(chartArea.originX / chartArea.grid) * chartArea.grid - chartArea.originX
                y: Math.ceil(chartArea.originY / chartArea.grid) * chartArea.grid - chartArea.originY
                width: Math.floor((chartArea.width - x) / chartArea.grid) * chartArea.grid
                height: Math.floor((chartArea.height - y) / chartArea.grid) * chartArea.grid
                controller: pane.controller
                logScale: pane.logScale
                showVolume: pane.showVolume
                rightMargin: pane.rightMargin
                verticalMargin: pane.verticalMargin
                showLastPriceLine: pane.showLastPriceLine
                backgroundColor: pane.paper
                foregroundColor: pane.ink
                mutedColor: pane.faint
                upColor: pane.isLight ? "#2F2F2F" : "#B5B5B5"
                downColor: pane.isLight ? "#2F2F2F" : "#28579C"
                hollowRises: pane.isLight
                accentColor: theme.accent
                accentForegroundColor: theme.accentForeground
                cornerRadius: Math.min(4, theme.radius)
                fontFamily: watermark.font.family
                labelPixelSize: theme.textSize - 1
                palette: pane.chartPalette
                onLayoutChanged: chartArea.inspect() // With any new data as well.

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
                    enabled: pane.charting && !pane.drawing && pane.dragged === null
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
                    // Nor in the middle of one, which has its start.
                    enabled: pane.charting && !pane.drawing && !pane.measuring && pane.dragged === null
                    target: null
                    acceptedModifiers: active ? Qt.KeyboardModifierMask : Qt.ShiftModifier
                    onActiveChanged: if (active) overlay.measure(centroid.pressPosition, centroid.position, false)
                    onActiveTranslationChanged: if (active) overlay.measure(centroid.pressPosition, centroid.position, false)
                }
                TapHandler {
                    id: tap
                    // As the button went down, since Shift may be let go of first.
                    property bool shift: false
                    property bool measures: false // Then two quick clicks aren't a double one.
                    enabled: !pane.drawing && !pane.covered
                    onPressedChanged: if (pressed) shift = (point.modifiers & Qt.ShiftModifier) !== 0
                    onTapped: eventPoint => {
                        measures = overlay.tapMeasure(eventPoint.position, shift)
                        if (!measures)
                            overlay.select(eventPoint.position)
                    }
                    onDoubleTapped: {
                        if (measures)
                            return
                        if (pane.picked) // The first of the two has selected it.
                            pane.styleRequested()
                        else
                            chart.resetView()
                    }
                }
                TapHandler {
                    // While drawing or measuring it gives that up instead.
                    enabled: !pane.drawing && !pane.covered
                    acceptedButtons: Qt.RightButton
                    onTapped: eventPoint => {
                        if (pane.measuring)
                            pane.measured = null
                        else
                            pane.contextMenuRequested(chart, eventPoint.position)
                    }
                }
            }
            Connections {
                target: translator
                function onChanged() { chart.update() }
            }

            Label {
                id: watermark
                objectName: "watermark"
                visible: pane.showWatermark && !chart.empty
                x: chart.x + overlay.plot.left + 16
                y: chart.y
                width: overlay.plot.width - 32
                height: overlay.plot.height
                text: (pane.controller.name === pane.controller.symbol ? Format.code(pane.controller.symbol) : pane.controller.name) + ", " + pane.periods[pane.controller.period]
                textFormat: Text.PlainText
                color: Qt.alpha(pane.ink, 0.06)
                font.pixelSize: 72
                fontSizeMode: Text.HorizontalFit
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            ChartOverlay {
                id: overlay
                objectName: "overlay"
                x: chart.x
                y: chart.y
                width: chart.width
                height: chart.height
                host: pane
                view: chart
                cursor: chartArea.cursor
                aim: chartArea.aim
                aiming: chartArea.aiming
            }

            // The price axis: a drag makes it the user's own, a double click automatic again.
            Item {
                objectName: "priceAxis"
                x: chart.x + overlay.plot.right
                y: chart.y
                width: chart.width - overlay.plot.right
                height: overlay.plot.height
                HoverHandler { enabled: pane.charting; cursorShape: Qt.SizeVerCursor }
                WheelHandler {
                    enabled: pane.charting
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: event => chart.scalePriceAxis(-event.angleDelta.y / 120 * 28)
                }
                DragHandler {
                    id: axisDrag
                    enabled: pane.charting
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
                HoverHandler { enabled: pane.charting; cursorShape: Qt.SizeHorCursor }
                DragHandler {
                    id: timeAxisDrag
                    enabled: pane.charting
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
                    enabled: pane.charting
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onDoubleTapped: chart.resetTimeAxis()
                }
            }

            // Over the candles, in the room the chart leaves above them.
            Column {
                x: chart.x + overlay.plot.left + 6
                y: chart.y + 4
                width: overlay.plot.width - 12
                spacing: 2

                Label {
                    objectName: "drawPrompt"
                    width: parent.width
                    visible: pane.drawing
                    readonly property string step: pane.drawTool === "ratio" ? (pane.drawEnd ? qsTr("Target") : pane.drawAnchor ? qsTr("Stop") : qsTr("Entry"))
                                                 : pane.drawEnd ? qsTr("Width") : pane.drawAnchor ? qsTr("Second point") : qsTr("First point")
                    text: [pane.tools.find(each => each.tool === pane.drawTool)?.name ?? "",
                           ...(pane.drawTool === "hline" || pane.drawTool === "vline" ? [] : [step]),
                           qsTr("Esc to cancel")].join(" · ")
                    color: pane.faint
                    elide: Text.ElideRight
                }
                RowLayout {
                    width: parent.width
                    visible: pane.showOhlc && !pane.drawing && chartArea.read.valid
                    spacing: 8
                    Label {
                        objectName: "readout"
                        readonly property var at: chartArea.read
                        function describe() {
                            const price = value => pane.number(value, chart.priceDecimals)
                            const change = at.hasChange ? [pane.percent(at.changePercent)] : []
                            const volume = qsTr("Vol") + " " + pane.compact(at.volume)
                            if (chart.period > 0)
                                return [qsTr("O") + " " + price(at.open), qsTr("H") + " " + price(at.high), qsTr("L") + " " + price(at.low),
                                        qsTr("C") + " " + price(at.close), ...change, volume].join("  ")
                            return [...change, price(at.price), ...(at.avgPrice > 0 ? [qsTr("Avg") + " " + price(at.avgPrice)] : []), volume].join("  ")
                        }
                        Layout.fillWidth: true
                        Layout.maximumWidth: Math.ceil(implicitWidth)
                        text: at.valid ? describe() : ""
                        color: pane.faint
                        elide: Text.ElideRight
                        font.pixelSize: theme.textSize - 1
                        font.features: ({ "tnum": 1 })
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
                    visible: pane.charting && !pane.drawing
                    clip: true
                    spacing: 12

                    component Opener: TapHandler {
                        required property string of
                        // Its own from the press on, or the chart would be told as well.
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: pane.openIndicators(of)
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
                            color: pane.faint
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
                                color: pane.faint
                                font.pixelSize: theme.textSize - 1
                                Accessible.role: Accessible.Button
                                Accessible.onPressAction: pane.openIndicators(indicator.entry.id)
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
                                    function toggle() {
                                        pane.activated()
                                        pane.controller.indicators.toggleSeries(indicator.entry.id, entry.label)
                                    }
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
                                        color: series.entry.hidden ? pane.faint : series.entry.color ?? pane.chartPalette[series.entry.colorIndex]
                                        opacity: series.entry.hidden ? 0.75 : 1
                                        font.strikeout: series.entry.hidden
                                        font.pixelSize: theme.textSize - 1
                                    }
                                    Label {
                                        objectName: "value"
                                        visible: !series.entry.hidden
                                        text: series.value === undefined ? "—" : pane.number(series.value, chart.priceDecimals)
                                        color: series.value === undefined ? pane.faint : pane.ink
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
                component Way: Word {
                    id: way
                    property string hint
                    chosen: false
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 2
                    bottomPadding: 2
                    Accessible.name: hint
                    background: Rectangle {
                        color: Qt.alpha(pane.paper, 0.85)
                        border.color: pane.line
                        radius: Math.min(4, theme.radius)
                    }
                    HoverHandler { id: wayHover }
                    Hint { visible: wayHover.hovered; text: way.hint; y: -height - 6 }
                }
                Way {
                    objectName: "autoScalePick"
                    visible: pane.charting && !chart.autoScale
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
                visible: chart.empty && pane.controller.symbol !== ""
                text: pane.connected || pane.connectionState === 1 ? qsTr("No chart data yet") : qsTr("No chart without a connection")
                color: pane.faint
            }
        }
    }

    // Above all of it, to see every press without taking it.
    Item {
        anchors.fill: parent
        PointHandler {
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onActiveChanged: if (active) pane.activated()
        }
    }
}
