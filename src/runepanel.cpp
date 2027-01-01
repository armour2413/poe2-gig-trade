#include "runepanel.h"
#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <tesseract/baseapi.h>
#include <map>
#include <thread>

// ---------------------------------------------------------------- NameMatcher

QString NameMatcher::normalize(const QString &s)
{
    QString out;
    out.reserve(s.size());
    for (QChar c : s.normalized(QString::NormalizationForm_KD))
        if (c.isLetterOrNumber() && c.unicode() < 128) out += c.toLower();
    return out;
}

static QString digitsOf(const QString &s)
{
    QString d;
    for (QChar c : s) if (c.isDigit()) d += c;
    return d;
}

void NameMatcher::setNames(const QStringList &names)
{
    m_entries.clear();
    m_entries.reserve(names.size());
    QSet<QString> seen;
    for (const QString &n : names) {
        const QString key = normalize(n);
        if (key.size() < 4 || seen.contains(key)) continue;
        seen.insert(key);
        m_entries.push_back({n, key.toStdU16String(), digitsOf(key)});
    }
}

static int editDistance(const std::u16string &a, const std::u16string &b, int limit)
{
    thread_local std::vector<int> prev, cur;
    prev.resize(b.size() + 1);
    cur.resize(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = int(j);
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = int(i);
        int best = cur[0];
        for (size_t j = 1; j <= b.size(); ++j) {
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] != b[j - 1])});
            best = std::min(best, cur[j]);
        }
        if (best > limit) return limit + 1;
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

QString NameMatcher::match(const QString &text, double *score) const
{
    if (score) *score = 0;
    const QString normalized = normalize(text);
    const std::u16string key = normalized.toStdU16String();
    if (key.size() < 4) return {};
    const QString digits = digitsOf(normalized);
    double best = 0.80; // below this it is a guess, and a wrong price is worse than none
    const Entry *hit = nullptr;
    for (const Entry &e : m_entries) {
        const double longest = double(std::max(key.size(), e.key.size()));
        if (std::abs(double(key.size()) - double(e.key.size())) / longest > 0.2) continue;
        const int limit = int(longest * (1.0 - best));
        const int d = editDistance(key, e.key, limit);
        if (d > limit) continue;
        const double s = 1.0 - d / longest;
        if (!hit || s > best) { best = s; hit = &e; }
    }
    if (!hit) return {};
    // "(Level 19)" and "(Level 20)" differ by one character and by a lot of money.
    if (!hit->digits.isEmpty() && hit->digits != digits) return {};
    if (score) *score = best;
    return hit->name;
}

// ---------------------------------------------------------------- panel layout

namespace {
struct Gray {
    int w = 0, h = 0;
    std::vector<uchar> lum, paper;
    uchar at(int x, int y) const { return lum[size_t(y) * w + x]; }
    bool isPaper(int x, int y) const { return paper[size_t(y) * w + x]; }
};

Gray toGray(const QImage &src)
{
    const QImage img = src.convertToFormat(QImage::Format_RGB32);
    Gray g;
    g.w = img.width();
    g.h = img.height();
    g.lum.resize(size_t(g.w) * g.h);
    g.paper.resize(g.lum.size());
    for (int y = 0; y < g.h; ++y) {
        auto *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for (int x = 0; x < g.w; ++x) {
            const int r = qRed(line[x]), gr = qGreen(line[x]), b = qBlue(line[x]);
            const int l = (r * 77 + gr * 150 + b * 29) >> 8;
            const int sat = std::max({r, gr, b}) - std::min({r, gr, b});
            g.lum[size_t(y) * g.w + x] = uchar(l);
            // Light parchment: bright (up to plain white with some display settings), close to grey, never bluish.
            g.paper[size_t(y) * g.w + x] = l > 105 && sat < 75 && b <= r + 12;
        }
    }
    return g;
}

} // namespace

// Distance between two rows of the panel, as a share of the UI height.
static constexpr double kRowPitch = 0.0438;
// Where the strips end when the panel is open at the left edge of the screen, just inside their right edge
// (0.4993 to 0.5009 measured at 1080, 1392 and 1408).
static constexpr double kStripsRight = 0.4990;

// The text lines on strips that span L to R.
static QVector<RewardRow> linesAt(const Gray &g, double H, int L, int R)
{
    QVector<RewardRow> rows;
    // 2. Text is right-aligned, so every line leaves ink in a narrow window at the right edge.
    const int margin = std::max(2, int(H * 0.0035));
    const int winL = std::max(L, R - int(H * 0.075)), winR = R - margin;
    enum { Clean, Ink, Gap };
    std::vector<char> kind(g.h);
    for (int y = 0; y < g.h; ++y) {
        int dark = 0, paper = 0;
        for (int x = winL; x <= winR; ++x) {
            dark += g.at(x, y) < 82;
            paper += g.isPaper(x, y);
        }
        const int n = winR - winL + 1;
        kind[y] = paper < n * 0.35 ? Gap : dark >= 2 ? Ink : Clean;
    }

    const int minH = std::max(4, int(H * 0.006)), maxH = int(H * 0.027), join = std::max(1, int(H * 0.0025));
    for (int y = 0; y < g.h;) {
        if (kind[y] != Ink) { ++y; continue; }
        int top = y, bottom = y;
        for (int k = y + 1; k < g.h && k - bottom <= join + 1 && kind[k] != Gap; ++k)
            if (kind[k] == Ink) bottom = k;
        y = bottom + 1;
        if (bottom - top + 1 < minH || bottom - top + 1 > maxH) continue;

        // Grow to a full line box, but never across the dark gap between strips.
        const int pad = int(H * 0.007);
        int t = top, b = bottom;
        while (t > 0 && top - t < pad && kind[t - 1] != Gap) --t;
        while (b < g.h - 1 && b - bottom < pad && kind[b + 1] != Gap) ++b;
        // A line cut in half by the scroll edge has no clean paper above or below it.
        // (A full-height line whose descender touches the strip's edge is still fine.)
        if ((top - t < 2 || b - bottom < 2) && bottom - top + 1 < H * 0.0115) continue;

        // 3. Walk left from the edge until a gap wider than a word space, or a rune tile's border.
        const int wordGap = std::max(5, int(std::lround(H * 0.0130)));
        // How bright this strip's paper is, to tell a tile's border from it even when neither is dark.
        std::vector<uchar> box;
        for (int yy = t; yy <= b; ++yy) for (int xx = winL; xx <= winR; xx += 2) box.push_back(g.at(xx, yy));
        std::nth_element(box.begin(), box.begin() + box.size() * 3 / 4, box.end());
        // Normal captures have dark borders already and textured paper that would only confuse this.
        const int paper = box[box.size() * 3 / 4], border = paper > 215 ? int(paper * 0.80) : 0;
        int x = winR, first = winR, lastInk = winR + 1, inkCols = 0;
        for (; x > L; --x) {
            int run = 0, longest = 0, dark = 0, dim = 0;
            for (int yy = t; yy <= b; ++yy) {
                dim += g.at(x, yy) < border;
                if (g.at(x, yy) < 95) { ++dark; longest = std::max(longest, ++run); } else run = 0;
            }
            if (longest >= (b - t + 1) * 0.82 || dim >= (b - t + 1) * 0.97) break; // tile frame
            if (dark) { first = x; lastInk = x; ++inkCols; }
            else if (inkCols && lastInk - x > wordGap) break;
        }
        if (inkCols < int(H * 0.02)) continue;
        RewardRow row;
        row.panelRight = R;
        row.rect = QRect(QPoint(first, t), QPoint(winR, b));
        rows.push_back(row);
    }
    return rows;
}

QVector<RewardRow> RunePanelReader::findLines(const QImage &image, int uiHeight)
{
    QVector<RewardRow> rows;
    if (image.isNull() || uiHeight < 400) return rows;
    const Gray g = toGray(image);
    const double H = uiHeight;

    // 1. Find the strips. The frame around them is almost as light, separated only by a thin
    //    shadow, so vote for right and left edges of clean runs separately and accept the pair
    //    that is exactly one strip width apart (0.455 of the UI height at every resolution).
    const int width = int(std::lround(H * 0.455)), minRun = int(H * 0.10), slack = std::max(3, int(H * 0.006));
    std::vector<int> rightVotes(g.w + 1), leftVotes(g.w + 1);
    for (int y = 0; y < g.h; ++y) {
        int start = -1, last = -3;
        for (int x = 0; x <= g.w; ++x) {
            const bool paper = x < g.w && g.isPaper(x, y);
            if (paper && x - last <= 2) { last = x; continue; }
            if (!paper && x < g.w) continue;
            if (start >= 0 && last - start >= minRun) { ++rightVotes[last]; ++leftVotes[start]; }
            start = last = x;
        }
    }
    auto sum = [&](const std::vector<int> &v, int from, int to) {
        int n = 0;
        for (int i = std::max(0, from); i <= std::min(g.w - 1, to); ++i) n += v[i];
        return n;
    };
    auto peak = [&](const std::vector<int> &v, int from, int to) {
        int at = std::max(0, from);
        for (int i = at; i <= std::min(g.w - 1, to); ++i) if (v[i] > v[at]) at = i;
        return at;
    };
    const int spread = std::max(1, int(H * 0.0015));
    int R = -1, L = -1;
    // Looks only at pixels brighter than `level` for the right edge, and accepts any step from the
    // dark border to something light one strip width further left.
    auto findStrips = [&](int level, int minVotes) {
        std::vector<int> votes(g.w + 1);
        for (int y = 0; y < g.h; ++y) {
            int start = -1, last = -3;
            for (int x = 0; x <= g.w; ++x) {
                const bool strip = x < g.w && g.isPaper(x, y) && g.at(x, y) > level;
                if (strip && x - last <= 2) { last = x; continue; }
                if (!strip && x < g.w) continue;
                if (start >= 0 && last - start >= minRun && last - width >= slack + 2) {
                    bool dark = false, step = false;
                    for (int i = last - width - slack - 2; i <= last - width + slack && !step; ++i) {
                        if (g.at(i, y) < 88) dark = true;
                        else if (dark && g.at(i, y) > 98) step = true;
                    }
                    if (step) ++votes[last];
                }
                start = last = x;
            }
        }
        for (int x = width; x < g.w; ++x)
            if (const int n = sum(votes, x - spread, x + spread); n > minVotes) { minVotes = n; R = peak(votes, x - spread, x + spread); }
        if (R >= 0) L = R - width;
    };
    // The strips are always clearly brighter than the frame around them, but how bright depends on the
    // display settings (185 to 245 seen). Start strict, so the frame can't pass for a strip.
    for (int level : {195, 160}) if (R < 0) findStrips(level, int(H * 0.05));

    int bestVotes = std::max(8, int(H * 0.012));
    const bool found = R >= 0;
    for (int x = std::min(g.w - 1, int(width * 0.9)); x < g.w && !found; ++x) {
        const int r = sum(rightVotes, x - spread, x + spread);
        if (r <= bestVotes) continue;
        const int l = x - width;
        // A capture cropped inside the panel has no left edge to offer.
        const int left = l <= slack ? r : sum(leftVotes, l - slack, l + slack);
        if (const int votes = std::min(r, left * 2); votes > bestVotes) {
            bestVotes = votes;
            R = peak(rightVotes, x - spread, x + spread);
            L = l <= 0 ? 0 : peak(leftVotes, l - slack, l + slack);
        }
    }
    // Short lists: the framed rune tiles hide nearly all of the left edge, so there are no clean runs.
    if (R < 0) findStrips(128, std::max(16, int(H * 0.02)));

    // Sand, stone and other light scenery can out-vote a dim panel. So look at the runner-ups as well, and let the
    // lines found there decide: the panel's are evenly spaced, scenery's aren't.
    std::vector<int> edges;
    if (R >= 0) edges.push_back(R);
    std::vector<std::pair<int, int>> ranked;             // votes, right edge
    for (int x = std::min(g.w - 1, int(width * 0.9)); x < g.w - 1; ++x) {
        const int votes = sum(rightVotes, x - spread, x + spread);
        if (votes > std::max(8, int(H * 0.012)) && x == peak(rightVotes, x - slack, x + slack)) ranked.push_back({votes, x});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (const auto &[votes, x] : ranked) if (edges.size() < 12) edges.push_back(x);
    int bestEven = -1;
    for (const int edge : edges) {
        const bool chosen = edge == R;
        // Another edge of the panel that was found already would only cut off its text.
        if (!chosen && !rows.isEmpty() && std::abs(edge - rows.first().panelRight) < H * 0.1) continue;
        const QVector<RewardRow> lines = linesAt(g, H, chosen ? L : std::max(0, edge - width), edge);
        int even = 0;
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const double steps = (lines[i].rect.center().y() - lines[i - 1].rect.center().y()) / (H * kRowPitch);
            even += std::abs(steps - 1) < 0.06;
        }
        if (even > bestEven && (chosen || even >= 2 || (even > 0 && rows.isEmpty()))) { bestEven = even; rows = lines; }
    }
    return rows;
}

QVector<RewardRow> RunePanelReader::linesAtScreenEdge(const QImage &image, int uiHeight)
{
    const int right = int(std::lround(uiHeight * kStripsRight));
    if (image.isNull() || uiHeight < 400 || right >= image.width()) return {};
    return linesAt(toGray(image), uiHeight, right - int(std::lround(uiHeight * 0.455)), right);
}

// ---------------------------------------------------------------- OCR

RunePanelReader::RunePanelReader(const QString &tessdata, int threads)
{
    if (threads <= 0) threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 8);
    qputenv("OMP_THREAD_LIMIT", "1"); // one engine per thread is far faster than OpenMP inside one
    // The AppImage brings its own language data; otherwise Tesseract looks where the system keeps it.
    const QString bundled = QCoreApplication::instance() ? QCoreApplication::applicationDirPath() + QStringLiteral("/../share/tessdata") : QString();
    const QByteArray path = (tessdata.isEmpty() && QFile::exists(bundled + QStringLiteral("/eng.traineddata")) ? bundled : tessdata).toUtf8();
    std::vector<std::thread> pool;
    m_engines.resize(threads);
    std::atomic<int> failed{0};
    for (int i = 0; i < threads; ++i) {
        pool.emplace_back([&, i] {
            auto api = std::make_unique<tesseract::TessBaseAPI>();
            if (api->Init(path.isEmpty() ? nullptr : path.constData(), "eng", tesseract::OEM_LSTM_ONLY)) {
                ++failed;
                return;
            }
            api->SetPageSegMode(tesseract::PSM_SINGLE_LINE);
            api->SetVariable("load_system_dawg", "0");
            api->SetVariable("debug_file", "/dev/null");
            m_engines[i] = std::move(api);
        });
    }
    for (auto &t : pool) t.join();
    m_ready = failed == 0;
}

RunePanelReader::~RunePanelReader() = default;

int RunePanelReader::gemLevel(const QString &raw)
{
    static const QRegularExpression re(QStringLiteral("evel\\s+(\\d{1,2})\\s*:"));
    return re.match(raw).captured(1).toInt();
}

bool RunePanelReader::parseLine(const QString &text, int *qty, QString *rest)
{
    const QString s = text.simplified();
    *qty = 1;
    // Gems carry no quantity; "Skill Level 20: Skyfall" is listed as "Skill: Skyfall".
    static const QRegularExpression gem(QStringLiteral("(Skill|Spirit|Support)(?:\\s+Level\\s+\\S+?)?\\s*:\\s*(.+)$"));
    if (const auto m = gem.match(s); m.hasMatch()) {
        *rest = m.captured(1) + QStringLiteral(": ") + m.captured(2);
        return true;
    }
    // The game's old-style "1" is regularly read as l, I, i, t or ].
    static const QRegularExpression re(QStringLiteral("(?:^|\\s)([0-9lIiTtJ|\\]\\[]{1,2})\\s?[xX×]\\s*(?=\\S{2})(.*)$"));
    if (const auto m = re.match(s); m.hasMatch()) {
        QString digits;
        for (QChar c : m.captured(1)) digits += c.isDigit() ? c : QChar(u'1');
        *qty = std::max(1, digits.toInt());
        *rest = m.captured(2);
        return true;
    }
    static const QRegularExpression junk(QStringLiteral("^\\S{1,3}[xX×]\\s+"));
    *rest = QString(s).remove(junk);
    return false;
}

static QImage prepareLine(const QImage &image, const QRect &rect, int uiHeight, double letterScale)
{
    const int side = std::max(3, int(uiHeight * 0.003));
    QImage crop = image.copy(rect.adjusted(-side, 0, 0, 0)).convertToFormat(QImage::Format_Grayscale8);
    // Bring every resolution to the same letter size before recognition.
    const double scale = letterScale * 1440.0 / uiHeight;
    crop = crop.scaled(int(crop.width() * scale), int(crop.height() * scale), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    // Flatten the parchment texture: paper to white, ink to black.
    int hist[256] = {};
    for (int y = 0; y < crop.height(); ++y)
        for (int x = 0; x < crop.width(); ++x) hist[crop.constScanLine(y)[x]]++;
    const int total = crop.width() * crop.height();
    int lo = 0, hi = 255, acc = 0;
    for (int i = 0; i < 256; ++i) { acc += hist[i]; if (acc > total * 0.02) { lo = i; break; } }
    acc = 0;
    for (int i = 0; i < 256; ++i) { acc += hist[i]; if (acc > total * 0.45) { hi = i; break; } }
    const double k = 255.0 / std::max(20, int((hi - lo) * 0.85));
    const int pad = 14;
    QImage out(crop.width() + pad * 2, crop.height() + pad * 2, QImage::Format_Grayscale8);
    out.fill(255);
    for (int y = 0; y < crop.height(); ++y) {
        const uchar *s = crop.constScanLine(y);
        uchar *d = out.scanLine(y + pad) + pad;
        for (int x = 0; x < crop.width(); ++x) d[x] = uchar(std::clamp(int((s[x] - lo) * k), 0, 255));
    }
    return out;
}

// The game's colour for magic text is (136, 136, 255); edges of letters are darker but keep the hue.
static bool isMagicBlue(QRgb p)
{
    const int r = qRed(p), g = qGreen(p), b = qBlue(p);
    return b >= 105 && b - std::max(r, g) >= b * 0.28 && std::min(r, g) >= b * 0.30 && std::abs(r - g) <= 12 + b * 0.06;
}

QVector<QRect> RunePanelReader::findBlueLines(const QImage &source, int uiHeight)
{
    if (source.isNull() || uiHeight < 400) return {};
    const QImage image = source.convertToFormat(QImage::Format_RGB32);
    const double H = uiHeight;
    const int gap = std::max(4, int(H * 0.012)), rise = std::max(1, int(H * 0.0015)); // word space, gaps inside letters
    struct Box { int l, t, r, b, ink; };
    QVector<Box> open, closed;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        QVector<Box> runs;
        for (int x = 0; x < image.width(); ++x) {
            if (!isMagicBlue(line[x])) continue;
            if (!runs.isEmpty() && x - runs.last().r <= gap) { runs.last().r = x; ++runs.last().ink; }
            else runs << Box{x, y, x, y, 1};
        }
        for (Box run : std::as_const(runs)) {
            for (qsizetype i = open.size() - 1; i >= 0; --i) {
                const Box &o = open[i];
                if (o.l > run.r + gap || o.r < run.l - gap) continue;
                run = {std::min(o.l, run.l), std::min(o.t, run.t), std::max(o.r, run.r), y, o.ink + run.ink};
                open.removeAt(i);
            }
            open << run;
        }
        for (qsizetype i = open.size() - 1; i >= 0; --i) if (y - open[i].b > rise) { closed << open[i]; open.removeAt(i); }
    }
    closed << open;
    QVector<QRect> out;
    for (const Box &c : std::as_const(closed)) {
        const int w = c.r - c.l + 1, h = c.b - c.t + 1;
        if (h < H * 0.008 || h > H * 0.024 || w < H * 0.075 || w > H * 0.45 || c.ink < w * h * 0.08) continue;
        out << QRect(QPoint(c.l, c.t), QPoint(c.r, c.b));
    }
    std::sort(out.begin(), out.end(), [](const QRect &a, const QRect &b) { return a.top() < b.top(); });
    return out.mid(0, 24);
}

QVector<RewardRow> RunePanelReader::readEssences(const QImage &image, int uiHeight, const NameMatcher &names)
{
    QVector<RewardRow> rows;
    if (!m_ready) return rows;
    for (const QRect &rect : findBlueLines(image, uiHeight)) {
        const int pad = std::max(3, uiHeight / 350);
        QImage crop = image.copy(rect.adjusted(-pad, -pad, pad, pad)).convertToFormat(QImage::Format_RGB32);
        // Dark letters on white, from the hue alone: what shines through the label doesn't matter then.
        QImage ink(crop.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < crop.height(); ++y) {
            const QRgb *s = reinterpret_cast<const QRgb *>(crop.constScanLine(y));
            for (int x = 0; x < crop.width(); ++x) ink.scanLine(y)[x] = uchar(255 - std::clamp((qBlue(s[x]) - std::max(qRed(s[x]), qGreen(s[x])) - 15) * 255 / 95, 0, 255));
        }
        for (const double letters : {2.1, 2.7, 1.6}) {
            const QImage line = prepareLine(ink, ink.rect(), uiHeight, letters);
            auto *api = m_engines.front().get();
            api->SetPageSegMode(tesseract::PSM_SINGLE_LINE);
            api->SetImage(line.constBits(), line.width(), line.height(), 1, int(line.bytesPerLine()));
            api->SetSourceResolution(300);
            char *text = api->GetUTF8Text();
            const QString raw = QString::fromUtf8(text).simplified();
            delete[] text;
            double score = 0;
            const QString name = names.match(raw, &score);
            if (!name.contains(QLatin1String("Essence"))) { if (!raw.contains(QLatin1String("ssence"), Qt::CaseInsensitive)) break; continue; }
            RewardRow row;
            row.rect = rect;
            row.raw = raw;
            row.name = name;
            row.score = score;
            row.qtyClear = row.essence = true;
            rows << row;
            break;
        }
    }
    // The essence's icon follows its name. Prices go in one column behind the longest.
    int right = 0;
    for (const RewardRow &r : std::as_const(rows)) right = std::max(right, r.rect.right());
    for (RewardRow &r : rows) r.panelRight = right + int(uiHeight * 0.008);
    return rows;
}

static QImage brightened(const QImage &source, double gain)
{
    QImage out = source.convertToFormat(QImage::Format_RGB32);
    uchar table[256];
    for (int i = 0; i < 256; ++i) table[i] = uchar(std::min(255, int(i * gain)));
    for (int y = 0; y < out.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) line[x] = qRgb(table[qRed(line[x])], table[qGreen(line[x])], table[qBlue(line[x])]);
    }
    return out;
}

// How bright the paper behind the recognised rows is.
static int paperLevel(const QImage &image, const QVector<RewardRow> &rows)
{
    std::vector<int> values;
    for (const RewardRow &r : rows) {
        if (r.name.isEmpty()) continue;
        const QRect box = r.rect & image.rect();
        for (int y = box.top(); y <= box.bottom(); y += 2) for (int x = box.left(); x <= box.right(); x += 3) values.push_back(qGray(image.pixel(x, y)));
    }
    if (values.empty()) return 0;
    std::nth_element(values.begin(), values.begin() + values.size() * 3 / 4, values.end());
    return values[values.size() * 3 / 4];
}

QVector<RewardRow> RunePanelReader::read(const QImage &image, int uiHeight, const NameMatcher &names)
{
    const auto count = [](const QVector<RewardRow> &rows) { return std::count_if(rows.begin(), rows.end(), [](const RewardRow &r) { return !r.name.isEmpty(); }); };
    // The game can show the panel much darker than usual. Judging its paper by fixed limits fails then,
    // so bring dark ones back to normal brightness.
    const auto rewards = [&](const QImage &part, bool atScreenEdge) {
        QVector<RewardRow> best;
        qsizetype most = -1;
        for (const double gain : {1.0, 1.6, 2.5}) {
            const QImage bright = gain == 1.0 ? part : brightened(part, gain);
            QVector<RewardRow> rows = findLines(bright, uiHeight);
            const bool expected = !rows.isEmpty() && std::abs(rows.first().panelRight - uiHeight * kStripsRight) < uiHeight * 0.006;
            readRewards(rows, bright, uiHeight, names);
            // With a short list, the empty parchment below it can pass for the strips. So look where they should be, too.
            if (atScreenEdge && !expected) {
                QVector<RewardRow> there = linesAtScreenEdge(bright, uiHeight);
                readRewards(there, bright, uiHeight, names);
                if (count(there) > count(rows)) rows = there;
            }
            const qsizetype named = count(rows);
            if (named > most) { most = named; best = rows; }
            if (named && paperLevel(bright, rows) >= 150) break;
        }
        return best;
    };
    const auto essences = readEssences(image, uiHeight, names);
    // The panel opens at the left edge of the screen. Looking only there keeps the scenery beside it, which can
    // look like paper, out of the picture.
    const int side = int(uiHeight * 0.56);
    if (image.width() > side * 1.5) {
        const QVector<RewardRow> rows = rewards(image.copy(0, 0, side, image.height()), true);
        // With essence labels around, a single name could be one of those. A quantity in front of it says it's a reward.
        const bool reward = std::any_of(rows.begin(), rows.end(), [](const RewardRow &r) { return !r.name.isEmpty() && r.qtyClear && !r.name.contains(QLatin1String("Essence")); });
        if (count(rows) >= (essences.isEmpty() || reward ? 1 : 2)) return rows;
    }
    return essences.isEmpty() ? rewards(image, false) : essences;
}

void RunePanelReader::readRewards(QVector<RewardRow> &rows, const QImage &image, int uiHeight, const NameMatcher &names)
{
    if (!m_ready) rows.clear();
    if (rows.isEmpty()) return;
    RewardRow *data = rows.data();
    const int count = int(rows.size());
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (size_t t = 0; t < std::min(m_engines.size(), size_t(count)); ++t) {
        pool.emplace_back([&, api = m_engines[t].get()] {
            for (int i; (i = next++) < count;) {
                RewardRow &row = data[i];
                // One size reads ~98% of names. A digit is easier to get wrong and changes the price, so a
                // quantity needs two reads at different sizes that agree.
                // The strip's dark lower edge, if it is in the picture, can hide a thin "1": then try without it.
                static constexpr struct { double letters; tesseract::PageSegMode mode; double trim = 0; } attempts[] = {
                    {2.1, tesseract::PSM_SINGLE_LINE}, {2.7, tesseract::PSM_SINGLE_LINE},
                    {2.1, tesseract::PSM_SINGLE_LINE, 0.003}, {2.7, tesseract::PSM_SINGLE_LINE, 0.003},
                    {1.6, tesseract::PSM_SINGLE_LINE}, {2.1, tesseract::PSM_RAW_LINE}};
                std::map<int, int> votes; // quantity -> reads
                for (const auto &[letters, mode, trim] : attempts) {
                    if (trim > 0 && row.name.isEmpty()) continue; // only the quantity is worth another look
                    api->SetPageSegMode(mode);
                    const QImage line = prepareLine(image, row.rect.adjusted(0, 0, 0, -int(std::lround(uiHeight * trim))), uiHeight, letters);
                    api->SetImage(line.constBits(), line.width(), line.height(), 1, int(line.bytesPerLine()));
                    api->SetSourceResolution(300);
                    char *text = api->GetUTF8Text();
                    const QString raw = QString::fromUtf8(text).simplified();
                    delete[] text;
                    int qty = 1;
                    double score = 0;
                    QString rest;
                    const bool clear = parseLine(raw, &qty, &rest);
                    const QString name = names.match(rest, &score);
                    if (row.raw.isEmpty() || score > row.score || (clear && !row.qtyClear && score >= row.score)) {
                        row.raw = raw;
                        row.name = name;
                        row.score = score;
                        row.level = gemLevel(raw);
                        row.qty = qty;
                        row.qtyClear = clear;
                    }
                    if (row.name.isEmpty() || !row.qtyClear) continue;
                    if (row.name.contains(QLatin1String(": "))) break; // gems have no quantity
                    if (clear && !name.isEmpty() && ++votes[qty] == 2) break;
                }
                if (votes.empty()) continue;
                const auto most = std::max_element(votes.begin(), votes.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
                row.qty = most->first;
                if (votes.size() > 1 && most->second < 2) row.qtyClear = false; // no agreement: show the price of one
            }
        });
    }
    for (auto &t : pool) t.join();
}
