pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Shapes as Shapes

// What lies over a ChartPane's candles: the crosshair, the drawings, the measure
// and their tags on the axes. As large as the chart. Nothing here takes a press but
// the selected line's handles and, while drawing, the whole of it, so the chart
// below still pans, zooms and is read.
Item {
    id: overlay
    // The ChartPane, which has what is drawn, picked and dragged. It can't be named
    // as a type here, as it is made of this.
    required property var host
    required property var view // Its CandleChartItem.
    required property var cursor // What is under the pointer, from the chart's inspectAt(),
    required property var aim // and from its pointAt().
    required property bool aiming // Whether the crosshair is shown.

    readonly property var plot: {
        void view.layoutRevision
        return view.plotGeometry()
    }
    // What a click at the pointer would make, or null.
    readonly property var sketch: {
        const kind = host.drawing ? host.drawTool : ""
        const from = host.drawAnchor
        if (kind === "" || !aim.valid)
            return null
        if (!from)
            return aiming && (kind === "hline" || kind === "vline") ? { kind: kind, time1: aim.timestamp, price1: aim.price } : null
        const to = host.drawEnd ?? aim
        const line = { kind: kind === "ray" || (kind === "channel" && !host.drawEnd) ? "trend" : kind, extendRight: kind === "ray" || kind === "fib",
                       time1: from.timestamp, price1: from.price, time2: to.timestamp, price2: to.price, offset: 0 }
        if (host.drawEnd)
            line.offset = apart(line, aim)
        return line
    }
    // From its first point to the second.
    readonly property var stretch: host.drawAnchor && sketch ? Object.assign({ kind: "trend" }, range(sketch)) : { valid: false }
    // What the axes show the reach of.
    readonly property var marked: {
        const line = host.measured ?? host.dragged ?? host.picked
        return !line ? stretch : line.kind === "hline" || line.kind === "vline" ? { valid: false } : range(line)
    }
    // Where a dragged end has snapped to, or null.
    property var snap: null

    // Of anything between two points, even on one candle.
    function range(line) {
        void view.layoutRevision
        const at = view.mapRange(line.time1, line.price1, line.time2, line.price2)
        return at.valid ? Object.assign(at, { price1: line.price1, price2: line.price2, endX: at.x2, endY: at.y2 }) : at
    }
    function place(line) {
        void view.layoutRevision
        if (!line)
            return { valid: false }
        const kind = line.kind
        if (kind === "hline") {
            const y = view.mapHorizontal(line.price1).y
            return y === undefined ? { valid: false } : { valid: true, kind: kind, x1: 0, y1: y, endX: plot.width, endY: y, strokes: [[0, y, plot.width, y]] }
        }
        const at = kind === "vline" ? view.mapRange(line.time1, line.price1, line.time1, line.price1)
                                    : view.mapTrend(line.time1, line.price1, line.time2, line.price2)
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
            const other = view.mapTrend(line.time1, line.price1 + line.offset, line.time2, line.price2 + line.offset)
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
                const y = view.mapHorizontal(price).y ?? 0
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
        const at = view.mapTrend(line.time1, line.price1, line.time2, line.price2)
        if (!at.valid)
            return 0
        const under = view.pointAt(point.snapX, at.y1 + (at.y2 - at.y1) * (point.snapX - at.x1) / (at.x2 - at.x1))
        return under.valid ? point.price - under.price : 0
    }
    function draw(position, modifiers) {
        const at = view.pointAt(position.x, position.y, host.snaps(modifiers))
        if (!at.valid || !at.inPlot)
            return
        const from = host.drawAnchor
        const tool = host.drawTool
        const point = { timestamp: at.timestamp, price: at.price }
        if (tool === "hline" || tool === "vline") {
            finish({ kind: tool, time1: at.timestamp, price1: at.price })
        } else if (!from) {
            host.drawAnchor = point
        } else if (host.drawEnd) {
            const line = { kind: tool, time1: from.timestamp, price1: from.price, time2: host.drawEnd.timestamp, price2: host.drawEnd.price, extendRight: false }
            line.offset = apart(line, at)
            if (line.offset !== 0)
                finish(line)
        } else if (at.timestamp !== from.timestamp && (!["rect", "fib"].includes(tool) || at.price !== from.price)) {
            if (tool === "channel")
                host.drawEnd = point
            else
                finish({ kind: tool === "ray" ? "trend" : tool, time1: from.timestamp, price1: from.price, time2: at.timestamp, price2: at.price,
                         offset: 0, extendRight: tool === "ray" || tool === "fib" })
        }
    }
    function finish(line) {
        host.clearTransient()
        if (!host.keepTool)
            host.toolCleared()
        add(line)
    }
    // The drawing at a place on the chart, or none. One handler for all
    // of them, as a drawing's own and the chart's would both be told.
    function select(position) {
        if (!view.pointAt(position.x, position.y).inPlot)
            return
        host.selectedDrawing = -1
        if (host.hideDrawings)
            return
        // An item of the Repeater is just an Item to qmllint.
        // qmllint disable missing-property
        for (let i = lines.count - 1; i >= 0 && host.selectedDrawing < 0; --i) {
            const line = lines.itemAt(i)
            if (near(line.at, position))
                host.selectedDrawing = line.saved.index
        }
        // qmllint enable missing-property
    }
    // Within the plot, or what is dragged would be lost from sight.
    function within(y) { return Math.max(plot.top, Math.min(plot.bottom - 1, y)) }
    function measure(start, end, open) {
        const from = view.pointAt(start.x, start.y)
        const to = view.pointAt(end.x, within(end.y))
        if (from.valid && from.inPlot && to.valid)
            host.measured = { time1: from.timestamp, price1: from.price, time2: to.timestamp, price2: to.price, open: open }
    }
    function measureTo(position) {
        const to = view.pointAt(position.x, within(position.y))
        if (to.valid)
            host.measured = Object.assign({}, host.measured, { time2: to.timestamp, price2: to.price })
    }
    // A click with Shift starts a measure, the next one ends it and one more clears
    // it. Answers whether this one did any of that.
    function tapMeasure(position, shift) {
        if (host.measuring) {
            measureTo(position)
            host.measured = Object.assign({}, host.measured, { open: false })
        } else if (shift && host.charting) {
            measure(position, position, true)
        } else if (host.measured) {
            host.measured = null
        } else {
            return false
        }
        return true
    }
    // Moves the first or second end of the selected drawing to the
    // pointer, with 3 a channel's other line, or with 0 all of it as
    // far as the pointer went.
    function drag(line, end, centroid) {
        if (!host.dragged)
            return // Cancelled, with the button still down.
        const position = view.mapFromItem(null, centroid.scenePosition)
        const next = Object.assign({}, host.dragged)
        snap = null
        if (end === 3) {
            const to = view.pointAt(position.x, within(position.y), host.snaps(centroid.modifiers))
            if (!to.valid)
                return
            next.offset = apart(next, to)
        } else if (end === 0) {
            const horizontal = line.kind === "hline"
            const press = view.mapFromItem(null, centroid.scenePressPosition)
            const start = horizontal ? place(line).y1 : press.y
            const to = horizontal ? within(start + position.y - press.y) : within(position.y)
            const moved = view.translateDrawing(horizontal, line.time1, line.price1, line.time2, line.price2,
                                                 position.x - press.x, line.kind === "vline" ? 0 : to - start)
            if (!moved.valid)
                return
            Object.assign(next, moved)
            if (host.logScale && line.offset) // Which keeps its place there as a share of the price.
                next.offset = line.offset * moved.price1 / line.price1
        } else {
            const level = (line.kind === "trend" || line.kind === "channel") && (centroid.modifiers & Qt.ShiftModifier) !== 0
            const to = view.pointAt(position.x, within(position.y), !level && host.snaps(centroid.modifiers))
            if (!to.valid)
                return
            next["price" + end] = level ? line["price" + (3 - end)] : to.price
            next["time" + end] = to.timestamp
            if (to.snapped)
                snap = { x: to.snapX, y: to.y }
        }
        if (place(next).valid) // Not with both ends on one candle.
            host.dragged = next
    }
    function drop() {
        const line = host.dragged
        snap = null
        if (!line)
            return
        if (line.copy)
            // Once the drag is over, as one drawing more replaces the item it is on.
            Qt.callLater(add, line)
        else if (line.kind === "hline")
            host.controller.updateHorizontalLine(line.index, line.price1)
        else if (line.kind === "trend")
            host.controller.updateTrendLine(line.index, line.time1, line.price1, line.time2, line.price2)
        else
            host.controller.updateShape(line.index, line.kind, line.time1, line.price1, line.time2, line.price2, line.offset)
        host.dragged = null
    }
    function add(line) {
        if (line.kind === "hline")
            host.controller.addHorizontalLine(line.price1)
        else if (line.kind === "trend")
            host.controller.addTrendLine(line.time1, line.price1, line.time2, line.price2, line.extendRight)
        else if (line.kind === "vline")
            host.controller.addShape(line.kind, line.time1, line.price1, line.time1, line.price1)
        else
            host.controller.addShape(line.kind, line.time1, line.price1, line.time2, line.price2, line.offset, line.extendRight)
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
            strokeColor: Qt.alpha(overlay.host.ink, 0.45)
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
        property color tone: overlay.host.accentInk
        readonly property string kind: at.valid ? at.kind : ""
        Stroke {
            at: ["hline", "trend", "channel"].includes(shape.kind) ? shape.at : { valid: false }
            color: shape.tone
            height: shape.kind === "hline" ? 1 / overlay.view.pixelRatio : 1
        }
        Rectangle {
            visible: shape.kind === "vline"
            x: visible ? Math.floor(shape.at.x1 * overlay.view.pixelRatio) / overlay.view.pixelRatio : 0
            width: 1 / overlay.view.pixelRatio
            height: overlay.plot.height
            color: shape.tone
        }
        Loader {
            active: shape.kind === "channel"
            sourceComponent: Item {
                id: channel
                readonly property var at: shape.kind === "channel" ? shape.at : { x1: 0, y1: 0, endX: 0, endY: 0, other: { valid: false, y1: 0, endY: 0 } }
                Shapes.Shape {
                    Shapes.ShapePath {
                        strokeColor: "transparent"
                        fillColor: Qt.alpha(shape.tone, 0.08)
                        startX: channel.at.x1
                        startY: channel.at.y1
                        PathLine { x: channel.at.endX; y: channel.at.endY }
                        PathLine { x: channel.at.endX; y: channel.at.other.endY }
                        PathLine { x: channel.at.x1; y: channel.at.other.y1 }
                    }
                }
                Stroke { at: channel.at.other; color: shape.tone }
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
                        y: Math.floor(level.y * overlay.view.pixelRatio) / overlay.view.pixelRatio
                        width: Math.max(0, (shape.at.reach ?? 0) - x)
                        height: 1 / overlay.view.pixelRatio
                        color: shape.tone
                        Label {
                            visible: parent.level.named
                            anchors { right: parent.right; bottom: parent.top; rightMargin: 4 }
                            text: parent.level.ratio + "  " + overlay.host.number(parent.level.price, overlay.view.priceDecimals)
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
        property color tone: overlay.host.ink
        property bool filled: true
        color: filled ? tone : overlay.host.paper
        border.color: tone
        radius: Math.min(4, theme.radius)
        Label {
            id: tagText
            anchors.centerIn: parent
            color: parent.filled ? overlay.host.paper : parent.tone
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
        color: overlay.host.accentInk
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
                overlay.host.measured = null
                overlay.host.dragged = Object.assign({ copy: end === 0 && (centroid.modifiers & Qt.ControlModifier) !== 0 }, line)
                overlay.drag(line, end, centroid)
            } else {
                overlay.drop()
            }
        }
        onActiveTranslationChanged: if (active) overlay.drag(line, end, centroid)
    }

    // The crosshair is its own items, so it never repaints the chart.
    DashedLine {
        objectName: "crosshair"
        visible: overlay.cursor.valid && overlay.aiming
        x: visible ? Math.floor(overlay.cursor.snapX * overlay.view.pixelRatio) / overlay.view.pixelRatio : 0
        width: 1 / overlay.view.pixelRatio
        height: overlay.plot.height
    }
    DashedLine {
        objectName: "cursorLine"
        visible: overlay.aiming
        y: visible ? Math.floor(overlay.aim.y * overlay.view.pixelRatio) / overlay.view.pixelRatio : 0
        width: overlay.plot.width
        height: 1 / overlay.view.pixelRatio
    }

    // So are the drawings.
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
            model: overlay.host.controller.drawings.length
            onCountChanged: overlay.host.clearTransient()
            delegate: Item {
                id: drawing
                objectName: "drawing" + index
                width: overlay.plot.width
                height: overlay.plot.height
                visible: !overlay.host.hideDrawings
                required property int index
                readonly property var saved: overlay.host.controller.drawings[index] ?? null
                readonly property string kind: saved?.kind ?? ""
                readonly property bool selected: saved !== null && saved.index === overlay.host.selectedDrawing
                readonly property var shown: selected && overlay.host.dragged && !overlay.host.dragged.copy ? overlay.host.dragged : saved
                readonly property var at: overlay.place(shown)
                readonly property color tone: selected ? overlay.host.accentInk : Qt.alpha(overlay.host.ink, 0.65)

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
            visible: overlay.host.dragged?.copy ?? false
            at: visible ? overlay.place(overlay.host.dragged) : { valid: false }
            tone: Qt.alpha(overlay.host.accentInk, 0.6)
        }
        // and what a click would, or at least how far that is.
        Shape {
            objectName: "preview"
            visible: at.valid
            readonly property var placed: overlay.place(overlay.sketch)
            at: placed.valid ? placed : overlay.stretch
            tone: Qt.alpha(overlay.host.accentInk, 0.6)
        }
        Dot {
            visible: overlay.stretch.valid
            x: visible ? overlay.stretch.x1 - 4 : 0
            y: visible ? overlay.stretch.y1 - 4 : 0
        }
        Rectangle {
            objectName: "snapRing"
            readonly property var at: overlay.snap ?? (overlay.host.drawing && overlay.aim.snapped ? { x: overlay.aim.snapX, y: overlay.aim.y } : null)
            visible: at !== null
            x: at ? at.x - width / 2 : 0
            y: at ? at.y - height / 2 : 0
            width: 12
            height: 12
            radius: 6
            color: "transparent"
            border.color: overlay.host.accentInk
            border.width: 1.5
        }

        Rectangle {
            id: ruler
            objectName: "ruler"
            readonly property var at: overlay.host.measured ? overlay.range(overlay.host.measured) : { valid: false }
            visible: at.valid
            // On one candle there is only a height to see.
            width: visible ? Math.max(8, Math.abs(at.x2 - at.x1)) : 0
            height: visible ? Math.max(1, Math.abs(at.y2 - at.y1)) : 0
            x: visible ? (at.x1 + at.x2 - width) / 2 : 0
            y: visible ? Math.min(at.y1, at.y2) : 0
            color: Qt.alpha(overlay.host.accentInk, 0.12)
            border.color: Qt.alpha(overlay.host.accentInk, 0.5)
        }
        Rectangle {
            visible: ruler.visible
            // Beyond the end of the measure, or before it where there is no room.
            readonly property bool down: visible && ruler.at.y2 > ruler.at.y1
            x: Math.max(4, Math.min(parent.width - width - 4, ruler.x + (ruler.width - width) / 2))
            y: Math.max(4, Math.min(parent.height - height - 4, down ? ruler.y + ruler.height + 6 : ruler.y - height - 6))
            width: rulerText.implicitWidth + 12
            height: rulerText.implicitHeight + 6
            color: Qt.alpha(overlay.host.paper, 0.92)
            border.color: overlay.host.line
            radius: Math.min(4, theme.radius)
            Label {
                id: rulerText
                objectName: "rulerText"
                anchors.centerIn: parent
                color: overlay.host.ink
                text: ruler.visible ? [overlay.host.signed(ruler.at.priceDiff, overlay.view.priceDecimals) + "  " + overlay.host.percent(ruler.at.percent),
                                       qsTr("%n candles", "", ruler.at.bars), qsTr("%n days", "", ruler.at.days)].join(" · ") : ""
                font.pixelSize: theme.textSize - 1
                font.features: ({ "tnum": 1 })
            }
        }
    }

    // On the axes: the horizontal and vertical lines, then how far what is
    // being drawn, measured or held reaches, then the pointer.
    Repeater {
        model: overlay.host.controller.drawings.length
        delegate: Item {
            id: lineTags
            required property int index
            // qmllint disable missing-property
            readonly property var drawing: lines.count > index ? lines.itemAt(index) : null
            readonly property string kind: drawing !== null && drawing.at.valid && !overlay.host.hideDrawings ? drawing.kind : ""
            readonly property color tone: drawing?.tone ?? overlay.host.ink
            readonly property bool filled: drawing?.selected ?? false
            PriceTag {
                objectName: "lineTag" + lineTags.index
                shown: lineTags.kind === "hline"
                lineY: shown ? lineTags.drawing.at.y1 : 0
                text: shown ? overlay.host.number(lineTags.drawing.shown.price1, overlay.view.priceDecimals) : ""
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
        color: Qt.alpha(overlay.host.accentInk, 0.18)
    }
    Rectangle {
        objectName: "timeSpan"
        readonly property real from: overlay.marked.valid ? Math.max(overlay.plot.left, Math.min(overlay.marked.x1, overlay.marked.x2)) : 0
        visible: overlay.marked.valid
        x: from
        y: overlay.plot.bottom
        width: visible ? Math.max(0, Math.min(overlay.plot.right, Math.max(overlay.marked.x1, overlay.marked.x2)) - from) : 0
        height: overlay.height - overlay.plot.bottom
        color: Qt.alpha(overlay.host.accentInk, 0.18)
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
                text: shown ? overlay.host.number(endTags.at["price" + (endTags.index + 1)], overlay.view.priceDecimals) : ""
                tone: overlay.host.accentInk
            }
            TimeTag {
                shown: endTags.at.valid
                lineX: shown ? endTags.at["x" + (endTags.index + 1)] : 0
                otherX: shown ? endTags.at["x" + (2 - endTags.index)] : 0
                text: shown ? endTags.at["timeText" + (endTags.index + 1)] : ""
                tone: overlay.host.accentInk
            }
        }
    }
    PriceTag {
        objectName: "cursorPriceTag"
        shown: overlay.aiming
        lineY: overlay.aim.y ?? 0
        text: shown ? overlay.host.number(overlay.aim.price, overlay.view.priceDecimals) : ""
    }
    TimeTag {
        objectName: "cursorTimeTag"
        shown: overlay.aiming && overlay.cursor.valid
        lineX: overlay.cursor.snapX ?? 0
        text: shown ? overlay.cursor.timeText : ""
    }

    TapHandler {
        id: drawTap
        enabled: overlay.host.drawing
        // Its own from the press on, for as long as that takes.
        gesturePolicy: TapHandler.ReleaseWithinBounds
        longPressThreshold: 0
        onTapped: eventPoint => overlay.draw(eventPoint.position, drawTap.point.modifiers)
    }
    TapHandler {
        enabled: overlay.host.drawing
        acceptedButtons: Qt.RightButton
        onTapped: { overlay.host.clearTransient(); overlay.host.toolCleared() }
    }
}
