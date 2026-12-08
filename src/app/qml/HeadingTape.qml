import QtQuick

// Heading tape for street view: a strip of degrees and compass points sliding under a fixed centre mark.
Item {
    id: root
    property real heading: 0
    property real pitch: 0
    property real eyeHeight: 1.7
    width: 360; height: 46
    readonly property real pxPerDeg: 4

    Rectangle { anchors.fill: parent; radius: 4; color: "#b0000000" }
    Canvas {
        id: tape
        anchors.fill: parent
        property real h: root.heading
        onHChanged: requestPaint()
        onPaint: {
            const c = getContext("2d");
            c.reset();
            const mid = width / 2, span = width / 2 / root.pxPerDeg + 10;
            c.strokeStyle = "#fff"; c.fillStyle = "#fff"; c.lineWidth = 1;
            c.font = "11px sans-serif"; c.textAlign = "center"; c.textBaseline = "top";
            const names = { 0: "N", 45: "NE", 90: "E", 135: "SE", 180: "S", 225: "SW", 270: "W", 315: "NW" };
            for (let d = Math.floor(h - span); d <= h + span; ++d) {
                if (d % 5 !== 0) continue;
                const x = mid + (d - h) * root.pxPerDeg, a = ((d % 360) + 360) % 360;
                const big = a % 15 === 0;
                c.beginPath(); c.moveTo(x, 4); c.lineTo(x, big ? 14 : 9); c.stroke();
                if (a % 45 === 0) {
                    c.fillStyle = a === 0 ? "#ff5252" : "#fff";
                    c.font = "bold 13px sans-serif"; c.fillText(names[a], x, 16);
                    c.fillStyle = "#fff"; c.font = "11px sans-serif";
                } else if (a % 15 === 0) c.fillText(String(a), x, 17);
            }
        }
    }
    // Fixed centre mark and readout
    Rectangle { x: parent.width / 2 - 1; y: 0; width: 2; height: 16; color: "#ffd54f" }
    Text {
        anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.bottomMargin: 2
        color: "#ffd54f"; font.pixelSize: 11; font.bold: true
        text: String(Math.round(root.heading) % 360).padStart(3, "0") + "°   pitch " + Math.round(root.pitch) + "°   eye " + root.eyeHeight.toFixed(1) + " m"
    }
}
