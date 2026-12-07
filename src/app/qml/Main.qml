import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Zombies

ApplicationWindow {
    id: win
    required property SimController sim
    width: 1400; height: 900
    visible: true
    title: "CrossPlatformZombies"

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            ToolButton { text: sim.running ? "Pause" : "Run"; enabled: sim.loaded; onClicked: sim.toggleRun() }
            ToolButton { text: "Step"; enabled: sim.loaded; onClicked: sim.stepOnce() }
            ToolSeparator {}
            Label { text: "Speed" }
            ComboBox {
                enabled: sim.loaded
                model: ["1x", "10x", "60x", "600x", "Unlimited"]
                currentIndex: 2
                onActivated: (i) => sim.setSpeed([1, 10, 60, 600, 0][i])
            }
            ToolSeparator {}
            ToolButton { text: "Top-down"; onClicked: map.setCamera(-1, 89.5, -1) }
            ToolButton { text: "Perspective"; onClicked: map.setCamera(-1, 50, -1) }
            ToolButton { text: "Reset view"; onClicked: map.resetCamera() }
            Item { Layout.fillWidth: true }
            Label { text: map.backendName + "  |  " + map.renderStats; rightPadding: 12; opacity: 0.8 }
        }
    }

    MapItem {
        id: map
        objectName: "map"
        anchors.fill: parent
        controller: win.sim
        focus: true

        Rectangle {   // Loading overlay
            visible: !win.sim.loaded
            anchors.centerIn: parent
            width: loadLabel.implicitWidth + 40; height: loadLabel.implicitHeight + 24
            radius: 6; color: "#cc202428"
            Label {
                id: loadLabel
                anchors.centerIn: parent
                color: "white"
                text: win.sim.progress !== "" ? win.sim.progress : "Start with --pack <region pack folder>"
            }
        }
        Label {      // Attribution required by the OSM licence
            anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 4
            text: "© OpenStreetMap contributors · USGS 3DEP · NLCD · U.S. Census Bureau"
            font.pixelSize: 11
            background: Rectangle { color: "#b0ffffff" }
            padding: 3
        }
    }

    footer: ToolBar {
        RowLayout {
            anchors.fill: parent
            Label { text: win.sim.loaded ? win.sim.status : win.sim.progress; leftPadding: 8; Layout.fillWidth: true; elide: Text.ElideRight }
            Label { text: win.sim.worldInfo; rightPadding: 8; opacity: 0.7 }
        }
    }
}
