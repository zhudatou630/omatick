import QtQuick
import QtQuick.Controls
import "qrc:/"

// Two charts side by side, with only what a ChartPane asks for.
ApplicationWindow {
    id: win
    width: 1000; height: 500; visible: true
    property string drawTool
    property Item current: left
    property Item openedFor // What was current when the indicators were asked for.
    property bool light: false
    property bool bare: false // Nothing written over the candles.
    color: light ? "#FFFFFF" : "#131313"
    component Half: ChartPane {
        height: win.height
        paper: win.color; ink: win.light ? "#2F2F2F" : "#E5E5E5"; faint: "#AAAAAA"; line: "#333333"; accentInk: ink
        isLight: win.light; rightToLeft: false; chartPalette: ["#E2B76A", "#7AB8D9", "#C48EC4", "#8E97A4", "#7BBF9A", "#D98A6C"]
        connected: true; connectionState: 2
        showOhlc: !win.bare; showVolume: true; showCrosshair: true; showWatermark: !win.bare; showLastPriceLine: true
        rightMargin: 7; verticalMargin: 8
        drawingMagnet: false; hideDrawings: false; keepTool: false; drawTool: win.drawTool
        periods: ["Intraday", "5m", "15m", "60m", "Day", "Week", "Month"]; tools: [{ tool: "trend", name: "Trendline" }]
        active: win.current === this
        onActivated: win.current = this
        onToolCleared: win.drawTool = ""
        onOpenIndicatorsRequested: win.openedFor = win.current
    }
    Half { id: left; objectName: "left"; width: Math.floor((win.width - 1) / 2); controller: dayChart }
    Rectangle { x: left.width; width: 1; height: win.height; color: "#333333" }
    Half { objectName: "right"; x: left.width + 1; width: win.width - x; controller: hourChart }
}
