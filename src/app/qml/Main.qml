import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import Zombies

ApplicationWindow {
    id: win
    required property SimController sim
    width: 1500; height: 950
    visible: true
    title: "CrossPlatformZombies" + (sim.loaded ? " — " + sim.worldInfo.split("  |  ")[0] : "")

    function openTuning(group) { tuningDialog.group = group; tuningDialog.open() }   // Also --tuning (testing)
    function stepLabel(s) { return s < 60 ? s + " s" : (s / 60) + " min" }
    function speedLabel(x) { return x > 0 ? x + "x" : "Unlimited" }

    // ------------------------------------------------------------------ Actions
    Action { id: runAction; text: sim.running ? "&Pause" : "&Run"; shortcut: "F5"; enabled: sim.loaded; onTriggered: sim.toggleRun() }
    Action { id: stepAction; text: "Single &Step"; shortcut: "F10"; enabled: sim.loaded; onTriggered: sim.stepOnce() }
    Action { id: newAction; text: "&New World..."; shortcut: StandardKey.New; onTriggered: newWorldDialog.open() }
    Action { id: openAction; text: "&Open Save..."; shortcut: StandardKey.Open; onTriggered: openDialog.open() }
    Action { id: saveAction; text: "&Save As..."; shortcut: StandardKey.Save; enabled: sim.loaded; onTriggered: saveDialog.open() }

    menuBar: MenuBar {
        Menu {
            title: "&File"
            MenuItem { action: newAction }
            MenuItem { action: openAction }
            MenuItem { action: saveAction }
            MenuSeparator {}
            MenuItem { text: "&Quit"; onTriggered: Qt.quit() }
        }
        Menu {
            title: "&Simulation"
            MenuItem { action: runAction }
            MenuItem { action: stepAction }
            MenuSeparator {}
            Menu {
                title: "Time Step"
                Repeater {
                    model: sim.stepPresets()
                    MenuItem { text: stepLabel(modelData); checkable: true; checked: Math.abs(sim.stepSeconds - modelData) < 1e-6; onTriggered: sim.stepSeconds = modelData }
                }
            }
            Menu {
                title: "Speed"
                Repeater {
                    model: sim.speedPresets()
                    MenuItem { text: speedLabel(modelData); checkable: true; checked: sim.speed === modelData; onTriggered: sim.setSpeed(modelData) }
                }
            }
            MenuSeparator {}
            MenuItem { text: "Slow Down for Combat in View"; checkable: true; checked: sim.slowMo; onTriggered: sim.slowMo = checked }
            MenuItem { text: "Highlight Combat"; checkable: true; checked: overlay.highlightCombat; onTriggered: overlay.highlightCombat = checked }
            MenuItem { text: "Show Labels"; checkable: true; checked: overlay.showLabels; onTriggered: overlay.showLabels = checked }
            MenuItem { text: "Show Road Names"; checkable: true; checked: overlay.showRoadNames; onTriggered: overlay.showRoadNames = checked }
        }
        Menu {
            title: "&Build"
            enabled: sim.loaded
            Menu {
                title: "Barrier"
                Repeater {
                    model: sim.barrierTypes()
                    MenuItem { text: modelData + "..."; onTriggered: { sim.beginTool("barrier", index); map.forceActiveFocus() } }
                }
            }
            Menu {
                title: "Generator"
                Repeater {
                    model: sim.generatorSizes()
                    MenuItem { text: modelData + "..."; onTriggered: { sim.beginTool("generator", index); map.forceActiveFocus() } }
                }
            }
            MenuItem { text: "Run Cable from Selected Generator..."; enabled: sim.selectedGeneratorId >= 0; onTriggered: { sim.beginTool("cable"); map.forceActiveFocus() } }
            MenuSeparator {}
            MenuItem { text: "Form Group from Selection..."; enabled: sim.multiCount > 1; onTriggered: { sidePanel.currentIndex = 1 } }
            MenuItem { text: "Assign Home to Selection..."; enabled: sim.multiCount > 0 || sim.selectedHumanId >= 0 || sim.selectedGroupId >= 0
                       onTriggered: { sim.beginTool("home"); map.forceActiveFocus() } }
        }
        Menu {
            title: "&Tuning"
            MenuItem { text: "&Zombie Behaviour..."; onTriggered: { tuningDialog.group = "zombies"; tuningDialog.open() } }
            MenuItem { text: "&People Behaviour..."; onTriggered: { tuningDialog.group = "people"; tuningDialog.open() } }
            MenuSeparator {}
            MenuItem { text: "Reset All to Defaults"; onTriggered: win.sim.resetTuning("") }
        }
        Menu {
            title: "&View"
            MenuItem { text: "Top-down (T)"; onTriggered: map.setCamera(-1, 89.5, -1) }
            MenuItem { text: "Perspective"; onTriggered: map.setCamera(-1, 50, -1) }
            MenuItem { text: "Reset View (Home)"; onTriggered: map.resetCamera() }
            MenuItem { text: "Street View (V)"; checkable: true; checked: map.streetView; onTriggered: map.streetView = checked }
            MenuItem { text: "Face North (N)"; onTriggered: map.faceNorth() }
            MenuItem { text: "Follow Selection (F)"; checkable: true; checked: map.following; enabled: win.sim.selectedHumanId >= 0 || win.sim.selectedZombieId >= 0 || win.sim.selectedGroupId >= 0
                       onTriggered: map.following = checked }
            MenuItem { text: "Turn Left 15° (Q)"; onTriggered: map.rotateBy(-15) }
            MenuItem { text: "Turn Right 15° (E)"; onTriggered: map.rotateBy(15) }
            MenuSeparator {}
            MenuItem { text: "Always Daylight (rendering only)"; checkable: true; checked: win.sim.alwaysDaylight
                       onTriggered: { win.sim.alwaysDaylight = checked; settings.alwaysDaylight = checked; map.update() } }
            MenuItem { text: "Photo-realistic World"; checkable: true; checked: win.sim.photoreal
                       onTriggered: { win.sim.photoreal = checked; settings.photoreal = checked; map.update() } }
            MenuItem { text: "Photo-realistic People (3D)"; checkable: true; enabled: win.sim.avatarsAvailable; checked: win.sim.showAvatars
                       onTriggered: { win.sim.showAvatars = checked; settings.showAvatars = checked; map.update() } }
            MenuItem { text: "Side Panel"; checkable: true; checked: sidePanel.visible; onTriggered: sidePanel.visible = checked }
        }
    }

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            spacing: 4
            ToolButton { action: runAction; text: sim.running ? "⏸ Pause" : "▶ Run" }
            ToolButton { action: stepAction; text: "⏭ Step" }
            ToolSeparator {}
            Label { text: "Step" }
            ComboBox {
                id: stepBox
                enabled: sim.loaded
                model: sim.stepPresets().map(stepLabel)
                currentIndex: sim.stepPresets().findIndex(s => Math.abs(s - sim.stepSeconds) < 1e-6)
                onActivated: (i) => sim.stepSeconds = sim.stepPresets()[i]
                implicitWidth: 95
            }
            Label { text: "Speed" }
            ComboBox {
                enabled: sim.loaded
                model: sim.speedPresets().map(speedLabel)
                currentIndex: sim.speedPresets().indexOf(sim.speed)
                onActivated: (i) => sim.setSpeed(sim.speedPresets()[i])
                implicitWidth: 115
            }
            ToolSeparator {}
            ToolButton { text: "Top-down"; onClicked: map.setCamera(-1, 89.5, -1) }
            ToolButton { text: "3D"; onClicked: map.setCamera(-1, 50, -1) }
            ToolButton { text: "Reset view"; onClicked: map.resetCamera() }
            ToolButton { text: "Photo"; checkable: true; checked: win.sim.photoreal
                         ToolTip.visible: hovered; ToolTip.text: "Photo-realistic world (procedural buildings, streets, trees and water over the GIS shapes)"
                         onClicked: { win.sim.photoreal = checked; settings.photoreal = checked; map.update() } }
            Item { Layout.fillWidth: true }
            Label { text: map.backendName + "  |  " + map.renderStats; rightPadding: 12; opacity: 0.75 }
        }
    }

    // ------------------------------------------------------------------ Main area
    SplitView {
        anchors.fill: parent

        Item {
            SplitView.fillWidth: true
            MapItem {
                id: map
                objectName: "map"
                anchors.fill: parent
                controller: win.sim
                focus: true
                onClicked: (x, y, r) => { win.sim.selectAt(x, y, r); if (win.sim.selection.length > 0) sidePanel.currentIndex = 1 }
                onContextMenuRequested: (x, y, sx, sy) => { contextMenu.wx = x; contextMenu.wy = y; contextMenu.popup(map, sx, sy) }
            }
            OverlayItem { id: overlay; anchors.fill: parent; map: map }

            // Orientation: compass rose overhead, heading tape in street view; camera buttons below the rose.
            Compass {
                visible: win.sim.loaded && !map.streetView
                anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 12
                heading: map.headingDeg
                onClickedNorth: map.faceNorth()
            }
            HeadingTape {
                visible: win.sim.loaded && map.streetView
                anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.topMargin: 8
                heading: map.headingDeg; pitch: map.pitchDeg; eyeHeight: map.viewHeight
            }
            NavPad {
                visible: win.sim.loaded
                map: map
                anchors.right: parent.right; anchors.rightMargin: 12
                y: 124
            }

            Pane {   // Map tool in use: what to do, the barrier type (changeable while drawing), finish / undo / cancel
                visible: win.sim.tool !== ""
                anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.bottomMargin: 36
                padding: 8
                background: Rectangle { color: "#e8202428"; radius: 6 }
                RowLayout {
                    spacing: 6
                    Label {
                        color: "white"
                        text: win.sim.tool === "barrier" ? "Click points along the barrier (" + win.sim.toolPointCount + "). Click the first point or C to close it."
                            : win.sim.tool === "generator" ? "Click where to put the generator."
                            : win.sim.tool === "cable" ? "Click a street, building or substation within 40 m of the cable's reach."
                            : "Click the building that will be their home."
                    }
                    ComboBox {
                        visible: win.sim.tool === "barrier" || win.sim.tool === "generator"
                        model: win.sim.tool === "generator" ? win.sim.generatorSizes() : win.sim.barrierTypes()
                        currentIndex: win.sim.toolType
                        onActivated: (i) => { win.sim.toolType = i; map.forceActiveFocus() }
                        implicitWidth: 210
                        focusPolicy: Qt.NoFocus
                    }
                    Button { visible: win.sim.tool === "barrier"; text: "Undo"; enabled: win.sim.toolPointCount > 0; focusPolicy: Qt.NoFocus; onClicked: win.sim.toolUndo() }
                    Button { visible: win.sim.tool === "barrier"; text: "Close shape"; enabled: win.sim.toolPointCount >= 3; focusPolicy: Qt.NoFocus; onClicked: win.sim.toolFinish(true) }
                    Button { visible: win.sim.tool === "barrier"; text: "Finish line"; enabled: win.sim.toolPointCount >= 2; focusPolicy: Qt.NoFocus; onClicked: win.sim.toolFinish(false) }
                    Button { text: win.sim.tool === "barrier" ? "Done" : "Cancel"; focusPolicy: Qt.NoFocus; onClicked: win.sim.cancelTool() }
                }
            }

            Rectangle {   // COMBAT IN VIEW banner
                visible: win.sim.combatInFocus && map.viewWidthMeters <= 3000
                anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.topMargin: map.streetView ? 60 : 8
                width: bannerLabel.implicitWidth + 24; height: bannerLabel.implicitHeight + 10
                color: "#b40000"; radius: 4
                Label {
                    id: bannerLabel; anchors.centerIn: parent; color: "white"; font.bold: true
                    text: "COMBAT IN VIEW" + (win.sim.slowMoActive ? "  —  slow motion" : "")
                }
            }
            Rectangle {   // Loading / welcome overlay
                visible: !win.sim.loaded
                anchors.centerIn: parent
                width: welcome.implicitWidth + 48; height: welcome.implicitHeight + 32
                radius: 8; color: "#e0202428"
                ColumnLayout {
                    id: welcome
                    anchors.centerIn: parent
                    spacing: 10
                    Label { color: "white"; font.pixelSize: 16; text: win.sim.busy ? win.sim.progress : "No world loaded" }
                    Label { visible: !win.sim.busy && win.sim.progress !== ""; color: "#ffb0b0"; text: win.sim.progress }
                    RowLayout {
                        visible: !win.sim.busy
                        Button { action: newAction }
                        Button { action: openAction }
                    }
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

        SidePanel {
            id: sidePanel
            objectName: "sidePanel"
            SplitView.preferredWidth: 380
            SplitView.minimumWidth: 260
            sim: win.sim
            map: map
            onFlyTo: (x, y) => map.flyTo(x, y, 600)
        }
    }

    footer: ToolBar {
        RowLayout {
            anchors.fill: parent
            Label { text: win.sim.loaded ? win.sim.status : win.sim.progress; leftPadding: 8; Layout.fillWidth: true; elide: Text.ElideRight }
            Label { text: win.sim.worldInfo; rightPadding: 8; opacity: 0.7 }
        }
    }

    // ------------------------------------------------------------------ Popups and dialogs
    Menu {
        id: contextMenu
        property real wx: 0
        property real wy: 0
        MenuItem { text: "Place Zombie Here"; onTriggered: win.sim.placeZombie(contextMenu.wx, contextMenu.wy) }
        MenuItem { text: "Place Human Here"; onTriggered: win.sim.placeHuman(contextMenu.wx, contextMenu.wy) }
        MenuSeparator {}
        MenuItem { text: "Remove Nearest Zombie"; onTriggered: win.sim.removeNearest(contextMenu.wx, contextMenu.wy, 50, false) }
        MenuItem { text: "Remove Nearest Human"; onTriggered: win.sim.removeNearest(contextMenu.wx, contextMenu.wy, 50, true) }
        MenuSeparator {}
        // Drops (ResourceType: 0 gun, 1 water, 2 food, 3 ammunition, 4 bow, 5 arrows, 6 hand weapon; kind = GunType,
        // BowType or MeleeType; amount = rounds, arrows or person-days). On a building it goes into its stores.
        function drop(type, kind, amount) { win.sim.placeResource(contextMenu.wx, contextMenu.wy, type, kind, amount) }
        Menu {
            title: "Drop Weapon"
            MenuItem { text: "Handgun (50 rounds)"; onTriggered: contextMenu.drop(0, 1, 50) }
            MenuItem { text: "Shotgun (50 shells)"; onTriggered: contextMenu.drop(0, 2, 50) }
            MenuItem { text: "Hunting Rifle (50 rounds)"; onTriggered: contextMenu.drop(0, 3, 50) }
            MenuSeparator {}
            MenuItem { text: "Homemade Bow (12 arrows)"; onTriggered: contextMenu.drop(4, 1, 12) }
            MenuItem { text: "Hunting Bow (12 arrows)"; onTriggered: contextMenu.drop(4, 2, 12) }
            MenuItem { text: "Crossbow (12 bolts)"; onTriggered: contextMenu.drop(4, 3, 12) }
            MenuSeparator {}
            MenuItem { text: "Kitchen Knife"; onTriggered: contextMenu.drop(6, 1, 1) }
            MenuItem { text: "Hammer"; onTriggered: contextMenu.drop(6, 2, 1) }
            MenuItem { text: "Baseball Bat"; onTriggered: contextMenu.drop(6, 3, 1) }
            MenuItem { text: "Homemade Spear"; onTriggered: contextMenu.drop(6, 4, 1) }
            MenuItem { text: "Crowbar"; onTriggered: contextMenu.drop(6, 5, 1) }
            MenuItem { text: "Machete"; onTriggered: contextMenu.drop(6, 6, 1) }
            MenuItem { text: "Axe"; onTriggered: contextMenu.drop(6, 7, 1) }
        }
        Menu {
            title: "Drop Ammunition"
            MenuItem { text: "1 Box (50 rounds)"; onTriggered: contextMenu.drop(3, 0, 50) }
            MenuItem { text: "5 Boxes (250 rounds)"; onTriggered: contextMenu.drop(3, 0, 250) }
            MenuItem { text: "20 Boxes (1,000 rounds)"; onTriggered: contextMenu.drop(3, 0, 1000) }
            MenuItem { text: "Ammo Cans (5,000 rounds)"; onTriggered: contextMenu.drop(3, 0, 5000) }
            MenuSeparator {}
            MenuItem { text: "12 Arrows"; onTriggered: contextMenu.drop(5, 0, 12) }
            MenuItem { text: "24 Arrows"; onTriggered: contextMenu.drop(5, 0, 24) }
            MenuItem { text: "100 Arrows"; onTriggered: contextMenu.drop(5, 0, 100) }
        }
        Menu {
            title: "Drop Water"
            MenuItem { text: "1 Person-Day (2 bottles)"; onTriggered: contextMenu.drop(1, 0, 1) }
            MenuItem { text: "5 Person-Days"; onTriggered: contextMenu.drop(1, 0, 5) }
            MenuItem { text: "20 Person-Days"; onTriggered: contextMenu.drop(1, 0, 20) }
            MenuItem { text: "100 Person-Days"; onTriggered: contextMenu.drop(1, 0, 100) }
        }
        Menu {
            title: "Drop Food"
            MenuItem { text: "1 Person-Day (3 cans)"; onTriggered: contextMenu.drop(2, 0, 1) }
            MenuItem { text: "5 Person-Days"; onTriggered: contextMenu.drop(2, 0, 5) }
            MenuItem { text: "20 Person-Days"; onTriggered: contextMenu.drop(2, 0, 20) }
            MenuItem { text: "100 Person-Days"; onTriggered: contextMenu.drop(2, 0, 100) }
        }
    }

    Settings { id: settings; property string lastPack: ""; property string lastSaveFolder: ""; property bool showAvatars: false
        property bool photoreal: false
        property bool alwaysDaylight: false
        Component.onCompleted: { win.sim.showAvatars = showAvatars || win.sim.avatarsRequested(); win.sim.photoreal = photoreal || win.sim.photorealRequested(); win.sim.alwaysDaylight = alwaysDaylight || win.sim.daylightRequested() } }

    FileDialog {
        id: saveDialog
        fileMode: FileDialog.SaveFile
        nameFilters: ["Zombie saves (*.zsim)"]
        defaultSuffix: "zsim"
        onAccepted: win.sim.saveTo(win.sim.urlToPath(selectedFile))
    }
    FileDialog {
        id: openDialog
        fileMode: FileDialog.OpenFile
        nameFilters: ["Zombie saves (*.zsim)", "All files (*)"]
        onAccepted: win.sim.loadSave(win.sim.urlToPath(selectedFile))
    }
    TuningDialog {
        id: tuningDialog
        sim: win.sim
        x: 40; y: 60
    }
    NewWorldDialog {
        id: newWorldDialog
        sim: win.sim
        anchors.centerIn: parent
        lastPack: settings.lastPack
        onCreate: (pack, humans, zombies, date, hour, gunRate, useRegionData, lateDays) => {
            settings.lastPack = pack
            win.sim.loadPack(pack, humans, zombies, date, hour, gunRate, useRegionData, lateDays)
        }
    }

    Connections {
        target: win.sim
        function onMessage(text) { toast.text = text; toast.open() }
        function onLoadedChanged() { map.forceActiveFocus() }
    }
    Popup {
        id: toast
        property alias text: toastLabel.text
        x: (win.width - width) / 2; y: win.height - height - 80
        padding: 10
        background: Rectangle { color: "#e0202428"; radius: 6 }
        Label { id: toastLabel; color: "white" }
        Timer { running: toast.visible; interval: 3000; onTriggered: toast.close() }
    }
}
