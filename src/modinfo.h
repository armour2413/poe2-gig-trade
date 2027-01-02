#pragma once
#include <QHash>
#include <QString>
#include <QVector>
#include <optional>

// Works out a modifier's tier from its value, with the game's own ranges (data/tiers.json, see tools/mod-tiers.py).
class ModInfo {
public:
    static const ModInfo &instance();
    struct Tier { int tier = 0; double lo = 0, hi = 0; };
    // The tier this value belongs to on this kind of item (T1 is the best). Nothing if the value fits several.
    std::optional<Tier> tierOf(const QString &itemClass, const QString &text) const;
    QStringList texts(const QString &itemClass) const { return m_tiers.value(itemClass).keys(); } // "# to maximum Life"
private:
    ModInfo();
    struct Row { int tier; QVector<std::pair<double, double>> ranges; };
    QHash<QString, QHash<QString, QVector<Row>>> m_tiers;
};
