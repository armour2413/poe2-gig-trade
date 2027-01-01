import QtQuick
import QtQuick.Window

// What changed in each version. Opens by itself the first time a new one runs.
Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    readonly property int room: app.changelogArea.height   // on its own, as moving the window must not touch its height
    visible: app.changelogVisible
    x: app.changelogArea.x
    y: app.changelogArea.y
    width: Math.max(1, app.changelogArea.width)
    height: Math.max(1, body.implicitHeight + body.pad)
    onHeightChanged: app.setWindowHeight("changelog", height)
    onVisibleChanged: if (visible) { raise(); flick.contentY = 0; app.setWindowHeight("changelog", height) }

    Frame { anchors.fill: parent }

    Column {
        id: body
        readonly property real pad: Theme.px(14)
        x: pad; y: Theme.px(3)
        width: parent.width - 2 * pad
        spacing: Theme.px(10)

        Header {
            window: "changelog"
            x: -body.pad + Theme.px(3); width: body.width + 2 * (body.pad - Theme.px(3))
            title: "What's new"
            subtitle: "Version " + app.version
            tint: Theme.gold
            onClosed: app.closeChangelog()
        }

        Flickable {
            id: flick
            width: parent.width
            height: Math.min(contentHeight, win.room - Theme.px(120))
            contentHeight: entries.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
                id: entries
                width: flick.width - Theme.px(10)
                spacing: Theme.px(16)
                Repeater {
                    model: app.changelog
                    delegate: Column {
                        id: entry
                        required property var modelData
                        required property int index
                        width: entries.width
                        spacing: Theme.px(5)
                        Row {
                            spacing: Theme.px(8)
                            Label { id: number; text: entry.modelData.version; color: Theme.gold; font.pixelSize: Theme.px(17) }
                            Label { anchors.baseline: number.baseline; text: entry.modelData.date; color: Theme.dim; font.pixelSize: Theme.px(13) }
                            Label { anchors.baseline: number.baseline; visible: entry.index < app.newEntries; text: "new"; color: Theme.warn; font.pixelSize: Theme.px(13) }
                        }
                        Repeater {
                            model: entry.modelData.groups
                            delegate: Column {
                                id: group
                                required property var modelData
                                width: entry.width
                                spacing: Theme.px(3)
                                Heading { text: group.modelData.title }
                                Repeater {
                                    model: group.modelData.items
                                    delegate: Item {
                                        id: change
                                        required property string modelData
                                        width: group.width
                                        height: words.height
                                        Label { text: "•"; color: Theme.heading; font.pixelSize: Theme.px(14) }
                                        Label {
                                            id: words
                                            x: Theme.px(13); width: parent.width - x
                                            wrapMode: Text.WordWrap; elide: Text.ElideNone
                                            textFormat: Text.PlainText
                                            text: change.modelData
                                            font.pixelSize: Theme.px(14)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // Shows that there is more below.
            Rectangle {
                parent: flick
                visible: flick.contentHeight > flick.height
                anchors.right: parent.right
                y: flick.visibleArea.yPosition * flick.height
                width: Theme.px(3); height: flick.visibleArea.heightRatio * flick.height
                color: Theme.frame
            }
        }
        Chip { text: "Close"; on: true; onClicked: app.closeChangelog() }
    }
}
