import QtQuick
import QtQuick.Controls

// Compass rose for the overhead views: the needle points to map north; click to face north.
Item {
    id: root
    property real heading: 0       // Direction the view faces (degrees, 0 = north, clockwise)
    signal clickedNorth()
    width: 84; height: 84

    Rectangle { anchors.fill: parent; radius: width / 2; color: "#c8ffffff"; border.color: "#60000000"; border.width: 1 }
    Canvas {
        id: rose
        anchors.fill: parent
        rotation: -root.heading        // North stays on map north as the view turns
        antialiasing: true
        onPaint: {
            const c = getContext("2d"), r = width / 2;
            c.reset();
            c.translate(r, r);
            // Ticks every 30 degrees
            c.strokeStyle = "#555"; c.lineWidth = 1;
            for (let a = 0; a < 360; a += 30) {
                const t = a * Math.PI / 180, l = a % 90 === 0 ? 8 : 4;
                c.beginPath(); c.moveTo(Math.sin(t) * (r - 2), -Math.cos(t) * (r - 2));
                c.lineTo(Math.sin(t) * (r - 2 - l), -Math.cos(t) * (r - 2 - l)); c.stroke();
            }
            // Star: north half red, the others grey
            const pts = [[0, -(r - 14)], [6, 0], [0, r - 14], [-6, 0]];
            const side = [[r - 18, 0], [0, 5], [-(r - 18), 0], [0, -5]];
            c.fillStyle = "#9aa0a6"; c.beginPath(); c.moveTo(side[0][0], side[0][1]);
            for (const p of side) c.lineTo(p[0], p[1]); c.closePath(); c.fill();
            c.fillStyle = "#c62828"; c.beginPath(); c.moveTo(0, -(r - 14)); c.lineTo(6, 0); c.lineTo(-6, 0); c.closePath(); c.fill();
            c.fillStyle = "#37474f"; c.beginPath(); c.moveTo(0, r - 14); c.lineTo(6, 0); c.lineTo(-6, 0); c.closePath(); c.fill();
            // Cardinal letters
            c.fillStyle = "#222"; c.font = "bold 11px sans-serif"; c.textAlign = "center"; c.textBaseline = "middle";
            const L = [["N", 0], ["E", 90], ["S", 180], ["W", 270]];
            for (const [s, a] of L) {
                const t = a * Math.PI / 180;
                c.save(); c.translate(Math.sin(t) * (r - 18), -Math.cos(t) * (r - 18)); c.rotate(t);
                c.fillStyle = s === "N" ? "#c62828" : "#222"; c.fillText(s, 0, 0); c.restore();
            }
        }
    }
    Text {   // Heading readout under the rose
        anchors.top: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.topMargin: 2
        text: Math.round(root.heading) % 360 + "°"; font.pixelSize: 11; color: "white"; style: Text.Outline; styleColor: "#000"
    }
    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.clickedNorth()
                ToolTip.visible: containsMouse; ToolTip.text: "Face north (N)"; hoverEnabled: true }
}
