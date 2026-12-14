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
    property var map: null           // For the Follow button
    padding: 0

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        TabBar {
            id: tabs
            Layout.fillWidth: true
            TabButton { text: "Statistics" }
            TabButton { text: "Selection" }
            TabButton { text: "Groups (" + panel.sim.groups.length + ")" }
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
                    width: panel.width - 28   // Room for the scroll bar
                    x: 8
                    spacing: 4
                    Item { height: 6 }
                    Label { visible: panel.sim.selection.length === 0; wrapMode: Text.Wrap; Layout.fillWidth: true; opacity: 0.6
                            text: "Click a person, zombie, building or road on the map. Shift + drag a box to pick several people (Ctrl as well to add to them). Right-click to place or remove entities." }
                    Repeater {
                        model: panel.sim.selection
                        ColumnLayout {
                            Layout.fillWidth: true
                            RowLayout {
                                Label { text: modelData.name; font.bold: true; font.pixelSize: 15; Layout.fillWidth: true; elide: Text.ElideRight }
                                Button { text: "Go to"; flat: true; onClicked: panel.flyTo(modelData.x, modelData.y) }
                                Button {
                                    visible: panel.map !== null && (modelData.kind === "Human" || modelData.kind === "Zombie" || modelData.kind === "Group")
                                    text: "Follow (F)"; flat: true; checkable: true
                                    checked: panel.map !== null && panel.map.following
                                    onToggled: panel.map.following = checked
                                    ToolTip.visible: hovered; ToolTip.text: "Keep them in view: the map re-centres when they leave it"
                                }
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
                            // ---- Actions for groups, box selections, barriers, generators
                            Flow {
                                id: actions
                                Layout.fillWidth: true
                                Layout.topMargin: 6
                                spacing: 4
                                property var sel: modelData
                                property string kind: modelData.kind
                                // A group
                                Button { visible: actions.kind === "Group"; text: "Rename..."; onClicked: { renameDialog.groupId = actions.sel.id; renameDialog.name = actions.sel.name; renameDialog.open() } }
                                Button { visible: actions.kind === "Group"; text: "Set home..."
                                         ToolTip.visible: hovered; ToolTip.text: "Click a building on the map: the group shelters there at night"
                                         onClicked: panel.sim.beginTool("home") }
                                Button { visible: actions.kind === "Group"; text: "Let them choose leader"; onClicked: panel.sim.setGroupLeader(actions.sel.id, -1) }
                                Button { visible: actions.kind === "Group"; text: "Disband"; onClicked: panel.sim.disbandGroup(actions.sel.id) }
                                // People picked with the box
                                Button { visible: actions.kind === "People"; text: "Form group..."; onClicked: { renameDialog.groupId = -1; renameDialog.name = ""; renameDialog.open() } }
                                Button { visible: actions.kind === "People" && panel.sim.groups.length > 0; text: "Add to group..."; onClicked: addMenu.popup() }
                                Button { visible: actions.kind === "People"; text: "Leave groups"; onClicked: panel.sim.removeSelectionFromGroups() }
                                Button { visible: actions.kind === "People" || actions.kind === "Human"; text: "Assign home..."
                                         ToolTip.visible: hovered; ToolTip.text: "Click a building on the map to make it their home"
                                         onClicked: panel.sim.beginTool("home") }
                                // A barrier
                                Button { visible: actions.kind === "Barrier"; text: "Repair"; onClicked: panel.sim.repairBarrier(actions.sel.id) }
                                Button { visible: actions.kind === "Barrier"; text: "Remove"; onClicked: panel.sim.removeBarrier(actions.sel.id) }
                                // A generator
                                Button { visible: actions.kind === "Generator"; text: "Run cable..."
                                         ToolTip.visible: hovered; ToolTip.text: "Click a street, building or substation within reach to connect it"
                                         onClicked: panel.sim.beginTool("cable") }
                                Button { visible: actions.kind === "Generator"; text: "Disconnect"; onClicked: panel.sim.disconnectGenerator(actions.sel.id) }
                                Button { visible: actions.kind === "Generator"; text: "Refuel"; onClicked: panel.sim.refuelGenerator(actions.sel.id) }
                                Button { visible: actions.kind === "Generator"; text: "Start"; onClicked: panel.sim.setGeneratorRunning(actions.sel.id, true) }
                                Button { visible: actions.kind === "Generator"; text: "Stop"; onClicked: panel.sim.setGeneratorRunning(actions.sel.id, false) }
                                Button { visible: actions.kind === "Generator"; text: "Remove"; onClicked: panel.sim.removeGenerator(actions.sel.id) }
                                Menu {
                                    id: addMenu
                                    Repeater {
                                        model: panel.sim.groups
                                        MenuItem { text: modelData.name + " (" + modelData.members + ")"; onTriggered: panel.sim.addSelectionToGroup(modelData.id) }
                                    }
                                }
                            }
                            // ---- People: inside a building, in a group, or picked with the box (click a name to select them)
                            readonly property bool listsPeople: modelData.kind === "Building" || modelData.kind === "Group" || modelData.kind === "People"
                            Label { visible: parent.listsPeople; font.bold: true; topPadding: 10; color: palette.highlight
                                    text: (modelData.kind === "Building" ? "Inside (" : modelData.kind === "Group" ? "Members (" : "People (")
                                          + (modelData.people ? modelData.people.length : 0) + ")" }
                            Label { visible: parent.listsPeople && (!modelData.people || modelData.people.length === 0); text: "Nobody"; opacity: 0.6 }
                            Repeater {
                                id: peopleList
                                property var sel: modelData
                                model: parent.listsPeople ? modelData.people : []
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    ItemDelegate {
                                        Layout.fillWidth: true
                                        padding: 2; leftPadding: 4
                                        contentItem: Label { text: modelData.text; wrapMode: Text.Wrap; color: palette.link }
                                        onClicked: panel.sim.selectHuman(modelData.id)
                                        ToolTip.visible: hovered; ToolTip.text: "Select " + modelData.text.split(",")[0]
                                    }
                                    Button { visible: peopleList.sel.kind === "Group" && modelData.text.indexOf("(leader)") < 0; text: "Lead"; flat: true
                                             ToolTip.visible: hovered; ToolTip.text: "Make them the group's leader"
                                             onClicked: panel.sim.setGroupLeader(peopleList.sel.id, modelData.id) }
                                    Button { visible: peopleList.sel.kind === "People"; text: "\u2715"; flat: true; implicitWidth: 28
                                             ToolTip.visible: hovered; ToolTip.text: "Drop from the selection"
                                             onClicked: panel.sim.unselectPerson(modelData.id) }
                                }
                            }
                            // ---- Editing: quick actions, then every editable field
                            Label { visible: panel.sim.editFields.length > 0; text: "Edit (values as of selection or last change)"; font.bold: true; topPadding: 10; color: palette.highlight }
                            Label { visible: panel.sim.editFields.length > 0 && modelData.kind === "Human"; text: "Name, age and ID are fixed."; opacity: 0.6 }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 4
                                visible: panel.sim.editFields.length > 0
                                property string kind: modelData.kind
                                Button { visible: parent.kind === "Human"; text: "Heal"; onClicked: { panel.sim.setField("health", 100); panel.sim.setField("energy", 1) } }
                                Button { visible: parent.kind === "Human"; text: "Supply"; onClicked: { panel.sim.setField("food", 7); panel.sim.setField("water", 7) } }
                                Button { visible: parent.kind === "Human"; text: "Arm"; onClicked: { panel.sim.setField("guns", 1); panel.sim.setField("ammo", 50) } }
                                Button { visible: parent.kind === "Human"; text: "Infect"; onClicked: panel.sim.setField("infected", 1) }
                                Button { visible: parent.kind === "Human"; text: "Kill"; onClicked: panel.sim.setField("health", 0) }
                                Button { visible: parent.kind === "Zombie"; text: "Destroy"; onClicked: panel.sim.setField("health", 0) }
                                Button { visible: parent.kind === "Building"; text: "Repair"; onClicked: panel.sim.setField("destroyed", 0) }
                                Button { visible: parent.kind === "Building"; text: "Destroy"; onClicked: panel.sim.setField("destroyed", 1) }
                                Button { visible: parent.kind === "Building"; text: "Empty stores"
                                         onClicked: { for (const k of ["food", "water", "guns", "ammo"]) panel.sim.setField(k, 0) } }
                            }
                            Repeater {
                                model: panel.sim.editFields
                                RowLayout {
                                    id: editRow
                                    Layout.fillWidth: true
                                    required property var modelData
                                    readonly property bool isBool: modelData.kind === 2
                                    readonly property bool isChoice: modelData.kind === 3
                                    readonly property int decimals: modelData.kind === 1 ? 0 : (modelData.max <= 1 ? 2 : 1)
                                    function commit(v) { panel.sim.setField(modelData.key, Math.max(modelData.min, Math.min(modelData.max, v))) }
                                    Label { text: editRow.modelData.label; Layout.preferredWidth: 130; opacity: 0.8 }
                                    Switch { visible: editRow.isBool; checked: editRow.modelData.value >= 0.5
                                             onToggled: editRow.commit(checked ? 1 : 0) }
                                    ComboBox { visible: editRow.isChoice; Layout.preferredWidth: 180
                                               model: editRow.isChoice ? editRow.modelData.options : []
                                               currentIndex: editRow.modelData.value
                                               onActivated: (index) => editRow.commit(index) }
                                    Button { visible: !editRow.isBool && !editRow.isChoice; text: "\u2212"; flat: true; implicitWidth: 28
                                             onClicked: editRow.commit(editRow.modelData.value - editRow.modelData.step) }
                                    TextField {
                                        visible: !editRow.isBool && !editRow.isChoice
                                        Layout.preferredWidth: 80
                                        text: Number(editRow.modelData.value).toFixed(editRow.decimals)
                                        validator: DoubleValidator { bottom: editRow.modelData.min; top: editRow.modelData.max }
                                        onEditingFinished: editRow.commit(parseFloat(text))
                                    }
                                    Button { visible: !editRow.isBool && !editRow.isChoice; text: "+"; flat: true; implicitWidth: 28
                                             onClicked: editRow.commit(editRow.modelData.value + editRow.modelData.step) }
                                    Item { Layout.fillWidth: true }
                                }
                            }
                        }
                    }
                }
            }

            // ---------------- Groups (largest first; click to select, double-click to go there)
            ListView {
                id: groupList
                clip: true
                model: panel.sim.groups
                header: Label { width: groupList.width; wrapMode: Text.Wrap; padding: 6; opacity: 0.75
                                text: "Click a group to select it (its members are ringed on the map). Shift + drag on the map to pick people and form your own." }
                ScrollBar.vertical: ScrollBar {}
                delegate: ItemDelegate {
                    width: groupList.width
                    highlighted: panel.sim.selectedGroupId === modelData.id
                    contentItem: ColumnLayout {
                        spacing: 0
                        RowLayout {
                            Label { text: modelData.name; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                            Label { text: modelData.members + (modelData.members === 1 ? " person" : " people") }
                        }
                        Label { text: "Leader: " + modelData.leader + (modelData.player ? "   (yours)" : "") + "   spread " + modelData.radius.toFixed(0) + " m"
                                opacity: 0.65; font.pixelSize: 11 }
                    }
                    onClicked: { panel.sim.selectGroup(modelData.id); panel.currentIndex = 1 }
                    onDoubleClicked: { panel.sim.selectGroup(modelData.id); panel.flyTo(modelData.x, modelData.y) }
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

    Dialog {   // Name a new group (groupId < 0) or rename one
        id: renameDialog
        property int groupId: -1
        property alias name: nameField.text
        title: groupId < 0 ? "Form a group" : "Rename group"
        modal: true
        anchors.centerIn: Overlay.overlay
        standardButtons: Dialog.Ok | Dialog.Cancel
        ColumnLayout {
            Label { text: renameDialog.groupId < 0 ? "Name (leave empty for a street name):" : "Name:" }
            TextField { id: nameField; Layout.preferredWidth: 260; onAccepted: renameDialog.accept() }
        }
        onOpened: nameField.forceActiveFocus()
        onAccepted: groupId < 0 ? panel.sim.createGroupFromSelection(name) : panel.sim.renameGroup(groupId, name)
    }
}
