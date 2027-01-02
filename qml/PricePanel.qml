import QtQuick
import QtQuick.Window

Window {
    id: win
    flags: Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    readonly property int room: app.panel.height   // on its own, as moving the window must not touch its height
    visible: app.priceVisible && !app.settingsVisible
    x: app.panel.x
    y: app.panel.y
    width: Math.max(1, app.panel.width)
    height: Math.max(1, Math.min(win.room, body.implicitHeight + body.pad))
    onHeightChanged: app.setWindowHeight("price", height)
    onVisibleChanged: if (visible) { raise(); app.setWindowHeight("price", height) }

    Frame { anchors.fill: parent }

    Column {
        id: body
        readonly property real pad: Theme.px(14)
        x: pad; y: Theme.px(3)
        width: parent.width - 2 * pad
        spacing: Theme.px(8)

        Header {
            window: "price"
            x: -body.pad + edge; width: body.width + 2 * (body.pad - edge)
            readonly property int edge: Theme.px(3)
            title: app.item.title ?? ""
            subtitle: app.item.subtitle ?? ""
            tint: Theme.rarity[app.item.rarity] ?? Theme.text
            gear: true
            onClosed: app.closePanel()
        }

        // Which one an unidentified unique is: a list to choose from, then small to change it
        Column {
            id: choose
            readonly property bool open: app.uniqueChoices.length > 0 && !app.uniqueChoices.some(c => c.on)
            visible: open
            width: parent.width
            Label { width: parent.width; text: "Unidentified. Which one is it?"; color: Theme.dim; bottomPadding: Theme.px(4) }
            Repeater {
                model: choose.open ? app.uniqueChoices : []
                delegate: Rectangle {
                    required property var modelData
                    width: choose.width; height: Theme.px(modelData.picture ? 66 : 32)
                    color: pick.containsMouse ? "#33270f" : "transparent"
                    Image {
                        id: picture
                        x: Theme.px(6); width: Theme.px(84); height: Theme.px(60)
                        anchors.verticalCenter: parent.verticalCenter
                        source: modelData.picture
                        asynchronous: true; smooth: true; mipmap: true
                        fillMode: Image.PreserveAspectFit
                    }
                    Label {
                        anchors { left: picture.right; leftMargin: Theme.px(10); right: worth.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        text: modelData.name; color: Theme.rarity["Unique"]
                    }
                    Label { id: worth; anchors { right: parent.right; rightMargin: Theme.px(6); verticalCenter: parent.verticalCenter } text: modelData.price || "no price"; color: modelData.price ? Theme.gold : Theme.dim }
                    MouseArea { id: pick; anchors.fill: parent; hoverEnabled: true; onClicked: app.chooseUnique(modelData.name) }
                }
            }
        }
        Flow {
            visible: app.uniqueChoices.length > 0 && !choose.open
            width: parent.width
            spacing: Theme.px(6)
            Repeater {
                model: choose.open ? [] : app.uniqueChoices
                delegate: Chip { required property var modelData; text: modelData.name; on: modelData.on; onClicked: app.chooseUnique(modelData.name) }
            }
        }

        // Market price from poe.ninja
        Item {
            visible: !!app.item.price
            width: parent.width
            height: bigPrice.height + source.height
            Label {
                id: bigPrice
                text: app.item.stackPrice ?? app.item.price ?? ""
                color: Theme.gold
                font.pixelSize: Theme.px(26)
            }
            Label {
                anchors { left: bigPrice.right; leftMargin: Theme.px(10); baseline: bigPrice.baseline }
                text: app.item.stackPrice ? app.item.stack + " x " + app.item.price : ""
                color: Theme.dim
            }
            Label {
                readonly property real c: app.item.change ?? 0
                anchors { right: parent.right; baseline: bigPrice.baseline }
                visible: app.item.change !== undefined
                text: (c > 0 ? "+" : "") + c.toFixed(0) + "% / 7d"
                color: c > 0 ? "#6fbf73" : c < 0 ? "#d9706c" : Theme.dim
                font.pixelSize: Theme.px(14)
            }
            Label {
                id: source
                anchors.top: bigPrice.bottom
                width: parent.width
                text: (app.item.source ?? "") + (app.item.listings > 0 ? " · " + app.item.listings + " listed" : "")
                color: Theme.dim
                font.pixelSize: Theme.px(13)
            }
        }

        HistoryChart { visible: !!app.item.history; width: parent.width; history: app.item.history ?? ({}) }

        // Whether converting looks worthwhile
        Column {
            readonly property var h: app.item.history ?? ({})
            visible: !!h.hintDetail
            width: parent.width
            spacing: Theme.px(2)
            Label { visible: !!parent.h.hint; width: parent.width; text: "◆ " + (parent.h.hint ?? ""); color: Theme.gold; font.pixelSize: Theme.px(16) }
            Label { width: parent.width; text: parent.h.hintDetail ?? ""; color: Theme.dim; wrapMode: Text.WordWrap; font.pixelSize: Theme.px(13) }
        }

        Rule { visible: (app.item.searchable ?? false) && !!app.item.price }

        // Short toggles: base type, item level, sockets ...
        Flow {
            visible: app.item.searchable ?? false
            width: parent.width
            spacing: Theme.px(6)
            Repeater {
                model: app.filters
                delegate: Chip {
                    visible: model.chip
                    width: model.chip ? implicitWidth : 0
                    height: model.chip ? Theme.px(25) : 0
                    on: model.on
                    text: model.hasValue ? model.label.split("  ")[0] + " " + model.bound + "+" : model.label
                    onClicked: app.filters.toggle(index)
                    onScrolled: steps => app.filters.nudge(index, steps)
                }
            }
        }

        // Stats
        Column {
            visible: app.item.searchable ?? false
            width: parent.width
            Repeater {
                model: app.filters
                delegate: Item {
                    id: row
                    readonly property bool hovered: area.containsMouse || boundArea.containsMouse || unfoldArea.containsMouse
                    readonly property bool shown: !model.chip && !model.hidden && (!model.part || model.open)
                    visible: shown
                    width: parent.width
                    height: !shown ? 0 : Math.max(Theme.px(26), stat.implicitHeight + Theme.px(8))
                    Rectangle { anchors.fill: parent; color: "#ffffff"; opacity: row.hovered ? 0.05 : 0; radius: 0 }
                    Rectangle {
                        id: box
                        width: Theme.px(14); height: width
                        x: Theme.px(model.part ? 22 : 4)
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 0
                        color: model.on ? Theme.gold : "transparent"
                        border.color: model.on ? Theme.gold : Theme.dim
                        Text { anchors.centerIn: parent; visible: model.on; text: "✓"; color: "#15110c"; font.pixelSize: Theme.px(13); font.bold: true }
                    }
                    Label {
                        id: stat
                        anchors { left: box.right; leftMargin: Theme.px(10); right: marks.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        text: model.label
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        color: model.on ? Theme.mod : Theme.dim
                        font.pixelSize: Theme.px(15)
                    }
                    ModMarks {
                        id: marks
                        anchors { right: boundBox.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        tiers: model.tiers
                        // For ranged rolls, how good the roll is says more than the tier alone.
                        unfolds: model.parts > 0
                        open: model.open
                        note: model.tag + (model.goodness >= 0 ? (model.tag ? " · " : "") + Math.round(model.goodness * 100) + "%" : "")
                        good: model.goodness >= 0.8
                        lit: unfoldArea.containsMouse
                    }
                    MouseArea {
                        id: area
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: app.filters.toggle(index)
                    }
                    MouseArea {
                        id: unfoldArea
                        visible: model.parts > 0
                        // Larger than the arrow it stands for
                        anchors { right: boundBox.left; top: parent.top; bottom: parent.bottom }
                        width: Theme.px(34)
                        hoverEnabled: true
                        onClicked: app.filters.unfold(index)
                    }
                    Rectangle {
                        id: boundBox
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: Theme.px(76)
                        height: Theme.px(21)
                        radius: 0
                        visible: model.hasValue
                        color: Theme.field
                        border.color: input.activeFocus ? Theme.gold : Theme.line
                        Label {
                            anchors { left: parent.left; leftMargin: Theme.px(6); verticalCenter: parent.verticalCenter }
                            text: model.isMin ? "min" : "max"
                            color: Theme.dim
                            font.pixelSize: Theme.px(14)
                        }
                        TextInput {
                            id: input
                            font.family: Theme.font
                            renderType: Text.NativeRendering
                            anchors { right: parent.right; rightMargin: Theme.px(6); verticalCenter: parent.verticalCenter }
                            text: model.bound
                            color: model.on ? Theme.text : Theme.dim
                            selectionColor: Theme.gold
                            selectedTextColor: "#15110c"
                            font.pixelSize: Theme.px(15)
                            onAccepted: { app.filters.setBound(index, text); focus = false; app.releaseKeyboard() }
                            onTextEdited: app.filters.type(index, text)
                            onActiveFocusChanged: if (activeFocus) app.filters.startTyping(); else if (text !== model.bound) app.filters.setBound(index, text)
                            Keys.onEscapePressed: { app.filters.undoTyping(); focus = false; app.releaseKeyboard() }
                        }
                        // Wheel adjusts without taking the keyboard from the game; a click lets you type.
                        MouseArea {
                            id: boundArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.IBeamCursor
                            onWheel: w => app.filters.nudge(index, Math.round(w.angleDelta.y / 120))
                            onClicked: { app.wantKeyboard(win); input.forceActiveFocus(); input.selectAll() }
                        }
                    }
                }
            }
        }

        Label {
            visible: !!app.item.unknown
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Not searchable: " + (app.item.unknown ?? "").replace(/\n/g, ", ")
            color: Theme.warn
            font.pixelSize: Theme.px(13)
        }

        // Jewels: what every two of the modifiers go for. Uniques: what each corruption goes for. Tablets: what sells.
        Item {
            readonly property bool button: !!app.survey.offer || !!app.survey.error
            visible: button || !!app.survey.progress
            width: parent.width
            height: Theme.px(26)
            Chip {
                id: surveyButton
                visible: parent.button
                anchors.verticalCenter: parent.verticalCenter
                text: app.survey.error ? "Try again" : app.survey.button ?? ""
                onClicked: app.runSurvey()
            }
            Label {
                anchors { left: surveyButton.visible ? surveyButton.right : parent.left; leftMargin: surveyButton.visible ? Theme.px(10) : 0; right: parent.right; verticalCenter: parent.verticalCenter }
                text: (app.survey.error || (app.survey.offer ? app.survey.hint : app.survey.progress) || "").replace(/\n/g, " ")
                elide: Text.ElideRight
                color: Theme.dim
                font.pixelSize: Theme.px(13)
            }
        }
        Column {
            id: surveyList
            visible: (app.survey.rows ?? []).length > 0
            width: parent.width
            Repeater {
                model: app.survey.rows ?? []
                delegate: Item {
                    width: surveyList.width
                    height: Math.max(Theme.px(24), surveyText.implicitHeight + Theme.px(6))
                    Rectangle { anchors.fill: parent; color: "#ffffff"; opacity: modelData.shown ? 0.1 : surveyArea.containsMouse && modelData.index >= 0 ? 0.05 : 0 }
                    Label {
                        id: surveyText
                        anchors { left: parent.left; leftMargin: Theme.px(4); right: surveyPrice.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        text: modelData.text
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        color: modelData.best ? Theme.gold : Theme.text
                        font.pixelSize: Theme.px(14)
                    }
                    Label {
                        id: surveyPrice
                        anchors { right: surveyNote.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        text: modelData.known ? modelData.price : "…"
                        color: modelData.best ? Theme.gold : modelData.few ? Theme.dim : Theme.text
                        font.pixelSize: Theme.px(modelData.best ? 17 : 15)
                    }
                    Label {
                        id: surveyNote
                        anchors { right: parent.right; rightMargin: Theme.px(4); verticalCenter: parent.verticalCenter }
                        width: Theme.px(78)
                        horizontalAlignment: Text.AlignRight
                        text: modelData.note ?? ""
                        color: modelData.few ? Theme.warn : Theme.dim
                        font.pixelSize: Theme.px(13)
                    }
                    MouseArea { id: surveyArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.showSurveyRow(modelData.index) }
                }
            }
        }

        Label { visible: !!app.survey.headline; width: parent.width; text: "◆ " + (app.survey.headline ?? ""); color: Theme.gold; font.pixelSize: Theme.px(16) }
        Label {
            visible: !!app.survey.verdict
            width: parent.width
            text: app.survey.verdict ?? ""
            color: Theme.dim
            wrapMode: Text.WordWrap
            font.pixelSize: Theme.px(13)
        }

        Rule { visible: app.item.searchable ?? false }

        // Result header
        Item {
            visible: app.item.searchable ?? false
            width: parent.width
            height: Theme.px(26)
            Chip {
                id: searchButton
                visible: app.toSearch
                anchors.verticalCenter: parent.verticalCenter
                text: "Search trade"
                // Taking the focus applies a number that is still being typed.
                onClicked: { body.forceActiveFocus(); app.releaseKeyboard(); app.searchNow() }
            }
            Label {
                id: median
                anchors.verticalCenter: parent.verticalCenter
                text: app.summary ? (app.item.floor ? "at least ~ " : "~ ") + app.summary : ""
                color: Theme.gold
                font.pixelSize: Theme.px(20)
            }
            Label {
                anchors { left: app.toSearch ? searchButton.right : median.right; leftMargin: app.toSearch || app.summary ? Theme.px(10) : 0; right: parent.right; verticalCenter: parent.verticalCenter }
                text: app.status
                color: Theme.dim
                font.pixelSize: Theme.px(14)
            }
        }

        // Listings
        Column {
            id: list
            visible: app.listings.length > 0
            width: parent.width
            Repeater {
                // Only as many as fit on screen
                model: Math.min(app.listings.length, 12)
                delegate: Item {
                    readonly property var l: app.listings[index] ?? ({})
                    width: list.width
                    height: Theme.px(22)
                    Rectangle { anchors.fill: parent; color: "#ffffff"; opacity: index % 2 ? 0 : 0.025 }
                    Label {
                        id: price
                        x: Theme.px(6)
                        anchors.verticalCenter: parent.verticalCenter
                        text: l.amount + " " + l.currency
                        color: l.currency === "div" ? Theme.gold : Theme.text
                        font.pixelSize: Theme.px(15)
                        }
                    Label {
                        anchors { left: price.right; leftMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        text: l.equiv ? "~ " + l.equiv : ""
                        color: Theme.dim
                        font.pixelSize: Theme.px(13)
                    }
                    Label {
                        anchors { right: age.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                        width: Theme.px(150)
                        horizontalAlignment: Text.AlignRight
                        text: (l.corrupted ? "corrupted · " : "") + (l.level ? "lvl " + l.level : l.ilvl ? "ilvl " + l.ilvl : "") + " · " + l.seller
                        color: Theme.dim
                        font.pixelSize: Theme.px(13)
                    }
                    Label {
                        id: age
                        anchors { right: parent.right; rightMargin: Theme.px(6); verticalCenter: parent.verticalCenter }
                        width: Theme.px(30)
                        horizontalAlignment: Text.AlignRight
                        text: l.age ?? ""
                        color: Theme.dim
                        font.pixelSize: Theme.px(13)
                    }
                }
            }
        }

        // Footer
        Item {
            width: parent.width
            height: Theme.px(18)
            Label {
                id: leagueText
                anchors.verticalCenter: parent.verticalCenter
                text: app.league
                color: Theme.dim
                font.pixelSize: Theme.px(13)
            }
            Label {
                visible: app.item.searchable ?? false
                anchors { left: leagueText.right; leftMargin: Theme.px(12); verticalCenter: parent.verticalCenter }
                text: ({ securable: "Instant buyout", available: "Buyout + in person", online: "In person", any: "All, incl. offline" })[app.listingType] ?? app.listingType
                color: listingArea.containsMouse ? Theme.text : Theme.dim
                font.underline: true
                font.pixelSize: Theme.px(13)
                MouseArea { id: listingArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.cycleListing() }
            }
            Label {
                visible: app.canOpen && (app.item.searchable ?? false)
                anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                text: "Open trade site ↗"
                color: openArea.containsMouse ? Theme.text : Theme.gold
                font.pixelSize: Theme.px(14)
                MouseArea { id: openArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.openInBrowser() }
            }
        }

        // How much of the trade site's rate limit is used
        Column {
            id: limits
            visible: app.item.searchable ?? false
            width: parent.width
            spacing: Theme.px(3)
            Timer { interval: 1000; repeat: true; running: win.visible && limits.visible; onTriggered: app.limitsChanged() }
            Label {
                text: app.limits.text + (app.limits.groups.length ? app.showLimits ? "  ▴" : "  ▾" : "")
                color: app.limits.low ? Theme.warn : limitsArea.containsMouse ? Theme.text : Theme.dim
                font.pixelSize: Theme.px(13)
                MouseArea { id: limitsArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.setShowLimits(!app.showLimits) }
            }
            Repeater {
                model: app.showLimits ? app.limits.groups : []
                delegate: Column {
                    id: limitGroup
                    required property var modelData
                    width: limits.width
                    topPadding: Theme.px(3)
                    Label { text: limitGroup.modelData.title; color: Theme.heading; font.pixelSize: Theme.px(13) }
                    Repeater {
                        model: limitGroup.modelData.rows
                        delegate: Item {
                            id: limit
                            required property var modelData
                            readonly property bool low: modelData.full >= 0.8
                            width: limitGroup.width; height: Theme.px(18)
                            Label { id: span; width: Theme.px(92); anchors.verticalCenter: parent.verticalCenter; text: limit.modelData.span; color: Theme.dim; font.pixelSize: Theme.px(13) }
                            Rectangle {
                                anchors { left: span.right; right: used.left; rightMargin: Theme.px(8); verticalCenter: parent.verticalCenter }
                                height: Theme.px(7)
                                color: Theme.field
                                border.color: Theme.line
                                Rectangle { x: 1; y: 1; width: (parent.width - 2) * Math.min(1, limit.modelData.full); height: parent.height - 2; color: limit.low ? Theme.warn : Theme.heading }
                            }
                            Label { id: used; width: Theme.px(66); anchors { right: next.left; verticalCenter: parent.verticalCenter } horizontalAlignment: Text.AlignRight; text: limit.modelData.used + " / " + limit.modelData.max; color: limit.low ? Theme.warn : Theme.text; font.pixelSize: Theme.px(13) }
                            Label { id: next; width: Theme.px(112); anchors { right: parent.right; verticalCenter: parent.verticalCenter } horizontalAlignment: Text.AlignRight; text: limit.modelData.next ? "+1 in " + limit.modelData.next : ""; color: Theme.dim; font.pixelSize: Theme.px(13) }
                        }
                    }
                }
            }
        }
    }
}
