#pragma once
#include "account.h"
#include "changelog.h"
#include "corruption.h"
#include "identify.h"
#include "gamelink.h"
#include "net.h"
#include "query.h"
#include "runepanel.h"
#include "savedstrings.h"
#include "tabletcheck.h"
#include "updater.h"
#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QPointF>
#include <QRect>
#include <memory>

// Where one of the windows is.
struct Place {
    QRect area;                  // its position and the most room it may take
    int height = 0;              // what it takes
    QPoint wanted, automatic;    // before it is kept inside the game; where it goes unless it was moved
    bool has(QPoint p) const { return QRect(area.topLeft(), QSize(area.width(), height)).contains(p); }
};

struct Config {
    QString league = QStringLiteral("auto");
    QString priceKey = QStringLiteral("Ctrl+D"), expeditionKey = QStringLiteral("Ctrl+E"), settingsKey = QStringLiteral("Ctrl+Shift+D"), stringsKey = QStringLiteral("Ctrl+Shift+F");
    QString currency = QStringLiteral("auto");   // auto, ex, chaos, div
    QString listing = QStringLiteral("securable");
    QString windowTitle = QStringLiteral("Path of Exile 2");
    bool autoUpdate = true;
    QString stringsGroup;                        // the group of saved strings that was open last; empty for all
    QHash<QString, QPointF> places;              // windows that were moved: 0 to 1, as a share of the game's size
    QString seenVersion;                         // whose changelog was shown
    double range = 10;
    bool autoSearch = true;                      // ask the trade site without a click
    bool showLimits = false;                     // the details of the rate limit in the price panel
    bool alerts = true;                          // tell when converting currency looks worthwhile
    QVector<QPair<QString, QString *>> hotkeys() { return {{QStringLiteral("price"), &priceKey}, {QStringLiteral("expedition"), &expeditionKey}, {QStringLiteral("strings"), &stringsKey}, {QStringLiteral("settings"), &settingsKey}}; }
    static QString path();
    void load();
    void save() const;
};

class FilterModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles { LabelRole = Qt::UserRole + 1, TagRole, EnabledRole, HasValueRole, BoundRole, IsMinRole, GoodnessRole, TiersRole, PartsRole, PartRole, OpenRole, HiddenRole, KindRole, ChipRole };
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex & = {}) const override { return int(filters.size()); }
    QVariant data(const QModelIndex &i, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void only(const QVector<int> &rows);          // tick these modifiers and no others
    void reset(const QVector<Filter> &f) { beginResetModel(); filters = f; m_before.clear(); m_untyped.clear(); endResetModel(); }
    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void setBound(int row, const QString &text);
    // While a number is being typed: it counts at once, but its text is left alone, as "1." is on its way to "1.5".
    Q_INVOKABLE void startTyping() { m_untyped = filters; }
    Q_INVOKABLE void type(int row, const QString &text);
    Q_INVOKABLE void undoTyping();
    Q_INVOKABLE void nudge(int row, int steps);
    Q_INVOKABLE void unfold(int row);             // show or hide what a total consists of
    QVector<Filter> filters;
private:
    void enable(int row, bool on, const QList<int> &roles = {});
    QVector<Filter> m_untyped;                    // as it was before
    void searchBase(bool on);                     // the base, item level and good modifiers only, or back to what was ticked before
    QVector<bool> m_before;                       // empty unless searching for the base
signals:
    void edited();
};

class App : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool priceVisible READ priceVisible NOTIFY changed)
    Q_PROPERTY(QRect panel READ panel NOTIFY placesChanged)
    Q_PROPERTY(double uiScale READ uiScale NOTIFY changed)
    Q_PROPERTY(QVariantMap item READ item NOTIFY changed)
    Q_PROPERTY(QVariantList uniqueChoices READ uniqueChoices NOTIFY changed)
    Q_PROPERTY(QAbstractItemModel *filters READ filters CONSTANT)
    Q_PROPERTY(QVariantList listings READ listings NOTIFY resultsChanged)
    Q_PROPERTY(QString status READ status NOTIFY resultsChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY resultsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY resultsChanged)
    Q_PROPERTY(bool toSearch READ toSearch NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap limits READ limits NOTIFY limitsChanged)
    Q_PROPERTY(bool showLimits READ showLimits NOTIFY changed)
    Q_PROPERTY(bool canOpen READ canOpen NOTIFY resultsChanged)
    Q_PROPERTY(QVariantMap survey READ survey NOTIFY surveyChanged)
    Q_PROPERTY(QString league READ league NOTIFY changed)
    Q_PROPERTY(QString listingType READ listingType NOTIFY changed)
    Q_PROPERTY(bool settingsVisible READ settingsVisible NOTIFY changed)
    Q_PROPERTY(QRect settingsArea READ settingsArea NOTIFY placesChanged)
    Q_PROPERTY(QStringList leagues READ leagues NOTIFY leaguesChanged)
    Q_PROPERTY(QString currency READ currency NOTIFY changed)
    Q_PROPERTY(double searchRange READ searchRange NOTIFY changed)
    Q_PROPERTY(bool autoSearch READ autoSearch NOTIFY changed)
    Q_PROPERTY(QVariantMap account READ account NOTIFY changed)
    Q_PROPERTY(bool alerts READ alerts NOTIFY changed)
    Q_PROPERTY(QVariantMap keys READ keys NOTIFY changed)
    Q_PROPERTY(QString settingsNote READ settingsNote NOTIFY changed)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool canUpdate READ canUpdate CONSTANT)
    Q_PROPERTY(bool autoUpdate READ autoUpdate NOTIFY changed)
    Q_PROPERTY(QString updateNote READ updateNote NOTIFY changed)
    Q_PROPERTY(QVariantList changelog READ changelog CONSTANT)
    Q_PROPERTY(bool changelogVisible READ changelogVisible NOTIFY changelogChanged)
    Q_PROPERTY(QRect changelogArea READ changelogArea NOTIFY placesChanged)
    Q_PROPERTY(int newEntries READ newEntries NOTIFY changelogChanged)
    Q_PROPERTY(bool cacheVisible READ cacheVisible NOTIFY cacheChanged)
    Q_PROPERTY(QRect cacheArea READ cacheArea NOTIFY placesChanged)
    Q_PROPERTY(QVariantMap cache READ cache NOTIFY cacheChanged)
    Q_PROPERTY(bool stringsVisible READ stringsVisible NOTIFY stringsChanged)
    Q_PROPERTY(QRect stringsArea READ stringsArea NOTIFY placesChanged)
    Q_PROPERTY(QVariantList strings READ strings NOTIFY stringsEdited)
    Q_PROPERTY(QStringList stringGroups READ stringGroups NOTIFY stringsEdited)
    Q_PROPERTY(QString stringGroup READ stringGroup NOTIFY stringsEdited)
    Q_PROPERTY(bool welcomeVisible READ welcomeVisible NOTIFY welcomeChanged)
    Q_PROPERTY(QRect gameArea READ gameArea NOTIFY welcomeChanged)
    Q_PROPERTY(bool rewardsVisible READ rewardsVisible NOTIFY rewardsChanged)
    Q_PROPERTY(QRect rewardArea READ rewardArea NOTIFY rewardsChanged)
    Q_PROPERTY(QVariantList rewards READ rewards NOTIFY rewardsChanged)
    Q_PROPERTY(QString rewardNote READ rewardNote NOTIFY rewardsChanged)
public:
    explicit App(QObject *parent = nullptr);
    ~App() override;
    Config config;
    bool start(QString *error);

    bool priceVisible() const { return m_priceVisible; }
    QRect panel() const { return m_price.area; }
    double uiScale() const { return m_scale; }
    QVariantMap item() const { return m_itemInfo; }
    // What an unidentified unique can be, dearest first. Empty if there is nothing to choose.
    QVariantList uniqueChoices() const;
    Q_INVOKABLE void chooseUnique(const QString &name);
    QAbstractItemModel *filters() { return &m_filters; }
    QVariantList listings() const { return m_listings; }
    QString status() const { return m_status; }
    QString summary() const { return m_summary; }
    bool busy() const { return m_busy; }
    bool toSearch() const { return m_toSearch; } // the search waits for a click
    Q_INVOKABLE void searchNow();
    // { text, low, groups: [{ title, rows: [{ span, used, max, full, next }] }] }, as it is right now
    QVariantMap limits() const;
    bool showLimits() const { return config.showLimits; }
    Q_INVOKABLE void setShowLimits(bool on);
    bool canOpen() const { return !m_api.browserUrl().isEmpty(); }
    QVariantMap survey() const { return m_survey; }
    QString league() const { return m_league; }
    QString listingType() const { return config.listing; }
    bool welcomeVisible() const { return m_welcome.isActive(); }
    QRect gameArea() const { return m_gameArea; }
    bool rewardsVisible() const { return m_rewardsVisible; }
    QRect rewardArea() const { return m_rewardArea; }
    QVariantList rewards() const { return m_rewards; }
    QString rewardNote() const { return m_rewardNote; }
    QStringList leagues() const { return m_data.leagues; }
    void setLeague(const QString &league);

    bool settingsVisible() const { return m_settingsVisible; }
    QRect settingsArea() const { return m_settings.area; }
    QString currency() const { return config.currency; }
    double searchRange() const { return config.range; }
    bool autoSearch() const { return config.autoSearch; }
    QVariantMap account() const;                 // { signedIn, signingIn, name, note }
    Q_INVOKABLE void signIn();
    Q_INVOKABLE void showSignIn();               // its window to the front, as soon as there is one
    Q_INVOKABLE void cancelSignIn() { m_account.cancel(); }
    Q_INVOKABLE void signOut() { m_account.signOut(); }
    bool alerts() const { return config.alerts; }
    QVariantMap keys();
    QString settingsNote() const { return m_settingsNote; }
    Q_INVOKABLE void openSettings();
    Q_INVOKABLE void closeSettings();            // back to the price check, if there was one
    Q_INVOKABLE void selectLeague(const QString &league);
    Q_INVOKABLE void selectCurrency(const QString &currency);
    Q_INVOKABLE void selectListing(const QString &listing);
    Q_INVOKABLE void setSearchRange(double percent);
    Q_INVOKABLE void setAutoSearch(bool on);
    Q_INVOKABLE void setAlerts(bool on);
    Q_INVOKABLE bool setHotkey(const QString &name, int key, int modifiers, int keycode = 0);

    QString version() const { return m_changelog.value(0).toMap().value(QStringLiteral("version")).toString(); }
    bool canUpdate() const { return m_updater.canUpdate(); }
    bool autoUpdate() const { return config.autoUpdate; }
    QString updateNote() const { return m_updater.note(); }
    QString appFile() const { return m_updater.file(); }
    Q_INVOKABLE void setAutoUpdate(bool on);
    QVariantList changelog() const { return m_changelog; }
    bool changelogVisible() const { return m_changelogVisible; }
    QRect changelogArea() const { return m_news.area; }
    int newEntries() const { return m_newEntries; } // how many at the top came since the last version that ran
    bool hasNews() const { return config.seenVersion != version(); }
    Q_INVOKABLE void openChangelog();
    Q_INVOKABLE void closeChangelog(bool read = true);

    bool cacheVisible() const { return m_cacheVisible; }
    QRect cacheArea() const { return m_kept.area; }
    // { total, groups: [{ title, rows: [{ name, size, detail }] }] }, as it is right now
    QVariantMap cache() const;
    Q_INVOKABLE void openCache();
    Q_INVOKABLE void closeCache();

    bool stringsVisible() const { return m_stringsVisible; }
    QRect stringsArea() const { return m_saved.area; }
    QVariantList strings() const;
    QStringList stringGroups() const { return m_strings.groups(); }
    QString stringGroup() const { return stringGroups().contains(config.stringsGroup) ? config.stringsGroup : QString(); }
    Q_INVOKABLE void showStringGroup(const QString &group);
    Q_INVOKABLE void openStrings();
    Q_INVOKABLE void closeStrings();
    Q_INVOKABLE void setStringsEditing(bool on) { m_stringsEditing = on; }
    Q_INVOKABLE bool saveString(int index, const QString &name, const QString &text, const QString &groups); // -1: a new one
    Q_INVOKABLE bool removeString(int index);
    Q_INVOKABLE void useString(int index, bool search); // into the game's search, or the field that has the cursor

    Q_INVOKABLE void closePanel();
    Q_INVOKABLE void openInBrowser();
    Q_INVOKABLE void cycleListing();
    Q_INVOKABLE void cycleHistoryUnit();
    // Prices of what matters on this kind of item: every two modifiers of a jewel, every corruption of a unique.
    Q_INVOKABLE void runSurvey();
    Q_INVOKABLE void showSurveyRow(int index);   // search for one of them, at this item's rolls
    Q_INVOKABLE void wantKeyboard(QObject *window);
    Q_INVOKABLE void releaseKeyboard();
    // The windows by name: price, settings, strings, changelog, cache.
    Q_INVOKABLE void setWindowHeight(const QString &name, int h);
    Q_INVOKABLE void grabWindow(const QString &name);    // the title was pressed
    void dragWindow();                                   // the mouse moved since
    Q_INVOKABLE void dropWindow();
    Q_INVOKABLE void resetWindow(const QString &name);   // back to where it goes by itself
    void moveWindow(const QString &name, QPoint topLeft);

    // Entry points shared by the hotkeys and the command line.
    void showItem(const QString &text, bool place = true);
    QVector<RewardRow> readPanel(const QImage &image, int uiHeight);
    QVariantList priceRewards(const QVector<RewardRow> &rows) const;
    void loadDatabases();
    const StatDb &statDb() const { return m_stats; }
    const ItemCatalog &catalog() const { return m_catalog; }
    PriceDb &prices() { return m_prices; }
    TradeData &tradeData() { return m_data; }
    TradeApi &api() { return m_api; }
    QNetworkAccessManager *network() { return &m_nam; }

signals:
    void changed();
    void resultsChanged();
    void surveyChanged();
    void limitsChanged();                        // also emitted by the price panel, as they recover by themselves
    void rewardsChanged();
    void welcomeChanged();
    void stringsChanged();
    void placesChanged();
    void changelogChanged();
    void cacheChanged();                         // also emitted by its window now and then, to keep the ages right
    void restartWanted();                        // an update is in place and nobody is using the app
    void stringsEdited();
    void leaguesChanged();
    void notify(const QString &text);
private:
    void onHotkey(const QString &name);
    void onClipboard();
    void search(bool asked);                     // not asked for: only if that is wanted, or if the answer is known
    void closeAll();
    void saveConfig();
    void updateItemPrice();
    void updateHistory();
    void checkAlerts();
    void findPairs();
    void updatePairs();
    void loadCheck();                            // what is known about corruptions at the ticked rolls
    void stepCorruptions();
    void updateCorruptions();
    bool canIdentify() const;
    void stepIdentify();
    void updateIdentify();
    bool isTablet() const { return TabletCheck::applies(m_spec.item); }
    void stepTablet();
    void updateTablet();
    void loadTablets();
    void saveTablets() const;
    void updateSurvey() { if (canIdentify()) updateIdentify(); else if (isTablet()) updateTablet(); else if (m_corruptions.isEmpty()) updatePairs(); else updateCorruptions(); }
    void updateListings();
    void placeScale(const QRect &game);
    Place *place(const QString &name);
    void putWindow(const QString &name, const QRect &automatic, const QRect &game);
    void keepInside(Place &p);
    void putIntoGame(const QString &text, bool search);
    void pasteWhenReady(bool search, int tries);
    QString bindHotkeys();                       // returns a problem to show, or nothing
    const Price *priceOf(const Item &item) const;
    enum class Scan { Hotkey, Refresh, Watch };
    void scanRewards(Scan why);
    void showRewards(const QVector<RewardRow> &rows, const QImage &image, const QRect &game);
    void hideRewards();
    void placeRewards();
    struct RewardPrice { double div = 0; bool upTo = false, pending = false; };
    RewardPrice rewardPrice(const RewardRow &row, QVector<QPair<QString, int>> *missing = nullptr) const;
    void setStatus(const QString &s, bool busy);
    void updateWatch();
    void welcome();                              // the keys, shown once when the game is in front
    void endWelcome(bool seen);
    void applyData();

    QNetworkAccessManager m_nam;
    TradeData m_data;
    PriceDb m_prices;
    TradeApi m_api;
    Account m_account{&m_nam};
    StatDb m_stats;
    ItemCatalog m_catalog;
    NameMatcher m_names;
    std::unique_ptr<RunePanelReader> m_reader;
    std::unique_ptr<GameLink> m_game;
    FilterModel m_filters;
    SearchSpec m_spec;
    QVector<ModPair> m_modPairs;
    QVariantMap m_survey;
    QString m_pairError;
    bool m_pairsWanted = false;
    QVector<Corruption> m_corruptions;
    struct CheckedUnique { CorruptionCheck check; qint64 at = 0; };
    QHash<QString, CheckedUnique> m_checked;     // finished ones, for two hours
    CorruptionCheck m_check;
    struct Identified { IdentifyCheck check; qint64 at = 0; };
    QHash<QString, Identified> m_identified;     // as well
    IdentifyCheck m_identify;
    struct CheckedTablet { TabletCheck check; qint64 at = 0; };
    QHash<QString, CheckedTablet> m_tablets;     // also unfinished ones, to go on with; finished ones are kept on disk
    TabletCheck m_tablet;
    QString m_checkKey, m_checkError;
    bool m_checkStarted = false;
    int m_checkWait = 0;                         // seconds, for the rate limit
    int m_shownCorruption = -1;                  // the one that is being searched for
    QTimer m_copyTimeout, m_debounce, m_rescan, m_watch, m_copyPoll, m_market, m_welcome, m_signInWindow;
    QElapsedTimer m_clock;
    QString m_league, m_status, m_summary, m_rewardNote;
    QString m_itemText, m_settingsNote, m_historyUnit;
    Place m_price, m_settings, m_saved, m_news, m_kept;
    QRect m_bounds;                              // the game, when a window was last placed
    QString m_dragged;
    QPoint m_dragFrom, m_dragOffset;
    bool m_dragMoved = false;
    QTimer m_drag;                               // follows the mouse: not every move of a fast one is reported
    QRect m_gameArea;
    bool m_welcomed = false;
    QVariantList m_changelog = Changelog::bundled();
    Updater m_updater{&m_nam, version()};
    QTimer m_restart;
    int m_newEntries = 0;
    bool m_changelogVisible = false, m_changelogNews = false; // it opened by itself
    QElapsedTimer m_changelogShown;
    SavedStrings m_strings;
    bool m_stringsVisible = false, m_stringsEditing = false;
    bool m_cacheVisible = false;
    bool m_settingsVisible = false, m_rebuild = false, m_research = false;
    QVariantMap m_itemInfo;
    QStringList m_uniques;                       // an unidentified unique is one of these
    QString m_chosenUnique;
    QVariantList m_listings, m_rewards;
    QRect m_rewardArea;
    QImage m_rewardImage;           // what the labels were read from, to notice when it changes
    QVector<QRect> m_rewardRects;
    QVector<RewardRow> m_rewardRows;
    double m_rewardScale = 1;
    double m_scale = 1;
    bool m_priceVisible = false, m_rewardsVisible = false, m_busy = false, m_toSearch = false, m_waitingCopy = false, m_scanning = false, m_keyboard = false;
};
