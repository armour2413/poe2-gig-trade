import QtQuick
import QtQuick.Window

// The hotkeys, in one line at the top of the game after the app starts. Never takes a click.
Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool | Qt.WindowTransparentForInput
    color: "transparent"
    visible: app.welcomeVisible || content.opacity > 0
    width: Math.ceil(row.width) + Theme.px(36)
    height: Theme.px(42)
    x: app.gameArea.x + Math.round((app.gameArea.width - width) / 2)
    y: app.gameArea.y + Math.round(app.gameArea.height * 0.03)
    onVisibleChanged: if (visible) raise()

    Item {
        id: content
        anchors.fill: parent
        opacity: app.welcomeVisible ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 400 } }
        Frame { anchors.fill: parent }
        Row {
            id: row
            anchors.centerIn: parent
            spacing: Theme.px(24)
            Repeater {
                model: [{ key: "price", text: "Price check" }, { key: "expedition", text: "Expedition, essences" }, { key: "strings", text: "Saved strings" }, { key: "settings", text: "Settings" }]
                delegate: Row {
                    spacing: Theme.px(8)
                    Rectangle {
                        width: Math.ceil(keyText.width) + Theme.px(14); height: Theme.px(24)
                        color: Theme.field
                        border.color: Theme.frame
                        Label { id: keyText; anchors.centerIn: parent; text: app.keys[modelData.key]; color: Theme.gold }
                    }
                    Label { height: Theme.px(24); text: modelData.text }
                }
            }
        }
    }
}
