import QtQuick
// The game's separators fade out towards both ends.
Rectangle {
    width: parent.width
    height: 1
    gradient: Gradient {
        orientation: Gradient.Horizontal
        GradientStop { position: 0; color: "transparent" }
        GradientStop { position: 0.25; color: Theme.frame }
        GradientStop { position: 0.75; color: Theme.frame }
        GradientStop { position: 1; color: "transparent" }
    }
}
