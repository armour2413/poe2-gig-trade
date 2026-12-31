import QtQuick
// How good a modifier is at a glance: its tier (for totals, those of its parts), then the roll.
Row {
    id: marks
    property var tiers: []
    property string note
    property bool good: false
    property bool unfolds: false   // a total that can show its parts
    property bool open: false
    property bool lit: false
    spacing: Theme.px(6)
    Row {
        visible: marks.tiers.length > 0
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.px(3)
        Repeater {
            model: marks.tiers.slice(0, 4)
            // Louder the better: T1 filled, T2 and T3 outlined, the rest plain.
            Rectangle {
                width: Math.ceil(name.width) + Theme.px(8); height: Theme.px(17)
                color: modelData === 1 ? Theme.gold : "transparent"
                border.color: modelData <= 2 ? Theme.gold : modelData === 3 ? Theme.frame : "transparent"
                Label { id: name; anchors.centerIn: parent; text: "T" + modelData; font.pixelSize: Theme.px(12); color: modelData === 1 ? "#15110c" : modelData === 2 ? Theme.gold : modelData === 3 ? Theme.text : Theme.dim }
            }
        }
    }
    Label { visible: text !== ""; anchors.verticalCenter: parent.verticalCenter; text: marks.note; color: marks.good ? Theme.gold : Theme.dim; font.pixelSize: Theme.px(13) }
    Rectangle {
        visible: marks.unfolds
        anchors.verticalCenter: parent.verticalCenter
        width: Theme.px(20); height: Theme.px(17)
        color: Theme.field
        border.color: marks.lit ? Theme.gold : Theme.frame
        Label { anchors.centerIn: parent; text: marks.open ? "▴" : "▾"; color: marks.lit ? Theme.gold : Theme.text; font.pixelSize: Theme.px(12) }
    }
}
