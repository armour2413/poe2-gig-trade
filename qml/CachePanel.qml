import QtQuick
import QtQuick.Window

// What is kept so that it doesn't have to be fetched again. Opens from the settings.
Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    readonly property int room: app.cacheArea.height   // on its own, as moving the window must not touch its height
    property var cache: ({ total: "", groups: [] })    // read only while it is open: that looks at every file
    function read() {
        if (!app.cacheVisible) return
        const at = flick.contentY                      // the rows are made anew, which would scroll to the top
        cache = app.cache
        flick.contentY = Math.max(0, Math.min(at, flick.contentHeight - flick.height))
    }
    visible: app.cacheVisible
    x: app.cacheArea.x
    y: app.cacheArea.y
    width: Math.max(1, app.cacheArea.width)
    height: Math.max(1, body.implicitHeight + body.pad)
    onHeightChanged: app.setWindowHeight("cache", height)
    onVisibleChanged: if (visible) { raise(); flick.contentY = 0; app.setWindowHeight("cache", height) }

    Connections { target: app; function onCacheChanged() { win.read() } }
    Timer { interval: 5000; repeat: true; running: win.visible; onTriggered: win.read() }

    Frame { anchors.fill: parent }

    Column {
        id: body
        readonly property real pad: Theme.px(14)
        x: pad; y: Theme.px(3)
        width: parent.width - 2 * pad
        spacing: Theme.px(10)

        Header {
            window: "cache"
            x: -body.pad + Theme.px(3); width: body.width + 2 * (body.pad - Theme.px(3))
            title: "Cache"
            subtitle: win.cache.total + " on disk"
            tint: Theme.gold
            onClosed: app.closeCache()
        }

        Flickable {
            id: flick
            width: parent.width
            height: Math.min(contentHeight, win.room - Theme.px(120))
            contentHeight: groups.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
                id: groups
                width: flick.width - Theme.px(10)
                spacing: Theme.px(14)
                Repeater {
                    model: win.cache.groups
                    delegate: Column {
                        id: group
                        required property var modelData
                        width: groups.width
                        spacing: Theme.px(7)
                        Heading { text: group.modelData.title }
                        Repeater {
                            model: group.modelData.rows
                            delegate: Column {
                                id: row
                                required property var modelData
                                readonly property bool empty: modelData.size === "empty"
                                width: group.width
                                Item {
                                    width: parent.width; height: name.height
                                    Label { id: name; text: row.modelData.name; color: row.empty ? Theme.dim : Theme.text }
                                    Label { anchors.right: parent.right; text: row.modelData.size; color: row.empty ? Theme.dim : Theme.gold }
                                }
                                Label {
                                    visible: text !== ""
                                    width: parent.width
                                    wrapMode: Text.WordWrap; elide: Text.ElideNone
                                    text: row.modelData.detail
                                    color: Theme.dim; font.pixelSize: Theme.px(13)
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
        Chip { text: "Back to settings"; on: true; onClicked: app.openSettings() }
    }
}
