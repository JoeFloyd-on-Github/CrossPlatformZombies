import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Zombies

// Statistics / Selection / Combat tabs (the MFC app's Stats, Selection and Attack History panes).
Pane {
    id: panel
    required property SimController sim
    property alias currentIndex: tabs.currentIndex
    signal flyTo(real x, real y)
    padding: 0

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        TabBar {
            id: tabs
            Layout.fillWidth: true
            TabButton { text: "Statistics" }
            TabButton { text: "Selection" }
            TabButton { text: "Combat (" + panel.sim.encounters.length + ")" }
        }
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabs.currentIndex

            // ---------------- Statistics
            ScrollView {
                clip: true
                ColumnLayout {
                    width: panel.width - 16
                    x: 8
                    spacing: 2
                    Item { height: 6 }
                    Repeater {
                        model: panel.sim.statGroups
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label { text: modelData.title; font.bold: true; topPadding: 8; color: palette.highlight }
                            Repeater {
                                model: modelData.rows
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: modelData.name; Layout.preferredWidth: 140; opacity: 0.8
                                            ToolTip.visible: tipArea.containsMouse && modelData.tip !== ""; ToolTip.text: modelData.tip
                                            MouseArea { id: tipArea; anchors.fill: parent; hoverEnabled: true } }
                                    Label { text: modelData.value; Layout.fillWidth: true; wrapMode: Text.Wrap; font.family: "monospace" }
                                }
                            }
                        }
                    }
                    Label { visible: !panel.sim.loaded; text: "Load a world to see statistics."; opacity: 0.6; topPadding: 12 }
                }
            }

            // ---------------- Selection
            ScrollView {
                clip: true
                ColumnLayout {
                    width: panel.width - 16
                    x: 8
                    spacing: 4
                    Item { height: 6 }
                    Label { visible: panel.sim.selection.length === 0; wrapMode: Text.Wrap; Layout.fillWidth: true; opacity: 0.6
                            text: "Click a person, zombie, building or road on the map. Right-click to place or remove entities." }
                    Repeater {
                        model: panel.sim.selection
                        ColumnLayout {
                            Layout.fillWidth: true
                            RowLayout {
                                Label { text: modelData.name; font.bold: true; font.pixelSize: 15; Layout.fillWidth: true }
                                Button { text: "Go to"; flat: true; onClicked: panel.flyTo(modelData.x, modelData.y) }
                                Button { text: "Clear"; flat: true; onClicked: panel.sim.clearSelection() }
                            }
                            Label { text: modelData.kind + "  at  " + modelData.x.toFixed(0) + ", " + modelData.y.toFixed(0) + " m"; opacity: 0.7 }
                            Repeater {
                                model: modelData.attributes
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: modelData.name; Layout.preferredWidth: 140; opacity: 0.8 }
                                    Label { text: modelData.value; Layout.fillWidth: true; wrapMode: Text.Wrap }
                                }
                            }
                        }
                    }
                }
            }

            // ---------------- Combat history + attack log
            SplitView {
                orientation: Qt.Vertical
                ListView {
                    id: encounterList
                    SplitView.fillHeight: true
                    clip: true
                    model: panel.sim.encounters
                    header: Label { text: "  Encounters (newest first) — click to view"; font.bold: true; padding: 6 }
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        width: encounterList.width
                        contentItem: ColumnLayout {
                            spacing: 0
                            RowLayout {
                                Label { text: "#" + modelData.id; Layout.preferredWidth: 50; font.bold: true }
                                Label { text: modelData.time; Layout.preferredWidth: 50 }
                                Label {
                                    text: modelData.status; Layout.preferredWidth: 70; font.bold: modelData.active
                                    color: modelData.status === "Turned" || modelData.status === "Killed" ? "#b00000"
                                         : modelData.active ? "#d06000" : "#207020"
                                }
                                Label { text: modelData.place; Layout.fillWidth: true; elide: Text.ElideRight }
                            }
                            Label { text: modelData.detail; opacity: 0.65; font.pixelSize: 11 }
                        }
                        onClicked: panel.flyTo(modelData.x, modelData.y)
                    }
                }
                ListView {
                    id: attackList
                    SplitView.preferredHeight: 220
                    clip: true
                    model: panel.sim.attackLog
                    header: Label { text: "  Attack log"; font.bold: true; padding: 6 }
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        width: attackList.width
                        text: modelData.text
                        font.pixelSize: 12
                        onClicked: panel.flyTo(modelData.x, modelData.y)
                    }
                }
            }
        }
    }
}
