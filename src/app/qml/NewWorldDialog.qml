import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Zombies

// Replaces the MFC SimSettingsDlg: the region comes from a region pack (built with `zsim fetch`), the rest
// are the simulation's start parameters.
Dialog {
    id: dlg
    title: "New World"
    modal: true
    standardButtons: Dialog.Ok | Dialog.Cancel
    required property SimController sim
    property string lastPack: ""
    signal create(string pack, int humans, int zombies, string date, real hour, real gunRate, bool useRegionData, real lateDays)

    onAboutToShow: if (packField.text === "") packField.text = lastPack
    onAccepted: create(packField.text, censusPop.checked ? -1 : humans.value, zombies.value, dateField.text, hour.value / 100,
                       gunRate.value / 100, regionData.checked, lateDays.value)

    GridLayout {
        columns: 3
        columnSpacing: 10
        rowSpacing: 8

        Label { text: "Region pack" }
        TextField { id: packField; Layout.preferredWidth: 380; placeholderText: "Folder made by: zsim fetch --out ..." }
        Button { text: "Browse..."; onClicked: folderDialog.open() }

        Label { text: "Humans" }
        RowLayout {
            Layout.columnSpan: 2
            SpinBox { id: humans; from: 0; to: 2000000; stepSize: 1000; value: 100000; editable: true; enabled: !censusPop.checked }
            CheckBox { id: censusPop; text: "Census population"; checked: true; enabled: regionData.checked
                       ToolTip.visible: hovered; ToolTip.text: "Everyone who lives in the region per the 2020 Census (needs census data in the pack)" }
        }

        Label { text: "Zombies" }
        SpinBox { id: zombies; from: 0; to: 100000; value: 10; editable: true; Layout.columnSpan: 2 }

        Label { text: "Start date" }
        TextField {
            id: dateField; Layout.columnSpan: 2; inputMask: "9999-99-99"
            text: new Date().toISOString().slice(0, 10)
        }

        Label { text: "Start time (h)" }
        SpinBox {
            id: hour; from: 0; to: 2375; stepSize: 25; value: 1000; editable: true; Layout.columnSpan: 2
            textFromValue: (v) => { const h = Math.floor(v / 100), m = Math.round((v % 100) * 0.6); return h + ":" + (m < 10 ? "0" : "") + m }
            valueFromText: (t) => { const p = t.split(":"); return parseInt(p[0]) * 100 + Math.round((parseInt(p[1] || "0")) / 0.6) }
        }

        Label { text: "Gun rate (%)" }
        SpinBox { id: gunRate; from: 0; to: 100; value: 5; editable: true; Layout.columnSpan: 2 }

        Label { text: "Late stage (days)" }
        RowLayout {
            Layout.columnSpan: 2
            SpinBox { id: lateDays; from: 0; to: 730; stepSize: 7; value: 0; editable: true
                      ToolTip.visible: hovered
                      ToolTip.text: "0 = the outbreak starts now. Otherwise the world starts this many days in: a few percent survive, " +
                                    "in groups round fortified buildings with caches; zombies have decayed and many buildings are ruins." }
            Label { text: lateDays.value > 0 ? "Zombie count comes from the dead" : ""; opacity: 0.7 }
        }

        Label { text: "Model" }
        CheckBox {
            id: regionData; Layout.columnSpan: 2; checked: true
            text: "Use region data: census homes, LODES jobs, real stores/police/hospitals, building heights, NOAA climate, terrain slope"
            ToolTip.visible: hovered; ToolTip.text: "Off = the original MFC model on the same map (for comparisons)"
        }

        Label {
            Layout.columnSpan: 3; Layout.preferredWidth: 520; wrapMode: Text.Wrap; opacity: 0.7
            text: "Region packs hold the OSM, elevation, land-cover and census data for an area and work offline. " +
                  "Create one with: zsim fetch --out <folder> --lat <lat> --lon <lon> --radius <metres>"
        }
    }

    FolderDialog {
        id: folderDialog
        onAccepted: packField.text = dlg.sim.urlToPath(selectedFolder)
    }
}
