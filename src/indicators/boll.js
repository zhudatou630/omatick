// Bollinger bands. The deviation is of the population (divided by N, not
// N - 1), as TradingView has it. A copy of this file in
// ~/.config/omatick/indicators replaces the built-in one.
defineIndicator({
    name: "BOLL",
    params: [
        { key: "period", label: "Period", type: "number", min: 2, max: 200, step: 1, default: 20 },
        { key: "multiplier", label: "Multiplier", type: "number", min: 0.5, max: 5, step: 0.5, default: 2 },
        { key: "width", label: "Width", type: "number", min: 1, max: 3, step: 0.5, default: 1 },
        { key: "color", label: "Color", type: "color", default: 1 }
    ],
    compute(bars, p, ta) {
        const mid = ta.sma(bars.close, p.period)
        const sd = ta.stdev(bars.close, p.period)
        const upper = mid.map((m, i) => m + p.multiplier * sd[i])
        const lower = mid.map((m, i) => m - p.multiplier * sd[i])
        return [
            { type: "band", values: upper, values2: lower, color: p.color },
            { type: "line", label: "UP", values: upper, color: p.color, width: p.width },
            { type: "line", label: "MB", values: mid, color: p.color, width: p.width },
            { type: "line", label: "DN", values: lower, color: p.color, width: p.width }
        ]
    }
})
