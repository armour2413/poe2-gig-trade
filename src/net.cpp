#include "net.h"
#include "account.h"
#include <QRegularExpression>
#include <QTimer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrlQuery>
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

static qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

QNetworkRequest apiRequest(const QUrl &url)
{
    QNetworkRequest r(url);
    r.setHeader(QNetworkRequest::UserAgentHeader, u"poe2-price-overlay/0.1"_s);
    r.setRawHeader("Accept", "application/json");
    r.setTransferTimeout(10000);
    return r;
}

QString cacheDir()
{
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/poe2-gig-trade"_s;
    QDir().mkpath(d);
    return d;
}

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static void writeFile(const QString &path, const QByteArray &data)
{
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) { f.write(data); f.commit(); }
}

static QString errorText(QNetworkReply *r)
{
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 0) return u"Can't reach %1"_s.arg(r->url().host());
    if (status == 429) return u"Rate limited by the trade site"_s;
    if (status == 503) return u"Trade site is down for maintenance"_s;
    const QString msg = QJsonDocument::fromJson(r->readAll()).object()["error"].toObject()["message"].toString();
    return msg.isEmpty() ? u"%1 answered with HTTP %2"_s.arg(r->url().host()).arg(status) : msg;
}

// ================================================================ RateLimiter

qint64 RateLimiter::waitMs(double share) const
{
    const qint64 t = now();
    qint64 until = m_blockedUntil;
    for (const Rule &r : m_rules) {
        QVector<qint64> in;
        for (qint64 h : m_hits) if (h > t - r.window * 1000LL) in << h;
        const int max = std::max(1, int(r.max * (share < 1 && r.window > 60 ? std::min(share, 0.5) : share)));
        if (in.size() >= max) until = std::max(until, in[in.size() - max] + r.window * 1000LL + 250);
    }
    return std::max<qint64>(0, until - t);
}

void RateLimiter::sent()
{
    m_hits << now();
    int longest = 0;
    for (const Rule &r : m_rules) longest = std::max(longest, r.window);
    const qint64 oldest = now() - longest * 1000LL;
    m_hits.erase(std::remove_if(m_hits.begin(), m_hits.end(), [&](qint64 h) { return h < oldest; }), m_hits.end());
}

void RateLimiter::update(const QNetworkReply *reply)
{
    const qint64 t = now();
    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429)
        m_blockedUntil = t + std::max(5, reply->rawHeader("Retry-After").toInt()) * 1000LL;
    const QByteArray names = reply->rawHeader("X-Rate-Limit-Rules");
    if (names.isEmpty()) return;
    QVector<Rule> rules;
    QVector<int> used;
    for (const QByteArray &name : names.split(',')) {
        const QByteArray key = "X-Rate-Limit-" + name.trimmed();
        const auto limits = reply->rawHeader(key).split(','), states = reply->rawHeader(key + "-State").split(',');
        for (int i = 0; i < limits.size(); ++i) {
            const auto l = limits[i].split(':');
            if (l.size() < 2 || l[0].toInt() <= 0) continue;
            rules << Rule{l[0].toInt(), l[1].toInt(), QString::fromLatin1(name.trimmed())};
            const auto s = i < states.size() ? states[i].split(':') : QByteArrayList();
            used << s.value(0).toInt();
            if (const int penalty = s.value(2).toInt(); penalty > 0) m_blockedUntil = std::max(m_blockedUntil, t + penalty * 1000LL);
        }
    }
    if (rules.isEmpty()) return;
    m_rules = rules;
    m_known = true;
    // Other tools on this IP share the budget: adopt the server's count when it is higher than ours.
    QVector<int> order(rules.size());
    for (int i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return rules[a].window < rules[b].window; });
    for (int k = 0; k < order.size(); ++k) {
        const Rule &r = rules[order[k]];
        const int mine = int(std::count_if(m_hits.begin(), m_hits.end(), [&](qint64 h) { return h > t - r.window * 1000LL; }));
        // Place unknown hits just outside the next shorter window, where they must have happened.
        // Signed in, there are rules for the account and for the IP with windows of the same length.
        int shorter = k - 1;
        while (shorter >= 0 && rules[order[shorter]].window == r.window) --shorter;
        const qint64 at = shorter >= 0 ? t - rules[order[shorter]].window * 1000LL - 1 : t;
        for (int i = mine; i < used[order[k]]; ++i) m_hits << at;
    }
    std::sort(m_hits.begin(), m_hits.end());
}

QVector<RateLimiter::Usage> RateLimiter::usage() const
{
    QVector<Usage> out;
    if (!m_known) return out;
    const qint64 t = now();
    for (const Rule &r : m_rules) {
        QVector<qint64> in;
        for (qint64 h : m_hits) if (h > t - r.window * 1000LL) in << h;
        Usage u{r.who, int(in.size()), r.max, r.window};
        // At the limit, as many have to run out as are over it.
        if (!in.isEmpty()) u.freeMs = std::max<qint64>(0, in[std::max<qsizetype>(0, in.size() - r.max)] + r.window * 1000LL - t);
        out << u;
    }
    std::stable_sort(out.begin(), out.end(), [](const Usage &a, const Usage &b) { return a.window < b.window; });
    return out;
}

QJsonObject RateLimiter::toJson() const
{
    if (!m_known) return {};
    QJsonArray rules, hits;
    for (const Rule &r : m_rules) rules << QJsonArray{r.max, r.window, r.who};
    for (const qint64 h : m_hits) hits << h;
    return {{"rules"_L1, rules}, {"sent"_L1, hits}};
}

void RateLimiter::restore(const QJsonObject &o)
{
    QVector<Rule> rules;
    int longest = 0;
    for (const auto v : o["rules"_L1].toArray())
        if (const Rule r{v[0].toInt(), v[1].toInt(), v[2].toString()}; r.max > 0 && r.window > 0) { rules << r; longest = std::max(longest, r.window); }
    if (rules.isEmpty()) return;
    m_rules = rules;
    m_known = true;
    const qint64 t = now();
    for (const auto v : o["sent"_L1].toArray()) if (const qint64 h = v.toInteger(); h <= t && h > t - longest * 1000LL) m_hits << h;
    std::sort(m_hits.begin(), m_hits.end());
}

// ================================================================ TradeData

void TradeData::load()
{
    apply();
    for (const QString &name : {u"leagues"_s, u"items"_s, u"static"_s, u"stats"_s}) {
        const QFileInfo f(cacheDir() + u'/' + name + u".json"_s);
        const qint64 maxAge = name == "leagues"_L1 ? 3600 : 24 * 3600;
        if (!f.exists() || f.lastModified().secsTo(QDateTime::currentDateTime()) > maxAge) refresh(name);
    }
}

void TradeData::refresh(const QString &name)
{
    ++m_pending;
    QNetworkReply *r = m_nam->get(apiRequest(QUrl(u"https://www.pathofexile.com/api/trade2/data/"_s + name)));
    connect(r, &QNetworkReply::finished, this, [this, r, name] {
        r->deleteLater();
        const QByteArray body = r->error() ? QByteArray() : r->readAll();
        if (!QJsonDocument::fromJson(body).object()["result"].toArray().isEmpty()) writeFile(cacheDir() + u'/' + name + u".json"_s, body);
        else emit failed(errorText(r));
        if (--m_pending == 0) apply();
    });
}

void TradeData::apply()
{
    const QString d = cacheDir();
    items = readFile(d + u"/items.json"_s);
    statics = readFile(d + u"/static.json"_s);
    stats = readFile(d + u"/stats.json"_s);
    leagues.clear();
    for (const auto l : QJsonDocument::fromJson(readFile(d + u"/leagues.json"_s)).object()["result"].toArray())
        if (l.toObject()["realm"].toString() == "poe2"_L1) leagues << l.toObject()["id"].toString();
    if (!items.isEmpty() && !leagues.isEmpty()) emit changed();
}

// ================================================================ PriceDb

static const QStringList kExchange{u"Currency"_s, u"Runes"_s, u"Expedition"_s, u"Verisium"_s, u"UncutGems"_s, u"Fragments"_s, u"Essences"_s, u"Ritual"_s, u"SoulCores"_s, u"Idols"_s,
    u"Breach"_s, u"Delirium"_s, u"Abyss"_s, u"Forgemarks"_s, u"LineageSupportGems"_s};
static const QStringList kStash{u"UniqueWeapons"_s, u"UniqueArmours"_s, u"UniqueAccessories"_s, u"UniqueJewels"_s, u"UniqueFlasks"_s, u"UniqueCharms"_s, u"UniqueTablets"_s, u"UniqueSanctumRelics"_s};
static constexpr qint64 kPriceTtl = 30 * 60 * 1000;

PriceDb::PriceDb(QNetworkAccessManager *nam, QObject *parent) : QObject(parent), m_nam(nam) {}

void PriceDb::setLeague(const QString &league)
{
    if (league == m_league) return;
    m_league = league;
    ++m_generation;
    m_queue.clear();
    m_prices.clear();
    m_tags.clear();
    m_details.clear();
    m_history.clear();
    m_historyBusy.clear();
    m_exalted = 0;
    m_updated = m_lastTry = 0;
    if (restore()) emit updated();
    refreshIfStale();
}

void PriceDb::refreshIfStale()
{
    if (m_league.isEmpty() || !m_queue.isEmpty()) return;
    if (now() - m_updated < kPriceTtl || now() - m_lastTry < 60 * 1000) return;
    m_lastTry = now();
    m_anyFailed = false;
    m_queue = kExchange + kStash;
    next();
}

void PriceDb::next()
{
    if (m_queue.isEmpty()) {
        if (!m_anyFailed) m_updated = now();
        save();
        emit updated();
        return;
    }
    const QString type = m_queue.first();
    QUrl url(kStash.contains(type) ? u"https://poe.ninja/poe2/api/economy/stash/current/item/overview"_s
                                   : u"https://poe.ninja/poe2/api/economy/exchange/current/overview"_s);
    QUrlQuery q;
    q.addQueryItem(u"league"_s, QString::fromLatin1(QUrl::toPercentEncoding(m_league)));
    q.addQueryItem(u"type"_s, type);
    url.setQuery(q);
    QNetworkReply *r = m_nam->get(apiRequest(url));
    connect(r, &QNetworkReply::finished, this, [this, r, type, gen = m_generation] {
        r->deleteLater();
        if (gen != m_generation) return;
        const QByteArray body = r->error() ? QByteArray() : r->readAll();
        if (body.isEmpty()) m_anyFailed = true;
        else loadFile(body, type);
        m_queue.removeFirst();
        if (type == "Verisium"_L1) emit updated(); // enough for the expedition panel
        QTimer::singleShot(150, this, [this, gen] { if (gen == m_generation) next(); });
    });
}

void PriceDb::loadFile(const QByteArray &json, const QString &type)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object(), core = o["core"].toObject();
    if (core["primary"].toString() == "divine"_L1)
        if (const double ex = core["rates"].toObject()["exalted"].toDouble(); ex > 0) m_exalted = ex;
    if (type.startsWith("Unique"_L1)) {
        QHash<QString, Price> fresh;
        QHash<QString, QString> pictures;
        for (const auto v : o["lines"].toArray()) {
            const QJsonObject l = v.toObject();
            const Price p{l["primaryValue"].toDouble(), l["sparkLine"].toObject()["totalChange"].toDouble(), l["listingCount"].toInt()};
            const QString name = l["name"].toString();
            // Only from the game's own server, whatever else the list may say.
            if (const QString icon = l["icon"].toString(); icon.startsWith("https://web.poecdn.com/"_L1))
                for (const QString &key : {name, name + u'|' + l["baseType"].toString()}) if (!pictures.contains(key)) pictures.insert(key, icon);
            if (p.div <= 0) continue;
            // Variants share a name; the most listed one is what people mean.
            for (const QString &key : {name, name + u'|' + l["baseType"].toString()}) {
                const auto old = fresh.constFind(key);
                if (old == fresh.constEnd() || old->listings < p.listings) fresh.insert(key, p);
            }
        }
        m_prices.insert(fresh);
        m_pictures.insert(pictures); // replaces those that have changed
        return;
    }
    QHash<QString, QString> names;
    for (const auto v : o["items"].toArray()) {
        const QJsonObject i = v.toObject();
        names.insert(i["id"].toString(), i["name"].toString());
        if (const QString id = i["detailsId"].toString(); !id.isEmpty()) m_details.insert(i["name"].toString(), type + u'/' + id);
    }
    for (const auto v : o["lines"].toArray()) {
        const QJsonObject l = v.toObject();
        const QString id = l["id"].toString();
        const Price p{l["primaryValue"].toDouble(), l["sparkline"].toObject()["totalChange"].toDouble(), -1};
        if (p.div <= 0) continue;
        m_tags.insert(id, p.div);
        if (names.contains(id)) m_prices.insert(names[id], p);
    }
    if (type == "Currency"_L1) m_tags.insert(u"divine"_s, 1.0), m_prices.insert(u"Divine Orb"_s, {1.0, 0, -1});
}

void PriceDb::save() const
{
    QJsonObject prices, tags, details, pictures;
    for (auto it = m_pictures.begin(); it != m_pictures.end(); ++it) pictures[it.key()] = it.value();
    for (auto it = m_details.begin(); it != m_details.end(); ++it) details[it.key()] = it.value();
    for (auto it = m_prices.begin(); it != m_prices.end(); ++it) prices[it.key()] = QJsonArray{it->div, it->change, it->listings};
    for (auto it = m_tags.begin(); it != m_tags.end(); ++it) tags[it.key()] = it.value();
    writeFile(cacheDir() + u"/prices.json"_s, QJsonDocument(QJsonObject{{"league"_L1, m_league}, {"updated"_L1, double(m_updated)}, {"exalted"_L1, m_exalted}, {"prices"_L1, prices}, {"tags"_L1, tags}, {"details"_L1, details}, {"pictures"_L1, pictures}}).toJson(QJsonDocument::Compact));
}

bool PriceDb::restore()
{
    const QJsonObject o = QJsonDocument::fromJson(readFile(cacheDir() + u"/prices.json"_s)).object();
    if (o["league"].toString() != m_league) return false;
    m_updated = qint64(o["updated"].toDouble());
    m_exalted = o["exalted"].toDouble();
    const QJsonObject details = o["details"].toObject();
    for (auto it = details.begin(); it != details.end(); ++it) m_details.insert(it.key(), it.value().toString());
    const QJsonObject pictures = o["pictures"].toObject();
    for (auto it = pictures.begin(); it != pictures.end(); ++it) m_pictures.insert(it.key(), it.value().toString());
    if (details.isEmpty() || pictures.isEmpty()) m_updated = 0; // saved by an older version: fetch again
    const QJsonObject prices = o["prices"].toObject(), tags = o["tags"].toObject();
    for (auto it = prices.begin(); it != prices.end(); ++it) { const auto a = it.value().toArray(); m_prices.insert(it.key(), {a[0].toDouble(), a[1].toDouble(), a[2].toInt()}); }
    for (auto it = tags.begin(); it != tags.end(); ++it) m_tags.insert(it.key(), it.value().toDouble());
    return true;
}

const History *PriceDb::history(const QString &name) const
{
    const auto it = m_history.constFind(name);
    return it == m_history.constEnd() || it->data.isEmpty() ? nullptr : &it->data;
}

void PriceDb::loadHistory(const QString &name)
{
    const auto id = m_details.constFind(name);
    if (id == m_details.constEnd() || m_historyBusy.contains(name)) return;
    // A failed attempt is remembered as well, but only for a minute.
    if (const auto it = m_history.constFind(name); it != m_history.constEnd() && now() - it->at < (it->data.isEmpty() ? 60 * 1000 : kPriceTtl)) return;
    QUrl url(u"https://poe.ninja/poe2/api/economy/exchange/current/details"_s);
    QUrlQuery q;
    q.addQueryItem(u"league"_s, QString::fromLatin1(QUrl::toPercentEncoding(m_league)));
    q.addQueryItem(u"type"_s, id->section(u'/', 0, 0));
    q.addQueryItem(u"id"_s, id->section(u'/', 1));
    url.setQuery(q);
    m_historyBusy.insert(name);
    QNetworkReply *r = m_nam->get(apiRequest(url));
    connect(r, &QNetworkReply::finished, this, [this, r, name, gen = m_generation] {
        r->deleteLater();
        if (gen != m_generation) return;
        m_historyBusy.remove(name);
        History h = r->error() ? History() : parseHistory(r->readAll());
        if (h.isEmpty()) qInfo("no price history for %s", qPrintable(name));
        Stored &s = m_history[name];
        if (!h.isEmpty() || s.data.isEmpty()) s = {std::move(h), now()};
        else s.at = now() - kPriceTtl + 60 * 1000; // keep showing the old one, try again in a minute
        emit historyChanged(name);
    });
}

History PriceDb::parseHistory(const QByteArray &json)
{
    History out;
    for (const auto p : QJsonDocument::fromJson(json).object()["pairs"].toArray()) {
        QVector<Day> days;
        for (const auto v : p.toObject()["history"].toArray()) {
            const Day d{QDate::fromString(v.toObject()["timestamp"].toString().left(10), Qt::ISODate), v.toObject()["rate"].toDouble()};
            if (d.date.isValid() && d.rate > 0) days << d;
        }
        std::sort(days.begin(), days.end(), [](const Day &a, const Day &b) { return a.date < b.date; });
        if (days.size() >= 2) out.insert(p.toObject()["id"].toString(), days);
    }
    return out;
}

const Price *PriceDb::find(const QString &name) const
{
    const auto it = m_prices.constFind(name);
    return it == m_prices.constEnd() ? nullptr : &*it;
}

const Price *PriceDb::findUnique(const QString &name, const QString &base) const
{
    const Price *p = find(name + u'|' + base);
    return p ? p : find(name);
}

QStringList PriceDb::uniquesOn(const QString &base) const
{
    QStringList names;
    for (auto it = m_prices.begin(); it != m_prices.end(); ++it)
        if (const qsizetype bar = it.key().indexOf(u'|'); bar > 0 && QStringView(it.key()).mid(bar + 1) == base) names << it.key().left(bar);
    return names;
}

int PriceDb::items() const
{
    return int(std::count_if(m_prices.keyBegin(), m_prices.keyEnd(), [](const QString &key) { return !key.contains(u'|'); }));
}

int PriceDb::historiesKept() const
{
    return int(std::count_if(m_history.begin(), m_history.end(), [](const Stored &s) { return !s.data.isEmpty() && now() - s.at < kPriceTtl; }));
}

QString PriceDb::pictureOf(const QString &name, const QString &base) const
{
    const QString exact = m_pictures.value(name + u'|' + base);
    return exact.isEmpty() ? m_pictures.value(name) : exact;
}

double PriceDb::currencyInDiv(const QString &tag) const
{
    if (tag == "divine"_L1) return 1.0;
    if (tag == "exalted"_L1 && m_exalted > 0) return 1.0 / m_exalted; // same rate as format(), so 1 ex stays 1 ex
    return m_tags.value(tag);
}

QString PriceDb::number(double v)
{
    // Tiny amounts keep two significant digits: 0.0007 div is not "0.001".
    const int prec = v >= 100 ? 0 : v >= 10 ? 1 : v >= 0.1 ? 2 : v > 0 ? std::min(8, 1 - int(std::floor(std::log10(v)))) : 0;
    QString s = QString::number(v, 'f', prec);
    if (s.contains(u'.')) { while (s.endsWith(u'0')) s.chop(1); if (s.endsWith(u'.')) s.chop(1); }
    return s;
}

QString PriceDb::format(double div) const
{
    const auto n = number;
    if (m_currency == "chaos"_L1)
        if (const double rate = currencyInDiv(u"chaos"_s); rate > 0) return n(div / rate) + u" chaos"_s;
    if (m_exalted <= 0 || m_currency == "div"_L1 || (div >= 1 && m_currency != "ex"_L1)) return n(div) + u" div"_s;
    return n(div * m_exalted) + u" ex"_s;
}

// ================================================================ TradeApi

static const QString kTrade = u"https://www.pathofexile.com"_s;
static constexpr int kPage = 10, kShown = 20;
static constexpr qint64 kSearchAge = 15 * 60 * 1000;

TradeApi::TradeApi(QNetworkAccessManager *nam, const PriceDb *prices, QObject *parent) : QObject(parent), m_nam(nam), m_prices(prices) { loadQuotes(); loadSearches(); }

QNetworkRequest TradeApi::request(const QUrl &url) const { return Account::withSession(apiRequest(url), m_session); }

void TradeApi::warmUp() { m_nam->connectToHostEncrypted(u"www.pathofexile.com"_s); }

QString TradeApi::browserUrl() const
{
    return m_queryId.isEmpty() ? QString() : kTrade + u"/trade2/search/poe2/"_s + QString::fromLatin1(QUrl::toPercentEncoding(m_league)) + u'/' + m_queryId;
}

void TradeApi::send(RateLimiter &limiter, int generation, std::function<void()> fn)
{
    if (generation != m_generation) return;
    const qint64 wait = limiter.waitMs();
    if (wait <= 0) { limiter.sent(); fn(); return; }
    if (wait > 1000) emit waiting(int((wait + 999) / 1000));
    QTimer::singleShot(std::min<qint64>(wait, 1000), this, [this, &limiter, generation, fn] { send(limiter, generation, fn); });
}

bool TradeApi::knows(const QJsonObject &query) const
{
    const auto known = m_cache.constFind(m_league.toUtf8() + '\n' + QJsonDocument(query).toJson(QJsonDocument::Compact));
    return known != m_cache.constEnd() && known->complete && now() - known->at < kSearchAge;
}

void TradeApi::search(const QJsonObject &query)
{
    const int gen = ++m_generation;
    const QByteArray body = QJsonDocument(query).toJson(QJsonDocument::Compact);
    const QByteArray key = m_league.toUtf8() + '\n' + body;
    if (const auto known = m_cache.constFind(key); known != m_cache.constEnd() && now() - known->at < kSearchAge) {
        const Cached c = *known;
        m_queryId = c.id;
        if (c.complete) { emit results(c.listings, c.total, true); return; }
        // It was called off halfway. The search has been paid for, so go on from there.
        emit started();
        if (!c.listings.isEmpty()) emit results(c.listings, c.total, false);
        send(m_fetchLimit, gen, [this, key, offset = c.fetched, gen] { fetch(key, offset, gen); });
        return;
    }
    m_queryId.clear();
    emit started();
    send(m_searchLimit, gen, [this, body, gen] { doSearch(body, gen); });
}

void TradeApi::doSearch(const QByteArray &body, int gen)
{
    QNetworkRequest req = request(QUrl(kTrade + u"/api/trade2/search/poe2/"_s + QString::fromLatin1(QUrl::toPercentEncoding(m_league))));
    req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    QNetworkReply *r = m_nam->post(req, body);
    connect(r, &QNetworkReply::finished, this, [this, r, body, gen, league = m_league] {
        r->deleteLater();
        blocked(m_searchLimit, r);
        if (r->error()) { if (gen == m_generation) emit failed(errorText(r)); return; }
        const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
        Cached c;
        c.id = o["id"].toString();
        c.total = o["total"].toInt();
        for (const auto v : o["result"].toArray()) if (c.ids.size() < kShown) c.ids << v.toString();
        c.complete = c.ids.isEmpty();
        c.at = now();
        m_cache.removeIf([](const auto &it) { return now() - it.value().at >= kSearchAge; });
        const QByteArray key = league.toUtf8() + '\n' + body;
        if (c.id.isEmpty()) { if (gen == m_generation) emit failed(u"The trade site sent no answer"_s); return; }
        m_cache.insert(key, c);
        if (c.complete) saveSearches();
        if (gen != m_generation) return;          // no longer wanted, but kept in case it is asked for again
        m_queryId = c.id;
        if (c.complete) emit results({}, 0, true);
        else send(m_fetchLimit, gen, [this, key, gen] { fetch(key, 0, gen); });
    });
}

void TradeApi::fetch(const QByteArray &key, int offset, int gen)
{
    const Cached c = m_cache.value(key);
    QUrl url(kTrade + u"/api/trade2/fetch/"_s + c.ids.mid(offset, kPage).join(u','));
    url.setQuery(u"query="_s + c.id + u"&realm=poe2"_s);
    QNetworkReply *r = m_nam->get(request(url));
    connect(r, &QNetworkReply::finished, this, [this, r, key, offset, gen] {
        r->deleteLater();
        blocked(m_fetchLimit, r);
        if (r->error()) { if (gen == m_generation) emit failed(errorText(r)); return; }
        const auto found = m_cache.find(key);
        if (found == m_cache.end()) return;
        Cached &c = *found;
        if (c.fetched == offset) {                // otherwise another one was faster
            for (const auto v : QJsonDocument::fromJson(r->readAll()).object()["result"].toArray())
                if (v.isObject()) c.listings << toListing(v.toObject());
            c.fetched = offset + kPage;
            c.complete = c.fetched >= c.ids.size();
            if (c.complete) saveSearches();
        }
        if (gen != m_generation) return;
        const Cached shown = c;                   // whoever listens may start another search
        emit results(shown.listings, shown.total, shown.complete);
        if (!shown.complete) send(m_fetchLimit, gen, [this, key, offset = shown.fetched, gen] { fetch(key, offset, gen); });
    });
}

QVariantMap TradeApi::toListing(const QJsonObject &result) const
{
    const QJsonObject listing = result["listing"].toObject(), price = listing["price"].toObject(), item = result["item"].toObject();
    const QString cur = price["currency"].toString();
    const double amount = price["amount"].toDouble();
    static const QHash<QString, QString> shortNames{{u"divine"_s, u"div"_s}, {u"exalted"_s, u"ex"_s}, {u"transmute"_s, u"trans"_s}, {u"regal"_s, u"regal"_s}, {u"mirror"_s, u"mirror"_s}};
    const double div = amount * m_prices->currencyInDiv(cur);
    const qint64 secs = QDateTime::fromString(listing["indexed"].toString(), Qt::ISODate).secsTo(QDateTime::currentDateTimeUtc());
    const QString age = secs < 60 ? u"now"_s : secs < 3600 ? u"%1m"_s.arg(secs / 60) : secs < 86400 ? u"%1h"_s.arg(secs / 3600) : u"%1d"_s.arg(secs / 86400);
    QString level;
    for (const auto p : item["properties"].toArray())
        if (p.toObject()["name"].toString().contains("Level"_L1)) level = p.toObject()["values"].toArray().at(0).toArray().at(0).toString();
    return {{u"amount"_s, amount > 0 ? QString::number(amount, 'g', 6) : u"—"_s},
            {u"currency"_s, shortNames.value(cur, QString(cur).replace(u'-', u' '))},
            {u"div"_s, div},
            {u"age"_s, age},
            {u"ilvl"_s, item["ilvl"].toInt()},
            {u"level"_s, level},
            {u"corrupted"_s, item["corrupted"].toBool()},
            {u"seller"_s, listing["account"].toObject()["name"].toString().section(u'#', 0, 0)}};
}

// Also keeps a block across a restart: asking again during one only makes it longer.
void TradeApi::blocked(RateLimiter &limiter, const QNetworkReply *reply)
{
    const qint64 before = limiter.blockedUntil();
    limiter.update(reply);
    if (limiter.blockedUntil() != before) saveSearches();
    // What is used outlasts the app: without it, a restart would mean to start blind.
    writeFile(cacheDir() + u"/limits.json"_s, QJsonDocument(QJsonObject{{"search"_L1, m_searchLimit.toJson()}, {"fetch"_L1, m_fetchLimit.toJson()}}).toJson(QJsonDocument::Compact));
    emit limitsChanged();
    // The site only hands out a new session if it doesn't know the one it got.
    if (!m_session.isEmpty() && reply->rawHeader("Set-Cookie").contains("POESESSID=")) emit sessionRefused();
}

void TradeApi::loadSearches()
{
    const QJsonObject o = QJsonDocument::fromJson(readFile(cacheDir() + u"/searches.json"_s)).object();
    // A clock that was set back must not keep us waiting for days.
    auto until = [&](const char *key) { const qint64 t = o[QLatin1String(key)].toInteger(); return t < now() + 3600 * 1000LL ? t : 0; };
    m_searchLimit.block(until("searchBlocked"));
    m_fetchLimit.block(until("fetchBlocked"));
    const QJsonObject limits = QJsonDocument::fromJson(readFile(cacheDir() + u"/limits.json"_s)).object();
    m_searchLimit.restore(limits["search"_L1].toObject());
    m_fetchLimit.restore(limits["fetch"_L1].toObject());
    for (const auto v : o["searches"].toArray()) {
        const QJsonObject s = v.toObject();
        Cached c;
        c.id = s["id"].toString();
        c.total = s["total"].toInt();
        c.listings = s["listings"].toArray().toVariantList();
        c.at = s["at"].toInteger();
        c.complete = true;
        if (const qint64 age = now() - c.at; age >= 0 && age < kSearchAge) m_cache.insert(s["key"].toString().toUtf8(), c);
    }
}

void TradeApi::saveSearches() const
{
    QJsonArray all;
    for (auto it = m_cache.begin(); it != m_cache.end(); ++it)
        if (it->complete && now() - it->at < kSearchAge)
            all << QJsonObject{{"key"_L1, QString::fromUtf8(it.key())}, {"id"_L1, it->id}, {"total"_L1, it->total}, {"listings"_L1, QJsonArray::fromVariantList(it->listings)}, {"at"_L1, it->at}};
    writeFile(cacheDir() + u"/searches.json"_s, QJsonDocument(QJsonObject{{"searches"_L1, all}, {"searchBlocked"_L1, m_searchLimit.blockedUntil()}, {"fetchBlocked"_L1, m_fetchLimit.blockedUntil()}}).toJson(QJsonDocument::Compact));
}

// ---------------------------------------------------------------- background prices

static constexpr qint64 kQuoteAge = 2 * 3600 * 1000LL;

int TradeApi::searchesKept() const
{
    return int(std::count_if(m_cache.begin(), m_cache.end(), [](const Cached &c) { return c.complete && now() - c.at < kSearchAge; }));
}

int TradeApi::quotesKept() const
{
    return int(std::count_if(m_quotes.begin(), m_quotes.end(), [](const Stored &s) { return now() - s.at <= kQuoteAge; }));
}

TradeApi::Quote TradeApi::quote(const QString &key) const
{
    const auto it = m_quotes.constFind(m_league + u'|' + key);
    if (it == m_quotes.constEnd() || now() - it->at > kQuoteAge) return {};
    return {true, it->div, it->total};
}

void TradeApi::requestQuotes(const QString &kind, const QVector<Wanted> &wanted, double share)
{
    m_queue.removeIf([&](const Queued &q) { return q.kind == kind; });
    for (const Wanted &w : wanted)
        if (!quote(w.key).known && std::none_of(m_queue.begin(), m_queue.end(), [&](const Queued &q) { return q.wanted.key == w.key; })) m_queue << Queued{kind, w, share};
    nextQuote();
}

void TradeApi::requestGems(const QVector<QPair<QString, int>> &gems)
{
    QVector<Wanted> wanted;
    for (const auto &[name, level] : gems) {
        QJsonObject misc{{"corrupted"_L1, QJsonObject{{"option"_L1, "false"_L1}}}};
        if (level) misc.insert("gem_level"_L1, QJsonObject{{"min"_L1, level}, {"max"_L1, level}});
        const QJsonObject filters{{"misc_filters"_L1, QJsonObject{{"filters"_L1, misc}}},
                                  {"trade_filters"_L1, QJsonObject{{"filters"_L1, QJsonObject{{"collapse"_L1, QJsonObject{{"option"_L1, "true"_L1}}}}}}}};
        const QJsonObject query{{"status"_L1, QJsonObject{{"option"_L1, "securable"_L1}}}, {"type"_L1, name},
                                {"stats"_L1, QJsonArray{QJsonObject{{"type"_L1, "and"_L1}, {"filters"_L1, QJsonArray()}}}}, {"filters"_L1, filters}};
        wanted << Wanted{gemKey(name, level), QJsonObject{{"query"_L1, query}, {"sort"_L1, QJsonObject{{"price"_L1, "asc"_L1}}}}};
    }
    requestQuotes(u"gem"_s, wanted, 0.6);
}

void TradeApi::nextQuote()
{
    if (m_quoteBusy || m_queue.isEmpty()) return;
    m_quoteBusy = true;
    auto again = [this](qint64 ms) { QTimer::singleShot(ms, this, [this] { m_quoteBusy = false; nextQuote(); }); };
    const double share = m_queue.first().share;
    if (const qint64 wait = std::max(m_searchLimit.waitMs(share), m_fetchLimit.waitMs(share)); wait > 0) { again(std::min<qint64>(wait, 500)); return; }

    const Wanted wanted = m_queue.takeFirst().wanted;
    const QString key = m_league + u'|' + wanted.key;
    auto failed = [this, again](QNetworkReply *r) {
        const QString why = errorText(r);
        qWarning("background price: %s", qPrintable(why));
        emit quoteFailed(why);
        again(3000);
    };
    QNetworkRequest req = request(QUrl(kTrade + u"/api/trade2/search/poe2/"_s + QString::fromLatin1(QUrl::toPercentEncoding(m_league))));
    req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    m_searchLimit.sent();
    QNetworkReply *r = m_nam->post(req, QJsonDocument(wanted.query).toJson(QJsonDocument::Compact));
    connect(r, &QNetworkReply::finished, this, [this, r, key, again, failed] {
        r->deleteLater();
        blocked(m_searchLimit, r);
        if (r->error()) { failed(r); return; }
        const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
        const int total = o["total"].toInt();
        QStringList ids;
        for (const auto v : o["result"].toArray()) if (ids.size() < kPage) ids << v.toString();
        if (ids.isEmpty()) { finishQuote(key, 0, 0); again(0); return; }
        QUrl url(kTrade + u"/api/trade2/fetch/"_s + ids.join(u','));
        url.setQuery(u"query="_s + o["id"].toString() + u"&realm=poe2"_s);
        m_fetchLimit.sent();
        QNetworkReply *f = m_nam->get(request(url));
        connect(f, &QNetworkReply::finished, this, [this, f, key, total, again, failed] {
            f->deleteLater();
            blocked(m_fetchLimit, f);
            if (f->error()) { failed(f); return; }
            QVector<double> v;
            for (const auto x : QJsonDocument::fromJson(f->readAll()).object()["result"].toArray())
                if (x.isObject()) if (const double div = toListing(x.toObject())["div"].toDouble(); div > 0) v << div;
            std::sort(v.begin(), v.end());
            if (!v.isEmpty()) finishQuote(key, v[v.size() / 2], total);
            else emit quoteFailed(u"No usable prices"_s);
            again(0);
        });
    });
}

void TradeApi::finishQuote(const QString &key, double div, int total)
{
    m_quotes.insert(key, {div, total, now()});
    saveQuotes();
    emit quoted();
}

void TradeApi::loadQuotes()
{
    const QJsonObject o = QJsonDocument::fromJson(readFile(cacheDir() + u"/quotes.json"_s)).object();
    for (auto it = o.begin(); it != o.end(); ++it)
        if (const auto a = it->toArray(); now() - a[2].toInteger() < kQuoteAge) m_quotes.insert(it.key(), {a[0].toDouble(), a[1].toInt(), a[2].toInteger()});
}

void TradeApi::saveQuotes() const
{
    QJsonObject o;
    for (auto it = m_quotes.begin(); it != m_quotes.end(); ++it) if (now() - it->at < kQuoteAge) o.insert(it.key(), QJsonArray{it->div, it->total, it->at});
    writeFile(cacheDir() + u"/quotes.json"_s, QJsonDocument(o).toJson(QJsonDocument::Compact));
}

// ---------------------------------------------------------------- corruptions

void TradeApi::later(RateLimiter &limiter, double share, int look, std::function<void()> fn)
{
    if (look != m_lookGeneration) return;
    const qint64 wait = limiter.waitMs(share);
    emit lookWaiting(wait > 5000 ? int((wait + 999) / 1000) : 0);
    if (wait <= 0) { limiter.sent(); fn(); return; }
    QTimer::singleShot(std::min<qint64>(wait, 500), this, [this, &limiter, share, look, fn] { later(limiter, share, look, fn); });
}

void TradeApi::readMods(const QJsonObject &item, Seen *to)
{
    static const QRegularExpression markup(u"\\[(?:[^\\]|]*\\|)?([^\\]]*)\\]"_s);
    to->veiled = !item["veiledMods"].toArray().isEmpty();
    for (const auto v : item["explicitMods"].toArray()) {
        const QJsonObject o = v.toObject();
        SeenMod m{o["hash"].toString(), o["description"].toString().replace(markup, u"\\1"_s).replace(u'\n', u' '), {}};
        if (m.id.startsWith("stat."_L1)) m.id.remove(0, 5);
        for (const auto part : o["mods"].toArray())
            for (const auto g : part.toObject()["magnitudes"].toArray()) {
                const QString lo = g.toObject()["min"].toVariant().toString(), hi = g.toObject()["max"].toVariant().toString();
                m.decimal |= lo.contains(u'.') || hi.contains(u'.');
                m.ranges.emplace_back(lo.toDouble(), hi.toDouble());
            }
        if (!m.id.isEmpty()) to->mods << m;
    }
}

void TradeApi::look(const QJsonObject &query, int pages, double share, SeenHandler done)
{
    const int look = ++m_lookGeneration;
    later(m_searchLimit, share, look, [=, this] {
        QNetworkRequest req = request(QUrl(kTrade + u"/api/trade2/search/poe2/"_s + QString::fromLatin1(QUrl::toPercentEncoding(m_league))));
        req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
        QNetworkReply *r = m_nam->post(req, QJsonDocument(query).toJson(QJsonDocument::Compact));
        connect(r, &QNetworkReply::finished, this, [=, this] {
            r->deleteLater();
            blocked(m_searchLimit, r);
            if (look != m_lookGeneration) return;
            if (r->error()) { done({}, 0, errorText(r)); return; }
            const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
            QStringList ids;
            for (const auto v : o["result"].toArray()) if (ids.size() < pages * kPage) ids << v.toString();
            lookFetch(ids, o["id"].toString(), o["total"].toInt(), {}, share, look, done);
        });
    });
}

void TradeApi::lookFetch(const QStringList &ids, const QString &query, int total, QVector<Seen> seen, double share, int look, SeenHandler done)
{
    if (ids.isEmpty()) { done(seen, total, {}); return; }
    later(m_fetchLimit, share, look, [=, this] {
        QUrl url(kTrade + u"/api/trade2/fetch/"_s + ids.mid(0, kPage).join(u','));
        url.setQuery(u"query="_s + query + u"&realm=poe2"_s);
        QNetworkReply *r = m_nam->get(request(url));
        connect(r, &QNetworkReply::finished, this, [=, this]() mutable {
            r->deleteLater();
            blocked(m_fetchLimit, r);
            if (look != m_lookGeneration) return;
            if (r->error()) { done({}, 0, errorText(r)); return; }
            const QJsonArray results = QJsonDocument::fromJson(r->readAll()).object()["result"].toArray();
            for (qsizetype i = 0; i < std::min<qsizetype>(ids.size(), kPage); ++i) {
                const QJsonObject o = results.at(i).toObject(); // sold in the meantime: empty, but still counts
                Seen s{o["listing"].toObject()["account"].toObject()["name"].toString(), o.isEmpty() ? 0 : toListing(o)["div"].toDouble(), {}};
                for (const auto h : o["item"].toObject()["extended"].toObject()["hashes"].toObject()["enchant"].toArray()) s.enchants << h.toArray().at(0).toString();
                readMods(o["item"].toObject(), &s);
                seen << s;
            }
            lookFetch(ids.mid(kPage), query, total, seen, share, look, done);
        });
    });
}
