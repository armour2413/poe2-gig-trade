import QtQuick

// Not an Item: windows nested in an Item stay hidden until that Item is on screen.
QtObject {
    property var price: PricePanel {}
    property var settings: SettingsPanel {}
    property var strings: StringsPanel {}
    property var changelog: ChangelogPanel {}
    property var cache: CachePanel {}
    property var rewards: RewardLabels {}
    property var welcome: Welcome {}
}
