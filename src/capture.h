#pragma once
#include <QImage>
#include <QRect>
#include <QVector>
class GameLink;
// Takes a picture of the game window. Tries KWin's screenshot service, then X11, then grim.
// Blocking; call from a worker thread. `error` explains the failure if the result is null.
QImage captureKWin(QString *error);
QImage captureGrim(const QRect &area);
bool looksBlank(const QImage &image);
// Whether any of the areas looks different, ignoring slight noise.
bool areasChanged(const QImage &before, const QImage &after, const QVector<QRect> &areas);
