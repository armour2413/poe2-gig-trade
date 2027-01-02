# Changelog

Versions are named after the Path of Exile 2 version they are made for, followed by a build number: `1.0.1-4` is the
fourth build for Path of Exile 2 1.0.1.

## 1.0.1-14 (2027-01-02)

### Added
- The price panel shows how many searches the trade site still allows. Click it for every limit: how much is used, and when
  the next search is free again. This is also remembered when the app restarts, so that it doesn't run into a limit then.

## 1.0.1-13 (2027-01-02)

### Added
- A modifier that an item has twice, such as Rarity of Items found as a prefix and as a suffix, unfolds with a click on ▾.
  You can then pick just one of the two, or change the number of each.
- "Elemental DPS" on weapons unfolds as well, into its fire, cold and lightning modifiers.

## 1.0.1-12 (2027-01-02)

### Added
- "3 empty modifiers" on magic and rare gear and jewels: click it to find only items with room for at least as many more.
  Scroll over it to change the number.

## 1.0.1-11 (2027-01-02)

### Fixed
- "Search base" on a magic item with a single modifier no longer finds items with two: it asks for an empty modifier.
- A number you type counts right away, so that "Search trade" appears without pressing Enter first. Esc undoes it.

## 1.0.1-10 (2027-01-02)

### Added
- Setting to search the trade site only when you click "Search trade", to save searches. Prices from poe.ninja, and
  searches that are still remembered, show at once as before.
- You can sign in to the trade site from the settings, which allows more complex searches. This opens the site in Firefox,
  so the app never sees your password.

## 1.0.1-9 (2027-01-02)

### Changed
- The trade site's rate limit is reached less often:
- Price checks are remembered for 15 minutes instead of 5, also after a restart.
- A search that you closed or changed before it was finished is no longer lost: asking for it again goes on from there.
- Longer checks, such as "What's wanted?" or "Check corruptions", leave half of the searches to your price checks.
- Changing a filter waits a second for further changes before it searches.
- If the trade site does block for a while, the app remembers it when it is restarted. Asking again would make it longer.

## 1.0.1-8 (2027-01-02)

### Added
- "What's wanted?" on tablets: which high rolls and pairs of modifiers make that kind of tablet sell for more, and whether
  yours has one. Click one to find it in your stash. Works on blank tablets too, to know what to roll for.
- Cache overview, from the settings: what the app keeps so that it doesn't have to ask again, how old it is, how long it is
  kept, and how much room it takes.

## 1.0.1-7 (2027-01-01)

### Added
- Unidentified uniques can be priced. If it can be one of several, choose which one it is; each is shown with its
  picture and price.
- "Identify it?" on unidentified uniques: tells whether one is worth more as it is, or identified.

### Fixed
- Tablets: the uses remaining are now always part of the search, with at least as many as yours has.

## 1.0.1-6 (2027-01-01)

### Added
- Windows can be moved: drag them by their title. They stay there, also after a restart. Double-click the title to put a
  window back.

## 1.0.1-5 (2027-01-01)

### Added
- Groups for saved strings, such as Maps or Items. Name them as you like, put a string in as many as you want, and show one
  group at a time.

## 1.0.1-4 (2027-01-01)

### Added
- Updates: when the AppImage starts, it looks for a new version on GitHub, installs it and restarts once nothing is open.
  This can be turned off in the settings.
- This changelog. It opens in the game the first time a new version runs, and any time from the settings or the tray icon.
- Versions now say which version of Path of Exile 2 they are made for.

## 1.0.1-3 (2027-01-01)

### Added
- Saved strings (`Ctrl+Shift+F`): keep regexes and other text, and put them into the game's search or any other field with
  a click.
- Nearly any key can be a shortcut now, such as Tab, Space, the arrows, punctuation and the numpad.

### Fixed
- Shortcuts with Shift or C in them, such as `Ctrl+Shift+G` or `Alt+C`, were accepted but never checked a price.
- One unusable shortcut no longer stops the others from working.
- Expedition: lists with only a few rewards were often not found.
- Expedition: a single reward was ignored when essences were on screen as well.

## 1.0.1-2 (2026-12-31)

### Added
- "Search base" for magic items: looks for the same base with the item's good modifiers.
- When no expedition reward is found, the picture is kept on your computer so the cause can be looked into.

### Fixed
- Expedition: rewards are found on dark panels and beside light scenery.
- Expedition: a reward whose quantity can't be read can still be marked as the best one.

## 1.0.1-1 (2026-12-31)

### Added
- Price check for the item under the cursor (`Ctrl+D`), with modifier tiers and a search you can adjust.
- Prices for expedition rewards, and for essences before you open them (`Ctrl+E`).
- Jewels: what every two of the modifiers go for. Uniques: what each corruption goes for.
- Price history for currency, and a hint when converting it looks worthwhile.
- Settings in the game (`Ctrl+Shift+D`) for currency, league, listings and shortcuts.
