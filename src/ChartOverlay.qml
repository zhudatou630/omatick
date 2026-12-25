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
        const tool = host.drawing ? host.drawTool : ""
        const from = host.drawAnchor
        if (tool === "" || !aim.valid)
            return null
        if (!from)
            return aiming && (tool === "hline" || tool === "vline") ? made(aim, aim) : null
        const line = made(from, host.drawEnd ?? aim)
        if (host.drawEnd)
            line.offset = third(line, aim)
        else if (tool === "channel")
            line.kind = "trend"
        return line
    }
    // From its first point to the second.
    readonly property var stretch: host.drawAnchor && sketch ? Object.assign({ kind: "trend" }, range(sketch)) : { valid: false }
    // What the axes show the reach of.
    readonly property var marked: {
        const line = host.measured ?? host.dragged ?? host.picked
        if (line?.kind === "ratio") // From the target to the stop.
            return range(Object.assign({}, line, { price1: line.price1 + line.offset }))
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
            return y === undefined ? { valid: false } : { valid: true, kind: kind, style: line.style, x1: 0, y1: y, endX: plot.width, endY: y, strokes: [[0, y, plot.width, y]] }
        }
        const at = kind === "vline" ? view.mapRange(line.time1, line.price1, line.time1, line.price1)
                 : kind === "ratio" ? view.mapRange(line.time1, line.price1, line.time2, line.price2)
                                    : view.mapTrend(line.time1, line.price1, line.time2, line.price2)
        if (!at.valid)
            return at
        at.kind = kind
        at.style = line.style
        if (kind === "ratio") {
            const risk = line.price2 - line.price1
            const y = view.mapHorizontal(line.price1 + line.offset).y
            // The target is across the entry from the stop, or still to be set.
            if (y === undefined || at.bars === 0 || risk === 0 || risk * line.offset > 0)
                return { valid: false }
            at.other = { valid: true, x1: at.x1, y1: y, x2: at.x2, y2: y }
            at.reward = -line.offset / risk
            at.gain = line.offset / Math.abs(line.price1) * 100
            at.loss = risk / Math.abs(line.price1) * 100
            at.strokes = [at.y1, at.y2, y].map(each => [at.x1, each, at.x2, each])
            return at
        }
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
            // Parallel to see, which on a logarithmic axis is as much in proportion.
            const beside = price => host.logScale ? price * (1 + line.offset / earlier(line)) : price + line.offset
            const other = view.mapTrend(line.time1, beside(line.price1), line.time2, beside(line.price2))
            if (!other.valid)
                return other
            end(other)
            at.other = other
            at.strokes.push([other.x1, other.y1, other.endX, other.endY])
        } else if (kind === "fib") {
            if (!line.style.joined)
                at.strokes = []
            // Back from the later end, to the earlier one.
            const [from, to] = line.time1 < line.time2 ? [line.price1, line.price2] : [line.price2, line.price1]
            at.reach = line.extendRight ? Math.max(at.x2, plot.width) : at.x2
            let last = -Infinity
            // A logarithmic axis has no place for those at zero and less.
            at.levels = line.style.levels.filter(level => level.shown && (!host.logScale || to + (from - to) * level.ratio > 0))
                            .map(level => level.ratio).sort((a, b) => a - b).map(ratio => {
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
    function earlier(line) { return line.time1 <= line.time2 ? line.price1 : line.price2 }
    // How far above the line between the two ends a point is, in price at the earlier.
    function apart(line, point) {
        const at = view.mapTrend(line.time1, line.price1, line.time2, line.price2)
        if (!at.valid)
            return 0
        const under = view.pointAt(point.snapX, at.y1 + (at.y2 - at.y1) * (point.snapX - at.x1) / (at.x2 - at.x1))
        return !under.valid ? 0 : host.logScale ? earlier(line) * (point.price / under.price - 1) : point.price - under.price
    }
    // What the tool in use makes of two points.
    function made(from, to) {
        const tool = host.drawTool
        const kind = tool === "ray" ? "trend" : tool
        const usual = host.drawingDefaults[kind]
        const line = { kind: kind, style: usual.style, extendRight: tool === "ray" || usual.extendRight,
                       time1: from.timestamp, price1: from.price, time2: to.timestamp, price2: to.price, offset: 0 }
        // The stop is often right under the entry, which leaves no width to see.
        if (kind === "ratio" && line.time1 === line.time2)
            line.time2 = view.translateDrawing(false, line.time1, line.price1, line.time1, line.price1, 160, 0).time1 ?? line.time2
        return line
    }
    // The offset a third point gives it, 0 where it can't be.
    function third(line, point) {
        if (line.kind !== "ratio")
            return apart(line, point)
        const offset = point.price - line.price1
        return offset * (line.price2 - line.price1) < 0 ? offset : 0
    }
    function draw(position, modifiers) {
        const at = view.pointAt(position.x, position.y, host.snaps(modifiers))
        if (!at.valid || !at.inPlot)
            return
        const from = host.drawAnchor
        const tool = host.drawTool
        const point = { timestamp: at.timestamp, price: at.price }
        if (tool === "hline" || tool === "vline") {
            finish(made(at, at))
        } else if (!from) {
            host.drawAnchor = point
        } else if (host.drawEnd) {
            const line = made(from, host.drawEnd)
            line.offset = third(line, at)
            if (line.offset !== 0)
                finish(line)
        } else if (tool === "ratio" ? at.price !== from.price : at.timestamp !== from.timestamp && (!["rect", "fib"].includes(tool) || at.price !== from.price)) {
            if (tool === "channel" || tool === "ratio")
                host.drawEnd = point
            else
                finish(made(from, at))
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
            next.offset = line.kind === "ratio" ? to.price - next.price1 : apart(next, to)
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
            if (line.kind === "ratio" && end === 1) // The target stays where it is.
                next.offset = line.price1 + line.offset - next.price1
            if (line.kind === "channel" && host.logScale) // As wide as it was.
                next.offset = line.offset / earlier(line) * earlier(next)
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
            Qt.callLater(host.controller.copyDrawing, line.index, line.time1, line.price1, line.time2, line.price2, line.offset)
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

    // The color a drawing has been given, or else the one it would have.
    function toneOf(line, usual) { return shade(line?.style?.color ?? -1, usual) }
    // Of a number in the palette, or a color's own code.
    function shade(color, usual) { return typeof color === "string" ? color : color < 0 ? usual : host.drawingPalette[color] }
    // In whole pixels of the screen, and the thinnest is just one of them.
    function hairline(width) { return (width > 1 ? Math.round(width * view.pixelRatio) : 1) / view.pixelRatio }
    // How far before a line it begins to be in its middle, in those as well.
    function half(thick) { return Math.floor(thick * view.pixelRatio / 2) / view.pixelRatio }
    // From where to where along a stroke it is in sight, or its dashes would go
    // on for as long as a steep one does.
    function seen(at, shift) {
        const dx = at.endX - at.x1
        const dy = at.endY - at.y1
        const length = Math.hypot(dx, dy)
        let from = 0
        let to = length
        for (const [start, way, most] of [[at.x1 + shift, dx, plot.width], [at.y1, dy, plot.height]]) {
            if (way === 0) {
                if (start < 0 || start > most)
                    return [0, 0]
                continue
            }
            const one = -start / way * length
            const other = (most - start) / way * length
            from = Math.max(from, Math.min(one, other))
            to = Math.min(to, Math.max(one, other))
        }
        return from < to ? [from, to] : [0, 0]
    }

    // From (x1, y1) to (endX, endY) of what the chart's map functions answer.
    component Stroke: Rectangle {
        id: stroke
        required property var at
        property color tone
        property bool dashed: false
        visible: at.valid
        x: at.valid ? at.x1 : 0
        y: at.valid ? at.y1 - overlay.half(height) : 0
        width: at.valid ? Math.hypot(at.endX - at.x1, at.endY - at.y1) : 0
        height: 1
        transformOrigin: Item.Left
        rotation: at.valid ? Math.atan2(at.endY - at.y1, at.endX - at.x1) * 180 / Math.PI : 0
        antialiasing: rotation !== 0
        color: dashed ? "transparent" : tone
        Loader {
            active: stroke.dashed && stroke.at.valid
            sourceComponent: Shapes.Shape {
                id: dashes
                readonly property var part: stroke.at.valid ? overlay.seen(stroke.at, stroke.parent?.x ?? 0) : [0, 0]
                Shapes.ShapePath {
                    strokeColor: stroke.tone
                    strokeWidth: stroke.height
                    strokeStyle: Shapes.ShapePath.DashLine
                    dashPattern: [6 / stroke.height, 4 / stroke.height]
                    dashOffset: dashes.part[0] % 10 / stroke.height
                    capStyle: Shapes.ShapePath.FlatCap
                    fillColor: "transparent"
                    startX: dashes.part[0]
                    startY: stroke.height / 2
                    PathLine { x: dashes.part[1]; y: stroke.height / 2 }
                }
            }
        }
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

    // How far it is from the price at `from` to the one at `to`, between x and x + width.
    component Way: Rectangle {
        required property real from
        required property real to
        required property color tone
        y: Math.min(from, to)
        height: Math.abs(to - from)
        color: Qt.alpha(tone, 0.14)
    }
    // Beyond the end of that.
    component Percent: Label {
        required property real from
        required property real to
        y: to < from ? to - height - 3 : to + 3
        horizontalAlignment: Text.AlignHCenter
        font.pixelSize: theme.textSize - 1
        font.features: ({ "tnum": 1 })
    }
    // From the entry to the target and to the stop, and how the one way compares
    // with the other.
    component Ratio: Item {
        id: ratio
        required property var at
        required property var look
        readonly property var nothing: ({ x1: 0, x2: 0, y1: 0, y2: 0, other: { y1: 0 }, reward: 0, gain: 0, loss: 0, strokes: [] })
        // Whichever of the two is the target.
        readonly property color above: overlay.shade(look.color, overlay.host.drawingPalette[4])
        readonly property color below: overlay.shade(look.color2, overlay.host.drawingPalette[6])
        readonly property bool long: at.y2 > at.y1
        readonly property color targetTone: long ? above : below
        readonly property color stopTone: long ? below : above
        x: Math.min(at.x1, at.x2)
        width: Math.abs(at.x2 - at.x1)
        Way { width: ratio.width; from: ratio.at.y1; to: ratio.at.other.y1; tone: ratio.targetTone }
        Way { width: ratio.width; from: ratio.at.y1; to: ratio.at.y2; tone: ratio.stopTone }
        Repeater {
            model: 3
            delegate: Stroke {
                required property int index
                readonly property real level: ratio.at.strokes[index]?.[1] ?? 0
                at: ({ valid: true, x1: 0, y1: level, endX: ratio.width, endY: level })
                tone: index === 0 ? overlay.host.faint : index === 1 ? ratio.stopTone : ratio.targetTone
                height: ratio.look.width
                dashed: ratio.look.dashed
            }
        }
        Percent {
            objectName: "gain"
            visible: ratio.at.reward > 0
            width: ratio.width
            from: ratio.at.y1
            to: ratio.at.other.y1
            text: overlay.host.percent(ratio.at.gain)
            color: ratio.targetTone
        }
        Percent {
            objectName: "loss"
            width: ratio.width
            from: ratio.at.y1
            to: ratio.at.y2
            text: overlay.host.percent(ratio.at.loss)
            color: ratio.stopTone
        }
        Rectangle {
            visible: ratio.at.reward > 0
            x: (ratio.width - width) / 2
            y: ratio.at.y1 - height / 2
            width: rewardText.implicitWidth + 12
            height: rewardText.implicitHeight + 4
            color: Qt.alpha(overlay.host.paper, 0.92)
            border.color: overlay.host.line
            radius: Math.min(4, theme.radius)
            Label {
                id: rewardText
                objectName: "reward"
                anchors.centerIn: parent
                text: overlay.host.number(ratio.at.reward, 2)
                color: overlay.host.ink
                font.features: ({ "tnum": 1 })
            }
        }
    }

    // A drawing, or one in the making, at what overlay.place() answers.
    component Shape: Item {
        id: shape
        required property var at
        property color tone: overlay.host.accentInk
        readonly property string kind: at.valid ? at.kind : ""
        // A stretch between two points has none.
        readonly property var look: at.style ?? ({ color: -1, color2: -1, width: 1, dashed: false, border: true, fill: true })
        Stroke {
            at: shape.kind === "hline" || shape.kind === "trend" || (shape.kind === "channel" && shape.look.border) ? shape.at : { valid: false }
            tone: shape.tone
            dashed: shape.look.dashed
            height: shape.kind === "hline" ? overlay.hairline(shape.look.width) : shape.look.width
        }
        Rectangle {
            visible: shape.kind === "vline" && !shape.look.dashed
            x: visible ? Math.floor(shape.at.x1 * overlay.view.pixelRatio) / overlay.view.pixelRatio - overlay.half(width) : 0
            width: overlay.hairline(shape.look.width)
            height: overlay.plot.height
            color: shape.tone
        }
        Stroke {
            at: shape.kind === "vline" && shape.look.dashed ? { valid: true, x1: shape.at.x1, y1: 0, endX: shape.at.x1, endY: overlay.plot.height } : { valid: false }
            tone: shape.tone
            dashed: true
            height: shape.look.width
        }
        Loader {
            active: shape.kind === "channel"
            sourceComponent: Item {
                id: channel
                readonly property var at: shape.kind === "channel" ? shape.at : { x1: 0, y1: 0, endX: 0, endY: 0, other: { valid: false, y1: 0, endY: 0 } }
                Shapes.Shape {
                    Shapes.ShapePath {
                        strokeColor: "transparent"
                        fillColor: shape.look.fill ? Qt.alpha(shape.tone, 0.08) : "transparent"
                        startX: channel.at.x1
                        startY: channel.at.y1
                        PathLine { x: channel.at.endX; y: channel.at.endY }
                        PathLine { x: channel.at.endX; y: channel.at.other.endY }
                        PathLine { x: channel.at.x1; y: channel.at.other.y1 }
                    }
                }
                Stroke { at: shape.look.border ? channel.at.other : { valid: false }; tone: shape.tone; dashed: shape.look.dashed; height: shape.look.width }
            }
        }
        Loader {
            active: shape.kind === "fib"
            sourceComponent: Item {
                Stroke { at: shape.look.joined ? shape.at : { valid: false }; tone: Qt.alpha(shape.tone, shape.tone.a * 0.4) }
                Repeater {
                    model: shape.at.levels?.length ?? 0
                    delegate: Stroke {
                        required property int index
                        readonly property var level: shape.at.levels?.[index] ?? { ratio: 0, price: 0, y: 0, named: false }
                        readonly property real across: Math.floor(level.y * overlay.view.pixelRatio) / overlay.view.pixelRatio
                        at: shape.at.valid ? { valid: true, x1: shape.at.x1, y1: across, endX: shape.at.reach ?? shape.at.x1, endY: across } : { valid: false }
                        tone: shape.tone
                        dashed: shape.look.dashed
                        height: overlay.hairline(shape.look.width)
                        Label {
                            visible: parent.level.named
                            anchors { right: parent.right; bottom: parent.top; rightMargin: 4 }
                            text: [...(shape.look.ratios ? [parent.level.ratio] : []),
                                   ...(shape.look.percents ? [Number((parent.level.ratio * 100).toFixed(2)) + "%"] : []),
                                   ...(shape.look.prices ? [overlay.host.number(parent.level.price, overlay.view.priceDecimals)] : [])].join("  ")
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
            color: shape.look.fill ? Qt.alpha(shape.tone, 0.08) : "transparent"
            border.color: shape.tone
            border.width: shape.look.border && !shape.look.dashed ? shape.look.width : 0
        }
        Repeater {
            model: shape.kind === "rect" && shape.look.border && shape.look.dashed ? 4 : 0
            delegate: Stroke {
                required property int index
                readonly property var ends: shape.at.strokes?.[index] ?? [0, 0, 0, 0]
                at: ({ valid: true, x1: ends[0], y1: ends[1], endX: ends[2], endY: ends[3] })
                tone: shape.tone
                dashed: true
                height: shape.look.width
            }
        }
        Loader {
            active: shape.kind === "ratio"
            sourceComponent: Ratio { at: shape.kind === "ratio" ? shape.at : nothing; look: shape.look }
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
        x: Math.round(Math.max(overlay.plot.left, Math.min(Math.floor(overlay.plot.right - width), center - width / 2)))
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
        x: visible ? Math.floor(overlay.aim.snapX * overlay.view.pixelRatio) / overlay.view.pixelRatio : 0
        width: 1 / overlay.view.pixelRatio
        height: overlay.plot.height
    }
    DashedLine {
        objectName: "cursorLine"
        visible: overlay.aiming
        x: overlay.plot.left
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
            model: overlay.host.drawings.length
            onCountChanged: overlay.host.clearTransient()
            delegate: Item {
                id: drawing
                objectName: "drawing" + index
                width: overlay.plot.width
                height: overlay.plot.height
                visible: !overlay.host.hideDrawings
                required property int index
                readonly property var saved: overlay.host.drawings[index] ?? null
                readonly property string kind: saved?.kind ?? ""
                readonly property bool selected: saved !== null && saved.index === overlay.host.selectedDrawing
                readonly property var shown: selected && overlay.host.dragged && !overlay.host.dragged.copy ? overlay.host.dragged : saved
                readonly property var at: overlay.place(shown)
                readonly property color tone: overlay.toneOf(saved, selected ? overlay.host.accentInk : Qt.alpha(overlay.host.ink, 0.65))

                Shape { at: drawing.at; tone: drawing.tone }
                // Those without ends to hold have this to say that they are selected.
                Dot {
                    visible: drawing.selected && drawing.at.valid && (drawing.kind === "hline" || drawing.kind === "vline")
                    x: (visible && drawing.kind === "vline" ? drawing.at.x1 : overlay.plot.width / 2) - 4
                    y: (visible && drawing.kind === "hline" ? drawing.at.y1 : overlay.plot.height / 2) - 4
                }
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
                        // The ends change places when one is dragged past the other, but
                        // an entry stays one.
                        readonly property bool swapped: drawing.kind !== "ratio" && drawing.shown !== null && drawing.shown.time1 > drawing.shown.time2
                        readonly property bool first: (index === 0) !== swapped
                        // The third is in the middle of a channel's other line, or of the target.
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
            tone: Qt.alpha(overlay.toneOf(overlay.host.dragged, overlay.host.accentInk), 0.6)
        }
        // and what a click would, or at least how far that is.
        Shape {
            objectName: "preview"
            visible: at.valid
            readonly property var placed: overlay.place(overlay.sketch)
            at: placed.valid ? placed : overlay.stretch
            tone: Qt.alpha(overlay.toneOf(overlay.sketch, overlay.host.accentInk), 0.6)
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
        model: overlay.host.drawings.length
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
        objectName: "entryTag"
        readonly property var line: overlay.host.measured ? null : overlay.host.dragged ?? overlay.host.picked
        shown: line?.kind === "ratio" && overlay.marked.valid
        lineY: shown ? overlay.place(line).y1 ?? -1 : 0 // Which follows the axis.
        text: shown ? overlay.host.number(line.price1, overlay.view.priceDecimals) : ""
        tone: overlay.host.accentInk
        filled: false
    }
    PriceTag {
        objectName: "cursorPriceTag"
        shown: overlay.aiming
        lineY: overlay.aim.y ?? 0
        text: shown ? overlay.host.number(overlay.aim.price, overlay.view.priceDecimals) : ""
        filled: !cursorPercentTag.shown
    }
    // On the intraday chart's left axis, where the price is second to it.
    PriceTag {
        id: cursorPercentTag
        objectName: "cursorPercentTag"
        shown: overlay.aiming && overlay.plot.left > 0
        lineY: overlay.aim.y ?? 0
        x: 2
        width: overlay.plot.left - 6
        text: shown ? overlay.host.percent((overlay.aim.price / overlay.view.prevClose - 1) * 100) : ""
    }
    TimeTag {
        objectName: "cursorTimeTag"
        shown: overlay.aiming && overlay.cursor.valid
        lineX: overlay.aim.snapX ?? 0
        text: shown ? overlay.aim.timeText : ""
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
