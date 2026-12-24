.pragma library

// Numbers and symbols as the window writes them. A library sees no property, so
// the caller hands over the locale and the language, and is told of a new one.

// The left-to-right mark keeps a sign in front of its number, and a percent
// sign behind it, in a right-to-left window.
function number(value, decimals, locale) {
    return "\u200e" + Number(value).toLocaleString(locale, "f", decimals)
}
function signed(value, decimals, locale) {
    return (value > 0 ? "\u200e+" : "") + number(value, decimals, locale)
}
function percent(value, locale) { return signed(value, 2, locale) + "%" }
function compact(value, language, locale) {
    const units = language.startsWith("zh") ? [[1e8, "亿"], [1e4, "万"]] : [[1e9, "B"], [1e6, "M"], [1e3, "K"]]
    for (const [size, unit] of units)
        if (value >= size)
            return number(value / size, 2, locale) + unit
    return number(value, 0, locale)
}
// A symbol without its market.
function code(symbol) { return symbol.slice(0, symbol.lastIndexOf(".")) }

// The fewest of QML's pixels that are a whole number of the screen's: 5 at
// a scale of 1.6, 8 at 1.875.
function pixelGrid(ratio) {
    for (let k = 1; k <= 20; ++k)
        if (Math.abs(k * ratio - Math.round(k * ratio)) < 1e-3)
            return k
    return 1
}
