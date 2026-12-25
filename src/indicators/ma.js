// Moving averages of the closes. A copy of this file in
// ~/.config/omatick/indicators replaces the built-in one.
defineIndicator({
    name: "MA",
    params: [
        { key: "method", label: "Method", type: "enum", options: ["SMA", "EMA"], default: "SMA" },
        { key: "periods", label: "Periods", type: "string", default: "5,10,20,60" },
        { key: "width", label: "Width", type: "number", min: 1, max: 3, step: 0.5, default: 1 },
        { key: "colors", label: "Colors", type: "colors", of: "periods", default: [0, 1, 2, 3, 4, 5] }
    ],
    compute(bars, p, ta) {
        const periods = p.periods.split(/[\s,，]+/).filter(text => text !== "").map(text => {
            const n = Number(text)
            if (!/^\d+$/.test(text) || n < 1 || n > 500)
                throw new Error(`"${text}" is not a period between 1 and 500`)
            return n
        })
        if (periods.length === 0)
            throw new Error("Enter periods between 1 and 500")
        const exponential = p.method === "EMA"
        return periods.map((n, i) => ({
            type: "line",
            label: (exponential ? "E" : "") + n,
            values: exponential ? ta.ema(bars.close, n) : ta.sma(bars.close, n),
            color: p.colors[i % p.colors.length],
            width: p.width
        }))
    }
})
