#pragma once
#include "net.h"
#include "query.h"

// What makes a kind of tablet sell for more? Compares what is on cheap ones with what is on expensive ones, then looks up
// the price of what stands out: high rolls of one modifier, and pairs. A common modifier at any roll is worth nothing by
// itself, however often it is on expensive ones. The answer serves every tablet of that kind.
class TabletCheck {
public:
    using Better = std::function<int(const QString &id)>; // as for IdentifyCheck
    TabletCheck() = default;
    TabletCheck(const SearchSpec &tablet, Better better); // any tablet of the kind; its own modifiers don't matter
    static bool applies(const Item &item) { return item.category == QLatin1String("TowerAugment") && item.rarity != QLatin1String("Unique") && !item.base.isEmpty(); }

    bool done() const { return m_done; }
    int step() const { return m_step; }
    int steps() const { return kSamples + (m_step < kSamples ? kSingles + kPairs : int(m_wants.size())); }
    int pages() const { return m_step < kSamples ? 3 : 1; }
    QJsonObject query() const;                    // the next search
    void take(const QVector<TradeApi::Seen> &listings);

    struct Want {
        QStringList ids;                          // one modifier, or two that have to be together
        QString text;
        QStringList find;                         // for the game's search, one for each modifier
        bool rolled = false, least = true;        // only from this roll on; least: that or more
        double bound = 0;
        double div = 0;
        int seen = 0;
        bool priced = false;
    };
    const QVector<Want> &wants() const { return m_wants; }
    double cheap() const { return m_cheap; }      // what one with any modifiers goes for
    bool worth(const Want &want, double least) const; // least: a difference below that (in divine) doesn't matter
    static bool has(const SearchSpec &tablet, const Want &want);

    // The shortest text that finds this modifier, and no other one of a tablet, in the game's search.
    static QString pattern(const QString &text);
    // The same for some rolls only: "55-60% increased ..."
    static QString rollPattern(const QString &text);

    QJsonObject toJson() const;                   // of a finished one
    static TabletCheck fromJson(const QJsonObject &o);
    static constexpr int kEnough = 3;             // listings needed to trust a price
    static constexpr int kSamples = 3, kSingles = 4, kPairs = 6; // searches
private:
    void choose();
    struct Count { TradeApi::SeenMod mod; int cheap = 0, dear = 0; };
    QJsonObject m_base;
    Better m_better;
    QHash<QString, Count> m_counts;               // by modifier
    QHash<std::pair<QString, QString>, std::pair<int, int>> m_together; // on cheap ones, on expensive ones
    int m_cheapSeen = 0, m_dearSeen = 0;
    QVector<Want> m_wants;
    double m_cheap = 0;
    bool m_done = false;
    int m_step = 0;
};
