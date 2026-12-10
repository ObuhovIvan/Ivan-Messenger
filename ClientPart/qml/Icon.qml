import QtQuick
import QtQuick.Shapes
import "Icons.js" as Icons

Item {
    id: icon

    property string glyph: ""
    property color color: "#A1A1AA"
    property real size: 20

    readonly property bool vector: Icons.has(glyph)
    readonly property real factor: size / 24

    implicitWidth: size
    implicitHeight: size

    Shape {
        visible: icon.vector
        anchors.centerIn: parent
        width: icon.size
        height: icon.size
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Icons.stroke(icon.glyph) !== "" ? icon.color : "transparent"
            strokeWidth: Math.max(1.4, 2 * icon.factor)
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            scale: Qt.size(icon.factor, icon.factor)

            PathSvg {
                path: Icons.stroke(icon.glyph)
            }
        }

        ShapePath {
            strokeColor: "transparent"
            fillColor: icon.color
            scale: Qt.size(icon.factor, icon.factor)

            PathSvg {
                path: Icons.fill(icon.glyph)
            }
        }
    }

    Text {
        visible: !icon.vector
        anchors.centerIn: parent
        text: icon.glyph
        color: icon.color
        font.pixelSize: icon.size
        font.bold: true
    }
}
