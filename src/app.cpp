#include "app.h"
#include "capture.h"
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QGuiApplication>
#include <QCursor>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMimeData>
#include <QPointer>
#include <QQuickWindow>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;

static const QStringList kCurrencies{u"auto"_s, u"ex"_s, u"chaos"_s, u"div"_s};
static const QStringList kListings{u"securable"_s, u"available"_s, u"any"_s, u"online"_s};
static constexpr qint64 kCheckAge = 2 * 3600 * 1000LL; // how long checks of corruptions and unidentified uniques are kept
static constexpr qint64 kTabletAge = 6 * 3600 * 1000LL; // the same for every tablet of a kind, and slow to change

// ================================================================ Config

QString Config::path() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/poe2-gig-trade/config.json"_s; }

void Config::load()
{
    QFile f(path());
    if (!f.open(QIODevice::ReadOnly)) { save(); return; }
    QJsonParseError err;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll(), &err).object();
    if (err.error) { qWarning("%s is not valid JSON (%s); using defaults", qPrintable(path()), qPrintable(err.errorString())); return; }
    league = o["league"].toString(league);
    priceKey = o["priceKey"].toString(priceKey);
    expeditionKey = o["expeditionKey"].toString(expeditionKey);
    settingsKey = o["settingsKey"].toString(settingsKey);
    stringsKey = o["stringsKey"].toString(stringsKey);
    if (const QString l = o["listing"].toString(); kListings.contains(l)) listing = l;
    if (const QString c = o["currency"].toString(); kCurrencies.contains(c)) currency = c;
    seenVersion = o["seenVersion"].toString(seenVersion);
    windowTitle = o["windowTitle"].toString(windowTitle);
    stringsGroup = o["stringsGroup"].toString(stringsGroup);
    places.clear();
    const QJsonObject moved = o["windowPositions"].toObject();
    for (auto it = moved.begin(); it != moved.end(); ++it)
        if (const QJsonArray at = it->toArray(); at.size() == 2) places[it.key()] = {std::clamp(at[0].toDouble(), 0.0, 1.0), std::clamp(at[1].toDouble(), 0.0, 1.0)};
    autoUpdate = o["autoUpdate"].toBool(autoUpdate);
    autoSearch = o["autoSearch"].toBool(autoSearch);
    showLimits = o["showLimits"].toBool(showLimits);
    alerts = o["convertAlerts"].toBool(alerts);
    range = std::clamp(o["searchRangePercent"].toDouble(range), 0.0, 50.0);
}

void Config::save() const
{
    QDir().mkpath(QFileInfo(path()).path());
    QJsonObject moved;
    for (auto it = places.begin(); it != places.end(); ++it) moved[it.key()] = QJsonArray{it->x(), it->y()};
    QSaveFile f(path());
    if (!f.open(QIODevice::WriteOnly)) { qWarning("cannot write %s", qPrintable(path())); return; }
    f.write(QJsonDocument(QJsonObject{{"league"_L1, league}, {"priceKey"_L1, priceKey}, {"expeditionKey"_L1, expeditionKey}, {"settingsKey"_L1, settingsKey}, {"stringsKey"_L1, stringsKey}, {"listing"_L1, listing}, {"currency"_L1, currency},
                                      {"windowTitle"_L1, windowTitle}, {"seenVersion"_L1, seenVersion}, {"searchRangePercent"_L1, range}, {"autoSearch"_L1, autoSearch}, {"showLimits"_L1, showLimits}, {"convertAlerts"_L1, alerts}, {"autoUpdate"_L1, autoUpdate}, {"stringsGroup"_L1, stringsGroup}, {"windowPositions"_L1, moved}}).toJson());
    f.commit();
}

// ================================================================ FilterModel

static QString plain(double v, bool decimal)
{
    QString s = QString::number(v, 'f', decimal ? 2 : 0);
    if (s.contains(u'.')) { while (s.endsWith(u'0')) s.chop(1); if (s.endsWith(u'.')) s.chop(1); }
    return s;
}

QVariant FilterModel::data(const QModelIndex &i, int role) const
{
    if (!i.isValid() || i.row() >= filters.size()) return {};
    const Filter &f = filters[i.row()];
    switch (role) {
    case LabelRole:
        if (f.key == "empty"_L1) return f.bound == 1 ? u"1 empty modifier"_s : plain(f.bound, false) + u" empty modifiers"_s;
        return f.kind == Filter::Property && f.hasValue ? f.label + u"  "_s + plain(f.value, f.decimal) : f.label;
    case TagRole: return f.tag;
    case EnabledRole: return f.enabled;
    case HasValueRole: return f.hasValue && f.key != "empty"_L1; // its label says it
    case BoundRole: return plain(f.bound, f.decimal);
    case IsMinRole: return f.isMin;
    case GoodnessRole: return f.goodness;
    case TiersRole: return QVariant::fromValue(QList<int>(f.tiers));
    case PartsRole: return f.parts;
    case PartRole: return f.part;
    case OpenRole: return f.open;
    case HiddenRole: return f.craftOnly && m_before.isEmpty();
    case KindRole: return int(f.kind);
    case ChipRole: return f.kind == Filter::Toggle || f.group == "type_filters"_L1 || f.key == "rune_sockets"_L1 || f.key == "match"_L1 || f.key == "empty"_L1;
    }
    return {};
}

QHash<int, QByteArray> FilterModel::roleNames() const
{
    return {{LabelRole, "label"}, {TagRole, "tag"}, {EnabledRole, "on"}, {HasValueRole, "hasValue"}, {BoundRole, "bound"}, {IsMinRole, "isMin"}, {GoodnessRole, "goodness"}, {TiersRole, "tiers"}, {PartsRole, "parts"}, {PartRole, "part"}, {OpenRole, "open"}, {HiddenRole, "hidden"}, {KindRole, "kind"}, {ChipRole, "chip"}};
}

// A total and the modifiers it consists of are alternatives: choosing one side drops the other.
void FilterModel::enable(int row, bool on, const QList<int> &roles)
{
    filters[row].enabled = on;
    int total = row;
    while (total > 0 && filters[total].part) --total;
    const int last = total + filters[total].parts;
    if (on) {
        if (row != total) filters[total].enabled = false;
        else for (int i = total + 1; i <= last; ++i) filters[i].enabled = false;
    }
    emit dataChanged(index(total), index(last), roles);
}

void FilterModel::only(const QVector<int> &rows)
{
    for (int i = 0; i < filters.size(); ++i) {
        if (filters[i].kind == Filter::StatFilter) filters[i].enabled = rows.contains(i);
        if (filters[i].key == "match"_L1) filters[i].enabled = false;
    }
    emit dataChanged(index(0), index(int(filters.size()) - 1));
}

void FilterModel::unfold(int row)
{
    if (row < 0 || row >= filters.size() || !filters[row].parts) return;
    const bool open = !filters[row].open;
    for (int i = row; i <= row + filters[row].parts; ++i) filters[i].open = open;
    emit dataChanged(index(row), index(row + filters[row].parts));
}

void FilterModel::toggle(int row)
{
    if (row < 0 || row >= filters.size()) return;
    m_untyped.clear();
    if (filters[row].key == "craft"_L1) searchBase(!filters[row].enabled);
    else enable(row, !filters[row].enabled);
    emit edited();
}

void FilterModel::searchBase(bool on)
{
    if (on) m_before.clear();
    for (qsizetype i = 0; i < filters.size(); ++i) {
        Filter &f = filters[i];
        if (on) {
            m_before << f.enabled;
            f.enabled = f.key == "craft"_L1 || f.key == "base"_L1 || f.key == "ilvl"_L1 || f.craft;
            // A total is ticked by its parts here, so they have to be seen.
            if (f.part && f.craft) for (qsizetype t = i; t >= 0; --t) if (!filters[t].part) { for (qsizetype k = t + 1; k <= t + filters[t].parts; ++k) filters[k].open = true; filters[t].open = true; break; }
        } else f.enabled = m_before.value(i);
    }
    if (!on) m_before.clear();
    emit dataChanged(index(0), index(int(filters.size()) - 1));
}

void FilterModel::setBound(int row, const QString &text)
{
    if (row < 0 || row >= filters.size()) return;
    bool ok = false;
    const double v = QString(text).replace(u',', u'.').toDouble(&ok);
    Filter &f = filters[row];
    if (!ok || v == f.bound) { emit dataChanged(index(row), index(row)); return; }
    f.bound = v;
    if (f.boundMax > 0) f.boundMax = v;
    m_untyped.clear();
    enable(row, true);
    emit edited();
}

void FilterModel::type(int row, const QString &text)
{
    if (row < 0 || row >= filters.size()) return;
    bool ok = false;
    const double v = QString(text).replace(u',', u'.').toDouble(&ok);
    Filter &f = filters[row];
    if (!ok || v == f.bound) return;             // empty, or only a sign so far
    f.bound = v;
    if (f.boundMax > 0) f.boundMax = v;
    enable(row, true, {EnabledRole});
    emit edited();
}

void FilterModel::undoTyping()
{
    if (m_untyped.size() != filters.size() || filters.isEmpty()) return;
    bool same = true;
    for (qsizetype i = 0; i < filters.size(); ++i) same = same && filters[i].bound == m_untyped[i].bound && filters[i].enabled == m_untyped[i].enabled;
    filters = std::exchange(m_untyped, {});
    emit dataChanged(index(0), index(int(filters.size()) - 1));
    if (!same) emit edited();
}

void FilterModel::nudge(int row, int steps)
{
    if (row < 0 || row >= filters.size() || !filters[row].hasValue) return;
    const Filter &f = filters[row];
    const double size = std::abs(f.value);
    const double step = f.decimal && size < 10 ? 0.05 : size >= 400 ? 25 : size >= 100 ? 5 : 1;
    if (f.most) { setBound(row, QString::number(std::clamp(int(f.bound) + steps, 1, f.most))); return; }
    setBound(row, QString::number(std::max(f.value >= 0 ? 0.0 : -1e9, f.bound + steps * step), 'f', f.decimal ? 2 : 0));
}

// ================================================================ App

// No fresh start, so nothing learned from past leagues applies.
static bool isPermanent(const QString &league) { return league == "Standard"_L1 || league == "Hardcore"_L1; }

App::App(QObject *parent) : QObject(parent), m_data(&m_nam), m_prices(&m_nam), m_api(&m_nam, &m_prices)
{
    loadTablets();
    m_copyTimeout.setSingleShot(true);
    m_copyPoll.setInterval(15);
    connect(&m_copyPoll, &QTimer::timeout, this, &App::onClipboard);
    m_debounce.setSingleShot(true);
    m_drag.setInterval(8);
    connect(&m_drag, &QTimer::timeout, this, &App::dragWindow);
    m_rescan.setSingleShot(true);
    connect(&m_data, &TradeData::changed, this, &App::applyData);
    connect(&m_data, &TradeData::failed, this, [this](const QString &e) { if (m_catalog.bases.isEmpty()) emit notify(u"Could not load trade data: "_s + e); });
    connect(&m_filters, &FilterModel::edited, this, [this] { m_debounce.start(config.autoSearch ? 1000 : 0); });
    connect(&m_debounce, &QTimer::timeout, this, [this] { search(false); });
    connect(&m_rescan, &QTimer::timeout, this, [this] { scanRewards(Scan::Refresh); });
    // The game can close the panel without a click (walking away), so keep looking while labels are up.
    m_watch.setInterval(250);
    connect(&m_watch, &QTimer::timeout, this, [this] { scanRewards(Scan::Watch); });
    connect(&m_copyTimeout, &QTimer::timeout, this, [this] {
        m_waitingCopy = false;
        m_copyPoll.stop();
        qInfo("no item text arrived; nothing under the cursor?");
    });
    connect(&m_api, &TradeApi::started, this, [this] { m_listings.clear(); m_summary.clear(); setStatus(u"Searching…"_s, true); });
    connect(&m_account, &Account::changed, this, [this] { m_api.setSession(m_account.session()); emit changed(); });
    m_signInWindow.setInterval(250);
    connect(&m_signInWindow, &QTimer::timeout, this, [this] {
        if (!m_account.signingIn() || !m_game || m_game->showWindow(Account::windowClass())) { m_signInWindow.stop(); return; }
        if (m_clock.elapsed() < 20000) return;
        m_signInWindow.stop();
        emit notify(u"The sign-in window didn't come to the front. Look for a Firefox window behind the game."_s);
    });
    connect(&m_account, &Account::notify, this, &App::notify);
    connect(&m_api, &TradeApi::limitsChanged, this, &App::limitsChanged);
    connect(&m_api, &TradeApi::sessionRefused, &m_account, &Account::check);
    connect(&m_api, &TradeApi::waiting, this, [this](int s) { setStatus(u"Trade site rate limit, continuing in %1s"_s.arg(s), true); });
    connect(&m_api, &TradeApi::failed, this, [this](const QString &e) { m_toSearch = !config.autoSearch; setStatus(e, false); });
    connect(&m_api, &TradeApi::results, this, [this](const QVariantList &l, int total, bool complete) {
        if (m_listings.isEmpty()) qInfo("listings after %lld ms (%d total)", m_clock.isValid() ? m_clock.elapsed() : -1LL, total);
        m_listings = l;
        updateListings();
        setStatus(total ? u"%1 listed"_s.arg(total >= 10000 ? u"10000+"_s : QString::number(total)) : u"No matches. Untick or lower a filter."_s, !complete);
    });
    connect(&m_api, &TradeApi::lookWaiting, this, [this](int s) { if (s != m_checkWait) { m_checkWait = s; updateSurvey(); } });
    connect(&m_api, &TradeApi::quoteFailed, this, [this](const QString &why) { if (m_pairsWanted) { m_pairError = why; updatePairs(); } });
    connect(&m_api, &TradeApi::quoted, this, [this] {
        if (m_corruptions.isEmpty()) updateSurvey();
        if (!m_rewardsVisible) return;
        m_rewards = priceRewards(m_rewardRows);
        placeRewards();
    });
    connect(&m_prices, &PriceDb::updated, this, [this] {
        if (m_priceVisible && m_spec.searchable && m_itemInfo.value(u"searchable"_s).toBool() && m_spec.item.rarity != "Unique"_L1 && priceOf(m_spec.item)) showItem(m_itemText, false);
        else { updateItemPrice(); updateListings(); }
    });
    connect(&m_prices, &PriceDb::updated, this, [this] { if (m_rewardsVisible) m_rescan.start(0); });
    // The divine's history also carries the convert hints, so it is kept fresh while the game runs.
    connect(&m_prices, &PriceDb::updated, this, [this] { m_prices.loadHistory(u"Divine Orb"_s); });
    connect(&m_prices, &PriceDb::historyChanged, this, [this](const QString &name) {
        if (name == "Divine Orb"_L1) checkAlerts();
        if (m_priceVisible && (name == m_spec.item.base || name == "Divine Orb"_L1)) updateItemPrice();
    });
    m_welcome.setSingleShot(true);
    m_welcome.setInterval(7000);
    connect(&m_welcome, &QTimer::timeout, this, [this] { m_welcomed = true; emit welcomeChanged(); });
    m_market.setInterval(30 * 60 * 1000);
    connect(&m_market, &QTimer::timeout, this, [this] { if (m_game && m_game->gameFound()) m_prices.loadHistory(u"Divine Orb"_s); });
    m_market.start();
}

App::~App() = default;

void App::loadDatabases()
{
    QFile f(u":/data/stats.ndjson"_s);
    if (f.open(QIODevice::ReadOnly)) m_stats.loadBundled(f.readAll());
    m_data.load();
}

void App::applyData()
{
    m_prices.setCurrency(config.currency);
    m_stats.loadTradeStats(m_data.stats);
    m_catalog.load(m_data.items, m_data.statics);
    m_names.setNames(m_catalog.names + QStringList{u"Verisium Pile"_s, u"Uncut Skill Gem"_s, u"Uncut Support Gem"_s, u"Uncut Spirit Gem"_s}); // rewards, but not items
    const QString wanted = m_data.leagues.contains(config.league) ? config.league : m_data.leagues.value(0);
    if (wanted != m_league) setLeague(wanted);
    emit leaguesChanged();
}

void App::setLeague(const QString &league)
{
    m_api.cancelLook();
    m_league = league;
    m_api.setLeague(league);
    m_prices.setLeague(league);
    emit changed();
}

bool App::start(QString *error)
{
    m_game = std::make_unique<GameLink>(config.windowTitle);
    if (!m_game->isValid()) { *error = u"No X11 display. The game runs through XWayland, so DISPLAY must be set."_s; return false; }
    if (const QString problem = bindHotkeys(); !problem.isEmpty()) emit notify(problem);
    connect(&m_updater, &Updater::changed, this, &App::changed);
    connect(&m_updater, &Updater::blocked, this, [this](const QString &v) { emit notify(u"Version %1 is available, but %2 can't be replaced. Download it from github.com/armour2413/poe2-gig-trade."_s.arg(v, m_updater.file())); });
    connect(&m_updater, &Updater::installed, this, [this] { m_restart.start(1000); });
    connect(&m_restart, &QTimer::timeout, this, [this] {
        // Never take something off the screen, or swallow a key press that is being worked on.
        if (m_priceVisible || m_settingsVisible || m_stringsVisible || m_changelogVisible || m_cacheVisible || m_rewardsVisible || m_waitingCopy || m_scanning || m_keyboard || m_account.signingIn()) return;
        m_restart.stop();
        emit restartWanted();
    });
    if (config.autoUpdate) m_updater.check();
    m_account.load();
    m_strings.load();
    emit stringsEdited();
    connect(m_game.get(), &GameLink::hotkey, this, &App::onHotkey);
    connect(m_game.get(), &GameLink::copySent, this, [this] { if (m_waitingCopy) m_copyTimeout.start(900); });
    connect(m_game.get(), &GameLink::escapePressed, this, [this] { closeChangelog(); closeAll(); });
    connect(m_game.get(), &GameLink::clicked, this, [this](QPoint p) {
        if (!m_dragged.isEmpty()) return; // the window only lags behind the mouse
        // News stays until it is closed: in the middle of a fight the next click would take it away unread.
        if (m_changelogVisible && !m_changelogNews && !m_news.has(p)) closeChangelog();
        if (m_cacheVisible && !m_kept.has(p)) closeCache();
        // While a string is being edited a click elsewhere, say to copy a regex from the browser, must not lose it.
        if (m_stringsVisible && !m_stringsEditing && !m_saved.has(p)) closeStrings();
        if (m_settingsVisible) {
            if (!m_settings.has(p)) { closeSettings(); closePanel(); }
            return;
        }
        if (m_priceVisible && !m_price.has(p)) closePanel();
        if (m_rewardsVisible) m_rescan.start(250); // the panel closed, changed tab, or nothing happened
    });
    connect(m_game.get(), &GameLink::gameDeactivated, this, [this] {
        // Switching away right after it appeared doesn't count as having read it.
        if (m_welcome.isActive()) endWelcome(m_welcome.remainingTime() < 4000);
        if (m_keyboard || (m_stringsVisible && m_stringsEditing)) return; // that was us, taking the keyboard for a text field
        closeAll();
    });
    connect(m_game.get(), &GameLink::gameActivated, this, &App::welcome);
    connect(m_game.get(), &GameLink::scrolled, this, [this](QPoint) { if (m_rewardsVisible) m_rescan.start(150); });
    connect(m_game.get(), &GameLink::gameChanged, this, [this] {
        qInfo("game window %s", m_game->gameFound() ? "found" : "gone");
        if (!m_game->gameFound()) { endWelcome(false); closeAll(); return; }
        m_prices.refreshIfStale();
        welcome();
        QStringList taken = m_game->takenHotkeys();
        for (QString &key : taken) key = GameLink::label(key);
        if (!taken.isEmpty())
            emit notify(u"%1 is already taken by another program (Exiled Exchange 2?). Close it or change the key in the settings."_s.arg(taken.join(u", "_s)));
    });
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &App::onClipboard);
    m_game->requestInputPermission();
    // Loading the OCR model takes a moment; do it now, not on the first key press.
    std::thread([this] {
        auto reader = std::make_shared<std::unique_ptr<RunePanelReader>>(std::make_unique<RunePanelReader>());
        QMetaObject::invokeMethod(this, [this, reader] {
            m_reader = std::move(*reader);
            if (!m_reader->isReady()) emit notify(u"Tesseract's English data (eng.traineddata) is missing; expedition prices are unavailable."_s);
        });
    }).detach();
    return true;
}

void App::welcome()
{
    if ((m_welcomed || m_welcome.isActive()) && !hasNews()) return;
    // The game's window still moves and resizes right after it opens, so give it a moment.
    QTimer::singleShot(1000, this, [this] {
        if (!m_game->gameActive()) return;
        if (hasNews() && !m_changelogVisible && !m_priceVisible && !m_rewardsVisible && !m_settingsVisible && !m_stringsVisible && !m_cacheVisible) { openChangelog(); m_changelogNews = true; }
        if (m_welcomed || m_welcome.isActive()) return;
        m_gameArea = m_game->geometry();
        placeScale(m_gameArea);
        m_welcome.start();
        emit changed();
        emit welcomeChanged();
    });
}

void App::endWelcome(bool seen)
{
    m_welcomed |= seen;
    if (!m_welcome.isActive()) return;
    m_welcome.stop();
    emit welcomeChanged();
}

// Called whenever a window opens or closes.
void App::updateWatch()
{
    dropWindow(); // one that closes while it is being dragged never hears of the mouse button
    if (m_game) m_game->watchDismiss(m_priceVisible || m_settingsVisible || m_rewardsVisible || m_stringsVisible || m_changelogVisible || m_cacheVisible);
}

void App::setStatus(const QString &s, bool busy)
{
    m_status = s;
    m_busy = busy;
    emit resultsChanged();
}

void App::onHotkey(const QString &name)
{
    m_clock.start();
    endWelcome(true); // they know the keys
    m_prices.refreshIfStale();
    closeChangelog(!m_changelogNews || m_changelogShown.elapsed() > 5000);
    closeCache();
    if (name == "strings"_L1) {
        if (m_stringsVisible) closeStrings(); else openStrings();
        return;
    }
    closeStrings();
    if (name == "settings"_L1) {
        if (m_settingsVisible) closeSettings(); else openSettings();
        return;
    }
    m_rebuild = m_research = false; // a new check uses the new settings anyway
    closeSettings();
    if (name == "expedition"_L1) {
        if (m_rewardsVisible) hideRewards(); else scanRewards(Scan::Hotkey);
        return;
    }
    hideRewards();
    m_api.warmUp();
    // Own the clipboard with a marker first: Proton does not always announce a copy when the game
    // already owned it, and repeated checks of the same item would go unnoticed.
    auto *mime = new QMimeData;
    mime->setText(u"-"_s);
    mime->setData(u"x-kde-passwordManagerHint"_s, "secret"); // keep the marker out of Klipper's history
    m_waitingCopy = false;
    QGuiApplication::clipboard()->setMimeData(mime);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 5);
    m_waitingCopy = true;
    m_copyTimeout.start(900);
    // Qt doesn't always report the game's copy, although the text is there: look for ourselves too.
    // Only with the marker in place, or we could take the previous item for the new one.
    if (QGuiApplication::clipboard()->text() == "-"_L1) m_copyPoll.start();
    m_game->copyItem();
}

void App::onClipboard()
{
    if (!m_waitingCopy) return; // never look at anything the user copies on their own
    const QString text = QGuiApplication::clipboard()->text();
    if (!ItemParser::looksLikeItem(text)) return;
    m_waitingCopy = false;
    m_copyTimeout.stop();
    m_copyPoll.stop();
    qInfo("item text after %lld ms", m_clock.elapsed());
    showItem(text);
}

void App::showItem(const QString &text, bool place)
{
    auto item = ItemParser(m_stats, m_catalog).parse(QString(text).remove(u'\r'));
    if (!item) return;
    m_itemText = text;
    // The game doesn't name an unidentified unique, but the trade site finds it by its name all the same.
    if (place) m_chosenUnique.clear();
    m_uniques = item->unidentified && item->rarity == "Unique"_L1 && item->name.isEmpty() ? m_catalog.uniquesOn(item->base) : QStringList();
    // The trade site's list is a day old at times. Prices are newer, so a unique that was just added is among them.
    if (item->unidentified && item->rarity == "Unique"_L1 && item->name.isEmpty())
        for (const QString &name : m_prices.uniquesOn(item->base)) if (!m_uniques.contains(name)) m_uniques << name;
    if (m_uniques.size() == 1) item->name = m_uniques.first();
    else if (m_uniques.contains(m_chosenUnique)) item->name = m_chosenUnique;
    const bool choosing = m_uniques.size() > 1 && item->name.isEmpty();
    m_spec = buildSearch(*item, config.range);
    m_spec.listing = config.listing;

    const QString title = item->name.isEmpty() ? item->base : item->name;
    const Price *p = priceOf(*item);
    const bool priceList = p && item->rarity != "Unique"_L1;
    m_itemInfo = {{u"title"_s, title}, {u"subtitle"_s, title == item->base ? item->itemClass : item->base}, {u"rarity"_s, item->rarity},
                  {u"unknown"_s, item->unknownMods.join(u'\n')}, {u"searchable"_s, !priceList && !choosing},
                  {u"stack"_s, item->stack}};
    if (place) m_historyUnit.clear();
    if (priceList) { m_prices.loadHistory(item->base); m_prices.loadHistory(u"Divine Orb"_s); }
    updateItemPrice();
    m_filters.reset(priceList || choosing ? QVector<Filter>() : m_spec.filters);
    m_modPairs = priceList ? QVector<ModPair>() : jewelPairs(m_spec);
    m_pairError.clear();
    m_api.requestQuotes(u"pair"_s, {}, 0); // those of the previous jewel
    // Known from an earlier jewel: no need to ask for them.
    m_pairsWanted = !m_modPairs.isEmpty() && std::all_of(m_modPairs.begin(), m_modPairs.end(), [this](const ModPair &p) { return m_api.quote(p.key).known; });
    m_api.cancelLook();
    m_corruptions = priceList ? QVector<Corruption>() : corruptionsFor(*item, m_stats);
    m_shownCorruption = -1;
    m_checkKey.clear();
    loadCheck();
    updateSurvey();

    if (place) {
        // Sit beside the inventory or stash panel, so the item and its tooltip stay visible.
        const QRect g = m_game && m_game->gameFound() ? m_game->geometry() : QRect(0, 0, 1920, 1080);
        placeScale(g);
        const int width = int(440 * m_scale), side = int(g.height() * 986 / 1600.0), gap = int(8 * m_scale);
        const QPoint c = m_game ? m_game->cursor() : g.center();
        int x = c.x() > g.center().x() ? g.right() - side - width - gap : g.left() + side + gap;
        x = std::clamp(x, g.left() + gap, std::max(g.left() + gap, g.right() - width - gap));
        putWindow(u"price"_s, QRect(x, g.top() + int(g.height() * 0.06), width, int(g.height() * 0.86)), g);
    }

    m_api.cancel();
    m_debounce.stop();
    m_listings.clear();
    m_summary.clear();
    m_status.clear();
    m_busy = m_toSearch = false;
    m_priceVisible = true;
    emit resultsChanged();
    emit changed();
    updateWatch();
    if (!priceList) search(false);
}

QVariantList App::uniqueChoices() const
{
    if (m_uniques.size() < 2) return {};
    QVector<std::pair<QString, const Price *>> all;
    for (const QString &name : m_uniques) all.emplace_back(name, m_prices.findUnique(name, m_spec.item.base));
    std::stable_sort(all.begin(), all.end(), [](const auto &a, const auto &b) { return (a.second ? a.second->div : -1) > (b.second ? b.second->div : -1); });
    QVariantList out;
    for (const auto &[name, price] : all) out << QVariantMap{{u"name"_s, name}, {u"price"_s, price ? m_prices.format(price->div) : QString()}, {u"on"_s, name == m_spec.item.name},
                                                                       {u"picture"_s, m_prices.pictureOf(name, m_spec.item.base)}};
    return out;
}

void App::chooseUnique(const QString &name)
{
    if (!m_priceVisible || !m_uniques.contains(name) || name == m_spec.item.name) return;
    m_chosenUnique = name;
    showItem(QString(m_itemText), false);
}

void App::searchNow()
{
    m_debounce.stop();
    search(true);
}

void App::search(bool asked)
{
    if (!m_priceVisible || !m_spec.searchable || m_league.isEmpty()) return;
    if (m_uniques.size() > 1 && m_spec.item.name.isEmpty()) return; // first it has to be known which one it is
    m_spec.filters = m_filters.filters;
    m_spec.listing = config.listing;
    if (m_shownCorruption < 0) loadCheck();       // other rolls, other prices
    SearchSpec query = m_spec;
    if (m_shownCorruption >= 0) {
        query.corrupted = true;
        query.withCorruption = m_corruptions[m_shownCorruption].ids;
        query.minSockets = m_corruptions[m_shownCorruption].sockets;
    }
    const QJsonObject json = query.toJson();
    m_toSearch = !asked && !config.autoSearch && !m_api.knows(json);
    if (m_toSearch) {
        m_api.cancel();                           // what is shown belongs to other filters
        m_listings.clear();
        m_summary.clear();
        setStatus(u"Not searched yet"_s, false);
    } else m_api.search(json);
    // With modifiers left open, the cheapest listings are those that lack the good one: a lower limit, not the price.
    int ticked = 0, match = 0;
    for (const Filter &f : m_spec.filters) {
        ticked += f.kind == Filter::StatFilter && f.enabled;
        if (f.key == "match"_L1 && f.enabled) match = int(f.bound);
    }
    m_itemInfo[u"floor"_s] = match > 0 && match < ticked;
    emit changed();
}

static QString inTime(qint64 msecs)
{
    const qint64 s = (msecs + 999) / 1000;
    return s < 60 ? u"%1s"_s.arg(s) : s < 3600 ? u"%1:%2"_s.arg(s / 60).arg(s % 60, 2, 10, QChar(u'0')) : u"%1 h %2 min"_s.arg(s / 3600).arg(s % 3600 / 60);
}

QVariantMap App::limits() const
{
    const auto searches = m_api.searchLimit().usage();
    QVariantList groups;
    auto group = [&](const QString &title, const QVector<RateLimiter::Usage> &all) {
        if (all.isEmpty()) return;
        const bool several = std::any_of(all.begin(), all.end(), [&](const auto &u) { return u.who != all[0].who; });
        QVariantList rows;
        for (const auto &u : all) {
            const QString span = u.window < 60 ? u"%1 sec"_s.arg(u.window) : u.window < 3600 ? u"%1 min"_s.arg(u.window / 60) : u"%1 h"_s.arg(u.window / 3600);
            rows << QVariantMap{{u"span"_s, several ? span + (u.who.compare("Ip"_L1, Qt::CaseInsensitive) ? u", account"_s : u", IP"_s) : span}, {u"used"_s, u.used}, {u"max"_s, u.max},
                                {u"full"_s, double(u.used) / u.max}, {u"next"_s, u.used ? inTime(u.freeMs) : QString()}};
        }
        groups << QVariantMap{{u"title"_s, title}, {u"rows"_s, rows}};
    };
    group(u"Searches"_s, searches);
    group(u"Loading listings"_s, m_api.fetchLimit().usage());
    // The limits over a few seconds recover while one looks at the result; what matters are the long ones.
    int left = -1;
    bool low = false;
    for (const auto &u : searches) {
        if (u.window <= 60) continue;
        const int l = std::max(0, u.max - u.used);
        left = left < 0 ? l : std::min(left, l);
        low |= l * 5 <= u.max;
    }
    const qint64 wait = std::max(m_api.searchLimit().waitMs(), m_api.fetchLimit().waitMs());
    const bool none = wait > 1000 && !searches.isEmpty();
    return {{u"text"_s, none ? u"Next search in %1"_s.arg(inTime(wait)) : left < 0 ? u"Searches left: known after the first one"_s : left == 1 ? u"1 search left"_s : u"%1 searches left"_s.arg(left)},
            {u"low"_s, none || low}, {u"groups"_s, groups}};
}

void App::setShowLimits(bool on)
{
    if (on == config.showLimits) return;
    config.showLimits = on;
    saveConfig();
    emit changed();
}

void App::findPairs()
{
    if (m_modPairs.isEmpty()) return;
    m_pairsWanted = true;
    m_pairError.clear();
    QVector<TradeApi::Wanted> wanted;
    for (const ModPair &p : m_modPairs) wanted << TradeApi::Wanted{p.key, p.query};
    m_api.requestQuotes(u"pair"_s, wanted, 0.8);
    updatePairs();
}

void App::updatePairs()
{
    static constexpr int kFew = 5; // a price asked by fewer sellers than this means little
    const double cheap = m_prices.exaltedPerDiv() > 0 ? 5 / m_prices.exaltedPerDiv() : 0; // what nearly any jewel is listed for
    struct Row { int index; TradeApi::Quote quote; };
    QVector<Row> rows;
    int open = 0;
    if (m_pairsWanted)
        for (int i = 0; i < m_modPairs.size(); ++i) { rows << Row{i, m_api.quote(m_modPairs[i].key)}; open += !rows.last().quote.known; }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.quote.div > b.quote.div; });
    QVariantList list;
    bool best = open > 0, found = false; // not before all of them are in
    for (const Row &r : rows) {
        const bool few = r.quote.known && r.quote.total < kFew, first = !best && r.quote.div >= cheap && r.quote.div > 0 && !few;
        best = best || first;
        found = found || first;
        list << QVariantMap{{u"index"_s, r.index}, {u"text"_s, m_modPairs[r.index].text}, {u"known"_s, r.quote.known}, {u"few"_s, few}, {u"best"_s, first}, {u"note"_s, !r.quote.known ? QString() : !r.quote.total ? u"none listed"_s : few ? u"only %1"_s.arg(r.quote.total) : r.quote.total >= 10000 ? u"10000+"_s : u"%1 listed"_s.arg(r.quote.total)},
                            {u"price"_s, r.quote.div > 0 ? u"~ "_s + m_prices.format(r.quote.div) : QString()}};
    }
    const QString verdict = rows.isEmpty() || open ? QString() : found ? u"Lowest prices at any roll. Good rolls can be worth more."_s : u"No pair stands out. Three mods together could still be wanted."_s;
    m_survey = {{u"verdict"_s, verdict}, {u"offer"_s, !m_modPairs.isEmpty() && rows.isEmpty()}, {u"rows"_s, list}, {u"button"_s, u"Find best pair"_s},
                {u"hint"_s, u"what each two of its mods sell for, %1 searches"_s.arg(m_modPairs.size())},
                {u"progress"_s, open ? u"Comparing pairs, %1 to go…"_s.arg(open) : QString()}, {u"error"_s, open ? m_pairError : QString()}};
    emit surveyChanged();
}

void App::loadCheck()
{
    const QString key = isTablet() ? u"tablet|"_s + m_league + u'|' + m_spec.item.base : canIdentify() ? u"identify|"_s + m_league + u'|' + config.listing + u'|' + m_spec.item.name + u'|' + m_spec.item.base : m_corruptions.isEmpty() ? u"-"_s : m_league + QString::fromUtf8(QJsonDocument(m_spec.toJson()).toJson(QJsonDocument::Compact)) + QString::number(m_corruptions.last().sockets);
    if (key == m_checkKey) return;
    m_checkKey = key;
    m_api.cancelLook();
    m_checkError.clear();
    if (isTablet()) {
        const auto known = m_tablets.constFind(key);
        m_tablet = known != m_tablets.constEnd() && QDateTime::currentMSecsSinceEpoch() - known->at < kTabletAge ? known->check : TabletCheck();
        m_checkStarted = m_tablet.done();
        updateSurvey();
        return;
    }
    if (canIdentify()) {
        const auto known = m_identified.constFind(key);
        m_checkStarted = known != m_identified.constEnd() && QDateTime::currentMSecsSinceEpoch() - known->at < kCheckAge;
        m_identify = m_checkStarted ? known->check : IdentifyCheck();
        updateSurvey();
        return;
    }
    const auto known = m_checked.constFind(key);
    m_checkStarted = known != m_checked.constEnd() && QDateTime::currentMSecsSinceEpoch() - known->at < kCheckAge;
    m_check = m_checkStarted ? known->check : CorruptionCheck();
    updateSurvey();
}

// ---------------------------------------------------------------- unidentified uniques: better left as they are?

bool App::canIdentify() const
{
    const Item &i = m_spec.item;
    return i.unidentified && !i.corrupted && !i.mirrored && i.rarity == "Unique"_L1 && !i.name.isEmpty();
}

void App::stepIdentify()
{
    updateIdentify();
    if (m_identify.done()) { m_identified.insert(m_checkKey, {m_identify, QDateTime::currentMSecsSinceEpoch()}); return; }
    m_api.look(m_identify.query(), 1, 0.8, [this](const QVector<TradeApi::Seen> &listings, int total, const QString &error) {
        if (!error.isEmpty()) { m_checkError = error; updateIdentify(); return; }
        m_identify.take(listings, total);
        stepIdentify();
    });
}

void App::updateIdentify()
{
    const double ex = m_prices.exaltedPerDiv() > 0 ? 1 / m_prices.exaltedPerDiv() : 0;
    const bool done = m_checkStarted && m_identify.done();
    QVariantList list;
    auto row = [&](const QString &text, const IdentifyCheck::Market &m, const QString &note) {
        const bool few = m.seen < IdentifyCheck::kEnough;
        list << QVariantMap{{u"index"_s, -1}, {u"text"_s, text}, {u"known"_s, true}, {u"few"_s, few}, {u"best"_s, false}, {u"shown"_s, false},
                            {u"price"_s, m.div > 0 ? u"~ "_s + m_prices.format(m.div) : QString()}, {u"note"_s, !m.seen ? u"none listed"_s : few ? u"only %1"_s.arg(m.seen) : note}};
    };
    if (m_checkStarted) {
        if (m_identify.step() > 0) row(u"Unidentified"_s, m_identify.asItIs(), {});
        if (m_identify.step() > 1) row(u"Identified, any roll"_s, m_identify.anyRoll(), {});
        for (int i = 0; i < m_identify.step() - 2 && i < m_identify.rolls().size(); ++i) {
            const auto &r = m_identify.rolls()[i];
            row(r.text, r.market, u"%1% chance"_s.arg(qRound(r.chance * 100)));
        }
    }
    QString headline, verdict;
    if (done) {
        const QString average = u"Identified, it is worth roughly %1 on average, judging by asking prices."_s.arg(m_prices.format(m_identify.identified()));
        switch (m_identify.verdict(ex)) {
        case IdentifyCheck::Identify:
            headline = u"Identify it"_s;
            verdict = m_identify.anyRoll().div >= m_identify.asItIs().div ? u"Even with a poor roll it sells for more."_s : average;
            break;
        case IdentifyCheck::Keep: headline = u"Keep it unidentified"_s; verdict = average; break;
        case IdentifyCheck::Even: headline = u"No clear difference"_s; verdict = average; break;
        case IdentifyCheck::Gamble:
            headline = u"It's a gamble"_s;
            verdict = u"Its modifiers are random, so there is no average to go by. Most are worth little, a few a lot."_s;
            break;
        case IdentifyCheck::Unknown: headline = u"Can't tell"_s; verdict = u"Too few are for sale to compare."_s; break;
        }
    }
    m_survey = {{u"headline"_s, headline}, {u"verdict"_s, verdict}, {u"offer"_s, !m_checkStarted}, {u"rows"_s, list}, {u"button"_s, u"Identify it?"_s},
                {u"hint"_s, u"or is it worth more as it is, up to %1 searches"_s.arg(IdentifyCheck().steps())},
                {u"progress"_s, m_checkStarted && !done ? m_checkWait ? u"Trade site rate limit, continuing in %1s"_s.arg(m_checkWait) : u"Comparing prices, search %1 of up to %2…"_s.arg(m_identify.step() + 1).arg(m_identify.steps()) : QString()},
                {u"error"_s, done ? QString() : m_checkError}};
    emit surveyChanged();
}

// ---------------------------------------------------------------- tablets: which modifiers are wanted?

void App::loadTablets()
{
    QFile f(cacheDir() + u"/tablets.json"_s);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject all = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const qint64 at = it.value()["at"_L1].toInteger();
        if (QDateTime::currentMSecsSinceEpoch() - at < kTabletAge) m_tablets.insert(it.key(), {TabletCheck::fromJson(it.value()["check"_L1].toObject()), at});
    }
}

void App::saveTablets() const
{
    QJsonObject all;
    for (auto it = m_tablets.cbegin(); it != m_tablets.cend(); ++it)
        if (it->check.done() && QDateTime::currentMSecsSinceEpoch() - it->at < kTabletAge) all[it.key()] = QJsonObject{{"at"_L1, it->at}, {"check"_L1, it->check.toJson()}};
    QSaveFile f(cacheDir() + u"/tablets.json"_s);
    if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument(all).toJson(QJsonDocument::Compact)); f.commit(); }
}

void App::stepTablet()
{
    updateTablet();
    if (m_tablet.step()) m_tablets.insert(m_checkKey, {m_tablet, QDateTime::currentMSecsSinceEpoch()});
    if (m_tablet.done()) { saveTablets(); return; }
    m_api.look(m_tablet.query(), m_tablet.pages(), 0.8, [this](const QVector<TradeApi::Seen> &listings, int, const QString &error) {
        if (!error.isEmpty()) { m_checkError = error; updateTablet(); return; }
        m_tablet.take(listings);
        stepTablet();
    });
}

void App::updateTablet()
{
    const double cheap = m_tablet.cheap(), least = 2 * m_prices.currencyInDiv(u"chaos"_s);
    const bool done = m_checkStarted && m_tablet.done();
    const Item &item = m_spec.item;
    const bool blank = item.unknownMods.isEmpty() && std::all_of(item.mods.begin(), item.mods.end(), [](const Mod &m) { return m.type == "implicit"_L1; });
    struct Row { int index; TabletCheck::Want want; bool mine, worth; };
    QVector<Row> rows;
    for (int i = 0; m_checkStarted && i < m_tablet.wants().size(); ++i)
        if (const auto &w = m_tablet.wants()[i]; w.priced) rows << Row{i, w, TabletCheck::has(m_spec, w), m_tablet.worth(w, least)};
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.want.div > b.want.div; });

    QVariantList list;
    double best = 0;
    bool any = false, unclear = false;
    int dull = 0;
    for (const Row &r : rows) {
        const bool few = r.want.seen < TabletCheck::kEnough;
        if (r.mine && r.worth) best = std::max(best, r.want.div);
        any |= r.worth;
        unclear |= r.mine && few;
        if (!r.worth && !r.mine) { ++dull; continue; }
        const double times = cheap > 0 ? r.want.div / cheap : 0;
        list << QVariantMap{{u"index"_s, r.index}, {u"text"_s, r.want.text + (r.mine ? u" (yours)"_s : QString())}, {u"known"_s, true}, {u"few"_s, few}, {u"best"_s, r.mine && r.worth}, {u"shown"_s, false},
                            {u"price"_s, r.want.div > 0 ? u"~ "_s + m_prices.format(r.want.div) : QString()},
                            {u"note"_s, !r.want.seen ? u"none listed"_s : few ? u"only %1"_s.arg(r.want.seen) : !r.worth ? u"no gain"_s : times > 0 ? u"x%1"_s.arg(qRound(times)) : QString()}};
    }
    QString headline;
    QStringList verdict;
    if (done) {
        if (!any) {
            headline = u"Nothing stands out"_s;
            verdict << u"No high roll and no pair of modifiers sells for clearly more on this kind of tablet."_s;
        } else if (best > 0) {
            headline = u"Keep it"_s;
            verdict << u"Others like it start at ~ %1."_s.arg(m_prices.format(best));
        } else if (item.unidentified) verdict << u"Look for these once it is identified."_s;
        else if (blank) verdict << u"Roll for these."_s;
        else if (unclear) {
            headline = u"Can't tell"_s;
            verdict << u"Too few like it are for sale to compare."_s;
        } else {
            headline = u"Nothing wanted on it"_s;
            verdict << (item.corrupted || item.mirrored ? u"These are what sells."_s : u"Reroll it for one of these."_s);
        }
        if (cheap > 0) verdict << u"Any other goes for ~ %1."_s.arg(m_prices.format(cheap));
        if (any && dull) verdict << u"%1 more looked at add nothing."_s.arg(dull);
        if (any) verdict << u"Click one to find it in your stash."_s;
    }
    m_survey = {{u"headline"_s, headline}, {u"verdict"_s, verdict.join(u' ')}, {u"offer"_s, !m_checkStarted}, {u"rows"_s, list}, {u"button"_s, u"What's wanted?"_s},
                {u"hint"_s, u"the modifiers that sell for more, up to %1 searches"_s.arg(TabletCheck().steps())},
                {u"progress"_s, m_checkStarted && !done ? m_checkWait ? u"Trade site rate limit, continuing in %1s"_s.arg(m_checkWait) : u"Comparing tablets, search %1 of up to %2…"_s.arg(m_tablet.step() + 1).arg(m_tablet.steps()) : QString()},
                {u"error"_s, done ? QString() : m_checkError}};
    emit surveyChanged();
}

void App::runSurvey()
{
    if (isTablet()) {
        if (m_league.isEmpty() || (m_checkStarted && m_checkError.isEmpty())) return;
        if (!m_tablet.step()) m_tablet = TabletCheck(m_spec, [this](const QString &id) { return m_stats.betterOf(id); }); // otherwise go on where it stopped
        m_checkStarted = true;
        m_checkError.clear();
        stepTablet();
        return;
    }
    if (canIdentify()) {
        if (m_league.isEmpty()) return;
        if (!m_checkStarted) {
            SearchSpec s = m_spec;
            s.listing = config.listing;
            for (Filter &f : s.filters) f.enabled = f.key == "base"_L1;
            m_identify = IdentifyCheck(s.toJson(), [this](const QString &id) { return m_stats.betterOf(id); });
        }
        m_checkStarted = true;
        m_checkError.clear();
        stepIdentify();
        return;
    }
    if (m_corruptions.isEmpty()) { findPairs(); return; }
    if (m_league.isEmpty()) return;
    if (!m_checkStarted) m_check = CorruptionCheck(m_spec, m_corruptions);
    m_checkStarted = true;
    m_checkError.clear();                         // after an error, go on where it stopped
    stepCorruptions();
}

void App::stepCorruptions()
{
    updateCorruptions();
    if (m_check.done()) { m_checked.insert(m_checkKey, {m_check, QDateTime::currentMSecsSinceEpoch()}); return; }
    m_api.look(m_check.query(), m_check.pages(), 0.8, [this](const QVector<TradeApi::Seen> &listings, int total, const QString &error) {
        if (error.contains("too complex"_L1) && m_check.smaller()) { stepCorruptions(); return; }
        if (!error.isEmpty()) { m_checkError = error; updateCorruptions(); return; }
        m_check.take(listings, total);
        stepCorruptions();
    });
}

void App::updateCorruptions()
{
    static constexpr int kRows = 6;
    const double ex = m_prices.exaltedPerDiv() > 0 ? 1 / m_prices.exaltedPerDiv() : 0, clean = m_checkStarted ? m_check.clean() : 0;
    const bool done = m_checkStarted && m_check.done();
    struct Row { int index; CorruptionCheck::Result r; bool mine; };
    QVector<Row> rows;
    QStringList none, unclear;
    for (int i = 0; m_checkStarted && i < m_corruptions.size(); ++i) {
        const Corruption &c = m_corruptions[i];
        bool mine = m_spec.item.corrupted && c.sockets && m_spec.item.sockets >= c.sockets;
        for (const Mod &m : m_spec.item.mods) for (const QString &id : c.ids) mine |= m.stat.ids.value(u"enchant"_s).contains(id) && m.type == "enchant"_L1;
        const auto r = m_check.result(i);
        const bool more = r.div >= clean * 1.15 && r.div - clean >= ex;
        if (r.div > 0 && (more || (mine && r.seen))) rows << Row{i, r, mine};
        else if (done && r.over) unclear << c.text;
        else if (done && !r.seen) none << c.text;
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.r.div > b.r.div; });
    const qsizetype found = rows.size();
    for (qsizetype i = rows.size() - 1; i >= 0 && rows.size() > kRows; --i) if (!rows[i].mine) rows.removeAt(i);

    QVariantList list;
    bool best = !done || clean <= 0, any = false;
    for (const Row &r : rows) {
        const bool few = r.r.seen < CorruptionCheck::kEnough, more = r.r.div >= clean * 1.15 && r.r.div - clean >= ex;
        const bool first = !best && !few && r.r.div >= clean * 1.25 && r.r.div - clean >= 5 * ex;
        best |= first;
        any |= more;
        const double times = clean > 0 ? r.r.div / clean : 0;
        const QString gain = clean <= 0 ? QString() : times >= 10 ? u"x%1"_s.arg(qRound(times)) : !more ? u"no gain"_s : u"+%1%"_s.arg(qRound((times - 1) * 100));
        list << QVariantMap{{u"index"_s, r.index}, {u"text"_s, m_corruptions[r.index].text + (r.mine ? u" (yours)"_s : QString())}, {u"known"_s, true},
                            {u"few"_s, few}, {u"best"_s, first}, {u"shown"_s, r.index == m_shownCorruption},
                            {u"price"_s, (r.r.over ? u"over "_s : u"from "_s) + m_prices.format(r.r.div)},
                            {u"note"_s, r.r.over ? u"rare"_s : few ? u"only %1"_s.arg(r.r.seen) : gain}};
    }
    auto names = [](const QStringList &l) { return l.mid(0, 3).join(u", "_s) + (l.size() > 3 ? u" and %1 more"_s.arg(l.size() - 3) : QString()); };
    QStringList verdict;
    if (done) {
        if (clean <= 0) verdict << u"Nobody sells a clean one to compare with."_s;
        else if (any) verdict << u"With the mods ticked above. A clean one goes for ~ %1."_s.arg(m_prices.format(clean));
        else verdict << u"No corruption sells for clearly more than a clean one (~ %1)."_s.arg(m_prices.format(clean));
        if (found > rows.size()) verdict << u"%1 more add less."_s.arg(found - rows.size());
        if (!none.isEmpty()) verdict << u"Nobody sells: %1."_s.arg(names(none));
        if (!unclear.isEmpty()) verdict << u"Not among the cheapest: %1."_s.arg(names(unclear));
    }
    m_survey = {{u"verdict"_s, verdict.join(u' ')}, {u"offer"_s, !m_corruptions.isEmpty() && !m_checkStarted}, {u"rows"_s, list}, {u"button"_s, u"Check corruptions"_s},
                {u"hint"_s, u"which sell for more, up to %1 searches"_s.arg(CorruptionCheck(m_spec, m_corruptions).steps())},
                {u"progress"_s, m_checkStarted && !done ? m_checkWait ? u"Trade site rate limit, continuing in %1s"_s.arg(m_checkWait) : u"Checking corruptions, search %1 of up to %2…"_s.arg(m_check.step() + 1).arg(m_check.steps()) : QString()},
                {u"error"_s, done ? QString() : m_checkError}};
    emit surveyChanged();
}

void App::showSurveyRow(int index)
{
    if (isTablet()) {
        if (!m_tablet.done() || index < 0 || index >= m_tablet.wants().size()) return;
        QString text = u'"' + m_spec.item.base + u'"';
        for (const QString &words : m_tablet.wants()[index].find) text += u" \"%1\""_s.arg(words);
        closePanel();
        putIntoGame(text, true);
        return;
    }
    bool asked = true;
    if (!m_corruptions.isEmpty()) {
        if (index < 0 || index >= m_corruptions.size()) return;
        m_shownCorruption = m_shownCorruption == index ? -1 : index; // a second click goes back
        asked = m_shownCorruption >= 0;
        updateCorruptions();
    } else {
        if (index < 0 || index >= m_modPairs.size()) return;
        m_filters.only({m_modPairs[index].first, m_modPairs[index].second});
    }
    m_debounce.stop();
    search(asked);
}

void App::closePanel()
{
    if (!m_priceVisible) return;
    m_api.cancel();
    m_api.cancelLook();
    m_api.requestQuotes(u"pair"_s, {}, 0);
    m_debounce.stop();
    m_priceVisible = false;
    m_itemText.clear();
    emit changed();
    releaseKeyboard();
    updateWatch();
}

void App::openInBrowser()
{
    const QString url = m_api.browserUrl();
    if (url.isEmpty()) return;
    QDesktopServices::openUrl(QUrl(url, QUrl::StrictMode));
    closePanel();
}

void App::cycleListing()
{
    // Instant buyout -> also in person (seller online) -> everything, including offline sellers
    config.listing = config.listing == "securable"_L1 ? u"available"_s : config.listing == "available"_L1 ? u"any"_s : u"securable"_s;
    saveConfig();
    emit changed();
    search(false);
}

// ---------------------------------------------------------------- settings

void App::placeScale(const QRect &g) { m_scale = std::clamp(g.height() / 1200.0, 0.85, 1.8); }

void App::saveConfig() { config.save(); }

// ---------------------------------------------------------------- where the windows are

Place *App::place(const QString &name)
{
    return name == "price"_L1 ? &m_price : name == "settings"_L1 ? &m_settings : name == "strings"_L1 ? &m_saved : name == "changelog"_L1 ? &m_news : name == "cache"_L1 ? &m_kept : nullptr;
}

void App::putWindow(const QString &name, const QRect &automatic, const QRect &game)
{
    Place &p = *place(name);
    m_bounds = game;
    p.area = automatic;
    p.wanted = p.automatic = automatic.topLeft();
    if (const auto at = config.places.constFind(name); at != config.places.constEnd())
        p.wanted = game.topLeft() + QPoint(int(std::lround(at->x() * (game.width() - automatic.width()))), int(std::lround(at->y() * game.height())));
    keepInside(p);
    emit placesChanged();
}

// A window can grow after it was placed, so this is not only for those that are being moved.
void App::keepInside(Place &p)
{
    const QRect &g = m_bounds;
    const QPoint at(std::max(g.left(), std::min(p.wanted.x(), g.right() + 1 - p.area.width())), std::max(g.top(), std::min(p.wanted.y(), g.bottom() + 1 - p.height)));
    if (at == p.area.topLeft()) return;
    p.area.moveTopLeft(at);
    emit placesChanged();
}

void App::setWindowHeight(const QString &name, int h)
{
    Place *p = place(name);
    if (!p || p->height == h) return;
    p->height = h;
    keepInside(*p);
}

void App::moveWindow(const QString &name, QPoint topLeft)
{
    Place *p = place(name);
    if (!p || m_bounds.isEmpty()) return;
    p->wanted = topLeft;
    keepInside(*p);
    p->wanted = p->area.topLeft();
}

void App::grabWindow(const QString &name)
{
    const Place *p = place(name);
    if (!p) return;
    m_dragged = name;
    m_dragFrom = QCursor::pos();
    m_dragOffset = p->area.topLeft() - m_dragFrom;
    m_dragMoved = false;
    m_drag.start();
}

void App::dragWindow()
{
    if (m_dragged.isEmpty()) return;
    const QPoint now = QCursor::pos();
    m_dragMoved |= (now - m_dragFrom).manhattanLength() > 4; // a click isn't a move
    if (m_dragMoved) moveWindow(m_dragged, now + m_dragOffset);
}

void App::dropWindow()
{
    dragWindow();
    m_drag.stop();
    const QString name = std::exchange(m_dragged, {});
    if (name.isEmpty() || !m_dragMoved) return;
    const QRect a = place(name)->area;
    config.places[name] = {std::clamp((a.left() - m_bounds.left()) / double(std::max(1, m_bounds.width() - a.width())), 0.0, 1.0),
                           std::clamp((a.top() - m_bounds.top()) / double(std::max(1, m_bounds.height())), 0.0, 1.0)};
    saveConfig();
}

void App::resetWindow(const QString &name)
{
    Place *p = place(name);
    if (!p) return;
    m_dragged.clear();
    m_drag.stop();
    p->wanted = p->automatic;
    keepInside(*p);
    if (config.places.remove(name)) saveConfig();
}

const Price *App::priceOf(const Item &item) const
{
    if (item.rarity == "Unique"_L1 && item.name.isEmpty()) return nullptr;
    return item.rarity == "Unique"_L1 ? m_prices.findUnique(item.name, item.base) : m_prices.find(item.base);
}

void App::updateItemPrice()
{
    if (m_itemInfo.isEmpty()) return;
    const Item &item = m_spec.item;
    for (const QString &k : {u"price"_s, u"change"_s, u"listings"_s, u"stackPrice"_s, u"source"_s, u"history"_s}) m_itemInfo.remove(k);
    if (const Price *p = priceOf(item)) {
        m_itemInfo[u"price"_s] = m_prices.format(p->div);
        m_itemInfo[u"change"_s] = p->change;
        m_itemInfo[u"listings"_s] = p->listings;
        if (item.stack > 1) m_itemInfo[u"stackPrice"_s] = m_prices.format(p->div * item.stack);
        const qint64 age = (QDateTime::currentMSecsSinceEpoch() - m_prices.updatedAt()) / 60000;
        m_itemInfo[u"source"_s] = u"poe.ninja · %1"_s.arg(age < 1 ? u"just now"_s : age < 60 ? u"%1 min ago"_s.arg(age) : u"%1 h ago"_s.arg(age / 60));
        if (item.rarity != "Unique"_L1) updateHistory();
    }
    emit changed();
}

static QString shortUnit(const QString &unit) { return unit == "divine"_L1 ? u"div"_s : unit == "exalted"_L1 ? u"ex"_s : unit; }

void App::updateHistory()
{
    const QString name = m_spec.item.base;
    const History *h = m_prices.history(name);
    if (!h) {
        if (m_prices.historyLoading(name)) m_itemInfo[u"history"_s] = QVariantMap{{u"loading"_s, true}}; // keeps the space free
        return;
    }
    // The unit: what was clicked, else what the price is shown in, else the most traded pair.
    static const QStringList order{u"chaos"_s, u"divine"_s, u"exalted"_s};
    QStringList units;
    for (const QString &u : order) if (h->contains(u)) units << u;
    if (units.isEmpty()) return;
    const QString shown = m_itemInfo[u"price"_s].toString().section(u' ', -1);
    QString unit = m_historyUnit;
    if (!units.contains(unit)) unit = name == "Exalted Orb"_L1 && units.contains(u"divine"_s) ? u"divine"_s : units.first();
    if (!units.contains(m_historyUnit))
        for (const QString &u : units) if (shortUnit(u) == shown) unit = u;
    const QVector<Day> &all = (*h)[unit];

    // "1 Divine Orb = 1 div" says nothing; use the graph's unit instead.
    const QString self = name == "Divine Orb"_L1 ? u"div"_s : name == "Exalted Orb"_L1 ? u"ex"_s : name == "Chaos Orb"_L1 ? u"chaos"_s : QString();
    if (shown == self) {
        m_itemInfo[u"price"_s] = PriceDb::number(all.last().rate) + u' ' + shortUnit(unit);
        if (m_spec.item.stack > 1) m_itemInfo[u"stackPrice"_s] = PriceDb::number(all.last().rate * m_spec.item.stack) + u' ' + shortUnit(unit);
    }
    if (const auto c = changeOver(all, 7)) m_itemInfo[u"change"_s] = *c * 100;
    else m_itemInfo.remove(u"change"_s);

    const QVector<Day> days = all.size() > 30 ? all.last(30) : all;
    const auto [lo, hi] = std::minmax_element(days.begin(), days.end(), [](const Day &a, const Day &b) { return a.rate < b.rate; });
    const double room = std::max((hi->rate - lo->rate) * 0.08, hi->rate * 0.01), low = lo->rate - room, high = hi->rate + room;
    const double span = std::max<qint64>(1, days.first().date.daysTo(days.last().date));
    const QLocale english(QLocale::English);
    QVariantList points, ticks;
    for (const Day &d : days)
        points << QVariantMap{{u"x"_s, days.first().date.daysTo(d.date) / span}, {u"y"_s, (high - d.rate) / (high - low)},
                              {u"date"_s, english.toString(d.date, u"d MMM"_s)}, {u"text"_s, PriceDb::number(d.rate) + u' ' + shortUnit(unit)}};
    for (const double t : axisTicks(low, high)) ticks << QVariantMap{{u"y"_s, (high - t) / (high - low)}, {u"text"_s, t > 0 ? PriceDb::number(t) : u"0"_s}};
    QVariantMap out{{u"points"_s, points}, {u"ticks"_s, ticks}, {u"unit"_s, unit}, {u"units"_s, units}};

    // Convert hints exist for divine against chaos and exalted, in leagues that start fresh.
    const History *divine = m_prices.history(u"Divine Orb"_s);
    if (divine && !self.isEmpty() && !isPermanent(m_league)) {
        const QStringList pair{self, shortUnit(unit)};
        const bool chaos = pair.contains(u"chaos"_s), ex = pair.contains(u"ex"_s);
        if (pair.contains(u"div"_s) && (chaos || ex)) {
            const auto hint = chaos ? buyChaosHint(divine->value(u"chaos"_s)) : sellExaltedHint(divine->value(u"exalted"_s));
            out[u"hint"_s] = hint ? hint->title : QString();
            out[u"hintDetail"_s] = hint ? hint->detail : u"No clear signal for converting between divine and %1 right now."_s.arg(chaos ? u"chaos"_s : u"exalted"_s);
        }
    }
    m_itemInfo[u"history"_s] = out;
}

void App::cycleHistoryUnit()
{
    const QVariantMap h = m_itemInfo[u"history"_s].toMap();
    const QStringList units = h[u"units"_s].toStringList();
    if (units.size() < 2) return;
    m_historyUnit = units[(units.indexOf(h[u"unit"_s].toString()) + 1) % units.size()];
    updateItemPrice();
}

// A signal is announced once when it appears, not on every refresh while it lasts.
void App::checkAlerts()
{
    const History *h = m_prices.history(u"Divine Orb"_s);
    if (!h || !config.alerts || isPermanent(m_league)) return;
    QFile f(cacheDir() + u"/alerts.json"_s);
    QJsonObject told = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    f.close();
    bool any = false;
    auto tell = [&](const QString &kind, const QVector<Day> &days, const std::optional<Hint> &hint, int quietDays) {
        if (!hint) return;
        const QString key = m_league + u'/' + kind;
        const QDate last = QDate::fromString(told[key].toString(), Qt::ISODate), today = days.last().date;
        if (last.isValid() && last.daysTo(today) < quietDays) return;
        told[key] = today.toString(Qt::ISODate);
        any = true;
        emit notify(hint->title + u". "_s + hint->detail);
    };
    const QVector<Day> chaos = h->value(u"chaos"_s), ex = h->value(u"exalted"_s);
    tell(u"chaos"_s, chaos, buyChaosHint(chaos), 5);     // the hint looks 5 days ahead
    tell(u"exalted"_s, ex, sellExaltedHint(ex), 365);    // once per league
    if (!any) return;
    QSaveFile out(f.fileName());
    if (out.open(QIODevice::WriteOnly)) { out.write(QJsonDocument(told).toJson(QJsonDocument::Compact)); out.commit(); }
}

void App::setAutoUpdate(bool on)
{
    if (on == config.autoUpdate) return;
    config.autoUpdate = on;
    saveConfig();
    emit changed();
    if (on) m_updater.check();
}

void App::setAutoSearch(bool on)
{
    if (on == config.autoSearch) return;
    config.autoSearch = on;
    if (on && m_toSearch) m_research = true;      // once the settings are closed
    saveConfig();
    emit changed();
}

QVariantMap App::account() const
{
    return {{u"signedIn"_s, m_account.signedIn()}, {u"signingIn"_s, m_account.signingIn()}, {u"name"_s, m_account.name()}, {u"note"_s, m_account.note()}};
}

void App::signIn()
{
    m_account.signIn();
    if (m_account.signingIn()) showSignIn();
}

void App::showSignIn()
{
    closeAll();
    m_clock.start();
    m_signInWindow.start();
}

void App::setAlerts(bool on)
{
    if (on == config.alerts) return;
    config.alerts = on;
    saveConfig();
    emit changed();
    if (on) checkAlerts();
}

void App::updateListings()
{
    // Cheapest listings are often bait, so quote the middle of the first ten.
    QVector<double> v;
    for (QVariant &x : m_listings) {
        QVariantMap m = x.toMap();
        const double div = m["div"].toDouble();
        const QString own = m["currency"].toString(), equiv = div > 0 ? m_prices.format(div) : QString();
        // The seller's price stays as listed; the conversion is only worth showing if it adds something.
        const bool same = equiv.endsWith(u' ' + own) || (config.currency == "auto"_L1 && (own == "div"_L1 || own == "ex"_L1));
        m[u"equiv"_s] = same ? QString() : equiv;
        if (div > 0 && v.size() < 10) v << div;
        x = m;
    }
    std::sort(v.begin(), v.end());
    m_summary = v.size() >= 3 ? m_prices.format(v[v.size() / 2]) : QString();
    emit resultsChanged();
}

// ---------------------------------------------------------------- changelog

void App::openChangelog()
{
    closeAll();
    const QRect g = m_game && m_game->gameFound() ? m_game->geometry() : QGuiApplication::primaryScreen()->geometry();
    placeScale(g);
    const int width = int(480 * m_scale);
    putWindow(u"changelog"_s, QRect(g.center().x() - width / 2, g.top() + int(g.height() * 0.15), width, int(g.height() * 0.7)), g);
    if (hasNews()) {
        // Everything above the version that ran last. Without one, only what this version brings.
        m_newEntries = 1;
        for (qsizetype i = 0; i < m_changelog.size(); ++i) if (m_changelog[i].toMap()[u"version"_s].toString() == config.seenVersion) m_newEntries = int(i);
    }
    m_changelogVisible = true;
    m_changelogNews = false;
    m_changelogShown.start();
    emit changed();
    emit changelogChanged();
    updateWatch();
}

void App::closeChangelog(bool read)
{
    if (!m_changelogVisible) return;
    m_changelogVisible = m_changelogNews = false;
    if (read && hasNews()) { config.seenVersion = version(); saveConfig(); }
    emit changelogChanged();
    updateWatch();
}

// ---------------------------------------------------------------- cache overview

static QString ago(qint64 msecs)
{
    const qint64 min = (QDateTime::currentMSecsSinceEpoch() - msecs) / 60000;
    return min < 1 ? u"just now"_s : min < 60 ? u"%1 min ago"_s.arg(min) : min < 48 * 60 ? u"%1 h ago"_s.arg(min / 60) : u"%1 days ago"_s.arg(min / (24 * 60));
}

QVariantMap App::cache() const
{
    const QDir dir(cacheDir());
    qint64 total = 0;
    QVariantList disk, memory;
    // The size of some files and folders, and when the oldest of them was written.
    auto onDisk = [&](const QString &name, const QStringList &paths, auto detail) {
        qint64 size = 0, oldest = 0;
        int files = 0;
        auto add = [&](const QFileInfo &f) {
            size += f.size();
            ++files;
            const qint64 at = f.lastModified().toMSecsSinceEpoch();
            oldest = oldest ? std::min(oldest, at) : at;
        };
        for (const QString &path : paths) {
            const QFileInfo f(dir.filePath(path));
            if (f.isFile()) add(f);
            else if (f.isDir()) for (QDirIterator it(f.filePath(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();) { it.next(); add(it.fileInfo()); }
        }
        total += size;
        disk << QVariantMap{{u"name"_s, name}, {u"size"_s, files ? QLocale::c().formattedDataSize(size, 1, QLocale::DataSizeSIFormat) : u"empty"_s},
                            {u"detail"_s, files ? detail(files, ago(oldest)) : QString()}};
    };
    auto inMemory = [&](const QString &name, int count, const QString &detail) {
        memory << QVariantMap{{u"name"_s, name}, {u"size"_s, count ? QString::number(count) : u"empty"_s}, {u"detail"_s, detail}};
    };

    onDisk(u"Prices"_s, {u"prices.json"_s}, [&](int, const QString &) {
        const qint64 at = m_prices.updatedAt();
        return u"%1 from poe.ninja, %2. Fetched again after 30 min."_s.arg(m_prices.items()).arg(at ? ago(at) : u"not complete yet"_s);
    });
    onDisk(u"Searches"_s, {u"searches.json"_s}, [&](int, const QString &) { return u"%1 price checks with their listings. Each is kept for 15 min."_s.arg(m_api.searchesKept()); });
    onDisk(u"Searches left"_s, {u"limits.json"_s}, [&](int, const QString &) { return u"The trade site's limits and when you searched, for up to 6 h."_s; });
    onDisk(u"Gems and jewel pairs"_s, {u"quotes.json"_s}, [&](int, const QString &) { return u"%1 prices from the trade site. Each is kept for 2 h."_s.arg(m_api.quotesKept()); });
    onDisk(u"Wanted on tablets"_s, {u"tablets.json"_s}, [&](int, const QString &) {
        const auto kept = std::count_if(m_tablets.begin(), m_tablets.end(), [](const CheckedTablet &t) { return t.check.done() && QDateTime::currentMSecsSinceEpoch() - t.at < kTabletAge; });
        return u"Results of \"What's wanted?\" for %1 kinds of tablets. Each is kept for 6 h."_s.arg(kept);
    });
    onDisk(u"Items and modifiers"_s, {u"items.json"_s, u"static.json"_s, u"stats.json"_s}, [](int, const QString &age) { return u"Lists of the trade site, %1. Renewed at the start of the app after a day."_s.arg(age); });
    onDisk(u"Leagues"_s, {u"leagues.json"_s}, [&](int, const QString &age) { return u"%1 leagues, %2. Renewed at the start of the app after 1 h."_s.arg(m_data.leagues.size()).arg(age); });
    onDisk(u"Pictures"_s, {u"pictures"_s}, [](int files, const QString &) { return u"%1 pictures of uniques. Kept up to 30 MB, then the oldest go."_s.arg(files); });
    onDisk(u"Windows"_s, {u"qmlcache"_s}, [](int, const QString &) { return u"Prepared by Qt, so that the app starts faster."_s; });
    onDisk(u"Convert hints"_s, {u"alerts.json"_s}, [](int, const QString &) { return u"Which ones you were told, so that they don't repeat."_s; });
    onDisk(u"Last unread screenshot"_s, {u"last-miss.png"_s}, [](int, const QString &age) { return u"From %1, when no rewards were found. Replaced by the next one."_s.arg(age); });

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto fresh = [now](const auto &checks) { return int(std::count_if(checks.begin(), checks.end(), [now](const auto &c) { return now - c.at < kCheckAge; })); };
    inMemory(u"Price histories"_s, m_prices.historiesKept(), u"The last 30 days of a currency. Each is kept for 30 min."_s);
    inMemory(u"Corruption checks"_s, fresh(m_checked), u"Each is kept for 2 h."_s);
    inMemory(u"Unidentified uniques"_s, fresh(m_identified), u"Results of \"Identify it?\". Each is kept for 2 h."_s);

    return {{u"total"_s, QLocale::c().formattedDataSize(total, 1, QLocale::DataSizeSIFormat)},
            {u"groups"_s, QVariantList{QVariantMap{{u"title"_s, u"On disk"_s}, {u"rows"_s, disk}}, QVariantMap{{u"title"_s, u"Until the app closes"_s}, {u"rows"_s, memory}}}}};
}

void App::openCache()
{
    closeAll();
    const QRect g = m_game && m_game->gameFound() ? m_game->geometry() : QGuiApplication::primaryScreen()->geometry();
    placeScale(g);
    const int width = int(440 * m_scale);
    putWindow(u"cache"_s, QRect(g.center().x() - width / 2, g.top() + int(g.height() * 0.15), width, int(g.height() * 0.7)), g);
    m_cacheVisible = true;
    emit changed();
    emit cacheChanged();
    updateWatch();
}

void App::closeCache()
{
    if (!m_cacheVisible) return;
    m_cacheVisible = false;
    emit cacheChanged();
    updateWatch();
}

// ---------------------------------------------------------------- saved strings

QVariantList App::strings() const
{
    QVariantList out;
    for (const SavedString &s : m_strings.all()) out << QVariantMap{{u"name"_s, s.name}, {u"text"_s, s.text}, {u"groups"_s, s.groups}, {u"row"_s, int(out.size())}};
    return out;
}

void App::openStrings()
{
    closeAll();
    const QRect g = m_game && m_game->gameFound() ? m_game->geometry() : QGuiApplication::primaryScreen()->geometry();
    placeScale(g);
    const int width = int(440 * m_scale);
    putWindow(u"strings"_s, QRect(g.center().x() - width / 2, g.top() + int(g.height() * 0.15), width, int(g.height() * 0.7)), g);
    m_stringsVisible = true;
    emit changed();
    emit stringsChanged();
    updateWatch();
}

void App::closeStrings()
{
    if (!m_stringsVisible) return;
    m_stringsVisible = false;
    emit stringsChanged();
    releaseKeyboard();
    updateWatch();
}

void App::showStringGroup(const QString &group)
{
    if (group == config.stringsGroup) return;
    config.stringsGroup = group;
    saveConfig();
    emit stringsEdited();
}

bool App::saveString(int index, const QString &name, const QString &text, const QString &groups)
{
    if (!m_strings.put(index, name, text, groups)) return false;
    emit stringsEdited();
    return true;
}

bool App::removeString(int index)
{
    if (!m_strings.remove(index)) return false;
    emit stringsEdited();
    return true;
}

void App::useString(int index, bool search)
{
    if (index < 0 || index >= m_strings.all().size()) return;
    const QString text = m_strings.all()[index].text;
    closeStrings();
    putIntoGame(text, search);
}

void App::putIntoGame(const QString &text, bool search)
{
    m_waitingCopy = false;
    m_copyTimeout.stop();
    m_copyPoll.stop();
    // It stays in the clipboard, so it can also be pasted by hand.
    QGuiApplication::clipboard()->setText(text);
    pasteWhenReady(search, 25);
}

// The keys must reach the game and nothing else, so wait until it has the focus again.
void App::pasteWhenReady(bool search, int tries)
{
    if (!m_game || !m_game->gameFound() || tries <= 0) { emit notify(u"The game isn't in front. The string is in the clipboard: paste it with Ctrl+V."_s); return; }
    QTimer::singleShot(40, this, [this, search, tries] {
        if (m_game->gameActive()) m_game->paste(search); else pasteWhenReady(search, tries - 1);
    });
}

// ---------------------------------------------------------------- settings panel

void App::openSettings()
{
    closeStrings();
    closeCache();
    const QRect g = m_game && m_game->gameFound() ? m_game->geometry() : QGuiApplication::primaryScreen()->geometry();
    placeScale(g);
    const int width = int(440 * m_scale);
    // Take the price panel's place if there is one, otherwise the middle of the game.
    putWindow(u"settings"_s, QRect(m_priceVisible ? m_price.area.left() : g.center().x() - width / 2, m_priceVisible ? m_price.area.top() : g.top() + int(g.height() * 0.2), width, int(g.height() * 0.78)), g);
    m_settingsNote.clear();
    m_settingsVisible = true;
    emit changed();
    updateWatch();
}

void App::closeSettings()
{
    if (!m_settingsVisible) return;
    m_settingsVisible = false;
    releaseKeyboard();
    emit changed();
    updateWatch();
    if (m_priceVisible && m_rebuild) showItem(QString(m_itemText), false);
    else if (m_priceVisible && m_research && m_itemInfo.value(u"searchable"_s).toBool()) search(false);
    m_rebuild = m_research = false;
}

void App::closeAll()
{
    m_rebuild = m_research = false;
    closeSettings();
    closePanel();
    closeStrings();
    closeChangelog(!m_changelogNews || m_changelogShown.elapsed() > 5000); // switching away at once isn't reading it
    closeCache();
    hideRewards();
}

void App::selectLeague(const QString &league)
{
    if (!m_data.leagues.contains(league)) return;
    // The first entry is the current challenge league; "auto" moves on with it next season.
    config.league = league == m_data.leagues.first() ? u"auto"_s : league;
    saveConfig();
    if (league != m_league) { setLeague(league); m_rebuild = true; }
    emit leaguesChanged();
}

void App::selectCurrency(const QString &currency)
{
    if (!kCurrencies.contains(currency)) return;
    config.currency = currency;
    saveConfig();
    m_prices.setCurrency(currency);
    updateItemPrice();
    updateSurvey();
    updateListings();
    if (m_rewardsVisible) { m_rewards = priceRewards(m_rewardRows); placeRewards(); }
    emit changed();
}

void App::selectListing(const QString &listing)
{
    if (!kListings.contains(listing) || listing == config.listing) return;
    config.listing = listing;
    m_research = true;
    saveConfig();
    emit changed();
}

void App::setSearchRange(double percent)
{
    percent = std::clamp(percent, 0.0, 50.0);
    if (percent == config.range) return;
    config.range = percent;
    m_rebuild = true;
    saveConfig();
    emit changed();
}

QVariantMap App::keys()
{
    QVariantMap out;
    for (const auto &[name, key] : config.hotkeys()) out[name] = GameLink::label(*key);
    return out;
}

QString App::bindHotkeys()
{
    if (!m_game) return {};
    m_game->clearHotkeys();
    QStringList bad;
    for (const auto &[name, key] : config.hotkeys())
        if (!m_game->addHotkey(name, *key)) bad << u'"' + *key + u'"';
    return bad.isEmpty() ? QString() : u"Not usable as a hotkey: %1."_s.arg(bad.join(u", "_s));
}

bool App::setHotkey(const QString &name, int key, int modifiers, int keycode)
{
    // The physical key is what gets grabbed. Qt's idea of it depends on the modifiers (Shift+1 is "!").
    QString text = m_game ? m_game->keyName(keycode) : QString();
    if (!text.isEmpty()) {}
    else if (key == Qt::Key_Tab || key == Qt::Key_Backtab) text = u"Tab"_s;
    else if (key >= Qt::Key_F1 && key <= Qt::Key_F12) text = u"F%1"_s.arg(key - Qt::Key_F1 + 1);
    else if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) text = QChar(key);
    const bool ctrl = modifiers & Qt::ControlModifier, alt = modifiers & Qt::AltModifier, shift = modifiers & Qt::ShiftModifier;
    auto refuse = [this](const QString &why) { m_settingsNote = why; emit changed(); return false; };
    if (text.isEmpty()) return refuse(u"That key can't be used."_s);
    if (modifiers & Qt::MetaModifier) return refuse(u"The Meta key belongs to the desktop. Use Ctrl, Alt or Shift."_s);
    if (!ctrl && !alt && GameLink::isTypingKey(text)) return refuse(u"Add Ctrl or Alt, or you can't type with that key in the game."_s);
    text = (ctrl ? u"Ctrl+"_s : QString()) + (alt ? u"Alt+"_s : QString()) + (shift ? u"Shift+"_s : QString()) + text;
    if (text == "Ctrl+C"_L1 || text == "Ctrl+Alt+C"_L1) return refuse(u"%1 is the game's own copy key."_s.arg(text));
    if (text == "Ctrl+V"_L1 || text == "Ctrl+F"_L1) return refuse(u"%1 is the game's own key, and saved strings need it."_s.arg(text));
    QString *target = nullptr;
    for (const auto &[n, k] : config.hotkeys()) if (n == name) target = k;
    if (!target) return false;
    for (const auto &[n, other] : config.hotkeys())
        if (other != target && !other->compare(text, Qt::CaseInsensitive)) return refuse(u"%1 is already used for something else here."_s.arg(GameLink::label(text)));
    *target = text;
    saveConfig();
    m_settingsNote = bindHotkeys();
    if (m_game && m_game->takenHotkeys().contains(text)) m_settingsNote = u"%1 is taken by another program and won't reach this one."_s.arg(GameLink::label(text));
    else if (m_settingsNote.isEmpty() && !ctrl && !alt && !shift) m_settingsNote = u"The game itself no longer gets %1."_s.arg(GameLink::label(text));
    emit changed();
    emit leaguesChanged(); // the tray tooltip lists the keys
    return true;
}

void App::wantKeyboard(QObject *window)
{
    auto *w = qobject_cast<QQuickWindow *>(window);
    if (!w || !m_game) return;
    m_keyboard = true;
    m_game->focusWindow(w->winId());
}

void App::releaseKeyboard()
{
    if (m_keyboard && m_game) m_game->focusGame();
    m_keyboard = false;
}

// ---------------------------------------------------------------- expedition

QVector<RewardRow> App::readPanel(const QImage &image, int uiHeight)
{
    if (!m_reader) m_reader = std::make_unique<RunePanelReader>();
    return m_reader->read(image, uiHeight, m_names);
}

App::RewardPrice App::rewardPrice(const RewardRow &row, QVector<QPair<QString, int>> *missing) const
{
    if (row.name.isEmpty()) return {};
    if (const Price *p = m_prices.find(row.name)) return {p->div};
    const int colon = int(row.name.indexOf(": "_L1));
    if (colon < 0) return {};
    const QString gem = row.name.mid(colon + 2);
    if (const Price *p = m_prices.find(gem)) return {p->div};
    // "Skill: X" doesn't say which level you get. Level 20 is the most it can be worth.
    const bool support = row.name.startsWith("Support"_L1), upTo = !support && !row.level;
    const int level = support ? 0 : row.level ? row.level : 20;
    const auto known = m_api.gemPrice(gem, level);
    if (!known.known && missing) missing->append({gem, level});
    return {known.div, upTo, !known.known};
}

QVariantList App::priceRewards(const QVector<RewardRow> &rows) const
{
    QVariantList out;
    double best = 0;
    QVector<RewardPrice> prices;
    for (const RewardRow &r : rows) {
        prices << rewardPrice(r);
        if (!prices.last().upTo) best = std::max(best, prices.last().div * (r.qtyClear ? r.qty : 1)); // unreadable: at least one
    }
    for (int i = 0; i < rows.size(); ++i) {
        const RewardRow &r = rows[i];
        if (r.name.isEmpty()) continue; // not a reward line, or not readable: say nothing rather than guess
        const RewardPrice &p = prices[i];
        const double total = p.div * (r.qtyClear ? r.qty : 1);
        QVariantMap m{{u"name"_s, r.name}, {u"qty"_s, r.qty}, {u"y"_s, r.rect.center().y()}, {u"best"_s, !p.upTo && total > 0 && total >= best * 0.999},
                      {u"share"_s, best > 0 && !p.upTo ? total / best : 0}, {u"price"_s, QString()}, {u"each"_s, QString()}, {u"pending"_s, p.pending},
                      {u"note"_s, r.name.startsWith("Uncut "_L1) && p.div <= 0 ? u"depends on level"_s : u"no price"_s}};
        if (p.div > 0) {
            m[u"price"_s] = p.upTo ? u"under "_s + m_prices.format(p.div) : r.qtyClear ? m_prices.format(total) : m_prices.format(p.div) + u" each"_s;
            if (r.qtyClear && r.qty > 1) m[u"each"_s] = m_prices.format(p.div) + u" each"_s;
        }
        if (r.essence) m[u"best"_s] = m_prices.exaltedPerDiv() > 0 && p.div * m_prices.exaltedPerDiv() >= 5; // you get all of them: mark what is worth opening it for
        out << m;
    }
    double sum = 0;
    int priced = 0;
    for (int i = 0; i < rows.size(); ++i) if (rows[i].essence && prices[i].div > 0) { sum += prices[i].div; ++priced; }
    if (priced > 1) { auto m = out.last().toMap(); m[u"each"_s] = u"all: "_s + m_prices.format(sum); out.last() = m; }
    return out;
}

void App::scanRewards(Scan why)
{
    const bool rescan = why != Scan::Hotkey;
    if (m_scanning && why == Scan::Refresh) { m_rescan.start(60); return; }
    if (m_scanning || !m_game || !m_game->gameFound()) return;
    if (!m_reader || !m_reader->isReady()) { if (!rescan) emit notify(u"OCR is not ready yet."_s); return; }
    m_scanning = true;
    const QRect game = m_game->geometry();
    std::thread([this, game, rescan, why] {
        QString error;
        QElapsedTimer t;
        t.start();
        QImage image = captureKWin(&error);
        const qint64 captured = t.elapsed();
        QMetaObject::invokeMethod(this, [this, image, error, game, rescan, why, captured]() mutable {
            if (rescan && !m_rewardsVisible) { m_scanning = false; return; } // dismissed meanwhile
            if (image.isNull()) image = m_game->grabWindow();
            if (looksBlank(image)) image = captureGrim(game);
            if (looksBlank(image)) {
                m_scanning = false;
                if (rescan) { hideRewards(); return; }
                emit notify(u"Can't capture the game window. "_s + error);
                return;
            }
            if (why == Scan::Watch && !areasChanged(m_rewardImage, image, m_rewardRects)) { m_scanning = false; return; }
            std::thread([this, image, game, rescan, captured, names = m_names] {
                QElapsedTimer t;
                t.start();
                const auto rows = m_reader->read(image, image.height(), names);
                const qint64 took = t.elapsed();
                QMetaObject::invokeMethod(this, [this, rows, image, game, rescan, captured, took] {
                    m_scanning = false;
                    qInfo("expedition: capture %lld ms, ocr %lld ms, %lld rows", captured, took, qlonglong(rows.size()));
                    if (rescan && !m_rewardsVisible) return; // dismissed meanwhile
                    showRewards(rows, image, game);
                });
            }).detach();
        });
    }).detach();
}

void App::showRewards(const QVector<RewardRow> &rows, const QImage &image, const QRect &game)
{
    m_rewards = priceRewards(rows);
    if (m_rewards.isEmpty()) {
        const bool was = m_rewardsVisible;
        hideRewards();
        if (!was) {
            // Kept so that a miss can be looked into; the next one replaces it.
            const QString file = cacheDir() + u"/last-miss.png"_s;
            std::thread([image, file] { image.save(file); }).detach();
            qInfo("nothing recognised, screenshot kept in %s", qPrintable(file));
            emit notify(u"No expedition rewards or essences found on screen."_s);
        }
        return;
    }
    m_rewardScale = double(game.height()) / image.height();
    const double k = m_rewardScale;
    m_rewardRows = rows;
    placeScale(game);
    const int right = game.left() + int(rows.first().panelRight * k);
    m_rewardArea = QRect(right + int(game.height() * 0.022), game.top(), int(300 * m_scale), game.height());
    if (m_rewardArea.right() > game.right()) m_rewardArea.moveRight(game.right());
    placeRewards();
    if (m_prices.size()) { // listings are in many currencies, so the rates have to be there first
        QVector<QPair<QString, int>> missing;
        for (const RewardRow &r : rows) rewardPrice(r, &missing);
        m_api.requestGems(missing);
    }
    m_rewardNote = m_prices.size() ? QString() : u"Prices are still loading…"_s;
    m_rewardsVisible = true;
    m_rewardImage = image;
    m_rewardRects.clear();
    for (const RewardRow &r : rows) if (!r.name.isEmpty()) m_rewardRects << r.rect;
    m_watch.start();
    emit rewardsChanged();
    emit changed();
    updateWatch();
}

void App::placeRewards()
{
    for (QVariant &v : m_rewards) { auto m = v.toMap(); m[u"y"_s] = int(m[u"y"_s].toInt() * m_rewardScale); v = m; }
    emit rewardsChanged();
}

void App::hideRewards()
{
    if (!m_rewardsVisible) return;
    m_rewardsVisible = false;
    m_rescan.stop();
    m_watch.stop();
    m_api.requestGems({});
    m_rewardImage = {};
    emit rewardsChanged();
    updateWatch();
}
