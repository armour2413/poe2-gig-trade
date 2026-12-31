import QtQuick

// Daily prices of the last month. Hover to read a day; click the unit to change it.
Item {
    id: chart
    property var history: ({})
    readonly property var points: history.points ?? []
    readonly property var ticks: history.ticks ?? []
    readonly property var hovered: area.containsMouse && points.length > 0 ? points[nearest(area.mouseX + area.x)] : null
    height: Theme.px(134)

    function px(p) { return p.x * plot.width }
    function py(p) { return p.y * plot.height }
    function nearest(x) {
        let best = 0
        for (let i = 1; i < points.length; ++i)
            if (Math.abs(px(points[i]) - x) < Math.abs(px(points[best]) - x)) best = i
        return best
    }

    Label {
        id: unit
        readonly property bool many: (chart.history.units ?? []).length > 1
        visible: !!chart.history.unit
        text: "Price in " + (chart.history.unit ?? "")
        color: unitArea.containsMouse && many ? Theme.text : Theme.dim
        font.underline: many
        font.pixelSize: Theme.px(13)
        MouseArea { id: unitArea; anchors.fill: parent; hoverEnabled: true; onClicked: app.cycleHistoryUnit() }
    }
    Label {
        anchors { right: parent.right; baseline: unit.baseline }
        text: chart.hovered ? chart.hovered.date + "   <b>" + chart.hovered.text + "</b>" : ""
        textFormat: Text.StyledText
        font.pixelSize: Theme.px(14)
    }

    Item {
        id: plot
        anchors { left: parent.left; right: parent.right; rightMargin: Theme.px(48); top: parent.top; topMargin: Theme.px(26); bottom: parent.bottom; bottomMargin: Theme.px(20) }

        Repeater {
            model: chart.ticks
            delegate: Item {
                y: Math.round(modelData.y * plot.height)
                width: plot.width
                Rectangle { width: parent.width; height: 1; color: Theme.line }
                Label { anchors { left: parent.right; leftMargin: Theme.px(10); verticalCenter: parent.top } text: modelData.text; color: Theme.dim; font.pixelSize: Theme.px(12) }
            }
        }
        Rectangle { visible: !!chart.hovered; x: chart.hovered ? Math.round(chart.px(chart.hovered)) : 0; width: 1; height: parent.height; color: Theme.dim }
        Canvas {
            id: canvas
            // Room for the line's width and the end dot at the edges
            readonly property real m: Theme.px(8)
            anchors { fill: parent; margins: -m }
            Connections { target: chart; function onHistoryChanged() { canvas.requestPaint() } }
            onPaint: {
                const c = getContext("2d"), p = chart.points
                c.reset()
                if (p.length < 2) return
                c.translate(m, m)
                c.strokeStyle = Theme.gold
                c.lineWidth = Math.max(2, 2 * Theme.s)
                c.lineJoin = c.lineCap = "round"
                c.beginPath()
                p.forEach((d, i) => i ? c.lineTo(chart.px(d), chart.py(d)) : c.moveTo(chart.px(d), chart.py(d)))
                c.stroke()
            }
        }
        Rectangle {
            readonly property var p: chart.hovered ?? chart.points[chart.points.length - 1]
            visible: !!p
            width: Theme.px(8) + 4; height: width; radius: width / 2
            x: p ? chart.px(p) - width / 2 : 0
            y: p ? chart.py(p) - height / 2 : 0
            color: Theme.gold
            border { width: 2; color: "#0b0907" }
        }
        MouseArea { id: area; anchors { fill: parent; margins: -Theme.px(6) } hoverEnabled: true }
    }
    Label { anchors { left: parent.left; bottom: parent.bottom } text: chart.points[0]?.date ?? ""; color: Theme.dim; font.pixelSize: Theme.px(12) }
    Label { anchors { right: plot.right; bottom: parent.bottom } text: chart.points[chart.points.length - 1]?.date ?? ""; color: Theme.dim; font.pixelSize: Theme.px(12) }
}
