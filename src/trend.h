#pragma once
#include <QDate>
#include <QHash>
#include <QString>
#include <QVector>
#include <optional>

struct Day { QDate date; double rate = 0; };
using History = QHash<QString, QVector<Day>>;     // price in "divine", "chaos", "exalted", oldest day first

// Days since a currency was first traded, i.e. how old the league is.
int ageOf(const QVector<Day> &days);
// Change over the last n days as a fraction, or nothing if the history is too short.
std::optional<double> changeOver(const QVector<Day> &days, int n);

// Advice on converting currency. Only rules that held up in the past leagues poe.ninja still has daily
// prices for are here (Rise of the Abyssal, Fate of the Vaal and their HC versions, Runes of Aldur,
// Forbidden Rites). Tested and left out: selling chaos after it jumped (21 of 42, a coin flip).
struct Hint { QString title, detail; };
std::optional<Hint> buyChaosHint(const QVector<Day> &chaosPerDivine);
std::optional<Hint> sellExaltedHint(const QVector<Day> &exaltedPerDivine);

// About three round numbers inside [low, high], for the axis.
QVector<double> axisTicks(double low, double high);
