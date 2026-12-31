#include "corruption.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

using namespace Qt::StringLiterals;

QVector<Corruption> corruptionsFor(const Item &item, const StatDb &stats)
{
    if (item.rarity != "Unique"_L1 || item.unidentified || item.name.isEmpty()) return {};
    static const QJsonObject all = [] {
        QFile f(u":/data/corruptions.json"_s);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }();
    static const QRegularExpression number(u"\\+?(\\([^)]*\\)|\\d+(\\.\\d+)?)"_s), range(u"\\(([\\d.]+)-([\\d.]+)\\)"_s);
    // The trade site words these differently.
    static const QHash<QString, QString> other{{u"Bow Attacks fire an additional Arrow"_s, u"Bow Attacks fire # additional Arrows"_s},
                                               {u"Charms gain # charges per Second"_s, u"Charms gain # charge per Second"_s}};
    QVector<Corruption> out;
    for (const auto v : all[item.itemClass].toArray()) {
        QString text = QString(v.toString()).replace(number, u"#"_s);
        text = other.value(text, text);
        StatDb::Hit hit;
        const bool local = item.isArmour() || item.isWeapon();
        if (!stats.findTradeText(text, u"enchant"_s, local, &hit)) { qInfo("corruption not on the trade site: %s", qPrintable(v.toString())); continue; }
        QStringList ids = hit.owned.ids.value(u"enchant"_s);
        if (local && stats.findTradeText(text, u"enchant"_s, false, &hit)) ids << hit.owned.ids.value(u"enchant"_s);
        ids.removeDuplicates();
        // Some differ only in wording or roll, which the trade site can't tell apart.
        if (std::any_of(out.begin(), out.end(), [&](const Corruption &c) { return c.ids == ids; })) continue;
        out << Corruption{QString(v.toString()).replace(range, u"\\1–\\2"_s), ids};
    }
    if (!out.isEmpty() && (item.isArmour() || item.isWeapon())) out << Corruption{u"Extra rune socket"_s, {}, std::max(item.corrupted ? 0 : item.sockets, normalSockets(item.tradeCategory)) + 1};
    return out;
}

CorruptionCheck::CorruptionCheck(const SearchSpec &spec, const QVector<Corruption> &kinds) : m_spec(spec)
{
    m_spec.withCorruption = {};
    for (const Filter &f : m_spec.filters) if (f.kind == Filter::StatFilter && f.enabled) m_batch = std::max(3, m_batch - int(std::max<qsizetype>(1, f.ids.size())));
    for (const Corruption &c : kinds) {
        if (c.sockets) m_socket = int(m_kinds.size());
        m_kinds << Kind{c.ids, c.sockets, {}};
    }
    m_spec.brief = true;
    plan();
}

void CorruptionCheck::plan()
{
    qsizetype ids = 0;
    for (const Kind &k : m_kinds) ids += k.ids.size();
    m_steps = std::max(m_step, firstRound()) + std::min(6, int((ids + m_batch - 1) / m_batch) + 2);
}

bool CorruptionCheck::smaller()
{
    if (m_batch <= 2) return false;
    m_batch = std::max(2, m_batch - 2);
    plan();
    return true;
}

QVector<int> CorruptionCheck::batch() const
{
    QVector<int> open;
    for (int i = 0; i < m_kinds.size(); ++i) if (const Kind &k = m_kinds[i]; !k.ids.isEmpty() && !k.all && k.prices.size() < kEnough) open << i;
    std::stable_sort(open.begin(), open.end(), [this](int a, int b) { return m_kinds[a].tries < m_kinds[b].tries; });
    qsizetype ids = 0, n = 0;
    while (n < open.size() && ids + m_kinds[open[n]].ids.size() <= m_batch) ids += m_kinds[open[n++]].ids.size();
    return open.mid(0, n);
}

QJsonObject CorruptionCheck::query() const
{
    SearchSpec s = m_spec;
    if (m_step == Clean) s.corrupted = false;
    else {
        s.corrupted = true;
        if (m_step < firstRound()) s.minSockets = m_kinds[m_socket].sockets;
        else for (const int i : batch()) s.withCorruption << m_kinds[i].ids;
    }
    return s.toJson();
}

void CorruptionCheck::take(const QVector<TradeApi::Seen> &listings, int total)
{
    auto add = [](QVector<double> &to, double div) { to.insert(std::upper_bound(to.begin(), to.end(), div), div); };
    if (m_step < firstRound()) {
        for (const auto &l : listings) if (l.div > 0) add(m_step == Clean ? m_clean : m_kinds[m_socket].prices, l.div);
        ++m_step;
        if (m_step == firstRound() && std::none_of(m_kinds.begin(), m_kinds.end(), [](const Kind &k) { return !k.ids.isEmpty(); })) m_step = m_steps;
        return;
    }
    const QVector<int> asked = batch();
    double last = 0;
    for (const auto &l : listings) {
        last = std::max(last, l.div);
        if (l.div <= 0) continue;
        Kind *has = nullptr;
        int count = 0;
        for (Kind &k : m_kinds)
            if (std::any_of(k.ids.begin(), k.ids.end(), [&](const QString &id) { return l.enchants.contains(id); })) { has = &k; ++count; }
        if (count != 1) continue;                 // with two of them there is no telling which one is paid for
        const QString key = l.seller + u'|' + has->ids.first();
        if (m_seen.contains(key)) continue;       // each seller once
        m_seen.insert(key);
        add(has->prices, l.div);
    }
    for (const int i : asked) {
        Kind &k = m_kinds[i];
        ++k.tries;
        k.all = listings.size() >= total;
        k.floor = !k.all && k.prices.isEmpty() ? last : 0;
    }
    ++m_step;
    if (batch().isEmpty()) m_step = m_steps;
}

// The very cheapest is often bait, so the second of three.
double CorruptionCheck::price(const QVector<double> &sorted)
{
    return sorted.isEmpty() ? 0 : sorted[(std::min<qsizetype>(sorted.size(), kEnough) - 1) / 2];
}

CorruptionCheck::Result CorruptionCheck::result(int kind) const
{
    const Kind &k = m_kinds[kind];
    if (k.prices.isEmpty()) return {k.floor, 0, k.floor > 0};
    return {price(k.prices), int(k.prices.size()), false};
}
