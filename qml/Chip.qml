import QtQuick
Rectangle {
    id: chip
    property string text
    property bool on: false
    signal clicked()
    signal scrolled(int steps)
    implicitWidth: Math.ceil(label.implicitWidth) + Theme.px(18)
    implicitHeight: Theme.px(25)
    color: on ? "#33270f" : Theme.field
    border.color: on ? "#a98a52" : area.containsMouse ? Theme.frame : Theme.line
    Label { id: label; anchors.centerIn: parent; elide: Text.ElideNone; text: chip.text; color: chip.on ? Theme.gold : Theme.dim; font.pixelSize: Theme.px(14) }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        onClicked: chip.clicked()
        onWheel: w => chip.scrolled(Math.round(w.angleDelta.y / 120))
    }
}
