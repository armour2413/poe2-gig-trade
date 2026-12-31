import QtQuick
Rectangle {
    color: Theme.bg
    border.color: Theme.frameDark
    border.width: Theme.px(2)
    Rectangle { anchors { fill: parent; margins: Theme.px(2) } color: "transparent"; border.color: Theme.frame }
    // Small gold studs mark the corners, as on the game's panels.
    Repeater {
        model: 4
        Rectangle {
            width: Theme.px(5); height: width; rotation: 45
            color: "#8f7444"; border.color: Theme.frameDark
            x: index % 2 ? parent.width - width - Theme.px(0) : 0
            y: index > 1 ? parent.height - height : 0
        }
    }
}
