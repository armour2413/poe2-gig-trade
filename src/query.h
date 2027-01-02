#pragma once
#include "item.h"

// One line of the search panel.
struct Filter {
    enum Kind { StatFilter, Property, Toggle };
    Kind kind = StatFilter;
    QString label, tag;          // tag: implicit / fractured / rune / T1 ...
    bool enabled = false;
    bool hasValue = false, isMin = true, decimal = false;
    double value = 0;            // the item's value, as displayed
    double bound = 0;            // what is searched for, as displayed
    double sign = 1;             // displayed -> trade site
    QStringList ids;             // StatFilter
    QString group, key;          // Property: filter group and key; Toggle: key
    QVector<int> tiers;          // of the modifiers behind this line, best first
    double goodness = -1;        // 0..1 roll quality
    int parts = 0;               // a total: how many of the following lines it consists of
    bool craft = false;          // a modifier worth paying for on a base: ticked by "Search base"
    bool craftOnly = false;      // listed only then, because a total covers it otherwise
    bool part = false, open = false; // one of those lines; whether they are shown
    double boundMax = 0;         // Property: optional upper bound (0 = none)
    int most = 0;                // what makes sense to search for at most, and then 1 is the least (0 = anything)
};

struct SearchSpec {
    Item item;
    QVector<Filter> filters;
    bool searchable = false;     // false: price list only
    QString listing = QStringLiteral("securable");
    // For looking up corruptions, whatever the item itself is:
    std::optional<bool> corrupted;
    QStringList withCorruption;  // any of these
    int minSockets = 0;
    bool brief = false;          // leave out what isn't needed, to stay below the site's complexity limit
    QJsonObject toJson() const;
};

int normalSockets(const QString &tradeCategory);
SearchSpec buildSearch(const Item &item, double rangePercent);

// What a jewel is worth usually comes down to two modifiers that suit the same build. These are the searches for every
// two of them, at any roll, so that an answer also serves the next jewel with the same pair. Empty if there are fewer than three.
struct ModPair { int first, second; QString text, key; QJsonObject query; };   // first, second: rows in spec.filters
QVector<ModPair> jewelPairs(const SearchSpec &spec);
