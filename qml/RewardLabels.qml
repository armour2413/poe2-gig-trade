import QtQuick
import QtQuick.Window

// Prices drawn right beside the game's Runeshape Combinations rows. Never takes a click.
Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool | Qt.WindowTransparentForInput
    color: "transparent"
    visible: app.rewardsVisible
    x: app.rewardArea.x
    y: app.rewardArea.y
    width: Math.max(1, app.rewardArea.width)
    height: Math.max(1, app.rewardArea.height)
    onVisibleChanged: if (visible) raise()

    Repeater {
        model: app.rewards
        delegate: Rectangle {
            readonly property bool best: modelData.best
            readonly property bool priced: modelData.price !== ""
            y: modelData.y - height / 2
            height: Theme.px(28)
            width: Math.ceil(content.width) + Theme.px(20)
            color: best ? "#f5302408" : "#f00b0907"
            border.color: best ? "#c9a45c" : Theme.frame
            Row {
                id: content
                anchors.centerIn: parent
                spacing: Theme.px(8)
                Label {
                    text: priced ? modelData.price : modelData.pending ? "…" : modelData.note
                    color: best ? "#ffdf9a" : !priced ? Theme.dim : modelData.share >= 0.3 ? Theme.text : "#a3967e"
                    font.pixelSize: Theme.px(priced ? 18 : 14)
                    anchors.verticalCenter: parent.verticalCenter
                }
                Label {
                    visible: modelData.each !== ""
                    text: modelData.each
                    color: Theme.dim
                    font.pixelSize: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }
    Label {
        visible: app.rewardNote !== ""
        anchors.verticalCenter: parent.verticalCenter
        text: app.rewardNote
        color: Theme.gold
        font.pixelSize: Theme.px(14)
    }
}
