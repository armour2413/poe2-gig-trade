#pragma once
#include "net.h"
#include "query.h"

// What a Vaal Orb can do to an item (data/corruptions.json, see tools/mod-tiers.py).
struct Corruption { QString text; QStringList ids; int sockets = 0; }; // ids on the trade site, or that many sockets
QVector<Corruption> corruptionsFor(const Item &item, const StatDb &stats);

// Prices every corruption of a unique with a few searches. A search for "any of these corruptions" lists the cheapest
// copies; what they have is priced then and left out of the next search, which so gets to the more expensive ones.
// The ticked modifiers apply throughout: a corruption is worth little to know about on a copy with other rolls.
class CorruptionCheck {
public:
    CorruptionCheck() = default;
    CorruptionCheck(const SearchSpec &spec, const QVector<Corruption> &kinds);
    bool done() const { return m_step >= m_steps; }
    int step() const { return m_step; }
    int steps() const { return m_steps; }
    QJsonObject query() const;                    // the next search
    int pages() const { return m_step < firstRound() ? 1 : 3; }
    void take(const QVector<TradeApi::Seen> &listings, int total);

    struct Result { double div = 0; int seen = 0; bool over = false; }; // over: costs more than that; seen 0 and not over: none listed
    double clean() const { return m_clean.isEmpty() ? 0 : m_clean[m_clean.size() / 2]; } // as in the headline: the median of ten
    bool smaller();                               // the site found the search too complex; false if it can't be simpler
    Result result(int kind) const;
    static constexpr int kEnough = 3;             // listings needed to trust a price
private:
    enum { Clean = 0 };
    void plan();
    QVector<int> batch() const;                  // the kinds to search for next: as many as fit
    int firstRound() const { return m_socket >= 0 ? 2 : 1; }
    static double price(const QVector<double> &sorted);
    struct Kind { QStringList ids; int sockets; QVector<double> prices; double floor = 0; int tries = 0; bool all = false; }; // all: every copy was seen
    SearchSpec m_spec;
    QVector<Kind> m_kinds;
    QVector<double> m_clean;
    QSet<QString> m_seen;
    int m_batch = 8;                             // the trade site refuses searches with more than ten modifiers as too complex
    int m_socket = -1, m_step = 0, m_steps = 0;
};
