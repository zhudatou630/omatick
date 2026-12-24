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
    component Half: ChartPane {
        width: 499; height: 500
        paper: "#131313"; ink: "#E5E5E5"; faint: "#AAAAAA"; line: "#333333"; accentInk: "#E5E5E5"
        isLight: false; rightToLeft: false; chartPalette: ["#E2B76A", "#7AB8D9", "#C48EC4", "#8E97A4", "#7BBF9A", "#D98A6C"]
        connected: true; connectionState: 2
        showOhlc: true; showVolume: true; showCrosshair: true; showWatermark: true; showLastPriceLine: true
        drawingMagnet: false; hideDrawings: false; keepTool: false; drawTool: win.drawTool
        periods: ["Intraday", "5m", "15m", "60m", "Day", "Week", "Month"]; tools: [{ tool: "trend", name: "Trendline" }]
        active: win.current === this
        onActivated: win.current = this
        onToolCleared: win.drawTool = ""
        onOpenIndicatorsRequested: win.openedFor = win.current
    }
    Half { id: left; objectName: "left"; controller: dayChart }
    Half { objectName: "right"; x: 501; controller: hourChart }
}
