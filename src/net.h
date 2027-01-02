#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include "trend.h"
#include <QSet>
#include <QNetworkAccessManager>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <functional>

QNetworkRequest apiRequest(const QUrl &url);
QString cacheDir();

// Follows the X-Rate-Limit-* headers the trade site sends, so we never get the IP blocked.
class RateLimiter {
public:
    // How long until another request is allowed, using at most `share` of the budget. Anything below 1 is background work:
    // of the long windows, which take minutes to recover, it leaves half to the price checks.
    qint64 waitMs(double share = 1) const;
    void sent();
    void update(const QNetworkReply *reply);
    qint64 blockedUntil() const { return m_blockedUntil; }
    void block(qint64 until) { m_blockedUntil = std::max(m_blockedUntil, until); }
    // What is used of each limit right now, shortest window first. Empty until the site has told its limits.
    struct Usage { QString who; int used = 0, max = 0, window = 0; qint64 freeMs = 0; }; // who: Ip or Account; freeMs: until there is one more
    QVector<Usage> usage() const;
    QJsonObject toJson() const;                  // to go on with after a restart; empty as long as nothing is known
    void restore(const QJsonObject &o);
private:
    struct Rule { int max; int window; QString who = {}; };
    bool m_known = false;
    QVector<Rule> m_rules{{1, 5}};
    QVector<qint64> m_hits;                   // msecs since epoch
    qint64 m_blockedUntil = 0;
};

// Static data published by the trade site: leagues, items, stats. Cached for a day.
class TradeData : public QObject {
    Q_OBJECT
public:
    explicit TradeData(QNetworkAccessManager *nam, QObject *parent = nullptr) : QObject(parent), m_nam(nam) {}
    void load();
    QStringList leagues;
    QByteArray items, statics, stats;
signals:
    void changed();
    void failed(const QString &what);
private:
    void apply();
    void refresh(const QString &name);
    QNetworkAccessManager *m_nam;
    int m_pending = 0;
};

struct Price { double div = 0; double change = 0; int listings = 0; };

// poe.ninja prices for one league, kept in memory so lookups are instant.
class PriceDb : public QObject {
    Q_OBJECT
public:
    explicit PriceDb(QNetworkAccessManager *nam, QObject *parent = nullptr);
    void setLeague(const QString &league);
    void refreshIfStale();
    const Price *find(const QString &name) const;
    const Price *findUnique(const QString &name, const QString &base) const;
    QStringList uniquesOn(const QString &base) const;    // those with a price
    QString pictureOf(const QString &name, const QString &base) const; // a link; empty if unknown
    double currencyInDiv(const QString &tradeTag) const; // 0 if unknown
    double exaltedPerDiv() const { return m_exalted; }
    int size() const { return int(m_prices.size()); }
    int items() const;                                   // as size(), but a unique counts once
    int historiesKept() const;                           // those that won't be fetched again yet
    qint64 updatedAt() const { return m_updated; }
    void setCurrency(const QString &c) { m_currency = c; } // "auto", "ex", "chaos" or "div"
    QString format(double div) const;                    // "1.4 div" / "23 ex"; auto picks by size
    static QString number(double v);
    void loadFile(const QByteArray &json, const QString &type); // also used by tests
    // Daily prices of one item: fetched on demand, kept for half an hour.
    bool hasHistory(const QString &name) const { return m_details.contains(name); }
    const History *history(const QString &name) const;
    bool historyLoading(const QString &name) const { return m_historyBusy.contains(name); }
    void loadHistory(const QString &name);
    static History parseHistory(const QByteArray &json);
signals:
    void updated();
    void historyChanged(const QString &name); // arrived, or failed
private:
    void next();
    void save() const;
    bool restore();
    QNetworkAccessManager *m_nam;
    QString m_league;
    QHash<QString, Price> m_prices;
    QHash<QString, double> m_tags;
    QHash<QString, QString> m_pictures;           // of uniques, by name and by name|base
    QHash<QString, QString> m_details;            // name -> "type/id" on poe.ninja
    struct Stored { History data; qint64 at = 0; };
    QHash<QString, Stored> m_history;
    QSet<QString> m_historyBusy;
    double m_exalted = 0;
    QString m_currency = QStringLiteral("auto");
    qint64 m_updated = 0, m_lastTry = 0;
    QStringList m_queue;
    bool m_anyFailed = false;
    int m_generation = 0;
};

class TradeApi : public QObject {
    Q_OBJECT
public:
    TradeApi(QNetworkAccessManager *nam, const PriceDb *prices, QObject *parent = nullptr);
    void setLeague(const QString &league) { m_league = league; }
    void setSession(const QByteArray &session) { m_session = session; } // signed in; empty: as anyone
    void warmUp();
    void search(const QJsonObject &query);
    void cancel() { ++m_generation; m_queryId.clear(); }
    bool knows(const QJsonObject &query) const;  // search() answers it without asking the site
    int searchesKept() const;                    // those that are answered without asking again
    int quotesKept() const;                      // of all leagues
    QString browserUrl() const;
    const RateLimiter &searchLimit() const { return m_searchLimit; }
    const RateLimiter &fetchLimit() const { return m_fetchLimit; }

    // Prices looked up in the background, a few at a time: gems, which poe.ninja doesn't list, and pairs of jewel
    // modifiers. They use only part of the rate limit, so that a price check doesn't have to wait for them.
    struct Quote { bool known = false; double div = 0; int total = 0; }; // known with 0 div: nobody sells one
    struct Wanted { QString key; QJsonObject query; };
    Quote quote(const QString &key) const;
    void requestQuotes(const QString &kind, const QVector<Wanted> &wanted, double share); // replaces what is still queued of this kind
    // Gems; level 0 means any.
    Quote gemPrice(const QString &name, int level) const { return quote(gemKey(name, level)); }
    void requestGems(const QVector<QPair<QString, int>> &gems);

    // The cheapest listings of a search with what corrupting added and how they rolled, for CorruptionCheck and
    // IdentifyCheck. One at a time.
    struct SeenMod { QString id, text; QVector<std::pair<double, double>> ranges; bool decimal = false; }; // as on the trade site
    struct Seen { QString seller; double div = 0; QStringList enchants; QVector<SeenMod> mods = {}; bool veiled = false; };
    using SeenHandler = std::function<void(const QVector<Seen> &listings, int total, const QString &error)>;
    void look(const QJsonObject &query, int pages, double share, SeenHandler done);
    static void readMods(const QJsonObject &item, Seen *to);
    void cancelLook() { ++m_lookGeneration; }
signals:
    void lookWaiting(int seconds);               // for the rate limit; 0: going on
    void quoted();
    void quoteFailed(const QString &message);
    void started();
    void waiting(int seconds);
    void results(const QVariantList &listings, int total, bool complete);
    void failed(const QString &message);
    void sessionRefused();
    void limitsChanged();
private:
    QNetworkRequest request(const QUrl &url) const;
    QByteArray m_session;
    struct Cached { QString id; QStringList ids; int total = 0; QVariantList listings; bool complete = false; qint64 at = 0; int fetched = 0; };
    void loadSearches();
    void saveSearches() const;
    void blocked(RateLimiter &limiter, const QNetworkReply *reply); // after every answer
    void send(RateLimiter &limiter, int generation, std::function<void()> fn);
    void doSearch(const QByteArray &body, int generation);
    void fetch(const QByteArray &body, int offset, int generation);
    QVariantMap toListing(const QJsonObject &result) const;
    struct Stored { double div; int total; qint64 at; };
    struct Queued { QString kind; Wanted wanted; double share; };
    static QString gemKey(const QString &name, int level) { return name + u'|' + QString::number(level); }
    void later(RateLimiter &limiter, double share, int look, std::function<void()> fn);
    void lookFetch(const QStringList &ids, const QString &query, int total, QVector<Seen> seen, double share, int look, SeenHandler done);
    void nextQuote();
    void finishQuote(const QString &key, double div, int total);
    void loadQuotes();
    void saveQuotes() const;
    QHash<QString, Stored> m_quotes;              // "league|key"
    QVector<Queued> m_queue;
    bool m_quoteBusy = false;
    QNetworkAccessManager *m_nam;
    const PriceDb *m_prices;
    QString m_league, m_queryId;
    RateLimiter m_searchLimit, m_fetchLimit;
    int m_lookGeneration = 0;
    QHash<QByteArray, Cached> m_cache;
    int m_generation = 0;
};
