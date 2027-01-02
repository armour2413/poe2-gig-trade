#include "tabletcheck.h"
#include "identify.h"
#include "modinfo.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

static constexpr double kFreshUses = 10; // those with fewer left are cheaper, whatever is on them

TabletCheck::TabletCheck(const SearchSpec &tablet, Better better) : m_better(std::move(better))
{
    SearchSpec s = tablet;
    // Only what can be bought right now. Sellers who are away leave behind what is priced too high to sell, and old bargains.
    s.listing = u"securable"_s;
    s.item.rarity = u"Rare"_s; // magic ones are found as well
    s.item.corrupted = s.item.mirrored = s.item.sanctified = false;
    for (Filter &f : s.filters) {
        const bool uses = f.kind == Filter::StatFilter && f.hasValue && f.label.contains("remaining"_L1);
        if (uses) f.bound = kFreshUses;
        f.enabled = uses || f.key == "base"_L1;
    }
    m_base = s.toJson();
}

QJsonObject TabletCheck::query() const
{
    QJsonObject root = m_base, query = root["query"].toObject();
    if (m_step > 0 && m_step < kSamples) {
        QJsonObject filters = query["filters"].toObject(), trade = filters["trade_filters"].toObject(), options = trade["filters"].toObject();
        const double first = std::max(1.0, std::ceil(m_cheap * 4));
        options["price"_L1] = QJsonObject{{"min"_L1, m_step == 1 ? first : first * 5}, {"option"_L1, "divine"_L1}};
        trade["filters"_L1] = options;
        filters["trade_filters"_L1] = trade;
        query["filters"_L1] = filters;
    } else if (m_step >= kSamples && m_step - kSamples < m_wants.size()) {
        QJsonArray groups = query["stats"].toArray();
        QJsonObject all = groups.at(0).toObject();
        QJsonArray mods = all["filters"].toArray();
        const Want &w = m_wants[m_step - kSamples];
        for (const QString &id : w.ids) {
            QJsonObject mod{{"id"_L1, id}};
            if (w.rolled) mod["value"_L1] = QJsonObject{{w.least ? "min"_L1 : "max"_L1, w.bound}};
            mods << mod;
        }
        all["filters"_L1] = mods;
        groups[0] = all;
        query["stats"_L1] = groups;
    }
    root["query"_L1] = query;
    return root;
}

void TabletCheck::take(const QVector<TradeApi::Seen> &listings)
{
    if (m_done) return;
    QVector<double> prices;
    for (const auto &l : listings) if (l.div > 0 && prices.size() < 10) prices << l.div;
    std::sort(prices.begin(), prices.end());
    const double middle = prices.isEmpty() ? 0 : prices[prices.size() / 2]; // as in the headline: the median of ten
    if (m_step < kSamples) {
        if (m_step == 0) m_cheap = middle;
        for (const auto &l : listings) {
            if (l.mods.isEmpty() || l.div <= 0) continue; // a blank one says nothing about modifiers
            ++(m_step ? m_dearSeen : m_cheapSeen);
            QStringList ids;
            for (const auto &m : l.mods) {
                if (ids.contains(m.id)) continue;
                ids << m.id;
                Count &c = m_counts[m.id];
                if (c.mod.id.isEmpty()) c.mod = m;
                ++(m_step ? c.dear : c.cheap);
            }
            ids.sort();
            for (qsizetype a = 0; a < ids.size(); ++a)
                for (qsizetype b = a + 1; b < ids.size(); ++b) {
                    auto &both = m_together[{ids[a], ids[b]}];
                    ++(m_step ? both.second : both.first);
                }
        }
        if (m_step == kSamples - 1) choose();
    } else {
        Want &w = m_wants[m_step - kSamples];
        w.div = middle;
        w.seen = int(prices.size());
        w.priced = true;
    }
    ++m_step;
    m_done = m_step >= kSamples + m_wants.size();
}

// "37% increased Quantity of Hiveblood found in Map" -> "Quantity of Hiveblood found"
static QString name(QString s)
{
    static const QRegularExpression lead(u"^[+-]?[\\d.]+%?\\s+(increased |reduced |more )?"_s), number(u"\\s[+-]?[\\d.]+%?(?=\\s)"_s), map(u"(^Map (has|contains) (an )?|\\s+in Map$)"_s);
    s = s.remove(lead).remove(map).remove(number).simplified();
    if (!s.isEmpty()) s[0] = s[0].toUpper();
    return s;
}

// Only a small sample, so this merely decides what is worth a search of its own.
void TabletCheck::choose()
{
    const double dearOnes = std::max(1, m_dearSeen), cheapOnes = std::max(1, m_cheapSeen);
    struct Single { QString id; double lift; };
    struct Pair { QString a, b; double lift; };
    QVector<Single> singles;
    QHash<QString, double> lifts;
    for (auto it = m_counts.cbegin(); it != m_counts.cend(); ++it) {
        const double lift = it->dear / dearOnes - it->cheap / cheapOnes;
        if (it->dear >= 3 && lift > 0) { singles << Single{it.key(), lift}; lifts[it.key()] = lift; }
    }
    std::sort(singles.begin(), singles.end(), [](const Single &x, const Single &y) { return x.lift != y.lift ? x.lift > y.lift : x.id < y.id; });
    QVector<Pair> pairs;
    for (qsizetype i = 0; i < singles.size(); ++i)
        for (qsizetype k = i + 1; k < singles.size(); ++k) {
            const QString a = std::min(singles[i].id, singles[k].id), b = std::max(singles[i].id, singles[k].id);
            const auto [cheap, dear] = m_together.value({a, b});
            // Seen together on expensive ones; failing that, each of them often enough.
            pairs << Pair{a, b, dear / dearOnes - cheap / cheapOnes + lifts[a] * lifts[b]};
        }
    std::sort(pairs.begin(), pairs.end(), [](const Pair &x, const Pair &y) { return x.lift != y.lift ? x.lift > y.lift : std::pair(x.a, x.b) < std::pair(y.a, y.b); });

    for (const Single &s : singles.mid(0, kSingles)) {
        const auto &mod = m_counts[s.id].mod;
        Want w{{s.id}, mod.text, {pattern(mod.text)}};
        IdentifyCheck::Roll roll;
        if (IdentifyCheck::goodRoll(mod, m_better ? m_better(s.id) : 1, &roll)) {
            w.rolled = true;
            w.least = roll.least;
            w.bound = roll.bound;
            w.text = roll.text;
            w.find = {rollPattern(roll.text)};
        }
        m_wants << w;
    }
    for (const Pair &p : pairs.mid(0, kPairs)) {
        const QString &a = m_counts[p.a].mod.text, &b = m_counts[p.b].mod.text;
        m_wants << Want{{p.a, p.b}, name(a) + u" + "_s + name(b), {pattern(a), pattern(b)}};
    }
}

bool TabletCheck::worth(const Want &w, double least) const
{
    return w.seen >= kEnough && w.div >= m_cheap * 2 && w.div - m_cheap >= least;
}

bool TabletCheck::has(const SearchSpec &tablet, const Want &want)
{
    return !want.ids.isEmpty() && std::all_of(want.ids.begin(), want.ids.end(), [&](const QString &id) {
        return std::any_of(tablet.filters.begin(), tablet.filters.end(), [&](const Filter &f) {
            if (f.kind != Filter::StatFilter || !f.ids.contains(id)) return false;
            const double value = f.value * f.sign;  // as on the trade site
            return !want.rolled || (want.least ? value >= want.bound - 1e-6 : value <= want.bound + 1e-6);
        });
    });
}

// ---------------------------------------------------------------- the game's search

namespace {
// As it is with several and with one, which is written in two ways: "# additional Rare Chests", "an additional Rare Chest".
QStringList forms(QString text)
{
    static const QRegularExpression number(u"[+-]?\\d+(\\.\\d+)?(-\\d+(\\.\\d+)?)?"_s), one(u"\\ban additional\\b"_s), plural(u"(additional (?:(?:Rare|Azmeri|Rogue|Verisium) )?\\w+?)(?:(?<=x)es|s)\\b"_s);
    text.replace(number, u"#"_s).replace(one, u"# additional"_s);
    QString single = text;
    if (const auto m = plural.match(single); m.hasMatch()) single.replace(m.capturedStart(), m.capturedLength(), m.captured(1));
    return {text, single, QString(single).replace(u"# additional"_s, u"an additional"_s)};
}

bool finds(const QRegularExpression &pattern, QString text) { return pattern.match(text.replace(u'#', u'5')).hasMatch(); }
}

QString TabletCheck::pattern(const QString &text)
{
    const QStringList own = forms(text);
    // What else is written on tablets.
    QStringList others{u"Adds an Otherworldy Breach to a Map"_s, u"Adds Abysses to a Map"_s, u"Adds Irradiated to a Map"_s, u"Adds Ritual Altars to a Map"_s, u"Adds Vaal Beacons to a Map"_s,
                       u"Adds a Kalguuran Expedition to a Map"_s, u"Adds a Mirror of Delirium to a Map"_s, u"Empowers the Map Boss of a Map"_s, u"# uses remaining"_s, u"Item Class: Tablet"_s,
                       u"Can be used in a personal Map Device to add modifiers to a Map."_s};
    for (const QString &t : ModInfo::instance().texts(u"Tablet"_s)) if (const QStringList f = forms(t); f[1] != own[1]) others << f;

    auto regex = [](QStringList words) {
        for (qsizetype i = 0; i < words.size(); ++i)
            if (words[i].contains(u'#')) words[i].replace(u'#', i + 1 < words.size() && words[i + 1] == "additional"_L1 ? u"\\w+"_s : u"[\\d.]+"_s); // or "an additional"
        return words.join(u' ');
    };
    const QStringList words = own.first().split(u' ', Qt::SkipEmptyParts);
    QString best;
    for (qsizetype from = 0; from < words.size(); ++from)
        for (qsizetype to = from; to < words.size(); ++to) {
            if (words[from].contains(u'#') || words[to].contains(u'#')) continue; // numbers only in between
            QString s = regex(words.mid(from, to - from + 1));
            while (s.endsWith(u',') || s.endsWith(u'.')) s.chop(1);
            QStringList variants{s};
            for (const QString &end : {u"s"_s, u"es"_s}) if (s.endsWith(end)) variants << s.chopped(end.size());
            for (const QString &v : variants) {
                if (v.size() < 5 || (!best.isEmpty() && v.size() >= best.size())) continue;
                const QRegularExpression re(v, QRegularExpression::CaseInsensitiveOption);
                if (std::all_of(own.begin(), own.end(), [&](const QString &o) { return finds(re, o); }) && std::none_of(others.begin(), others.end(), [&](const QString &o) { return finds(re, o); })) best = v;
            }
        }
    return best.isEmpty() ? regex(own[0].split(u' ', Qt::SkipEmptyParts)) : best;
}

QString TabletCheck::rollPattern(const QString &text)
{
    const QString words = pattern(text);
    static const QRegularExpression range(u"(\\d+)(?:-(\\d+))?"_s);
    const auto m = range.match(text);
    const qsizetype at = text.indexOf(words, 0, Qt::CaseInsensitive);
    if (!m.hasMatch() || at < 0) return words;    // has the number in it, or can't be told apart by it
    const int from = m.captured(1).toInt(), to = m.captured(2).isEmpty() ? from : m.captured(2).toInt();
    if (to < from || to - from > 20 || text.mid(m.capturedEnd(), 1) == u".") return words;
    QStringList rolls;
    for (int i = from; i <= to; ++i) rolls << QString::number(i);
    const QString number = u"("_s + rolls.join(u'|') + u")"_s;
    if (at >= m.capturedEnd()) return number + text.mid(m.capturedEnd(), at + words.size() - m.capturedEnd());
    return text.mid(at, m.capturedStart() - at) + number;
}

// ---------------------------------------------------------------- kept on disk

QJsonObject TabletCheck::toJson() const
{
    QJsonArray wants;
    for (const Want &w : m_wants)
        wants << QJsonObject{{"ids"_L1, QJsonArray::fromStringList(w.ids)}, {"text"_L1, w.text}, {"find"_L1, QJsonArray::fromStringList(w.find)}, {"rolled"_L1, w.rolled}, {"least"_L1, w.least},
                             {"bound"_L1, w.bound}, {"div"_L1, w.div}, {"seen"_L1, w.seen}};
    return {{"cheap"_L1, m_cheap}, {"wants"_L1, wants}};
}

TabletCheck TabletCheck::fromJson(const QJsonObject &o)
{
    TabletCheck c;
    c.m_cheap = o["cheap"].toDouble();
    for (const auto v : o["wants"].toArray()) {
        const QJsonObject w = v.toObject();
        c.m_wants << Want{w["ids"].toVariant().toStringList(), w["text"].toString(), w["find"].toVariant().toStringList(), w["rolled"].toBool(), w["least"].toBool(), w["bound"].toDouble(), w["div"].toDouble(), w["seen"].toInt(), true};
    }
    c.m_step = kSamples + int(c.m_wants.size());
    c.m_done = true;
    return c;
}
