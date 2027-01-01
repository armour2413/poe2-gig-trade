import QtQuick
import QtQuick.Window

// The user's own strings. A click hands one to the game.
Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    readonly property int room: app.stringsArea.height   // on its own, as moving the window must not touch its height
    visible: app.stringsVisible
    x: app.stringsArea.x
    y: app.stringsArea.y
    width: Math.max(1, app.stringsArea.width)
    height: Math.max(1, body.implicitHeight + body.pad)
    onHeightChanged: app.setWindowHeight("strings", height)
    onVisibleChanged: if (visible) { raise(); app.setWindowHeight("strings", height) } else done()

    property bool editing: false
    property int row: -1                // the one being edited, -1 for a new one
    property bool sure: false           // "Delete" was clicked once
    property string problem
    readonly property var shown: app.stringGroup === "" ? app.strings : app.strings.filter(s => s.groups.includes(app.stringGroup))
    function groupsIn(text) { return text.split(",").map(g => g.trim()).filter(g => g !== "") }
    onEditingChanged: app.setStringsEditing(editing)

    function edit(index) {
        row = index
        nameField.text = index < 0 ? "" : app.strings[index].name
        textField.text = index < 0 ? "" : app.strings[index].text
        // A new one most likely belongs to the group that is open.
        groupField.text = index < 0 ? app.stringGroup : app.strings[index].groups.join(", ")
        sure = false
        problem = ""
        editing = true
        type(index < 0 ? nameField : textField)
    }
    function type(field) { app.wantKeyboard(win); field.forceActiveFocus() }
    function done() {
        if (!editing) return
        editing = false
        nameField.focus = textField.focus = groupField.focus = false
        app.releaseKeyboard()
    }
    function save() {
        if (textField.text.trim() === "") { problem = "There is no text to save yet."; return }
        if (app.saveString(row, nameField.text, textField.text, groupField.text)) done()
        else problem = "Could not write strings.json."
    }

    component Hint: Label { color: Theme.dim; font.pixelSize: Theme.px(13); width: body.width; wrapMode: Text.WordWrap }

    component Field: Rectangle {
        default property alias content: inner.data
        property Item input
        width: body.width
        height: Math.max(Theme.px(28), inner.childrenRect.height + Theme.px(10))
        color: Theme.field
        border.color: input && input.activeFocus ? Theme.gold : Theme.line
        Item { id: inner; x: Theme.px(8); y: Theme.px(5); width: parent.width - 2 * x; height: parent.height - 2 * y }
    }

    Frame { anchors.fill: parent }

    Column {
        id: body
        readonly property real pad: Theme.px(14)
        x: pad; y: Theme.px(3)
        width: parent.width - 2 * pad
        spacing: Theme.px(10)

        Header {
            window: "strings"
            x: -body.pad + Theme.px(3); width: body.width + 2 * (body.pad - Theme.px(3))
            title: !win.editing ? "Saved strings" : win.row < 0 ? "New string" : "Edit string"
            tint: Theme.gold
            onClosed: app.closeStrings()
        }

        // ---- the list
        Flow {
            id: groupBar
            visible: !win.editing && app.stringGroups.length > 0
            width: parent.width
            spacing: Theme.px(5)
            Repeater {
                model: [""].concat(app.stringGroups)
                delegate: Chip { text: modelData || "All"; on: modelData === app.stringGroup; onClicked: app.showStringGroup(modelData) }
            }
        }
        ListView {
            id: list
            visible: !win.editing && count > 0
            width: parent.width
            height: Math.min(contentHeight, win.room - Theme.px(150) - (groupBar.visible ? groupBar.height : 0))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            spacing: Theme.px(5)
            model: win.shown
            delegate: Rectangle {
                width: list.width
                height: Theme.px(46)
                color: area.containsMouse ? "#33270f" : Theme.field
                border.color: area.containsMouse ? "#a98a52" : Theme.line
                MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: app.useString(modelData.row, true) }
                Column {
                    anchors { left: parent.left; leftMargin: Theme.px(9); right: buttons.left; rightMargin: Theme.px(9); verticalCenter: parent.verticalCenter }
                    Item {
                        width: parent.width; height: title.height
                        Label { id: title; width: Math.min(implicitWidth, parent.width); text: modelData.name; textFormat: Text.PlainText; color: area.containsMouse ? Theme.gold : Theme.text }
                        Label {
                            anchors { left: title.right; leftMargin: Theme.px(8); right: parent.right; baseline: title.baseline }
                            visible: app.stringGroup === "" && width > Theme.px(20)
                            text: modelData.groups.join(", "); textFormat: Text.PlainText
                            color: Theme.heading; font.pixelSize: Theme.px(12)
                        }
                    }
                    Label { width: parent.width; text: modelData.text; textFormat: Text.PlainText; color: Theme.dim; font.pixelSize: Theme.px(13); font.family: "monospace" }
                }
                Row {
                    id: buttons
                    anchors { right: parent.right; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                    spacing: Theme.px(5)
                    Chip { text: "Paste"; onClicked: app.useString(modelData.row, false) }
                    Chip { text: "Edit"; onClicked: win.edit(modelData.row) }
                }
            }
        }
        Hint {
            visible: !win.editing
            text: app.strings.length === 0 ? "Nothing saved yet. Add a regex or any other text you want to reuse in the game."
                : "Click a string to put it in the game's search (Ctrl+F). \"Paste\" puts it in the field you are typing in."
        }
        Chip { visible: !win.editing; text: "+ Add"; onClicked: win.edit(-1) }

        // ---- the editor
        Heading { visible: win.editing; text: "Name" }
        Field {
            visible: win.editing
            input: nameField
            TextInput {
                id: nameField
                width: parent.width
                clip: true
                color: Theme.text; selectionColor: Theme.gold; selectedTextColor: "#15110c"
                font.family: Theme.font; font.pixelSize: Theme.px(15); renderType: Text.NativeRendering
                selectByMouse: true
                onAccepted: win.type(textField)
                KeyNavigation.tab: textField
                Keys.onEscapePressed: win.done()
                TapHandler { onPressedChanged: if (pressed) win.type(nameField) }
            }
        }
        Heading { visible: win.editing; text: "Text" }
        Field {
            visible: win.editing
            input: textField
            TextEdit {
                id: textField
                width: parent.width
                wrapMode: TextEdit.WrapAnywhere
                textFormat: TextEdit.PlainText
                color: Theme.text; selectionColor: Theme.gold; selectedTextColor: "#15110c"
                font.family: "monospace"; font.pixelSize: Theme.px(14)   // l and | look the same in the game's font
                renderType: Text.NativeRendering
                selectByMouse: true
                KeyNavigation.tab: groupField
                KeyNavigation.priority: KeyNavigation.BeforeItem
                Keys.onReturnPressed: win.save()
                Keys.onEnterPressed: win.save()
                Keys.onEscapePressed: win.done()
                TapHandler { onPressedChanged: if (pressed) win.type(textField) }
            }
        }
        Hint { visible: win.editing; text: textField.length + " characters" }
        Heading { visible: win.editing; text: "Groups" }
        Field {
            visible: win.editing
            input: groupField
            TextInput {
                id: groupField
                width: parent.width
                clip: true
                color: Theme.text; selectionColor: Theme.gold; selectedTextColor: "#15110c"
                font.family: Theme.font; font.pixelSize: Theme.px(15); renderType: Text.NativeRendering
                selectByMouse: true
                onAccepted: win.save()
                KeyNavigation.tab: nameField
                Keys.onEscapePressed: win.done()
                TapHandler { onPressedChanged: if (pressed) win.type(groupField) }
            }
        }
        // The groups there are, to add or remove with a click instead of typing.
        Flow {
            visible: win.editing && app.stringGroups.length > 0
            width: parent.width
            spacing: Theme.px(5)
            Repeater {
                model: app.stringGroups
                delegate: Chip {
                    text: modelData
                    on: win.groupsIn(groupField.text).some(g => g.toLowerCase() === modelData.toLowerCase())
                    onClicked: {
                        const now = win.groupsIn(groupField.text)
                        groupField.text = (on ? now.filter(g => g.toLowerCase() !== modelData.toLowerCase()) : now.concat(modelData)).join(", ")
                    }
                }
            }
        }
        Hint { visible: win.editing; text: "Any names you like, such as Maps or Items. Put a comma between several." }
        Hint { visible: win.editing && win.problem !== ""; text: win.problem; color: Theme.warn }
        Item {
            visible: win.editing
            width: parent.width; height: Theme.px(25)
            Row {
                spacing: Theme.px(6)
                Chip { text: "Save"; on: true; onClicked: win.save() }
                Chip { text: "Cancel"; onClicked: win.done() }
            }
            Chip {
                visible: win.row >= 0
                anchors.right: parent.right
                text: win.sure ? "Really delete?" : "Delete"
                onClicked: { if (!win.sure) win.sure = true; else if (app.removeString(win.row)) win.done(); else win.problem = "Could not write strings.json." }
            }
        }
    }
}
