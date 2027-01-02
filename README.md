# poe2-gig-trade

A small, native Path of Exile 2 price checker for Linux. Hover an item, press a key, see the price.

| Key | Does |
|---|---|
| `Ctrl+D` | Price check the item under the cursor |
| `Ctrl+E` | Price every reward in the expedition "Runeshape Combinations" panel, or the essences on an imprisoned monster you point at (press again to hide) |
| `Ctrl+Shift+F` | Your saved strings, such as regexes for rolling maps |
| `Ctrl+Shift+D`, or ⚙ in the price panel | Settings |
| `Esc`, or click elsewhere | Close |

The keys also appear at the top of the game for a few seconds when the app starts.

In the price panel, click a stat to include or exclude it. Scroll over a number to change it, or click it to type.
The search repeats by itself, unless you turned automatic searches off: then click "Search trade".
The badges show each modifier's tier, T1 being the best; totals show the tiers of the modifiers they consist of.
"3 empty modifiers" limits the search to items with room for at least that many more. Click to turn it on, scroll to change it.
A total such as "total Elemental Resistance" unfolds with a click on ▾, to search for single resistances instead.
"Elemental DPS" on weapons unfolds into its fire, cold and lightning modifiers; the site has no DPS for a single element.
So does a modifier that the item has twice. The trade site only knows their sum: one of them alone finds items with at least
that much in total, and both are searched for as one number.

### Saved strings

Open the list with `Ctrl+Shift+F` and add a name and a text. With your stash or a shop open, click a string to put it in
the search: the app presses `Ctrl+F` and `Ctrl+V` for you. "Paste" only presses `Ctrl+V`, for any other field that has the
cursor. The string stays in the clipboard.

Strings can be in any number of groups, such as Maps or Items: type the names when you edit one. The buttons above the list
show one group at a time, and a new string starts out in the group that is open. The strings are kept in `~/.config/poe2-gig-trade/strings.json`.

### Moving windows

Drag a window by its title. Each one remembers its place, relative to the size of the game. Double-click the title to put
it back to where it opens by itself; the price panel then sits beside your stash or inventory again.

## Install

**AppImage:** download
[poe2-gig-trade-x86_64.AppImage](https://github.com/armour2413/poe2-gig-trade/releases/latest/download/poe2-gig-trade-x86_64.AppImage),
make it executable, run it. See [what changed](CHANGELOG.md); the app also shows that
after an update, and any time from its settings.

The AppImage keeps itself up to date: when it starts, it asks GitHub for a newer release, checks the download, replaces its
own file and restarts once nothing is open. Turn that off in the settings if you prefer. It must be in a folder you can
write to. Builds of your own are never touched. It needs a 64-bit Linux with glibc 2.36 or newer (Debian 12,
Ubuntu 23.04, Fedora 37, SteamOS 3.5 or later, and any current rolling distribution).

    chmod +x poe2-gig-trade-x86_64.AppImage
    ./poe2-gig-trade-x86_64.AppImage

**To build the AppImage** you only need Docker or Podman. Run this again after any change:

    ./packaging/build-appimage.sh        # writes dist/poe2-gig-trade-x86_64.AppImage

**To publish a new version**, add it at the top of `CHANGELOG.md` and push to `main`. That entry decides the version
everywhere: in the app, in the list it shows in the game, and for the release that GitHub builds. The name is the Path of
Exile 2 version followed by a build number, which starts again at 1 when the game is updated. Pushes without a new version
are built and tested, but not published.

The first run prepares a Debian 12 build image, later runs only compile what changed. It runs the tests and stops if one
fails.

**To build for this computer only:**

Needs Qt 6.4+ (base, declarative), Tesseract 5 with English data, libX11, libXtst, libXi, zlib, CMake and Ninja.

    cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=$HOME/.local
    cmake --build build
    cmake --install build
    poe2-gig-trade

- **The game's font** (Fontin) is downloaded once from its designer, exljbris, on first start. Its licence doesn't allow
  shipping it here. Until then, or without a connection, the overlay uses your system's serif font.
- **Allow input when KDE asks.** On first start Plasma asks whether poe2-gig-trade may control input devices. It needs
  this to press the game's copy key, `Ctrl+C`. Tick "Always allow".
- **Don't run it beside Exiled Exchange 2 with the same hotkey.** The other program gets the key press. Change the key
  in the settings or close it. Both also share one trade site rate limit, because that is counted per IP address.
- The game must run through XWayland (Proton's default), in windowed or borderless mode, with English text.

## Settings

Open them in the game with `Ctrl+Shift+D`, the ⚙ in the price panel, or the tray icon. Changes apply at once and are
saved to `~/.config/poe2-gig-trade/config.json`. If you edit that file by hand, restart the app.

| Setting | Key in the file | Values |
|---|---|---|
| Show prices in | `currency` | `auto` (divine from 1 div up, exalted below), `ex`, `chaos`, `div` |
| League | `league` | `auto` follows the current challenge league, or a league name |
| Listings to search | `listing` | `securable` instant buyout, `available` plus in-person, `any` includes offline |
| Search below my rolls by | `searchRangePercent` | 0 to 50 |
| Search the trade site automatically | `autoSearch` | `true`, or `false` to search only when you click "Search trade". Prices that are still remembered show at once either way |
| Tell me when to convert currency | `convertAlerts` | `true` or `false` |
| Update when the app starts | `autoUpdate` | `true` or `false` |
| Hotkeys | `priceKey`, `expeditionKey`, `stringsKey`, `settingsKey` | Active only in the game. Nearly any key works; keys you type with need `Ctrl` or `Alt`. The file uses X11 key names: `Ctrl+Tab`, `Alt+space`, `Ctrl+Prior` (Page Up) |

**Cache** in the settings shows what the app keeps so that it doesn't have to ask again: how old it is, how long it is kept,
and how much room it takes. The files are in `~/.cache/poe2-gig-trade`.

## Where prices come from

- **Official trade site** (`pathofexile.com/api/trade2`): rares, uniques, gems, maps and bases. The headline price is the
  median of the ten cheapest listings, because the very cheapest are often bait.
- **The trade site allows only so many searches**, at the time of writing 30 in 5 minutes and 300 in 6 hours per IP address,
  shared with your browser and other tools. The app waits before it would exceed that. To need fewer, it remembers every price
  check for 15 minutes, and its longer checks leave half of the searches to your price checks. If you still run into the
  limit, turn off automatic searches in the settings.
- **"18 searches left"** at the bottom of the price panel is the tightest of the limits over more than a minute. Click it to
  see all of them, and when the next search is free. Searches by your browser or other tools count as well, but the app only
  learns of them from the site's answer to its own next search.
- **If `Ctrl+E` finds nothing**, the screenshot it looked at is kept in `~/.cache/poe2-gig-trade/last-miss.png` (never sent
  anywhere).
- **Expedition gems** also come from the trade site, because poe.ninja doesn't list them. They fill in one by one in the
  background, so price checks keep priority, and are remembered for two hours. "Skill: X" without a level shows "under"
  the level 20 price.
- **poe.ninja**: currency, runes, uncut gems and other stackables, all other expedition rewards, and a reference price for
  uniques. Refreshed every 30 minutes. The pictures of unidentified uniques come from the game's image server
  (`web.poecdn.com`) and are kept in `~/.cache/poe2-gig-trade/pictures`. The trade site's bulk exchange requires a login, so it isn't used.

## Bases

On magic items, **Search base** looks for the same base at your item level or higher, magic only, with the good
modifiers it has (tier 1 or 2), and with an empty modifier if yours has one. Untick those to price the bare base. Click it again to go back to the normal search.

## Jewels

A jewel's price usually comes from two modifiers that suit the same build. `Ctrl+D` first looks for jewels that share all
but one of the modifiers. The cheapest of those tend to lack the good modifier, so the result is a lower limit ("at least").
**Find best pair** then prices every two modifiers, at any roll: six searches for four modifiers. These are the lowest asking
prices, not what jewels sold for. The best pair with at least five listings is highlighted, if it goes for 5 exalted or more. Click a pair to see its listings at your jewel's rolls. Pairs are remembered for two
hours. A jewel that is wanted for three particular modifiers can be worth more; tick those yourself.

## Corruptions on uniques

**Check corruptions** shows which corruptions of a unique sell for more than a clean copy, and for how much. It compares
copies with the modifiers ticked above, and groups corrupted listings by what the Vaal Orb added, so it needs about 5 to 8
searches rather than one per corruption. "from" is a low asking price (the second cheapest of three sellers), not what
copies sold for. "only 2" means too few sellers to trust it. Click a corruption to see its listings, click it again to go
back. Results are remembered for two hours. The list doesn't say how likely a corruption is: the game doesn't publish that.

## Unidentified uniques

If an unidentified unique can be one of several, choose which one it is by its picture. **Identify it?** then compares what
it goes for unidentified, identified with any roll, and with a good roll of each modifier (the best fifth or so), weighed
by how likely that is. This takes up to 8 searches, and is remembered for two hours. It is a rough estimate: it uses asking
prices, assumes every roll is equally likely, and doesn't know which rolls matter only together. For uniques with random
modifiers, such as Heart of the Well, there is no average, so it says that it's a gamble.

## Tablets

**What's wanted?** shows what makes a kind of tablet, such as Breach Tablets, sell for more, and whether yours has it: high
rolls of one modifier (the best fifth or so), and pairs of modifiers at any roll. It compares what is on cheap ones with what
is on those from 1 and from 5 divine, then looks up the price of what stands out: up to 13 searches, for tablets with all 10
uses. The answer is the same for every tablet of that kind, so it is remembered for six hours, also after a restart. Click a
line to find such tablets in your open stash.

It only looks at instant buyouts, whatever you chose in the settings: sellers who are away leave behind what is priced too
high to sell. These are low asking prices from a sample, so something that is rarely listed can be missed.

## Price history and convert hints

Checking a currency, rune or other stackable shows its daily prices for the last 30 days (poe.ninja). Hover to read a
day, click "Price in ..." to switch between chaos, divine and exalted.

Two hints appear in the panel, and once as a desktop notification. Both were checked against the daily prices of six past
leagues, before trading costs:

- **Divine into chaos**, when a divine buys at least 15% more chaos than 3 days ago. Chaos was worth more 5 days later 24 of
  33 times: typically +8%, worst case -25%.
- **Exalted into divine**, from day 3 to day 24 of a league. A divine cost more exalted a week later 22 of 24 times.

The opposite, selling chaos after it jumped, was a coin flip (21 of 42), so there is no hint for it. Past leagues are no
guarantee for this one. Standard and Hardcore get no hints.

Screenshots are read on your computer and never uploaded. No account is needed.

### Signing in to the trade site

The trade site allows more complex searches if you are signed in. It may also count searches differently, but not
necessarily allow more of them. "Sign in" in the settings opens the site's own login page in Firefox, in a separate profile
that is deleted afterwards. The app never sees your password and doesn't touch your normal Firefox profile. It takes only
the session (`POESESSID`) and closes that window.

- The session is kept in `~/.local/share/poe2-gig-trade/session.json`, readable only by your user, and is sent only to
  `www.pathofexile.com`. Treat that file like a password: it gives access to your account on the website.
- "Sign out" deletes it from your computer. To end the session everywhere, log out on the website or change your password.
- Grinding Gear Games has no official way for apps to use the trade site with an account, so this is at your own risk.

## Tests

    ctest --test-dir build --output-on-failure      # LIVE_API=1 adds one real search
    build/poe2-gig-trade --ocr screenshot.png       # read an expedition panel from a file
    build/poe2-gig-trade --item item.txt            # show the search built for a copied item

See `THIRD_PARTY.txt` for the sources of bundled data.
