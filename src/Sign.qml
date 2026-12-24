import QtQuick
import QtQuick.Shapes

// A sign of thin lines, drawn on a grid of 18 by 18.
Shape {
    id: sign
    required property string icon
    required property color tone
    width: 18
    height: 18
    scale: theme.textSize / 12
    preferredRendererType: Shape.CurveRenderer
    ShapePath {
        strokeColor: sign.tone
        strokeWidth: 1.15
        fillColor: "transparent"
        capStyle: ShapePath.RoundCap
        joinStyle: ShapePath.RoundJoin
        PathSvg { path: sign.icon }
    }
}
