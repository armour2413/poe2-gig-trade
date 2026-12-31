#include "modinfo.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

using namespace Qt::StringLiterals;

static QJsonObject resource(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

const ModInfo &ModInfo::instance()
{
    static const ModInfo info;
    return info;
}

ModInfo::ModInfo()
{
    const QJsonObject tiers = resource(u":/data/tiers.json"_s);
    for (auto c = tiers.begin(); c != tiers.end(); ++c) {
        const QJsonObject texts = c.value().toObject();
        for (auto t = texts.begin(); t != texts.end(); ++t)
            for (const auto v : t.value().toArray()) {
                const QJsonArray a = v.toArray();
                Row row{a[0].toInt(), {}};
                for (qsizetype i = 1; i < a.size(); ++i) row.ranges << std::pair{a[i].toArray()[0].toDouble(), a[i].toArray()[1].toDouble()};
                m_tiers[c.key()][t.key()] << row;
            }
    }
}

std::optional<ModInfo::Tier> ModInfo::tierOf(const QString &itemClass, const QString &text) const
{
    const auto table = m_tiers.constFind(itemClass);
    if (table == m_tiers.constEnd()) return {};
    static const QRegularExpression number(u"(?<![\\d)])[+-]?\\d+(?:\\.\\d+)?"_s);
    QVector<double> values;
    for (auto it = number.globalMatch(text); it.hasNext();) values << it.next().captured().toDouble();
    std::optional<Tier> found;
    for (const Row &r : table->value(QString(text).replace(number, u"#"_s))) {
        if (r.ranges.size() != values.size() || values.isEmpty()) continue;
        bool in = true;
        Tier t{r.tier, 0, 0};
        for (qsizetype i = 0; i < values.size(); ++i) {
            in = in && values[i] >= r.ranges[i].first && values[i] <= r.ranges[i].second;
            t.lo += r.ranges[i].first / double(values.size());
            t.hi += r.ranges[i].second / double(values.size());
        }
        if (!in) continue;
        if (found && found->tier != t.tier) return {};
        if (!found) found = t;
    }
    return found && found->tier ? found : std::nullopt;
}
