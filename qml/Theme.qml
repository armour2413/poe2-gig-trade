pragma Singleton
import QtQuick

// The look of Path of Exile 2's own tooltips and panels.
QtObject {
    readonly property real s: app.uiScale
    readonly property string font: gameFont.body   // Fontin, or a serif until it has been downloaded
    readonly property string capsFont: gameFont.caps
    readonly property color bg: "#f50b0907"
    readonly property color frame: "#5c4a2f"
    readonly property color frameDark: "#1c150d"
    readonly property color line: "#3a2f20"
    readonly property color field: "#15110c"
    readonly property color text: "#d6cbb5"
    readonly property color dim: "#8a7d68"
    readonly property color gold: "#e3c68a"
    readonly property color heading: "#b69a66"
    readonly property color mod: "#8f8fff"
    readonly property color warn: "#d2703a"
    readonly property var rarity: ({ Normal: "#c8c8c8", Magic: "#8888ff", Rare: "#ffff77", Unique: "#cf6a30", Gem: "#1ba29b", Currency: "#c2b591" })
    function px(v) { return Math.round(v * s) }
}
