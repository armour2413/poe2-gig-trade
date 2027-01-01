import QtQuick
// Title bar tinted by rarity with the name in the middle, like an item tooltip.
Item {
    id: header
    property string title
    property string subtitle
    property color tint: Theme.heading
    property bool gear: false
    property string window          // which one it moves, see App::grabWindow
    signal closed()
    height: Theme.px(subtitle !== "" ? 54 : 38)
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Qt.alpha(header.tint, 0.04) }
            GradientStop { position: 0.5; color: Qt.alpha(header.tint, 0.22) }
            GradientStop { position: 1; color: Qt.alpha(header.tint, 0.04) }
        }
    }
    Rule { anchors.bottom: parent.bottom }
    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.SizeAllCursor
        onPressed: app.grabWindow(header.window)
        onReleased: app.dropWindow()
        onCanceled: app.dropWindow()
        onDoubleClicked: app.resetWindow(header.window)
    }
    Column {
        anchors.centerIn: parent
        width: parent.width - Theme.px(header.gear ? 116 : 64)
        Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; text: header.title; color: header.tint; font.family: Theme.capsFont; font.pixelSize: Theme.px(20) }
        Label { visible: text !== ""; width: parent.width; horizontalAlignment: Text.AlignHCenter; text: header.subtitle; color: Theme.dim; font.pixelSize: Theme.px(14) }
    }
    component Button: Label {
        id: button
        signal clicked()
        anchors.verticalCenter: parent.verticalCenter
        width: Theme.px(26); height: width
        horizontalAlignment: Text.AlignHCenter
        color: area.containsMouse ? Theme.gold : Theme.dim
        MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: button.clicked() }
    }
    Button { visible: header.gear; anchors { right: cross.left } text: "⚙"; font.pixelSize: Theme.px(17); onClicked: app.openSettings() }
    Button { id: cross; anchors { right: parent.right; rightMargin: Theme.px(4) } text: "✕"; onClicked: header.closed() }
}
