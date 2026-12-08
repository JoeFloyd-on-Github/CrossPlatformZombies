import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// On-map camera buttons: turn, tilt, zoom / eye height, and street view.
Pane {
    id: root
    required property var map
    padding: 4
    background: Rectangle { color: "#c8ffffff"; radius: 6; border.color: "#40000000" }
    GridLayout {
        columns: 3; rowSpacing: 2; columnSpacing: 2
        component B: ToolButton { focusPolicy: Qt.NoFocus; implicitWidth: 30; implicitHeight: 28; font.pixelSize: 14; ToolTip.visible: hovered; ToolTip.delay: 400 }
        B { text: "⟲"; ToolTip.text: "Turn left (Q, Shift+←)"; onClicked: root.map.rotateBy(-15); autoRepeat: true }
        B { text: "▲"; ToolTip.text: root.map.streetView ? "Look up" : "Tilt towards the horizon (Shift+↑)"; autoRepeat: true
            onClicked: root.map.tiltBy(root.map.streetView ? 5 : -5) }
        B { text: "⟳"; ToolTip.text: "Turn right (E, Shift+→)"; onClicked: root.map.rotateBy(15); autoRepeat: true }
        B { text: "+"; ToolTip.text: root.map.streetView ? "Lower the eye (PgUp)" : "Zoom in (PgUp, wheel)"; onClicked: root.map.zoomBy(1 / 1.25); autoRepeat: true }
        B { text: "▼"; ToolTip.text: root.map.streetView ? "Look down" : "Tilt to straight down (Shift+↓)"; autoRepeat: true
            onClicked: root.map.tiltBy(root.map.streetView ? -5 : 5) }
        B { text: "−"; ToolTip.text: root.map.streetView ? "Raise the eye (PgDn)" : "Zoom out (PgDn, wheel)"; onClicked: root.map.zoomBy(1.25); autoRepeat: true }
        B { Layout.columnSpan: 3; Layout.fillWidth: true; font.pixelSize: 12
            text: root.map.streetView ? "Overhead (V)" : "Street view (V)"
            ToolTip.text: root.map.streetView ? "Back to the overhead view" : "Stand at the view centre at eye height; ↑↓ walk, ←→ turn"
            onClicked: root.map.toggleStreetView() }
    }
}
