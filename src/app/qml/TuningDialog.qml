import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Zombies

// Global tuning of zombie or people behaviour (Tuning menu). Changes apply to the running world at once and to
// every world loaded later, and are remembered between runs (SimController::setTuning).
Dialog {
    id: dlg
    required property SimController sim
    property string group: "zombies"   // "zombies" or "people"
    title: group === "zombies" ? "Zombie Behaviour" : "People Behaviour"
    modal: false
    standardButtons: Dialog.Close

    ColumnLayout {
        spacing: 6
        Label {
            text: "Changes apply at once, to this world and the next ones, and are kept between runs. Hover a name for details."
            opacity: 0.7; wrapMode: Text.Wrap; Layout.preferredWidth: 560
        }
        Repeater {
            model: dlg.sim.tuningFields.filter(f => f.group === dlg.group)
            RowLayout {
                id: row
                required property var modelData
                readonly property int decimals: modelData.step < 1 ? 1 : 0
                readonly property bool changed: Math.abs(modelData.value - modelData.default) > 1e-9
                function commit(v) { if (!isNaN(v)) dlg.sim.setTuning(modelData.key, Math.max(modelData.min, Math.min(modelData.max, v))) }
                spacing: 4
                Label {
                    text: row.modelData.label; Layout.preferredWidth: 250
                    ToolTip.visible: tipArea.containsMouse; ToolTip.text: row.modelData.tip
                    MouseArea { id: tipArea; anchors.fill: parent; hoverEnabled: true }
                }
                Button { text: "−"; flat: true; implicitWidth: 28; onClicked: row.commit(row.modelData.value - row.modelData.step) }
                TextField {
                    Layout.preferredWidth: 80
                    text: Number(row.modelData.value).toFixed(row.decimals)
                    validator: DoubleValidator { bottom: row.modelData.min; top: row.modelData.max }
                    onEditingFinished: row.commit(parseFloat(text))
                }
                Button { text: "+"; flat: true; implicitWidth: 28; onClicked: row.commit(row.modelData.value + row.modelData.step) }
                Label { text: row.modelData.unit; opacity: 0.8; Layout.preferredWidth: 150 }
                Label {
                    text: row.changed ? "default " + Number(row.modelData.default).toFixed(row.decimals) : "default"
                    opacity: row.changed ? 0.9 : 0.4
                    color: row.changed ? palette.highlight : palette.windowText
                    Layout.preferredWidth: 90
                }
            }
        }
        Button {
            text: "Reset to Defaults"
            onClicked: dlg.sim.resetTuning(dlg.group)
        }
    }
}
