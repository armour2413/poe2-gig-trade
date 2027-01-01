#include "identify.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

QJsonObject IdentifyCheck::query() const
{
    QJsonObject root = m_base, query = root["query"].toObject(), filters = query["filters"].toObject();
    QJsonObject misc = filters["misc_filters"].toObject(), options = misc["filters"].toObject();
    options["identified"_L1] = QJsonObject{{"option"_L1, m_step == 0 ? "false"_L1 : "true"_L1}};
    misc["filters"_L1] = options;
    filters["misc_filters"_L1] = misc;
    query["filters"_L1] = filters;
    QJsonArray mods;
    if (m_step >= 2 && m_step - 2 < m_rolls.size()) {
        const Roll &r = m_rolls[m_step - 2];
        mods << QJsonObject{{"id"_L1, r.id}, {"value"_L1, QJsonObject{{r.least ? "min"_L1 : "max"_L1, r.bound}}}};
    }
    query["stats"_L1] = QJsonArray{QJsonObject{{"type"_L1, "and"_L1}, {"filters"_L1, mods}}};
    root["query"_L1] = query;
    return root;
}

void IdentifyCheck::take(const QVector<TradeApi::Seen> &listings, int)
{
    if (m_done) return;
    QVector<double> prices;
    for (const auto &l : listings) if (l.div > 0) prices << l.div;
    std::sort(prices.begin(), prices.end());
    const Market market{prices.isEmpty() ? 0 : prices[prices.size() / 2], int(prices.size())}; // as in the headline: the median of ten
    if (m_step == 0) m_unidentified = market;
    else if (m_step == 1) {
        m_any = market;
        QSet<QString> kinds;
        const TradeApi::Seen *one = nullptr;
        for (const auto &l : listings) {
            if (l.div <= 0) continue;
            QStringList ids;
            for (const auto &m : l.mods) ids << m.id;
            ids.sort();
            kinds.insert(ids.join(u'|'));
            m_random |= l.veiled;
            one = &l;
        }
        m_random |= kinds.size() > 1;
        if (one && !m_random)
            for (const auto &m : one->mods) {
                Roll r;
                if (m_rolls.size() < kRolls && goodRoll(m, m_better ? m_better(m.id) : 1, &r)) m_rolls << r;
            }
        // Nothing to find out if there is no price to compare with, or if even a bad roll brings as much.
        if (!m_unidentified.trusted() || !m_any.trusted() || m_random || m_any.div >= m_unidentified.div) m_rolls.clear();
    } else m_rolls[m_step - 2].market = market;
    ++m_step;
    m_done = m_step >= 2 && m_step - 2 >= m_rolls.size();
}

double IdentifyCheck::identified() const
{
    double sum = m_any.div;
    for (const Roll &r : m_rolls)
        if (r.market.trusted() && r.market.div > m_any.div * 1.1) sum += r.chance * (r.market.div - m_any.div); // less is noise
    return sum;
}

IdentifyCheck::Verdict IdentifyCheck::verdict(double least) const
{
    if (!m_done || !m_unidentified.trusted() || !m_any.trusted()) return Unknown;
    const double as = m_unidentified.div, id = identified();
    const bool differs = std::abs(id - as) >= std::max(least, as * 0.1);
    if (id >= as) return differs ? Identify : Even;
    return m_random ? Gamble : differs ? Keep : Even;
}

bool IdentifyCheck::goodRoll(const TradeApi::SeenMod &mod, int better, Roll *out)
{
    if (!better || mod.ranges.isEmpty() || mod.ranges.size() > 2) return false;
    // Every value it can have; of two numbers ("Adds 5 to 9") the trade site looks at the average.
    QVector<double> values{0};
    bool rolls = false;
    for (const auto &[a, b] : mod.ranges) {
        const double lo = std::min(a, b), hi = std::max(a, b);
        rolls |= hi > lo;
        const bool whole = !mod.decimal && lo == std::floor(lo) && hi == std::floor(hi);
        const int steps = hi <= lo ? 0 : whole ? int(std::min(hi - lo, 200.0)) : 100;
        QVector<double> next;
        next.reserve(values.size() * (steps + 1));
        for (const double v : std::as_const(values))
            for (int i = 0; i <= steps; ++i) next << v + (steps ? lo + (hi - lo) * i / steps : lo) / double(mod.ranges.size());
        values = next;
    }
    if (!rolls) return false;
    if (better > 0) std::sort(values.begin(), values.end(), std::greater<>());
    else std::sort(values.begin(), values.end());
    const auto same = [](double x, double y) { return std::abs(x - y) < 1e-6; };
    qsizetype n = 0;                              // as many of the best as make up a fifth
    while (n < values.size() && (n < values.size() * 0.2 || same(values[n], values[n - 1]))) ++n;
    if (n >= values.size()) return false;
    out->id = mod.id;
    out->bound = std::round(values[n - 1] * 100) / 100;
    out->least = better > 0;
    out->chance = double(n) / double(values.size());
    out->text = mod.text;
    if (mod.ranges.size() == 1) {                 // "19% increased ..." -> "27-30% increased ..."
        static const QRegularExpression number(u"\\d+(\\.\\d+)?"_s);
        const double x = std::abs(out->bound), y = std::abs(values[0]);
        const QString range = same(x, y) ? QString::number(x) : QString::number(std::min(x, y)) + u'-' + QString::number(std::max(x, y));
        if (const auto m = number.match(mod.text); m.hasMatch()) out->text.replace(m.capturedStart(), m.capturedLength(), range);
    }
    return true;
}
