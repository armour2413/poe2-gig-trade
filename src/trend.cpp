#include "trend.h"
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

int ageOf(const QVector<Day> &d) { return d.isEmpty() ? 0 : int(d.first().date.daysTo(d.last().date)); }

std::optional<double> changeOver(const QVector<Day> &d, int n)
{
    if (ageOf(d) < n) return {};
    const QDate then = d.last().date.addDays(-n);
    for (auto it = d.rbegin(); it != d.rend(); ++it)
        if (it->date <= then) return it->rate > 0 ? std::optional(d.last().rate / it->rate - 1) : std::nullopt;
    return {};
}

std::optional<Hint> buyChaosHint(const QVector<Day> &d)
{
    // The first week of a league is too wild for any rule.
    const auto c = changeOver(d, 3);
    if (!c || *c < 0.15 || ageOf(d) < 7) return {};
    return Hint{u"Good moment to turn divine into chaos"_s,
                u"A divine buys %1% more chaos than 3 days ago. After drops like this in past leagues, chaos was worth more 5 days later 24 of 33 times (typically +8%, worst case -25%)."_s.arg(std::round(*c * 100))};
}

std::optional<Hint> sellExaltedHint(const QVector<Day> &d)
{
    const int age = ageOf(d);
    if (age < 3 || age > 24) return {};
    return Hint{u"Turn spare exalted into divine"_s,
                u"Exalted usually loses value in the first weeks of a league: in past leagues, a divine cost more exalted a week later 22 of 24 times."_s};
}

QVector<double> axisTicks(double low, double high)
{
    if (!(high > low)) return {};
    const double raw = (high - low) / 3, mag = std::pow(10, std::floor(std::log10(raw)));
    double step = mag * 10;
    for (const double m : {1.0, 2.0, 5.0}) if (raw <= m * mag) { step = m * mag; break; }
    QVector<double> t;
    for (double i = std::ceil(low / step - 1e-9); i * step <= high + step * 1e-9; ++i) t << i * step;
    return t;
}
