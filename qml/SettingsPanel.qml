import QtQuick
import QtQuick.Window

Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    visible: app.settingsVisible
    x: app.settingsArea.x
    y: app.settingsArea.y
    width: Math.max(1, app.settingsArea.width)
    height: Math.max(1, body.implicitHeight + body.pad)
    onHeightChanged: app.setWindowHeight("settings", height)
    onVisibleChanged: if (visible) { raise(); app.setWindowHeight("settings", height) }

    component Hint: Label { color: Theme.dim; font.pixelSize: Theme.px(13); width: body.width; wrapMode: Text.WordWrap }

    // One value out of a few, all visible: a single click, no drop-down.
    component Choice: Column {
        id: choice
        property string title
        property var options: []        // [{ value, label }]
        property string current
        signal picked(string value)
        width: body.width
        spacing: Theme.px(6)
        Heading { text: choice.title }
        Flow {
            width: parent.width
            spacing: Theme.px(6)
            Repeater {
                model: choice.options
                delegate: Chip {
                    on: modelData.value === choice.current
                    text: modelData.label
                    onClicked: choice.picked(modelData.value)
                }
            }
        }
    }

    component KeyRow: Item {
        id: keyRow
        property string title
        property string name
        width: body.width
        height: Theme.px(28)
        Label { text: keyRow.title; anchors.verticalCenter: parent.verticalCenter }
        Rectangle {
            id: field
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: Theme.px(150); height: Theme.px(24)
            radius: 0
            color: Theme.field
            border.color: activeFocus ? Theme.gold : fieldArea.containsMouse ? Theme.dim : Theme.line
            Label { anchors.centerIn: parent; text: field.activeFocus ? "Press a key…" : app.keys[keyRow.name]; color: field.activeFocus ? Theme.gold : Theme.text }
            MouseArea { id: fieldArea; anchors.fill: parent; hoverEnabled: true; onClicked: { app.wantKeyboard(win); field.forceActiveFocus() } }
            Keys.onPressed: event => {
                event.accepted = true
                if ([Qt.Key_Control, Qt.Key_Shift, Qt.Key_Alt, Qt.Key_Meta, Qt.Key_AltGr].includes(event.key)) return
                if ((event.key === Qt.Key_Escape && event.modifiers === Qt.NoModifier) || app.setHotkey(keyRow.name, event.key, event.modifiers, event.nativeScanCode)) { focus = false; app.releaseKeyboard() }
            }
        }
    }

    Frame { anchors.fill: parent }

    Column {
        id: body
        readonly property real pad: Theme.px(14)
        x: pad; y: Theme.px(3)
        width: parent.width - 2 * pad
        spacing: Theme.px(14)

        Header {
            window: "settings"
            x: -body.pad + Theme.px(3); width: body.width + 2 * (body.pad - Theme.px(3))
            title: "Settings"
            tint: Theme.gold
            onClosed: app.closeSettings()
        }

        Choice {
            title: "Show prices in"
            current: app.currency
            options: [{ value: "auto", label: "Automatic" }, { value: "ex", label: "Exalted" }, { value: "chaos", label: "Chaos" }, { value: "div", label: "Divine" }]
            onPicked: v => app.selectCurrency(v)
        }
        Choice {
            title: "League"
            current: app.league
            options: app.leagues.map(l => ({ value: l, label: l }))
            onPicked: v => app.selectLeague(v)
        }
        Choice {
            title: "Listings to search"
            current: app.listingType
            options: [{ value: "securable", label: "Instant buyout" }, { value: "available", label: "Buyout + in person" }, { value: "any", label: "All, incl. offline" }]
            onPicked: v => app.selectListing(v)
        }

        Choice {
            title: "Search the trade site automatically"
            current: app.autoSearch ? "on" : "off"
            options: [{ value: "on", label: "On" }, { value: "off", label: "Only when I click" }]
            onPicked: v => app.setAutoSearch(v === "on")
        }
        Column {
            width: parent.width
            spacing: Theme.px(4)
            Item {
                width: parent.width; height: Theme.px(25)
                Label {
                    anchors { left: parent.left; right: accountChip.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                    elide: Text.ElideRight
                    text: app.account.signingIn ? "Signing in…" : app.account.signedIn ? "Trade site: " + (app.account.name || "signed in") : "Trade site account"
                }
                Chip {
                    visible: app.account.signingIn
                    anchors { right: accountChip.left; rightMargin: Theme.px(6); verticalCenter: parent.verticalCenter }
                    text: "Show window"
                    onClicked: app.showSignIn()
                }
                Chip {
                    id: accountChip
                    anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                    text: app.account.signingIn ? "Cancel" : app.account.signedIn ? "Sign out" : "Sign in"
                    onClicked: app.account.signingIn ? app.cancelSignIn() : app.account.signedIn ? app.signOut() : app.signIn()
                }
            }
            Hint {
                text: app.account.note || "Not needed. Allows more complex searches. Opens Firefox to sign in."
                visible: !app.account.signedIn && !app.account.signingIn
                color: app.account.note ? Theme.warn : Theme.dim
            }
        }

        Choice {
            title: "Tell me when to convert currency"
            current: app.alerts ? "on" : "off"
            options: [{ value: "on", label: "On" }, { value: "off", label: "Off" }]
            onPicked: v => app.setAlerts(v === "on")
        }

        Item {
            width: parent.width
            height: Theme.px(28)
            Label { text: "Search below my rolls by"; anchors.verticalCenter: parent.verticalCenter }
            Row {
                anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                spacing: Theme.px(6)
                component Step: Rectangle {
                    id: step
                    property string sign
                    property int by
                    width: Theme.px(26); height: Theme.px(24); radius: 0
                    color: Theme.field
                    border.color: stepArea.containsMouse ? Theme.dim : Theme.line
                    Label { anchors.centerIn: parent; text: step.sign }
                    MouseArea { id: stepArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.setSearchRange(app.searchRange + step.by) }
                }
                Step { sign: "–"; by: -5 }
                Label { width: Theme.px(44); height: Theme.px(24); horizontalAlignment: Text.AlignHCenter; text: app.searchRange + "%" }
                Step { sign: "+"; by: 5 }
            }
        }

        Rule {}

        Column {
            spacing: Theme.px(4)
            KeyRow { title: "Price check"; name: "price" }
            KeyRow { title: "Expedition, essences"; name: "expedition" }
            KeyRow { title: "Saved strings"; name: "strings" }
            KeyRow { title: "Settings"; name: "settings" }
        }
        Hint { visible: app.settingsNote !== ""; text: app.settingsNote; color: Theme.warn }
        Choice {
            visible: app.canUpdate
            title: "Update when the app starts"
            current: app.autoUpdate ? "on" : "off"
            options: [{ value: "on", label: "On" }, { value: "off", label: "Off" }]
            onPicked: v => app.setAutoUpdate(v === "on")
        }
        Item {
            width: parent.width; height: Theme.px(25)
            Label { anchors.verticalCenter: parent.verticalCenter; width: parent.width - more.width - Theme.px(8); text: "Version " + app.version + (app.updateNote ? "  ·  " + app.updateNote : ""); color: Theme.dim }
            Row {
                id: more
                anchors.right: parent.right
                spacing: Theme.px(6)
                Chip { text: "Cache"; onClicked: app.openCache() }
                Chip { text: "What's new"; onClicked: app.openChangelog() }
            }
        }
        Hint { text: "Saved automatically. Shortcuts of your desktop, such as Alt+Tab, can't be used here." }
        Hint { text: "Drag a window by its title to move it. Double-click the title to put it back." }
    }
}
