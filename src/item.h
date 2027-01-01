#pragma once
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

// ---- stat database -------------------------------------------------------

struct StatMatcher { QString text, advanced; bool negate = false; std::optional<double> value; };

struct Stat {
    QString ref;
    int better = 1;                  // 1 higher is better, -1 lower is better, 0 not comparable
    bool dp = false, inverted = false, option = false;
    QVector<StatMatcher> matchers;
    QMap<QString, QStringList> ids;  // mod type -> trade ids
};

struct StatGroup { QString strategy; QVector<QJsonValue> test; QVector<Stat> stats; };

class StatDb {
public:
    bool loadBundled(const QByteArray &ndjson);
    // The trade site's own stat list; covers stats newer than the bundled data.
    void loadTradeStats(const QByteArray &json);
    struct Hit { const Stat *stat = nullptr; const StatMatcher *matcher = nullptr; Stat owned; StatMatcher ownedMatcher; };
    bool find(const QString &text, const QString &type, const QString &category, const QString &rarity,
              const QString &refName, Hit *out) const;
    bool findTradeText(const QString &text, const QString &type, bool local, Hit *out) const;
    int betterOf(const QString &tradeId) const;      // as Stat::better, for the value the trade site uses; 0 if unknown
    int size() const { return int(m_groups.size()); }
private:
    std::vector<StatGroup> m_groups;
    QHash<QString, int> m_byText;
    QHash<QString, QString> m_trade; // "type\ntext" -> id
};

// ---- item ----------------------------------------------------------------

struct Mod {
    QString text;                    // as printed, without roll ranges
    QString type;                    // explicit, implicit, fractured, rune, ...
    int tier = 0;
    QString generation;              // prefix / suffix / unique
    Stat stat;
    StatMatcher matcher;
    bool known = false, hasRoll = false, hasBounds = false, decimal = false;
    double value = 0, lo = 0, hi = 0; // canonical, i.e. after negation
};

struct Item {
    QString raw, itemClass, rarity, name, base;
    QString category;                // name used by the stat data ("Body Armour", "Ring", ...)
    QString tradeCategory;           // trade site category id
    int ilvl = 0, quality = 0, sockets = 0, stack = 1, gemLevel = 0, gemSockets = 0, tier = 0, areaLevel = 0, unidTier = 0;
    bool corrupted = false, twiceCorrupted = false, mirrored = false, sanctified = false, unidentified = false, fractured = false;
    double ar = 0, ev = 0, es = 0, ward = 0, block = 0, spirit = 0;
    double phys = 0, fire = 0, cold = 0, lightning = 0, chaos = 0, crit = 0, aps = 0, reload = 0;
    QVector<Mod> mods;
    QStringList unknownMods;
    bool isWeapon() const { return tradeCategory.startsWith(QLatin1String("weapon")); }
    bool isArmour() const { return tradeCategory.startsWith(QLatin1String("armour")) && tradeCategory != QLatin1String("armour.quiver"); }
    bool isGem() const { return rarity == QLatin1String("Gem"); }
};

// Base types and uniques known to the trade site.
struct ItemCatalog {
    QSet<QString> bases;
    QMultiHash<QString, QString> uniquesByBase; // base -> unique names
    QStringList uniquesOn(const QString &base) const; // by name, each once
    QStringList names;                          // everything a reward line could say
    QHash<QString, QString> tagByName;          // currency-like items
    void load(const QByteArray &itemsJson, const QByteArray &staticJson);
    QString baseIn(const QString &magicName) const;
};

class ItemParser {
public:
    ItemParser(const StatDb &stats, const ItemCatalog &catalog) : m_stats(stats), m_catalog(catalog) {}
    static bool looksLikeItem(const QString &text);
    std::optional<Item> parse(const QString &text) const;
private:
    void parseMods(Item &item, const QStringList &lines, const QString &type, const QString &generation, int tier, bool strict) const;
    bool parseStat(const Item &item, const QString &line, const QString &type, Mod *out) const;
    const StatDb &m_stats;
    const ItemCatalog &m_catalog;
};
