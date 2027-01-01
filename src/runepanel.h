#pragma once
#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>
#include <vector>

namespace tesseract { class TessBaseAPI; }

// One reward line of the expedition "Runeshape Combinations" panel.
struct RewardRow {
    QRect rect;        // text line, in image coordinates
    int panelRight = 0; // right edge of the panel strip, in image coordinates
    int qty = 1;
    bool qtyClear = false; // false when the "Nx" prefix could not be read
    QString raw;       // what OCR read
    QString name;      // matched known name, empty if nothing was close enough
    int level = 0;     // gem level if the line states one
    double score = 0;  // 0..1 similarity to `name`
    bool essence = false; // on the label of an imprisoned monster, not in the panel
};

// Fuzzy lookup of OCR text among known item names.
class NameMatcher {
public:
    void setNames(const QStringList &names);
    bool isEmpty() const { return m_entries.empty(); }
    // Returns the best match or an empty string.
    QString match(const QString &text, double *score) const;
    static QString normalize(const QString &s);
private:
    struct Entry { QString name; std::u16string key; QString digits; };
    std::vector<Entry> m_entries;
};

class RunePanelReader {
public:
    explicit RunePanelReader(const QString &tessdata = {}, int threads = 0);
    ~RunePanelReader();
    bool isReady() const { return m_ready; }
    // uiHeight: height of the game window in image pixels; the game scales its UI by it.
    QVector<RewardRow> read(const QImage &image, int uiHeight, const NameMatcher &names);
    static QVector<RewardRow> findLines(const QImage &image, int uiHeight);
    // Text in the blue of essence names, anywhere on screen.
    static QVector<QRect> findBlueLines(const QImage &image, int uiHeight);
    static int gemLevel(const QString &raw);
    static bool parseLine(const QString &text, int *qty, QString *rest);
private:
    static QVector<RewardRow> linesAtScreenEdge(const QImage &image, int uiHeight);
    void readRewards(QVector<RewardRow> &rows, const QImage &image, int uiHeight, const NameMatcher &names);
    QVector<RewardRow> readEssences(const QImage &image, int uiHeight, const NameMatcher &names);
    std::vector<std::unique_ptr<tesseract::TessBaseAPI>> m_engines;
    bool m_ready = false;
};
