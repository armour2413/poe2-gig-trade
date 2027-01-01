#pragma once
#include "net.h"

// Is an unidentified unique worth more as it is, or identified? Compares what it goes for unidentified, identified with
// any roll, and with a good roll of each modifier, weighed by how likely that roll is.
class IdentifyCheck {
public:
    // The query finds the unique by name. better: 1 if a higher value of that modifier is the good one, -1 a lower, 0 unknown.
    using Better = std::function<int(const QString &id)>;
    IdentifyCheck() = default;
    IdentifyCheck(const QJsonObject &query, Better better) : m_base(query), m_better(std::move(better)) {}

    bool done() const { return m_done; }
    int step() const { return m_step; }
    int steps() const { return m_step < 2 ? 2 + kRolls : 2 + int(m_rolls.size()); }
    QJsonObject query() const;                    // the next search
    void take(const QVector<TradeApi::Seen> &listings, int total);

    struct Market { double div = 0; int seen = 0; bool trusted() const { return seen >= kEnough; } };
    struct Roll { QString id, text; double bound = 0; bool least = true; double chance = 0; Market market; }; // least: bound or more
    enum Verdict { Unknown, Identify, Keep, Even, Gamble };
    Verdict verdict(double least) const;          // least: a difference below that (in divine) doesn't matter
    double identified() const;                    // what to expect on average, a rough estimate
    const Market &asItIs() const { return m_unidentified; }
    const Market &anyRoll() const { return m_any; }
    const QVector<Roll> &rolls() const { return m_rolls; }
    bool random() const { return m_random; }      // copies have different modifiers

    // The roll that about a quarter of all copies reach. False if the modifier doesn't roll.
    static bool goodRoll(const TradeApi::SeenMod &mod, int better, Roll *out);
    static constexpr int kEnough = 3;             // listings needed to trust a price
    static constexpr int kRolls = 6;              // searches for modifiers, at most
private:
    QJsonObject m_base;
    Better m_better;
    Market m_unidentified, m_any;
    QVector<Roll> m_rolls;
    bool m_random = false, m_done = false;
    int m_step = 0;
};
