import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Zombies

ApplicationWindow {
    id: win
    width: 1400; height: 900
    visible: true
    title: "CrossPlatformZombies"

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            ToolButton { text: "Run" }
            ToolButton { text: "Pause" }
            ToolButton { text: "Step" }
            Item { Layout.fillWidth: true }
            Label { text: "Renderer: " + map.backendName; rightPadding: 12 }
        }
    }

    SplitView {
        anchors.fill: parent

        MapItem {
            id: map
            SplitView.fillWidth: true
            NumberAnimation on angle { from: 0; to: 360; duration: 6000; loops: Animation.Infinite }
        }

        Pane {
            SplitView.preferredWidth: 320
            ColumnLayout {
                anchors.fill: parent
                Label { text: "Statistics"; font.bold: true }
                Label { text: "Simulation panels arrive in M4."; wrapMode: Text.Wrap; Layout.fillWidth: true }
                Item { Layout.fillHeight: true }
            }
        }
    }

    footer: Label { padding: 6; text: "Stopped"; }
}
