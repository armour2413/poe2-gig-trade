#include "account.h"
#include "app.h"
#include "gamelink.h"
#include "gamefont.h"
#include "modinfo.h"
#include "tabletcheck.h"
#include <QNetworkProxy>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QSignalSpy>
#include <QtTest>
#include <sqlite3.h>

using namespace Qt::StringLiterals;

// A trade site that answers as it is told, and counts.
class FakeReply : public QNetworkReply {
public:
    FakeReply(const QNetworkRequest &request, const QByteArray &body, int status, const QList<std::pair<QByteArray, QByteArray>> &headers, QObject *parent) : QNetworkReply(parent), m_body(body)
    {
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        for (const auto &[name, value] : headers) setRawHeader(name, value);
        if (status >= 400) setError(UnknownContentError, u"HTTP error"_s);
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this] { setFinished(true); emit finished(); });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return m_body.size() + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *to, qint64 max) override
    {
        const qint64 n = std::min<qint64>(max, m_body.size());
        memcpy(to, m_body.constData(), size_t(n));
        m_body.remove(0, n);
        return n;
    }
private:
    QByteArray m_body;
};
class FakeSite : public QNetworkAccessManager {
public:
    int searches = 0, fetches = 0, status = 200;
    QByteArray cookie, good;                     // what came last; the session that is signed in
    int asked = 0;
    QList<std::pair<QByteArray, QByteArray>> headers;
protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *) override
    {
        cookie = request.rawHeader("Cookie");
        if (request.url().path() == "/api/profile"_L1) {
            ++asked;
            const bool in = !good.isEmpty() && cookie == "POESESSID=" + good;
            return new FakeReply(request, in ? R"({"uuid":"1","name":"Exile#1234"})" : R"({"error":{"code":8}})", status != 200 ? status : in ? 200 : 401, headers, this);
        }
        if (op == PostOperation) { ++searches; return new FakeReply(request, R"({"id":"Q","total":1,"result":["a"]})", status, headers, this); }
        ++fetches;
        return new FakeReply(request, R"({"result":[{"listing":{"price":{"currency":"divine","amount":2},"account":{"name":"x"}},"item":{"ilvl":80}}]})", status, headers, this);
    }
};

// Offline by default. LIVE_API=1 also runs one real search (it counts against your rate limit).
class Tests : public QObject {
    Q_OBJECT
    StatDb stats;
    ItemCatalog catalog;
    static QByteArray read(const QString &p) { QFile f(QStringLiteral(TEST_DIR "/") + p); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }
    Item item(const QString &name) { return *ItemParser(stats, catalog).parse(QString::fromUtf8(read(u"items/"_s + name + u".txt"_s))); }
    static const Filter *find(const SearchSpec &s, const QString &part) { for (const Filter &f : s.filters) if (f.label.contains(part)) return &f; return nullptr; }
private slots:
    void initTestCase()
    {
        QFile f(u":/data/stats.ndjson"_s);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(stats.loadBundled(f.readAll()));
        QVERIFY(stats.size() > 2500);
        catalog.load(read(u"catalog.json"_s), {});
        QVERIFY(!catalog.bases.isEmpty());
    }
    void parsesEverySample()
    {
        const QDir d(QStringLiteral(TEST_DIR "/items"));
        for (const QString &n : d.entryList({u"*.txt"_s})) {
            const Item i = item(n.chopped(4));
            QVERIFY2(!i.base.isEmpty(), qPrintable(n));
            // Every enabled filter must carry a well-formed trade id.
            for (const Filter &f : buildSearch(i, 10).filters)
                for (const QString &id : f.ids) QVERIFY2(id.contains(u'.'), qPrintable(n + u": "_s + id));
        }
    }
    void magicBaseType() { QCOMPARE(item(u"MagicItem"_s).base, u"Temple Maul"_s); }
    void superiorIsStripped() { QCOMPARE(item(u"NormalItem"_s).base, u"Divine Crown"_s); }
    void weaponDps()
    {
        const Item i = item(u"HighDamageRareItem"_s);
        QCOMPARE(i.phys, 728.5);
        QCOMPARE(i.aps, 2.07);
        const auto s = buildSearch(i, 10);
        const Filter *f = find(s, u"Physical DPS"_s); // 29% quality is above 20, so nothing is added
        QVERIFY(f && f->enabled);
        QCOMPARE(f->value, std::round(728.5 * 2.07));
    }
    void resistancesAreSummed()
    {
        const auto s = buildSearch(item(u"RareWithImplicit"_s), 10);
        const Filter *f = find(s, u"total Elemental"_s); // 3 x 8 all res + 15 cold
        QVERIFY(f && f->enabled);
        QCOMPARE(f->value, 39.0);
        QCOMPARE(f->ids, QStringList{u"pseudo.pseudo_total_elemental_resistance"_s});
    }
    void reducedStatsFlipSign()
    {
        // "20% reduced X" is stored by the trade site as -20% increased X.
        const auto s = buildSearch(item(u"WandRareItem"_s), 10);
        const Filter *f = find(s, u"reduced Attribute Requirements"_s);
        QVERIFY(f);
        QVERIFY(f->isMin);
        QCOMPARE(f->sign, -1.0);
        SearchSpec one = s;
        one.filters = {*f};
        one.filters[0].enabled = true;
        const auto v = one.toJson()["query"_L1].toObject()["stats"_L1].toArray()[0].toObject()["filters"_L1].toArray()[0].toObject()["value"_L1].toObject();
        QCOMPARE(v["max"_L1].toDouble(), -f->bound);
        QVERIFY(!v.contains("min"_L1));
    }
    void worksWithoutTierLines()
    {
        // The same item as a plain copy: no "{ Prefix Modifier ... }" lines, no roll ranges.
        QString text = QString::fromUtf8(read(u"items/NewExplicitTypeDefinitions.txt"_s)).remove(u'\r');
        text.remove(QRegularExpression(u"^\\{.*\\}\\n"_s, QRegularExpression::MultilineOption)).remove(QRegularExpression(u"(?<=\\d)\\([\\d.-]+\\)"_s));
        const auto i = ItemParser(stats, catalog).parse(text);
        QVERIFY(i && i->unknownMods.isEmpty());
        QCOMPARE(i->base, u"Gold Amulet"_s);
        const auto s = buildSearch(*i, 10);
        for (const QString &part : {u"total Elemental"_s, u"Level of all Spell"_s}) { const Filter *f = find(s, part); QVERIFY2(f && f->enabled, qPrintable(part)); }
    }
    void totalsUnfold()
    {
        FilterModel m;
        m.reset(buildSearch(item(u"NewExplicitTypeDefinitions"_s), 10).filters);
        int total = 0;
        while (!m.filters[total].label.contains("total Elemental"_L1)) ++total;
        QVERIFY(m.filters[total].enabled && m.filters[total].parts >= 2);
        for (int i = 1; i <= m.filters[total].parts; ++i) {
            const Filter &p = m.filters[total + i];
            QVERIFY(p.part && !p.enabled && !p.open && p.label.contains("Resistance"_L1) && p.ids.first().startsWith("explicit."_L1));
        }
        m.unfold(total);
        QVERIFY(m.filters[total + 1].open);
        m.toggle(total + 1);                    // one resistance instead of the total
        QVERIFY(m.filters[total + 1].enabled && !m.filters[total].enabled);
        m.toggle(total);                        // and back
        QVERIFY(!m.filters[total + 1].enabled && m.filters[total].enabled);
        m.nudge(total + 2, 1);                  // changing a number selects it as well
        QVERIFY(m.filters[total + 2].enabled && !m.filters[total].enabled);
    }
    void unreadableQuantityCanBeBest()
    {
        App app;
        app.prices().loadFile(R"({"core":{"primary":"divine","rates":{"exalted":300}},"items":[{"id":"exalted","name":"Exalted Orb"}],"lines":[{"id":"exalted","primaryValue":0.0033}]})", u"Currency"_s);
        RewardRow a, b;
        a.name = u"Divine Orb"_s;
        b.name = u"Exalted Orb"_s;
        a.qtyClear = false;
        b.qtyClear = true;
        const auto rows = app.priceRewards({a, b});
        QCOMPARE(rows.size(), 2);
        QVERIFY(!rows[1].toMap()["price"_L1].toString().isEmpty());
        QVERIFY(rows[0].toMap()["best"_L1].toBool());
        QVERIFY(!rows[1].toMap()["best"_L1].toBool());
    }
    void darkPanel_data()
    {
        QTest::addColumn<double>("light");
        for (const double l : {0.8, 0.6, 0.45}) QTest::newRow(qPrintable(QString::number(l))) << l;
    }
    void darkPanel()
    {
        QFETCH(double, light);
        static RunePanelReader reader;
        if (!reader.isReady()) QSKIP("Tesseract eng data is not installed");
        NameMatcher m;
        m.setNames(QString::fromUtf8(read(u"panels/names.txt"_s)).split(u'\n', Qt::SkipEmptyParts));
        QImage image = QImage(QStringLiteral(TEST_DIR "/panels/dim-with-scenery-1392.png")).convertToFormat(QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) { const QColor c = image.pixelColor(x, y); image.setPixel(x, y, qRgb(int(c.red() * light), int(c.green() * light), int(c.blue() * light))); }
        const auto rows = reader.read(image, 1392, m);
        QCOMPARE(std::count_if(rows.begin(), rows.end(), [](const RewardRow &r) { return !r.name.isEmpty(); }), 9);
    }
    void shortListOnBrightPanel()
    {
        // Two strips and a lot of empty parchment, which is light enough to be taken for strips itself.
        static RunePanelReader reader;
        if (!reader.isReady()) QSKIP("Tesseract eng data is not installed");
        NameMatcher m;
        m.setNames(QString::fromUtf8(read(u"panels/names.txt"_s)).split(u'\n', Qt::SkipEmptyParts));
        const QImage source = QImage(QStringLiteral(TEST_DIR "/panels/short-list-bright-1080.png")).convertToFormat(QImage::Format_RGB32);
        for (const double light : {0.7, 1.0, 1.3}) {
            QImage image = source;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) { const QColor c = image.pixelColor(x, y); image.setPixel(x, y, qRgb(std::min(255, int(c.red() * light)), std::min(255, int(c.green() * light)), std::min(255, int(c.blue() * light)))); }
            QStringList got;
            for (const RewardRow &r : reader.read(image, 1080, m)) if (!r.name.isEmpty()) got << r.name;
            QCOMPARE(got, QStringList({u"Thaumaturgic Flux (Level 19)"_s, u"Orb of Chance"_s}));
        }
    }
    void panelBesidePaper()
    {
        // The rest of the screen is full of what looks like more panels, nearer to white than the real one.
        static RunePanelReader reader;
        if (!reader.isReady()) QSKIP("Tesseract eng data is not installed");
        NameMatcher m;
        m.setNames(QString::fromUtf8(read(u"panels/names.txt"_s)).split(u'\n', Qt::SkipEmptyParts));
        const QImage panel(QStringLiteral(TEST_DIR "/panels/scrollable-1392.png")), other(QStringLiteral(TEST_DIR "/panels/bright-1408.png"));
        QImage screen(2560, 1392, QImage::Format_RGB32);
        screen.fill(Qt::black);
        {
            QPainter p(&screen);
            for (int x = 760; x < 2560; x += other.width()) for (int y = 0; y < 1392; y += other.height()) p.drawImage(x, y, other);
            p.drawImage(0, 150, panel, 0, 0, 730, panel.height());
        }
        const auto rows = reader.read(screen, 1392, m);
        QCOMPARE(std::count_if(rows.begin(), rows.end(), [](const RewardRow &r) { return !r.name.isEmpty() && r.rect.right() < 730; }), 11);
    }
    void searchBase()
    {
        const SearchSpec s = buildSearch(item(u"MagicItem"_s), 10);
        QVERIFY(!s.filters[0].enabled);
        QCOMPARE(s.filters[0].key, u"craft"_s);
        const QJsonObject before = s.toJson();
        SearchSpec now = s;
        FilterModel m;
        m.reset(s.filters);
        m.toggle(0);
        now.filters = m.filters;
        const QJsonObject q = now.toJson()["query"_L1].toObject(), f = q["filters"_L1].toObject();
        QCOMPARE(q["type"_L1].toString(), u"Temple Maul"_s);
        QVERIFY(q["stats"_L1].toArray()[0]["filters"_L1].toArray().isEmpty() && q["stats"_L1].toArray().size() == 1);
        QCOMPARE(f["type_filters"_L1]["filters"_L1]["rarity"_L1]["option"_L1].toString(), u"magic"_s);
        QCOMPARE(f["type_filters"_L1]["filters"_L1]["ilvl"_L1]["min"_L1].toInt(), 32);
        QVERIFY(!f.contains("equipment_filters"_L1)); // and none of its tier 7 and 8 modifiers
        m.toggle(0);                             // and back
        now.filters = m.filters;
        QCOMPARE(now.toJson(), before);
        // Good modifiers are kept, one by one: those in the DPS and in resistance totals too.
        QString text = QString::fromUtf8(read(u"items/MagicItem.txt"_s));
        text = text.left(text.indexOf(u"{ Prefix"_s)) + u"{ Prefix Modifier \"Merciless\" (Tier: 1) — Damage }\n175(170-179)% increased Physical Damage\n{ Suffix Modifier \"of the Volcano\" (Tier: 2) — Fire }\n+38(36-40)% to Fire Resistance\n"_s;
        SearchSpec good = buildSearch(*ItemParser(stats, catalog).parse(text), 10);
        m.reset(good.filters);
        const auto shown = [&](int i) { return !m.data(m.index(i), FilterModel::HiddenRole).toBool(); };
        int hidden = -1;
        for (int i = 0; i < good.filters.size(); ++i) if (!shown(i)) { QCOMPARE(hidden, -1); hidden = i; }
        QVERIFY(hidden > 0 && !good.filters[hidden].enabled && good.filters[hidden].label.contains(u"increased Physical Damage"_s));
        m.toggle(0);
        QVERIFY(shown(hidden));
        good.filters = m.filters;
        const auto mods = good.toJson()["query"_L1]["stats"_L1][0]["filters"_L1].toArray();
        QCOMPARE(mods.size(), 2);
        QSet<QString> mins;
        for (const auto v : mods) { QVERIFY(v["id"_L1].toString().startsWith("explicit."_L1)); mins << QString::number(v["value"_L1]["min"_L1].toInt()); }
        QCOMPARE(mins, (QSet<QString>{u"170"_s, u"36"_s})); // never below the tier
        m.toggle(0);
        QVERIFY(!shown(hidden));
        for (const auto &n : {u"RareItem"_s, u"NormalItem"_s, u"RareJewelPlain"_s})
            for (const Filter &x : buildSearch(item(n), 10).filters) QVERIFY(x.key != "craft"_L1);
    }
    void emptyModifier()
    {
        const QString id = u"pseudo.pseudo_number_of_empty_affix_mods"_s;
        const QString both = QString::fromUtf8(read(u"items/MagicItem.txt"_s)), one = both.left(both.indexOf(u"{ Suffix"_s));
        auto rowOf = [](const QVector<Filter> &f) { for (int i = 0; i < f.size(); ++i) if (f[i].key == "empty"_L1) return i; return -1; };
        QCOMPARE(rowOf(buildSearch(*ItemParser(stats, catalog).parse(both), 10).filters), -1);
        // Rare ones have room for three of each, jewels for two.
        const QString top = u"Item Class: %1\nRarity: Rare\nDoom Loop\n%2\n--------\nItem Level: 80\n--------\n"_s, pre = u"{ Prefix Modifier \"A\" (Tier: 1) — Life }\n+50 to maximum Life\n"_s, suf = u"{ Desecrated Suffix Modifier \"of B\" (Tier: 1) — Attribute }\n+20 to Strength\n"_s;
        auto rare = [&](const QString &text) { return buildSearch(*ItemParser(stats, catalog).parse(text), 10); };
        const QString ring = top.arg(u"Rings"_s, u"Iron Ring"_s), jewel = top.arg(u"Jewels"_s, u"Ruby"_s);
        auto count = [&](const QString &text) { const auto f = rare(text).filters; const int row = rowOf(f); return row < 0 ? 0 : int(f[row].bound); };
        QCOMPARE(count(ring + pre + pre + suf), 3);
        QCOMPARE(count(ring + pre + pre + pre + suf + suf + suf), 0);
        QCOMPARE(count(ring + u"{ Implicit Modifier }\n-1 Prefix Modifier allowed (implicit)\n+1 Suffix Modifier allowed (implicit)\n--------\n"_s + pre + pre + suf), 3);
        QCOMPARE(count(ring + u"{ Implicit Modifier }\n+1 Suffix Modifier allowed (implicit)\n--------\n"_s + pre + pre + suf), 4);
        QCOMPARE(count(jewel + pre + suf + suf), 1);
        QCOMPARE(count(ring + u"+50 to maximum Life\n"_s), 0);   // the text doesn't tell
        QCOMPARE(count(ring + pre + u"--------\nCorrupted\n"_s), 0);
        {
            SearchSpec s = rare(jewel + pre + suf + QString(suf).replace(u"+20 to Strength"_s, u"+20 to Dexterity"_s));
            FilterModel m;
            m.reset(s.filters);
            const int row = rowOf(s.filters);
            QCOMPARE(m.data(m.index(row), FilterModel::LabelRole).toString(), u"1 empty modifier"_s);
            m.nudge(row, 1);
            QCOMPARE(m.data(m.index(row), FilterModel::LabelRole).toString(), u"2 empty modifiers"_s);
            QVERIFY(m.filters[row].enabled);
            m.nudge(row, 9);
            QCOMPARE(m.filters[row].bound, 4.);
            m.nudge(row, -9);
            QCOMPARE(m.filters[row].bound, 1.);
            // Required, and not just one of the "mods in common".
            s.filters = m.filters;
            const QJsonArray groups = s.toJson()["query"_L1]["stats"_L1].toArray();
            QCOMPARE(groups.size(), 2);
            QCOMPARE(groups[0]["filters"_L1].toArray().size(), 1);
            QCOMPARE(groups[0]["filters"_L1][0]["id"_L1].toString(), id);
            QVERIFY(!QJsonDocument(groups[1].toObject()).toJson().contains(id.toLatin1()));
        }
        // One modifier can have two lines, and is still one.
        for (const QString &text : {one, one + u"+5 to Strength\n"_s, both.left(both.indexOf(u"{ Prefix"_s)) + both.mid(both.indexOf(u"{ Suffix"_s))}) {
            SearchSpec s = buildSearch(*ItemParser(stats, catalog).parse(text), 10);
            FilterModel m;
            m.reset(s.filters);
            const int row = rowOf(s.filters);
            QVERIFY(row > 0 && !s.filters[row].enabled && m.data(m.index(row), FilterModel::ChipRole).toBool());
            QVERIFY(!QJsonDocument(s.toJson()).toJson().contains(id.toLatin1()));
            m.toggle(0);                         // Search base
            s.filters = m.filters;
            const QJsonArray mods = s.toJson()["query"_L1]["stats"_L1][0]["filters"_L1].toArray();
            QCOMPARE(mods.size(), 1);
            QCOMPARE(mods[0]["id"_L1].toString(), id);
            QCOMPARE(mods[0]["value"_L1]["min"_L1].toInt(), 1);
            m.toggle(row);                       // can be unticked
            s.filters = m.filters;
            QVERIFY(s.toJson()["query"_L1]["stats"_L1][0]["filters"_L1].toArray().isEmpty());
        }
    }
    void sameModifierTwice()
    {
        const QString top = u"Item Class: Rings\nRarity: %1\nDoom Loop\nIron Ring\n--------\nItem Level: 80\n--------\n"_s;
        const QString both = u"{ Prefix Modifier \"Magpie's\" (Tier: 1) — Drop }\n18(16-19)% increased Rarity of Items found\n{ Suffix Modifier \"of Raiding\" (Tier: 3) — Drop }\n10(8-11)% increased Rarity of Items found\n"_s;
        SearchSpec s = buildSearch(*ItemParser(stats, catalog).parse(top.arg(u"Rare"_s) + both), 10);
        int row = -1;
        for (int i = 0; i < s.filters.size(); ++i) if (s.filters[i].parts == 2) row = i;
        QVERIFY(row >= 0);
        QVERIFY(s.filters[row].label.startsWith(u"28%"_s) && s.filters[row].tiers == (QVector<int>{1, 3}));
        QVERIFY(s.filters[row + 1].part && s.filters[row + 2].part && !s.filters[row + 1].enabled && !s.filters[row + 2].enabled);
        QVERIFY(s.filters[row + 1].label.startsWith(u"18%"_s) && s.filters[row + 1].tiers == QVector<int>{1});
        QVERIFY(s.filters[row + 2].label.startsWith(u"10%"_s) && s.filters[row + 2].tiers == QVector<int>{3});
        FilterModel m;
        m.reset(s.filters);
        for (int i = 0; i < m.filters.size(); ++i) if (m.filters[i].enabled) m.toggle(i);
        auto mins = [&] {
            s.filters = m.filters;
            QList<int> out;
            for (const auto v : s.toJson()["query"_L1]["stats"_L1][0]["filters"_L1].toArray()) out << v["value"_L1]["min"_L1].toInt();
            return out;
        };
        m.toggle(row);
        QCOMPARE(mins(), QList<int>{25});
        m.toggle(row + 1);                       // just one of them, instead of both
        QVERIFY(!m.filters[row].enabled);
        QCOMPARE(mins(), QList<int>{16});
        m.setBound(row + 1, u"17"_s);
        QCOMPARE(mins(), QList<int>{17});
        m.setBound(row + 2, u"10"_s);             // and the other: one number, as the site adds them up
        QCOMPARE(mins(), QList<int>{27});
        m.toggle(row);
        QVERIFY(!m.filters[row + 1].enabled && !m.filters[row + 2].enabled);
        // On a base only the good one counts.
        s = buildSearch(*ItemParser(stats, catalog).parse(QString(top.arg(u"Magic"_s)).replace(u"Doom Loop\nIron Ring"_s, u"Iron Ring"_s) + both), 10);
        m.reset(s.filters);
        m.toggle(0);
        QCOMPARE(mins(), QList<int>{16});
        // Within a total too: two life modifiers are two lines.
        s = buildSearch(*ItemParser(stats, catalog).parse(top.arg(u"Rare"_s) + u"{ Prefix Modifier \"A\" (Tier: 1) — Life }\n+100 to maximum Life\n{ Desecrated Suffix Modifier \"of B\" (Tier: 2) — Life }\n+50 to maximum Life\n"_s), 10);
        QVERIFY(std::any_of(s.filters.begin(), s.filters.end(), [](const Filter &f) { return f.parts == 2 && f.label.contains(u"150"_s); }));
    }
    void elementalDps()
    {
        const QString text = QString::fromUtf8(read(u"items/MagicItem.txt"_s));
        const QString rare = QString(text).replace(u"Rarity: Magic\nCrackling Temple Maul of the Brute"_s, u"Rarity: Rare\nDoom Loop\nTemple Maul"_s) + u"\n{ Prefix Modifier \"Icy\" (Tier: 3) — Cold }\nAdds 20(18-22) to 30(28-34) Cold Damage\n"_s;
        SearchSpec s = buildSearch(*ItemParser(stats, catalog).parse(rare), 10);
        int row = -1;
        for (int i = 0; i < s.filters.size(); ++i) if (s.filters[i].key == "edps"_L1) row = i;
        QVERIFY(row >= 0);
        QCOMPARE(s.filters[row].parts, 2);
        QVERIFY(s.filters[row + 1].part && s.filters[row + 1].label.contains(u"Lightning"_s) && s.filters[row + 2].part && s.filters[row + 2].label.contains(u"Cold"_s));
        FilterModel m;
        m.reset(s.filters);
        for (int i = 0; i < m.filters.size(); ++i) if (m.filters[i].enabled) m.toggle(i);
        m.toggle(row);
        m.toggle(row + 2);                       // the cold damage instead of the DPS
        QVERIFY(!m.filters[row].enabled && m.filters[row + 2].enabled);
        s.filters = m.filters;
        const QJsonObject q = s.toJson()["query"_L1].toObject();
        QVERIFY(!QJsonDocument(q).toJson().contains("edps"));
        const QJsonArray mods = q["stats"_L1][0]["filters"_L1].toArray();
        QCOMPARE(mods.size(), 1);
        QCOMPARE(mods[0]["id"_L1].toString(), u"explicit.stat_1037193709"_s);
        QVERIFY(mods[0]["value"_L1]["min"_L1].toDouble() > 18 && mods[0]["value"_L1]["min"_L1].toDouble() <= 25); // the site compares the average
        // A weapon without such a modifier has nothing to unfold.
        for (const Filter &f : buildSearch(item(u"HighDamageRareItem"_s), 10).filters) QVERIFY(f.kind != Filter::Property || !f.parts);
    }
    void typingCounts()
    {
        FilterModel m;
        m.reset(buildSearch(item(u"MagicItem"_s), 10).filters);
        int row = -1;
        for (int i = 0; i < m.filters.size(); ++i) if (m.filters[i].hasValue && !m.filters[i].enabled && !m.filters[i].part) row = i;
        QVERIFY(row >= 0);
        const double was = m.filters[row].bound;
        QSignalSpy edited(&m, &FilterModel::edited), changed(&m, &FilterModel::dataChanged);
        m.startTyping();
        m.type(row, u""_s);
        QVERIFY(edited.isEmpty());
        m.type(row, u"1."_s);
        QVERIFY(edited.size() == 1 && m.filters[row].enabled && m.filters[row].bound == 1);
        QCOMPARE(changed.last()[2].value<QList<int>>(), QList<int>{FilterModel::EnabledRole}); // the text stays "1."
        m.type(row, u"1.5"_s);
        QCOMPARE(m.filters[row].bound, 1.5);
        m.undoTyping();
        QVERIFY(edited.size() == 3 && !m.filters[row].enabled && m.filters[row].bound == was);
        m.startTyping();
        m.undoTyping();                          // nothing typed, nothing to search for
        QCOMPARE(edited.size(), 3);
    }
    void corruptions()
    {
        StatDb trade;
        trade.loadTradeStats(read(u"trade-enchants.json"_s));
        const Item belt = item(u"Mageblood"_s);
        const auto kinds = corruptionsFor(belt, trade);
        QCOMPARE(kinds.size(), 12);
        QVERIFY(corruptionsFor(item(u"RareItem"_s), trade).isEmpty());
        const auto focus = corruptionsFor(item(u"UniqueItem"_s), trade);
        QVERIFY(focus.size() == 5 && focus.last().sockets >= 2);

        // A market of 400 corrupted belts from 10 divine up. Only two corruptions are worth anything.
        const auto indexOf = [&](const QString &t) { for (int i = 0; i < kinds.size(); ++i) if (kinds[i].text.contains(t)) return i; return -1; };
        const int life = indexOf(u"maximum Life"_s), charge = indexOf(u"Endurance"_s), fire = indexOf(u"Maximum Fire"_s);
        QVERIFY(life >= 0 && charge >= 0 && fire >= 0);
        QVector<TradeApi::Seen> market;
        for (int i = 0; i < 400; ++i) {
            const int k = i % int(kinds.size());
            if (k == fire) continue;             // nobody sells this one
            market << TradeApi::Seen{u"id%1"_s.arg(i), (k == life ? 20 : k == charge ? 50 : 10) + i * 0.001, {kinds[k].ids[0]}};
        }
        std::sort(market.begin(), market.end(), [](const auto &a, const auto &b) { return a.div < b.div; });
        CorruptionCheck c(buildSearch(belt, 10), kinds);
        int searches = 0;
        for (; !c.done(); ++searches) {
            QVERIFY(searches < 10);
            const QJsonObject q = c.query()["query"_L1].toObject();
            QCOMPARE(q["name"_L1].toString(), u"Mageblood"_s);
            const bool clean = q["filters"_L1]["misc_filters"_L1]["filters"_L1]["corrupted"_L1]["option"_L1].toString() == "false"_L1;
            QCOMPARE(clean, searches == 0);
            QCOMPARE(q["stats"_L1].toArray()[0]["filters"_L1].toArray().size(), 2); // at these rolls
            if (clean) { c.take({{u"a"_s, 9, {}}, {u"b"_s, 10, {}}, {u"c"_s, 11, {}}}, 3); continue; }
            QSet<QString> ids;
            QVERIFY(q["stats"_L1].toArray()[1]["filters"_L1].toArray().size() <= 8); // with the two above; more is "too complex"
            for (const auto v : q["stats"_L1].toArray()[1]["filters"_L1].toArray()) ids << v.toObject()["id"_L1].toString();
            QVector<TradeApi::Seen> hits;
            for (const auto &l : market) if (ids.contains(l.enchants[0])) hits << l;
            c.take(hits.mid(0, c.pages() * 10), int(hits.size()));
        }
        QVERIFY2(searches <= c.steps(), qPrintable(QString::number(searches)));
        QCOMPARE(c.clean(), 10.);
        QCOMPARE(qRound(c.result(life).div), 20);
        QCOMPARE(qRound(c.result(charge).div), 50);
        QVERIFY(c.result(charge).seen >= CorruptionCheck::kEnough && !c.result(charge).over);
        QVERIFY(c.result(fire).seen == 0);

        // Looking at one corruption keeps the ticked modifiers.
        SearchSpec s = buildSearch(belt, 10);
        s.corrupted = true;
        s.withCorruption = kinds[life].ids;
        const auto groups = s.toJson()["query"_L1]["stats"_L1].toArray();
        QVERIFY(!groups[0]["filters"_L1].toArray().isEmpty());
        QCOMPARE(groups[1]["filters"_L1].toArray().size(), kinds[life].ids.size());
    }
    void jewels()
    {
        const Item jewel = item(u"RareJewelPlain"_s);
        QVERIFY(jewel.unknownMods.isEmpty());
        SearchSpec s = buildSearch(jewel, 10);
        const Filter *crit = find(s, u"Critical Damage"_s);
        QVERIFY(crit && crit->enabled && crit->tiers.isEmpty() && crit->goodness > 0); // one tier only: say nothing about it
        auto groups = [](const SearchSpec &x) { return x.toJson()["query"_L1].toObject()["stats"_L1].toArray(); };
        QCOMPARE(groups(s).size(), 2);          // any three of the four
        QCOMPARE(groups(s)[1]["type"_L1].toString(), u"count"_s);
        QCOMPARE(groups(s)[1]["value"_L1]["min"_L1].toInt(), 3);
        QCOMPARE(groups(s)[1]["filters"_L1].toArray().size(), 4);

        const auto pairs = jewelPairs(s);
        QCOMPARE(pairs.size(), 6);
        QSet<QString> keys;
        for (const ModPair &p : pairs) {
            keys << p.key;
            const QJsonArray g = p.query["query"_L1].toObject()["stats"_L1].toArray();
            QCOMPARE(g.size(), 1);
            QCOMPARE(g[0]["filters"_L1].toArray().size(), 2);
            for (const auto f : g[0]["filters"_L1].toArray()) QVERIFY(!f.toObject().contains("value"_L1)); // any roll
        }
        QCOMPARE(keys.size(), 6);
        QCOMPARE(pairs[0].text, u"Projectile Damage + Evasion Rating"_s);

        // The same modifiers in another order and with other rolls are the same pairs.
        Item other = jewel;
        std::reverse(other.mods.begin(), other.mods.end());
        for (Mod &m : other.mods) m.value += 1;
        for (const ModPair &p : jewelPairs(buildSearch(other, 10))) QVERIFY(keys.contains(p.key));

        FilterModel m;
        m.reset(s.filters);
        m.only({pairs[0].first, pairs[0].second});
        s.filters = m.filters;
        QCOMPARE(groups(s).size(), 1);
        QCOMPARE(groups(s)[0]["filters"_L1].toArray().size(), 2);

        QVERIFY(jewelPairs(buildSearch(item(u"RareItem"_s), 10)).isEmpty());
        QVERIFY(jewelPairs(buildSearch(item(u"HeartOfTheWell"_s), 10)).isEmpty());
    }
    void singleResistanceUnfolds()
    {
        const auto i = ItemParser(stats, catalog).parse(u"Item Class: Body Armours\nRarity: Rare\nHate Pelt\nSoldier Cuirass\n--------\nArmour: 500\n--------\nItem Level: 80\n--------\n+37% to Cold Resistance\n+80 to maximum Life\n"_s);
        QVERIFY(i);
        const SearchSpec s = buildSearch(*i, 10);
        int totals = 0;
        for (int n = 0; n < s.filters.size(); ++n) {
            if (!s.filters[n].label.contains(" total "_L1)) continue;
            ++totals;
            QCOMPARE(s.filters[n].parts, 1);
            QVERIFY(s.filters[n + 1].part && !s.filters[n + 1].enabled);
        }
        QCOMPARE(totals, 2);
        const Filter *cold = find(s, u"to Cold Resistance"_s);
        QVERIFY(cold && cold->ids.first().startsWith("explicit."_L1));
    }
    void tiersFromValues()
    {
        const ModInfo &info = ModInfo::instance();
        const auto life = info.tierOf(u"Rings"_s, u"+15 to maximum Life"_s);
        QVERIFY(life && life->tier > 3 && life->lo == 10 && life->hi == 19);
        QVERIFY(!info.tierOf(u"Rings"_s, u"+999 to maximum Life"_s));
        QVERIFY(!info.tierOf(u"No such class"_s, u"+15 to maximum Life"_s));
        // A plain copy ends up with the tiers the detailed one states, or none where the value is ambiguous.
        int same = 0;
        for (const QString &name : QDir(QStringLiteral(TEST_DIR "/items")).entryList({u"*.txt"_s})) {
            QString text = QString::fromUtf8(read(u"items/"_s + name)).remove(u'\r');
            if (!text.contains("Rarity: Rare"_L1) || !text.contains("(Tier: "_L1)) continue;
            const auto full = ItemParser(stats, catalog).parse(text);
            text.remove(QRegularExpression(u"^\\{.*\\}\\n"_s, QRegularExpression::MultilineOption)).remove(QRegularExpression(u"(?<=\\d)\\([\\d.-]+\\)"_s));
            const auto plain = ItemParser(stats, catalog).parse(text);
            QVERIFY(full && plain);
            for (const Mod &p : plain->mods)
                for (const Mod &f : full->mods)
                    if (p.tier && f.tier && p.text == f.text) { if (p.tier == f.tier) ++same; else qInfo("%s: %s is T%d, worked out T%d", qPrintable(name), qPrintable(f.text), f.tier, p.tier); }
        }
        qInfo("%d tiers agree", same);
    }
    void uniqueQueryHasName()
    {
        const auto q = buildSearch(item(u"UniqueItem"_s), 10).toJson()["query"_L1].toObject();
        QCOMPARE(q["name"_L1].toString(), u"The Eternal Spark"_s);
        QCOMPARE(q["type"_L1].toString(), u"Crystal Focus"_s);
    }
    void rejectsOtherText()
    {
        QVERIFY(!ItemParser(stats, catalog).parse(u"hunter2"_s));
        QVERIFY(!ItemParser(stats, catalog).parse(u"Item Class: Rings"_s));
        QVERIFY(ItemParser(stats, catalog).parse(u"Item Class: Rings\nRarity: Rare\nA\nPrismatic Ring\n--------\n{ Prefix Modifier\n{\n}"_s));
    }
    void ocrQuantities_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("qty");
        QTest::addColumn<QString>("rest");
        QTest::addColumn<bool>("clear");
        QTest::newRow("plain") << u"3x Divine Orb"_s << 3 << u"Divine Orb"_s << true;
        QTest::newRow("ten") << u"10x Divine Orb |"_s << 10 << u"Divine Orb |"_s << true;
        QTest::newRow("one as l") << u"lx Chaos Orb"_s << 1 << u"Chaos Orb"_s << true;
        QTest::newRow("gem") << u"| Skill Level 20: Skyfall"_s << 1 << u"Skill: Skyfall"_s << true;
        QTest::newRow("unreadable") << u"sx Divine Orb"_s << 1 << u"Divine Orb"_s << false;
    }
    void ocrQuantities()
    {
        QFETCH(QString, text);
        int qty = 0;
        QString rest;
        const bool clear = RunePanelReader::parseLine(text, &qty, &rest);
        QTEST(qty, "qty");
        QTEST(rest, "rest");
        QTEST(clear, "clear");
    }
    void gemLevels()
    {
        QCOMPARE(RunePanelReader::gemLevel(u"Skill Level 20: Grim Pillars"_s), 20);
        QCOMPARE(RunePanelReader::gemLevel(u"Skill: Grim Pillars"_s), 0);
        QCOMPARE(RunePanelReader::gemLevel(u"1x Thaumaturgic Flux (Level 19)"_s), 0);
    }
    void nameMatching()
    {
        NameMatcher m;
        m.setNames({u"Uncut Skill Gem (Level 19)"_s, u"Uncut Skill Gem (Level 18)"_s, u"Chaos Orb"_s, u"Greater Chaos Orb"_s, u"Farrul's Rune of the Hunt"_s});
        double s;
        QCOMPARE(m.match(u"Farrul’s Rune ot the Hunt |"_s, &s), u"Farrul's Rune of the Hunt"_s);
        QCOMPARE(m.match(u"Chaos Orb"_s, &s), u"Chaos Orb"_s);
        QCOMPARE(m.match(u"Uncut Skill Gem (Level 18)"_s, &s), u"Uncut Skill Gem (Level 18)"_s);
        QCOMPARE(m.match(u"Uncut Skill Gem (Level 1)"_s, &s), QString()); // never guess a level
        QCOMPARE(m.match(u"Stash"_s, &s), QString());
    }
    void panels_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<int>("height");
        QTest::addColumn<QStringList>("truth");
        for (const QByteArray &l : read(u"panels/truth.tsv"_s).split('\n')) {
            const auto p = QString::fromUtf8(l).split(u'\t');
            if (p.size() == 3) QTest::newRow(qPrintable(p[0])) << p[0] << p[1].toInt() << p[2].split(u';');
        }
    }
    void panels()
    {
        QFETCH(QString, file);
        QFETCH(int, height);
        QFETCH(QStringList, truth);
        static RunePanelReader reader;
        if (!reader.isReady()) QSKIP("Tesseract eng data is not installed");
        NameMatcher m;
        m.setNames(QString::fromUtf8(read(u"panels/names.txt"_s)).split(u'\n', Qt::SkipEmptyParts));
        QStringList got;
        for (const RewardRow &r : reader.read(QImage(QStringLiteral(TEST_DIR "/panels/") + file), height, m)) got << u"%1|%2"_s.arg(r.qty).arg(r.name);
        for (const QString &t : truth) QVERIFY2(got.contains(t), qPrintable(t + u" not in "_s + got.join(u"; "_s)));
    }
    void noPanelNoRows()
    {
        QImage blank(1920, 1080, QImage::Format_RGB32);
        blank.fill(QColor(170, 160, 145));
        QVERIFY(RunePanelReader::findLines(blank, 1080).isEmpty());
        for (int y = 0; y < 1080; ++y) for (int x = 0; x < 1920; ++x) blank.setPixel(x, y, qRgb((x * 7 + y * 13) % 255, (x * y) % 255, (x + y * 3) % 255));
        QVERIFY(RunePanelReader::findLines(blank, 1080).isEmpty());
    }
    void displayCurrency()
    {
        QNetworkAccessManager nam;
        PriceDb db(&nam);
        QCOMPARE(db.format(0.5), u"0.5 div"_s); // no rates yet: stay with what we know
        db.loadFile(R"({"core":{"primary":"divine","rates":{"exalted":400}},"items":[{"id":"chaos","name":"Chaos Orb"}],"lines":[{"id":"chaos","primaryValue":0.05}]})", u"Currency"_s);
        QCOMPARE(db.format(2), u"2 div"_s);
        QCOMPARE(db.format(0.5), u"200 ex"_s);
        QCOMPARE(db.format(db.currencyInDiv(u"exalted"_s)), u"1 ex"_s);
        db.setCurrency(u"ex"_s);
        QCOMPARE(db.format(2), u"800 ex"_s);
        db.setCurrency(u"chaos"_s);
        QCOMPARE(db.format(2), u"40 chaos"_s);
        db.setCurrency(u"div"_s);
        QCOMPARE(db.format(0.5), u"0.5 div"_s);
        QCOMPARE(db.format(0.00074), u"0.00074 div"_s);
    }
    static QVector<Day> daily(std::initializer_list<double> rates)
    {
        QVector<Day> d;
        for (double r : rates) d << Day{QDate(2026, 1, 1).addDays(d.size()), r};
        return d;
    }
    void priceHistory()
    {
        // Newest first, as poe.ninja sends it; a day without trades is missing.
        const History h = PriceDb::parseHistory(R"({"pairs":[{"id":"chaos","history":[{"timestamp":"2026-12-30T00:00:00Z","rate":15},{"timestamp":"2026-12-28T00:00:00Z","rate":20},{"timestamp":"2026-12-27T00:00:00Z","rate":30}]},{"id":"exalted","history":[]}]})");
        QCOMPARE(h.size(), 1);
        const QVector<Day> d = h[u"chaos"_s];
        QCOMPARE(d.size(), 3);
        QCOMPARE(d.last().rate, 15.0);
        QCOMPARE(ageOf(d), 3);
        QCOMPARE(*changeOver(d, 3), -0.5);
        QCOMPARE(*changeOver(d, 1), -0.25); // falls back to the last day before
        QVERIFY(!changeOver(d, 4));
        QVERIFY(PriceDb::parseHistory("<html>").isEmpty());
    }
    void convertHints()
    {
        QVERIFY(buyChaosHint(daily({20, 20, 20, 20, 20, 20, 20, 24})));
        QVERIFY(!buyChaosHint(daily({20, 20, 20, 20, 20, 20, 20, 22})));  // a normal day
        QVERIFY(!buyChaosHint(daily({30, 30, 30, 30, 30, 30, 30, 20})));  // chaos jumped: no pattern in past leagues
        QVERIFY(!buyChaosHint(daily({20, 20, 20, 24})));                  // first week
        QVERIFY(!sellExaltedHint(daily({50, 60, 70})));
        QVERIFY(sellExaltedHint(daily({50, 60, 70, 80})));
        QVector<Day> old = daily({50});
        old << Day{old.first().date.addDays(25), 300};
        QVERIFY(!sellExaltedHint(old));
        QVERIFY(!buyChaosHint({}) && !sellExaltedHint({}));
    }
    void ticks()
    {
        QCOMPARE(axisTicks(14, 32), (QVector<double>{20, 30}));
        QCOMPARE(axisTicks(0, 400).size(), 3);
        QVERIFY(axisTicks(5, 5).isEmpty());
    }
    void settingsSurviveRestart()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(Config::path());
        {
            App app;
            app.config.load();
            QCOMPARE(app.config.currency, u"auto"_s);
            app.selectCurrency(u"chaos"_s);
            app.selectCurrency(u"nonsense"_s);
            app.selectListing(u"any"_s);
            app.setSearchRange(20);
            QVERIFY(app.alerts());
            app.setAlerts(false);
            QVERIFY(app.autoUpdate());
            app.setAutoUpdate(false);
            QVERIFY(app.setHotkey(u"price"_s, Qt::Key_G, Qt::ControlModifier | Qt::ShiftModifier));
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_G, Qt::NoModifier));        // would swallow normal typing
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_F, Qt::NoModifier));
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_E, Qt::ControlModifier));   // expedition's key
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_C, Qt::ControlModifier));   // the game's copy key
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_V, Qt::ControlModifier));
            QVERIFY(!app.setHotkey(u"price"_s, Qt::Key_G, Qt::MetaModifier | Qt::ControlModifier));
            QVERIFY(app.setHotkey(u"settings"_s, Qt::Key_Backtab, Qt::ControlModifier | Qt::ShiftModifier));
            QVERIFY(app.setHotkey(u"expedition"_s, Qt::Key_F6, Qt::NoModifier));
        }
        Config c;
        c.load();
        QCOMPARE(c.currency, u"chaos"_s);
        QCOMPARE(c.listing, u"any"_s);
        QCOMPARE(c.range, 20.0);
        QVERIFY(!c.alerts);
        QVERIFY(!c.autoUpdate);
        QCOMPARE(c.priceKey, u"Ctrl+Shift+G"_s);
        QCOMPARE(c.expeditionKey, u"F6"_s);
        QCOMPARE(c.settingsKey, u"Ctrl+Shift+Tab"_s);
        QFile::remove(Config::path());
        QStandardPaths::setTestModeEnabled(false);
    }
    void savedStrings()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(SavedStrings::path());
        const QString regex = uR"~("!(d el|lier|f el)" "m q.*(1[2-9]\d|2..)%"  "ö|\\")~"_s;
        {
            SavedStrings s;
            s.load();
            QVERIFY(s.all().isEmpty());
            QVERIFY(s.put(-1, u"Maps"_s, regex + u"\r\n"_s));
            QVERIFY(s.put(-1, QString(), u"a\nb"_s));
            QVERIFY(!s.put(-1, u"empty"_s, u" \n"_s));
            QVERIFY(!s.put(5, u"x"_s, u"x"_s));
        }
        SavedStrings s;
        s.load();
        QCOMPARE(s.all().size(), 2);
        QCOMPARE(s.all()[0].text, regex);
        QCOMPARE(s.all()[1].name, u"a b"_s);
        QVERIFY(s.put(1, u"B"_s, u"c"_s) && s.remove(0) && !s.remove(1));
        s.load();
        QCOMPARE(s.all().size(), 1);
        QCOMPARE(s.all()[0].text, u"c"_s);
        QVERIFY(s.put(0, u"c"_s, u"c"_s, u" maps ,Items,, MAPS"_s) && s.put(-1, u"d"_s, u"d"_s, u"Maps, a b"_s));
        s.load();
        QCOMPARE(s.all()[0].groups, QStringList({u"maps"_s, u"Items"_s}));
        QCOMPARE(s.all()[1].groups, QStringList({u"maps"_s, u"a b"_s}));     // spelled like the one that exists
        QCOMPARE(s.groups(), QStringList({u"a b"_s, u"Items"_s, u"maps"_s}));
        // A broken file is set aside, not overwritten.
        QFile f(SavedStrings::path());
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write("[{oops") > 0);
        f.close();
        s.load();
        QVERIFY(s.all().isEmpty() && QFile::exists(SavedStrings::path() + u".broken"_s));
        QFile::remove(SavedStrings::path() + u".broken"_s);
        QStandardPaths::setTestModeEnabled(false);
    }
    void changelog()
    {
        const auto made = Changelog::parse(u"# Changelog\n\nIntro\n\n## 1.0.2-1 (2027-02-03)\n\n### Fixed\n- One `key`,\n  wrapped\n- Two\n"_s);
        QCOMPARE(made.size(), 1);
        QCOMPARE(made[0].toMap()["groups"_L1].toList()[0].toMap()["items"_L1].toStringList(), QStringList({u"One key, wrapped"_s, u"Two"_s}));
        // The real one: every entry has content, newest first, and its top is the version that was built.
        const auto all = Changelog::bundled();
        QCOMPARE(App().version(), QStringLiteral(APP_VERSION));
        QVERIFY(all.size() >= 4);
        QFile f(u":/CHANGELOG.md"_s);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(all.size(), ('\n' + f.readAll()).count("\n## ")); // none was skipped for a typo
        QList<int> before;
        for (const QVariant &v : all) {
            const auto e = v.toMap();
            QVERIFY(!e["groups"_L1].toList().isEmpty());
            for (const QVariant &g : e["groups"_L1].toList()) QVERIFY(!g.toMap()["items"_L1].toStringList().isEmpty());
            QList<int> n;
            for (const QString &p : e["version"_L1].toString().split(QRegularExpression(u"[.-]"_s))) {
                const bool letter = p.back().isLetter();       // the game has versions like 1.0.1b
                n << (letter ? p.chopped(1) : p).toInt() * 100 + (letter ? p.back().unicode() - u'a' + 1 : 0);
            }
            QVERIFY(before.isEmpty() || n < before);
            before = n;
        }
    }
    void updates()
    {
        QVERIFY(Updater::order(u"1.0.1-4"_s) < Updater::order(u"v1.0.1-10"_s));
        QVERIFY(Updater::order(u"1.0.1-10"_s) < Updater::order(u"1.0.1b-1"_s));
        QVERIFY(Updater::order(u"1.0.1b-9"_s) < Updater::order(u"1.0.2-1"_s));
        QVERIFY(Updater::order(u"1.0.9-9"_s) < Updater::order(u"1.0.10-1"_s));
        for (const QString &bad : {u"latest"_s, u"1.0.1"_s, u"1.0.1-4-rc"_s, u""_s}) QVERIFY(Updater::order(bad).isEmpty());
        const QString from = u"https://github.com/armour2413/poe2-gig-trade/releases/download/"_s;
        const auto answer = [&](const QString &tag, const QString &url, const QString &digest, bool draft = false) {
            return QJsonDocument(QJsonObject{{"tag_name"_L1, tag}, {"draft"_L1, draft}, {"assets"_L1, QJsonArray{QJsonObject{
                {"name"_L1, "poe2-gig-trade-x86_64.AppImage"_L1}, {"size"_L1, 7}, {"browser_download_url"_L1, url}, {"digest"_L1, digest}}}}}).toJson(); };
        const QString url = from + u"v1.0.1-5/x"_s, sum = u"sha256:"_s + QString(64, u'a');
        const auto found = [&](const QByteArray &a) { return Updater::newer(a, u"1.0.1-4"_s, from).version; };
        QCOMPARE(found(answer(u"v1.0.1-5"_s, url, sum)), u"1.0.1-5"_s);
        QVERIFY(found(answer(u"v1.0.1-4"_s, url, sum)).isEmpty());               // the same
        QVERIFY(found(answer(u"v1.0.1-3"_s, url, sum)).isEmpty());               // older
        QVERIFY(found(answer(u"latest"_s, url, sum)).isEmpty());
        QVERIFY(found(answer(u"v1.0.1-5"_s, url, sum, true)).isEmpty());
        QVERIFY(found(answer(u"v1.0.1-5"_s, url, QString())).isEmpty());         // nothing to check it against
        QVERIFY(found(answer(u"v1.0.1-5"_s, u"https://example.com/x"_s, sum)).isEmpty());
        QVERIFY(found("<html>").isEmpty());
    }
    void changelogOnce()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(Config::path());
        {
            App app;
            app.config.load();
            QVERIFY(app.hasNews());
            app.config.seenVersion = u"1.0.1-2"_s;
            app.openChangelog();
            QCOMPARE(app.newEntries(), int(app.changelog().size()) - 2);
            app.closeChangelog(false);                     // not read yet
            QVERIFY(app.hasNews());
            app.openChangelog();
            app.closeChangelog();
            QVERIFY(!app.hasNews());
        }
        App app;
        app.config.load();
        QVERIFY(!app.hasNews());
        QFile::remove(Config::path());
        QStandardPaths::setTestModeEnabled(false);
    }
    void identify()
    {
        using Mod = TradeApi::SeenMod;
        IdentifyCheck::Roll r;
        QVERIFY(IdentifyCheck::goodRoll(Mod{u"m"_s, u"19% increased Mana Regeneration Rate"_s, {{15, 30}}}, 1, &r));
        QCOMPARE(r.bound, 27.);
        QCOMPARE(r.chance, 0.25);                 // 27 to 30 of 15 to 30
        QCOMPARE(r.text, u"27-30% increased Mana Regeneration Rate"_s);
        QVERIFY(IdentifyCheck::goodRoll(Mod{u"m"_s, u"71% reduced Duration"_s, {{-75, -60}}}, 1, &r));
        QCOMPARE(r.bound, -63.);
        QCOMPARE(r.text, u"60-63% reduced Duration"_s);
        QVERIFY(IdentifyCheck::goodRoll(Mod{u"m"_s, u"71% reduced Cost"_s, {{-75, -60}}}, -1, &r));
        QVERIFY(r.bound == -72 && !r.least);
        QVERIFY(IdentifyCheck::goodRoll(Mod{u"m"_s, u"Has 1 Charm Slot"_s, {{1, 2}}}, 1, &r));
        QVERIFY(r.bound == 2 && r.chance == 0.5 && r.text == "Has 2 Charm Slot"_L1);
        QVERIFY(IdentifyCheck::goodRoll(Mod{u"m"_s, u"Adds 5 to 9 Damage"_s, {{1, 10}, {11, 20}}}, 1, &r));
        QVERIFY(r.bound > 10.5 && r.chance >= 0.2 && r.chance < 0.3); // of the average
        QVERIFY(!IdentifyCheck::goodRoll(Mod{u"m"_s, u"Fixed 5"_s, {{5, 5}}}, 1, &r));
        QVERIFY(!IdentifyCheck::goodRoll(Mod{u"m"_s, u"Unknown 5"_s, {{1, 5}}}, 0, &r));

        const Mod life{u"explicit.life"_s, u"12 to Life"_s, {{1, 20}}}, mana{u"explicit.mana"_s, u"3 to Mana"_s, {{1, 20}}};
        auto market = [](double div, int n, const QVector<Mod> &mods) { QVector<TradeApi::Seen> v; for (int i = 0; i < n; ++i) v << TradeApi::Seen{QString::number(i), div, {}, mods}; return v; };
        // What it goes for unidentified, identified, with good life, with good mana.
        auto run = [&](double as, double any, double goodLife, double goodMana, int n = 10) {
            IdentifyCheck c(QJsonObject{{"query"_L1, QJsonObject{{"name"_L1, u"X"_s}}}}, [](const QString &) { return 1; });
            for (int guard = 0; !c.done() && guard < 20; ++guard) {
                const QJsonObject q = c.query()["query"_L1].toObject();
                const bool whole = q["filters"_L1]["misc_filters"_L1]["filters"_L1]["identified"_L1]["option"_L1].toString() == "true"_L1;
                const QString id = q["stats"_L1].toArray()[0]["filters"_L1].toArray().at(0)["id"_L1].toString();
                c.take(market(!whole ? as : id == life.id ? goodLife : id == mana.id ? goodMana : any, whole ? 10 : n, whole ? QVector<Mod>{life, mana} : QVector<Mod>{}), n);
            }
            return c;
        };
        QCOMPARE(run(10, 5, 5, 5).verdict(0.01), IdentifyCheck::Keep);
        QCOMPARE(run(10, 5, 50, 5).identified(), 14.); // one in five is worth 45 more
        QCOMPARE(run(10, 5, 50, 5).verdict(0.01), IdentifyCheck::Identify);
        QCOMPARE(run(10, 5, 30, 5).verdict(0.01), IdentifyCheck::Even);
        QCOMPARE(run(10, 5, 50, 5).verdict(20), IdentifyCheck::Even); // not worth the trouble
        QCOMPARE(run(5, 10, 0, 0).verdict(0.01), IdentifyCheck::Identify);
        QCOMPARE(run(5, 10, 0, 0).step(), 2);     // and nothing more to search for
        QCOMPARE(run(10, 5, 50, 5, 2).verdict(0.01), IdentifyCheck::Unknown);
        IdentifyCheck c(QJsonObject(), [](const QString &) { return 1; });
        c.take(market(10, 10, {}), 10);
        c.take(market(5, 5, {life}) + market(5, 5, {mana}), 10);
        QVERIFY(c.done() && c.random());
        QCOMPARE(c.verdict(0.01), IdentifyCheck::Gamble);
    }
    void pictures()
    {
        PriceDb db(nullptr);
        db.loadFile(QByteArray(R"({"lines":[{"name":"A","baseType":"Ruby","primaryValue":1,"icon":"@web.poecdn.com/r.png"},{"name":"A","baseType":"Emerald","primaryValue":1,"icon":"@web.poecdn.com/e.png"},{"name":"B","baseType":"Ring","primaryValue":0,"icon":"@web.poecdn.com/b.png"},{"name":"C","baseType":"Ring","primaryValue":1,"icon":"@example.com/c.png"}]})").replace("@", "https:/" "/"), u"UniqueJewels"_s);
        QCOMPARE(db.pictureOf(u"A"_s, u"Emerald"_s), u"https://web.poecdn.com/e.png"_s);
        QCOMPARE(db.pictureOf(u"A"_s, u"Runemastered Ruby"_s), u"https://web.poecdn.com/r.png"_s);
        QCOMPARE(db.pictureOf(u"B"_s, u"Ring"_s), u"https://web.poecdn.com/b.png"_s); // has no price
        QVERIFY(db.pictureOf(u"C"_s, u"Ring"_s).isEmpty());
        QCOMPARE(db.uniquesOn(u"Ring"_s), QStringList{u"C"_s});
        // A patch: one looks different, one is new. What the update doesn't mention stays.
        db.loadFile(QByteArray(R"({"lines":[{"name":"A","baseType":"Ruby","primaryValue":1,"icon":"@web.poecdn.com/new.png"},{"name":"D","baseType":"Ring","primaryValue":1,"icon":"@web.poecdn.com/d.png"}]})").replace("@", "https:/" "/"), u"UniqueJewels"_s);
        QCOMPARE(db.pictureOf(u"A"_s, u"Ruby"_s), u"https://web.poecdn.com/new.png"_s);
        QCOMPARE(db.pictureOf(u"A"_s, u"Emerald"_s), u"https://web.poecdn.com/e.png"_s);
        QCOMPARE(db.pictureOf(u"D"_s, u"Ring"_s), u"https://web.poecdn.com/d.png"_s);
        QStringList rings = db.uniquesOn(u"Ring"_s);
        rings.sort();
        QCOMPARE(rings, QStringList({u"C"_s, u"D"_s}));
    }
    void unidentifiedUnique()
    {
        ItemCatalog c;
        c.load(R"({"result":[{"id":"accessory","entries":[{"type":"Utility Belt"},{"type":"Utility Belt","name":"Mageblood"},{"type":"Utility Belt","name":"Ingenuity"},{"type":"Utility Belt","name":"Mageblood"}]}]})", "{}");
        QCOMPARE(c.uniquesOn(u"Utility Belt"_s), QStringList({u"Ingenuity"_s, u"Mageblood"_s}));
        QVERIFY(c.uniquesOn(u"Nothing"_s).isEmpty());
        auto item = ItemParser(stats, c).parse(u"Item Class: Belts\nRarity: Unique\nSuperior Utility Belt\n--------\nItem Level: 80\n--------\nUnidentified\n"_s);
        QVERIFY(item && item->unidentified && item->name.isEmpty());
        QCOMPARE(item->base, u"Utility Belt"_s);
        QVERIFY(!buildSearch(*item, 10).toJson()["query"].toObject().contains("name"_L1));
        item->name = u"Mageblood"_s;
        const QJsonObject q = buildSearch(*item, 10).toJson()["query"].toObject();
        QCOMPARE(q["name"].toString(), u"Mageblood"_s);
        QCOMPARE(q["type"].toString(), u"Utility Belt"_s);
        QCOMPARE(q["filters"]["misc_filters"]["filters"]["identified"]["option"].toString(), u"false"_s);
    }
    void tabletUses_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("uses");
        QTest::addColumn<int>("others"); // further modifiers that are ticked
        const QString tail = u"--------\nCan be used in a personal Map Device to add modifiers to a Map.\n"_s;
        QTest::newRow("normal") << u"Item Class: Tablet\nRarity: Normal\nTemple Tablet\n--------\nItem Level: 80\n--------\n{ Implicit Modifier }\nAdds Vaal Beacons to a Map\n10 uses remaining\n"_s + tail << 10.0 << 0;
        QTest::newRow("magic, used") << u"Item Class: Tablet\nRarity: Magic\nTreasurer's Expedition Tablet\n--------\nItem Level: 80\n--------\n{ Implicit Modifier }\nAdds a Kalguuran Expedition to a Map\n6 uses remaining\n--------\n{ Prefix Modifier \"Treasurer's\" (Tier: 1) }\nMap contains 3(2-3) additional Rare Chests\n"_s + tail << 6.0 << 1;
        QTest::newRow("last use") << u"Item Class: Tablet\nRarity: Normal\nOverseer Tablet\n--------\nItem Level: 80\n--------\n{ Implicit Modifier }\nEmpowers the Map Boss of a Map\n1 use remaining\n"_s + tail << 1.0 << 0;
        QTest::newRow("unique") << u"Item Class: Tablet\nRarity: Unique\nFreedom of Faith\nRitual Tablet\n--------\nItem Level: 80\n--------\n{ Implicit Modifier }\nAdds Ritual Altars to a Map\n5 uses remaining\n--------\n{ Unique Modifier }\nFavours at Ritual Altars in Area costs 15(10-15)% increased Tribute\n{ Unique Modifier }\nCan Reroll Favours at Ritual Altars in your Maps twice as many times\n"_s + tail << 5.0 << 1;
        QTest::newRow("plain copy") << u"Item Class: Tablet\nRarity: Normal\nAbyss Tablet\n--------\nItem Level: 80\n--------\nAdds Abysses to a Map\n10 uses remaining (implicit)\n"_s + tail << 10.0 << 0;
    }
    void tabletUses()
    {
        QFETCH(QString, text);
        QFETCH(double, uses);
        QFETCH(int, others);
        const auto item = ItemParser(stats, catalog).parse(text);
        QVERIFY(item);
        const SearchSpec spec = buildSearch(*item, 10);
        int found = 0, more = 0;
        for (const Filter &f : spec.filters) {
            if (f.kind != Filter::StatFilter) continue;
            if (f.label.contains("remaining"_L1)) {
                ++found;
                QVERIFY(f.enabled && f.isMin);
                QCOMPARE(f.value, uses);
                QCOMPARE(f.bound, uses);
            } else if (f.enabled) ++more;
        }
        QCOMPARE(found, 1);
        QCOMPARE(more, others);
    }
    void windowsStayWhereTheyAre()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(Config::path());
        const QRect screen = QGuiApplication::primaryScreen()->geometry();
        {
            Config c;
            c.places[u"strings"_s] = {0.25, 0.5};
            c.places[u"settings"_s] = {1, 1};
            c.save();
        }
        App app;
        app.config.load();
        app.openStrings();
        app.setWindowHeight(u"strings"_s, 100);
        const QPoint put(screen.left() + int(std::lround(0.25 * (screen.width() - app.stringsArea().width()))), screen.top() + int(std::lround(0.5 * screen.height())));
        QCOMPARE(app.stringsArea().topLeft(), put);
        // One that grows moves up to stay inside, and returns when it shrinks.
        app.setWindowHeight(u"strings"_s, screen.height() - 10);
        QCOMPARE(app.stringsArea().top(), screen.top() + 10);
        app.setWindowHeight(u"strings"_s, 100);
        QCOMPARE(app.stringsArea().topLeft(), put);
        app.moveWindow(u"strings"_s, {-5000, 99999});
        QCOMPARE(app.stringsArea().topLeft(), QPoint(screen.left(), screen.bottom() + 1 - 100));
        app.resetWindow(u"strings"_s);
        QCOMPARE(app.stringsArea().center().x() / 2, screen.center().x() / 2);
        app.openSettings();
        app.setWindowHeight(u"settings"_s, 200);
        QCOMPARE(app.settingsArea().right(), screen.right());
        QCOMPARE(app.settingsArea().top(), screen.bottom() + 1 - 200);
        Config c;
        c.load();
        QVERIFY(!c.places.contains(u"strings"_s) && c.places.contains(u"settings"_s));
        QFile::remove(Config::path());
        QStandardPaths::setTestModeEnabled(false);
    }
    void tabletSearchWords()
    {
        QCOMPARE(TabletCheck::pattern(u"56% increased Quantity of Hiveblood found in Map"_s), u"Hiveblood"_s);
        QCOMPARE(TabletCheck::pattern(u"13% increased Effectiveness"_s.prepend(u"Monsters have "_s)), u"Monsters have [\\d.]+% increased Effectiveness"_s);
        QCOMPARE(TabletCheck::pattern(u"30-60% increased Quantity of Hiveblood found in Map"_s), u"Hiveblood"_s);
        // Only some rolls.
        const QRegularExpression high(TabletCheck::rollPattern(u"54-60% increased Quantity of Hiveblood found in Map"_s));
        QVERIFY(high.match(u"54% increased Quantity of Hiveblood found in Map"_s).hasMatch() && high.match(u"60% increased Quantity of Hiveblood found in Map"_s).hasMatch());
        QVERIFY(!high.match(u"53% increased Quantity of Hiveblood found in Map"_s).hasMatch() && !high.match(u"60% increased Quantity of Wombgifts found in Map"_s).hasMatch());
        QVERIFY(QRegularExpression(TabletCheck::rollPattern(u"Monsters have 14-15% increased Effectiveness"_s)).match(u"Monsters have 15% increased Effectiveness"_s).hasMatch());
        // Every modifier is found by its words, however many it adds, and no other one is.
        const QStringList all = ModInfo::instance().texts(u"Tablet"_s);
        QVERIFY(all.size() > 50);
        auto shown = [](QString s, int n) {
            s.replace(u"# additional"_s, n == 1 ? u"an additional"_s : u"2 additional"_s);
            if (n == 1) { s.replace(u"additional Rare Monsters"_s, u"additional Rare Monster"_s).replace(u"additional Rare Chests"_s, u"additional Rare Chest"_s).replace(u"additional Shrines"_s, u"additional Shrine"_s).replace(u"additional Essences"_s, u"additional Essence"_s).replace(u"additional Strongboxes"_s, u"additional Strongbox"_s).replace(u"additional Azmeri Spirits"_s, u"additional Azmeri Spirit"_s); }
            return s.replace(u'#', u"25"_s);
        };
        for (const QString &mod : all)
            for (const int n : {1, 2}) {
                const QRegularExpression words(TabletCheck::pattern(shown(mod, n)), QRegularExpression::CaseInsensitiveOption);
                QVERIFY2(words.isValid(), qPrintable(mod));
                for (const QString &other : all) {
                    // The one that is part of another. That is only on Abyss Tablets, and the search is for one kind.
                    if (mod == "Monsters have #% increased Effectiveness"_L1 && other.startsWith("Abyssal Monsters have"_L1)) continue;
                    const bool same = other == mod || (mod.contains("additional Azmeri"_L1) && other.contains("additional Azmeri"_L1));
                    for (const int k : {1, 2}) QVERIFY2(words.match(shown(other, k)).hasMatch() == same, qPrintable(words.pattern() + u" / "_s + other));
                }
            }
    }
    void tabletCheck()
    {
        const auto mine = ItemParser(stats, catalog).parse(u"Item Class: Tablet\nRarity: Magic\nTreasurer's Breach Tablet\n--------\nItem Level: 80\n--------\n{ Implicit Modifier }\nAdds an Otherworldy Breach to a Map\n4 uses remaining\n--------\n{ Prefix Modifier \"Treasurer's\" (Tier: 1) }\nMap contains 3(2-3) additional Rare Chests\n"_s);
        QVERIFY(mine && TabletCheck::applies(*mine));
        QVERIFY(!TabletCheck::applies(item(u"MagicItem"_s)));
        const auto up = [](const QString &) { return 1; };
        TabletCheck c(buildSearch(*mine, 10), up);
        using Mod = TradeApi::SeenMod;
        const Mod hive{u"explicit.hive"_s, u"56% increased Quantity of Hiveblood found in Map"_s, {{30, 60}}}, womb{u"explicit.womb"_s, u"31% increased Quantity of Wombgifts found in Map"_s, {{30, 60}}},
                  gold{u"explicit.gold"_s, u"26% increased Gold found in Map"_s, {{25, 35}}};
        auto listed = [](double div, int n, const QVector<Mod> &mods) { QVector<TradeApi::Seen> v; for (int i = 0; i < n; ++i) v << TradeApi::Seen{QString::number(i), div, {}, mods}; return v; };
        auto query = [&] { return c.query()["query"_L1].toObject(); };
        auto least = [&] { return query()["filters"_L1]["trade_filters"_L1]["filters"_L1]["price"_L1]["min"_L1].toDouble(); };
        // Any fresh tablet of this kind: neither its own modifier nor its used state matters.
        QCOMPARE(query()["type"_L1].toString(), u"Breach Tablet"_s);
        QCOMPARE(query()["status"_L1]["option"_L1].toString(), u"securable"_s); // whatever the setting is
        QCOMPARE(query()["stats"_L1][0]["filters"_L1].toArray().size(), 1);
        QCOMPARE(query()["stats"_L1][0]["filters"_L1][0]["value"_L1]["min"_L1].toDouble(), 10.);
        QCOMPARE(least(), 0.);
        c.take(listed(0.05, 10, {gold}) + listed(0.05, 5, {}));
        QCOMPARE(least(), 1.);
        c.take(listed(1, 10, {hive, womb}) + listed(1, 10, {gold}));
        QCOMPARE(least(), 5.);
        c.take(listed(5, 10, {hive, womb}));
        // Gold is as common on cheap ones. Two high rolls and the pair are left.
        QCOMPARE(c.wants().size(), 3);
        QCOMPARE(c.steps(), 6);
        while (!c.done()) {
            const QJsonArray f = query()["stats"_L1][0]["filters"_L1].toArray();
            if (f.size() == 3) { QVERIFY(!f[1].toObject().contains("value"_L1)); c.take(listed(1.4, 10, {hive, womb})); }
            else { QCOMPARE(f[1].toObject()["value"_L1]["min"_L1].toDouble(), 54.); c.take(listed(f[1].toObject()["id"_L1].toString() == hive.id ? 0.3 : 0.06, 10, {hive})); }
        }
        auto want = [](const TabletCheck &t, const QStringList &ids) { for (const auto &w : t.wants()) if (w.ids == ids) return w; return TabletCheck::Want(); };
        const auto pair = want(c, {hive.id, womb.id}), high = want(c, {hive.id}), dull = want(c, {womb.id});
        QCOMPARE(pair.text, u"Quantity of Hiveblood found + Quantity of Wombgifts found"_s);
        QCOMPARE(high.text, u"54-60% increased Quantity of Hiveblood found in Map"_s);
        QCOMPARE(pair.find.size(), 2);
        QVERIFY(c.worth(pair, 0.1) && c.worth(high, 0.1) && !c.worth(dull, 0.001));
        QVERIFY(!c.worth(high, 1));              // too small a difference

        SearchSpec own;                          // whether a tablet has it, and rolled high enough
        own.filters.resize(1);
        own.filters[0].ids = QStringList{hive.id};
        own.filters[0].value = 50;
        QVERIFY(!TabletCheck::has(own, high) && !TabletCheck::has(own, pair));
        own.filters[0].value = 54;
        QVERIFY(TabletCheck::has(own, high));
        own.filters << own.filters[0];
        own.filters[1].ids = QStringList{womb.id};
        QVERIFY(TabletCheck::has(own, pair) && !TabletCheck::has(own, TabletCheck::Want()));

        const TabletCheck again = TabletCheck::fromJson(QJsonDocument::fromJson(QJsonDocument(c.toJson()).toJson()).object());
        QVERIFY(again.done() && again.step() == c.step() && again.cheap() == c.cheap());
        const auto kept = want(again, {hive.id});
        QVERIFY(kept.div == 0.3 && kept.seen == 10 && kept.rolled && kept.least && kept.bound == 54 && kept.find == high.find && kept.priced);
        TabletCheck none(buildSearch(*mine, 10), up); // nothing for sale
        for (int i = 0; i < TabletCheck::kSamples; ++i) none.take({});
        QVERIFY(none.done() && none.wants().isEmpty());
    }
    void fewerRequests()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir(cacheDir()).removeRecursively();
        const QJsonObject query{{"query"_L1, QJsonObject{{"type"_L1, u"X"_s}}}};
        FakeSite site;
        PriceDb prices(nullptr);
        {
            TradeApi api(&site, &prices);
            api.setLeague(u"L"_s);
            QSignalSpy results(&api, &TradeApi::results);
            // Called off while the search is under way: what it found is used the next time.
            api.search(query);
            api.cancel();
            QTest::qWait(50);
            QVERIFY(results.isEmpty() && site.searches == 1 && site.fetches == 0);
            api.search(query);
            QVERIFY(results.wait(2000));
            QVERIFY(site.searches == 1 && site.fetches == 1);
            QVERIFY(results.last()[2].toBool());
            QCOMPARE(results.last()[0].toList().size(), 1);
            QCOMPARE(api.searchesKept(), 1);
        }
        {
            TradeApi api(&site, &prices);        // after a restart
            api.setLeague(u"L"_s);
            QSignalSpy results(&api, &TradeApi::results);
            api.search(query);
            QCOMPARE(results.size(), 1);
            QCOMPARE(results[0][0].toList()[0].toMap()[u"amount"_s].toString(), u"2"_s);
            QVERIFY(!api.browserUrl().isEmpty() && site.searches == 1 && site.fetches == 1);
            // Blocked by the site.
            site.status = 429;
            site.headers = {{"Retry-After", "600"}};
            QSignalSpy failed(&api, &TradeApi::failed);
            api.setLeague(u"M"_s);
            api.search(query);
            QVERIFY(failed.wait(2000));
            QCOMPARE(site.searches, 2);
        }
        TradeApi api(&site, &prices);            // still blocked after another one
        api.setLeague(u"M"_s);
        QSignalSpy waiting(&api, &TradeApi::waiting);
        api.search(query);
        QCOMPARE(waiting.size(), 1);
        QVERIFY(waiting[0][0].toInt() > 500);
        QCOMPARE(site.searches, 2);
        api.cancel();
        QDir(cacheDir()).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
    }
    void searchOnClick()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir(cacheDir()).removeRecursively();
        QFile::remove(Config::path());
        const QString text = QString::fromUtf8(read(u"items/RareWithImplicit.txt"_s));
        {
            App app;
            app.network()->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, u"127.0.0.1"_s, 1)); // nothing gets out
            app.setLeague(u"L"_s);
            QSignalSpy started(&app.api(), &TradeApi::started);
            app.showItem(text);
            QVERIFY(started.size() == 1 && !app.toSearch());
            app.closePanel();
            app.setAutoSearch(false);
        }
        {
            App app;                             // a new one, as the second search of the same one would have to wait
            app.config.load();
            app.network()->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, u"127.0.0.1"_s, 1));
            app.setLeague(u"L"_s);
            QSignalSpy started(&app.api(), &TradeApi::started), failed(&app.api(), &TradeApi::failed);
            app.showItem(text);
            QVERIFY(started.isEmpty() && app.toSearch() && !app.busy());
            app.cycleListing();                  // neither does a change search
            QVERIFY(started.isEmpty() && app.toSearch());
            app.searchNow();
            QVERIFY(started.size() == 1 && !app.toSearch());
            QVERIFY(failed.wait(5000));
            QVERIFY(app.toSearch());             // to try again
            app.openSettings();
            app.setAutoSearch(true);
            app.closeSettings();
            QVERIFY(started.size() == 2 && !app.toSearch());
            app.setAutoSearch(false);
            app.closePanel();
        }
        Config c;
        c.load();
        QVERIFY(!c.autoSearch);
        // What is known shows without a click.
        FakeSite site;
        PriceDb prices(nullptr);
        TradeApi api(&site, &prices);
        api.setLeague(u"L"_s);
        QSignalSpy results(&api, &TradeApi::results);
        const QJsonObject query{{"query"_L1, QJsonObject{{"type"_L1, u"X"_s}}}};
        QVERIFY(!api.knows(query));
        api.search(query);
        QVERIFY(results.wait(2000));
        QVERIFY(api.knows(query) && !api.browserUrl().isEmpty());
        api.cancel();
        QVERIFY(api.browserUrl().isEmpty());
        QFile::remove(Config::path());
        QDir(cacheDir()).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
    }
    // As Firefox writes it, without compressing anything.
    static QByteArray packed(const QByteArray &text)
    {
        QByteArray out("mozLz40\0", 8);
        for (int i = 0; i < 4; ++i) out += char(text.size() >> (8 * i));
        out += char(0xf0);
        qsizetype n = text.size() - 15;
        for (; n >= 255; n -= 255) out += char(255);
        return out + char(n) + text;
    }
    static QByteArray cookies(const QByteArray &host, const QByteArray &session) { return packed(R"({"windows":[],"cookies":[{"host":"other.com","name":"POESESSID","value":"ffffffffffffffffffffffffffffffff"},{"host":")" + host + R"(","name":"POESESSID","value":")" + session + R"("}]})"); }
    void firefoxFiles()
    {
        // "abcabcabcabc!": three plain, nine copied from three back, one plain
        const QByteArray lz = QByteArray("mozLz40\0\x0d\0\0\0", 12) + QByteArray("\x35" "abc" "\x03\0" "\x10" "!", 8);
        QCOMPARE(Account::unpack(lz), QByteArray("abcabcabcabc!"));
        for (qsizetype n = 0; n < lz.size(); ++n) QVERIFY(Account::unpack(lz.left(n)).isEmpty());
        QByteArray far = lz;
        far[16] = 9;                             // from before the start
        QVERIFY(Account::unpack(far).isEmpty());
        QCOMPARE(Account::unpack(packed(QByteArray(1000, 'x'))), QByteArray(1000, 'x'));

        const QByteArray a(32, 'a'), b(32, 'b');
        QTemporaryDir profile;
        QVERIFY(Account::sessionIn(profile.path()).isEmpty());
        sqlite3 *db = nullptr;
        QCOMPARE(sqlite3_open(QFile::encodeName(profile.filePath(u"cookies.sqlite"_s)).constData(), &db), SQLITE_OK);
        // Left open and not written back, as by a browser that runs.
        const QByteArray sql = "PRAGMA journal_mode=WAL; CREATE TABLE moz_cookies(name, value, host, lastAccessed);"
                               "INSERT INTO moz_cookies VALUES('POESESSID','" + b + "','evil.com',9),('POESESSID','bad value','.pathofexile.com',8),('POESESSID','" + a + "','.pathofexile.com',1)";
        QCOMPARE(sqlite3_exec(db, sql.constData(), nullptr, nullptr, nullptr), SQLITE_OK);
        QCOMPARE(Account::sessionIn(profile.path()), a);
        sqlite3_close(db);
        QVERIFY(QDir(profile.path()).mkdir(u"sessionstore-backups"_s));
        QFile f(profile.filePath(u"sessionstore-backups/recovery.jsonlz4"_s));
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write(cookies(".pathofexile.com", b)) > 0);
        f.close();
        QCOMPARE(Account::sessionIn(profile.path()), b);
    }
    void sessionGoesOnlyToTheSite()
    {
        const QByteArray s(32, 'a');
        QCOMPARE(Account::withSession(QNetworkRequest(QUrl(u"https://www.pathofexile.com/api/x"_s)), s).rawHeader("Cookie"), "POESESSID=" + s);
        for (const QString &url : {u"http://www.pathofexile.com/"_s, u"https://poe.ninja/"_s, u"https://www.pathofexile.com.evil.com/"_s, u"https://web.poecdn.com/"_s})
            QVERIFY(!Account::withSession(QNetworkRequest(QUrl(url)), s).hasRawHeader("Cookie"));

        QStandardPaths::setTestModeEnabled(true);
        QDir(cacheDir()).removeRecursively();
        FakeSite site;
        PriceDb prices(nullptr);
        TradeApi api(&site, &prices);
        api.setLeague(u"L"_s);
        QSignalSpy results(&api, &TradeApi::results), refused(&api, &TradeApi::sessionRefused);
        api.setSession(s);
        api.search({{"a"_L1, 1}});
        QVERIFY(results.wait(2000));
        QVERIFY(site.cookie == "POESESSID=" + s && refused.isEmpty()); // the listings too
        QDir(cacheDir()).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
    }
    void signingIn()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(Account::path());
        const QByteArray path = qgetenv("PATH"), anyone(32, 'a'), mine(32, 'b');
        // A browser that has a session from the start, and is signed in when the test says so.
        QTemporaryDir bin;
        auto write = [](const QString &name, const QByteArray &data) { QFile f(name); return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner); };
        QVERIFY(write(bin.filePath(u"anyone"_s), cookies(".pathofexile.com", anyone)) && write(bin.filePath(u"mine"_s), cookies(".pathofexile.com", mine)));
        QVERIFY(write(bin.filePath(u"firefox"_s), "#!/bin/bash\nd=\"$6/sessionstore-backups\"; mkdir -p \"$d\"; here=$(dirname \"$0\"); cp \"$here/anyone\" \"$d/recovery.jsonlz4\"\n"
                                                 "while sleep 0.05; do [ -e \"$here/close\" ] && exit; [ -e \"$here/in\" ] && cp \"$here/mine\" \"$d/recovery.jsonlz4\"; done\n"));
        qputenv("PATH", QFile::encodeName(bin.path()) + ':' + path);
        const QString profile = Account::findBrowser().profile;
        if (!Account::findBrowser().program.startsWith(bin.path())) { qputenv("PATH", path); QStandardPaths::setTestModeEnabled(false); QSKIP("Firefox is a snap here"); }
        FakeSite site;
        site.good = mine;
        {
            Account a(&site);
            a.signIn();
            QVERIFY(a.signingIn() && QFileInfo::exists(profile + u"/user.js"_s));
            QTRY_COMPARE_WITH_TIMEOUT(site.asked, 1, 4000);
            QTest::qWait(50);
            QVERIFY(a.signingIn() && !a.signedIn()); // a session, but anyone's
            QVERIFY(write(bin.filePath(u"in"_s), "1"));
            QTRY_VERIFY_WITH_TIMEOUT(a.signedIn(), 9000);
            QVERIFY(!a.signingIn() && a.session() == mine && a.name() == "Exile#1234"_L1);
            QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(profile), 4000); // closed, and nothing left behind
            QCOMPARE(QFileInfo(Account::path()).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
        }
        QVERIFY(QFile::remove(bin.filePath(u"in"_s)));
        {
            Account a(&site);                    // after a restart
            a.load();
            QVERIFY(a.signedIn());
            QTest::qWait(50);
            QVERIFY(a.signedIn());
        }
        {
            site.status = 503;                   // says nothing about the session
            Account a(&site);
            a.load();
            QTest::qWait(50);
            QVERIFY(a.signedIn());
            site.status = 200;
        }
        {
            site.good.clear();                   // it ran out
            Account a(&site);
            QSignalSpy told(&a, &Account::notify);
            a.load();
            QTRY_VERIFY(!a.signedIn());
            QVERIFY(told.size() == 1 && !QFileInfo::exists(Account::path()));
            // The browser is closed without signing in.
            QVERIFY(write(bin.filePath(u"close"_s), "1"));
            a.signIn();
            QTRY_VERIFY(!a.signingIn());
            QVERIFY(!a.signedIn() && !a.note().isEmpty() && !QFileInfo::exists(profile));
            QVERIFY(QFile::remove(bin.filePath(u"close"_s)));
            a.signIn();
            a.cancel();
            QVERIFY(!a.signingIn());
            QTRY_VERIFY(!QFileInfo::exists(profile));
        }
        qputenv("PATH", path);
        QStandardPaths::setTestModeEnabled(false);
    }
    void accountAndIpLimits()
    {
        RateLimiter limit;
        const QList<std::pair<QByteArray, QByteArray>> headers{{"X-Rate-Limit-Rules", "Account,Ip"}, {"X-Rate-Limit-Account", "5:10:60,30:300:1800"}, {"X-Rate-Limit-Account-State", "0:10:0,0:300:0"},
                                                               {"X-Rate-Limit-Ip", "5:10:60,30:300:1800"}, {"X-Rate-Limit-Ip-State", "0:10:0,30:300:0"}};
        const FakeReply reply(QNetworkRequest(), {}, 200, headers, nullptr);
        limit.update(&reply);
        QVERIFY(limit.waitMs() > 60 * 1000);     // used up by someone else with this IP
    }
    void searchesLeft()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir(cacheDir()).removeRecursively();
        QVERIFY(RateLimiter().usage().isEmpty() && RateLimiter().toJson().isEmpty());
        const QJsonObject query{{"query"_L1, QJsonObject{{"type"_L1, u"X"_s}}}};
        FakeSite site;
        site.headers = {{"X-Rate-Limit-Rules", "Ip"}, {"X-Rate-Limit-Ip", "30:300:1800,5:10:60"}, {"X-Rate-Limit-Ip-State", "12:300:0,1:10:0"}};
        PriceDb prices(nullptr);
        {
            TradeApi api(&site, &prices);
            api.setLeague(u"L"_s);
            QSignalSpy results(&api, &TradeApi::results), limits(&api, &TradeApi::limitsChanged);
            api.search(query);
            QVERIFY(results.wait(2000));
            QVERIFY(!limits.isEmpty());
            const auto u = api.searchLimit().usage();
            QCOMPARE(u.size(), 2);
            QVERIFY(u[0].window == 10 && u[0].used == 1 && u[0].max == 5 && u[0].freeMs > 8000 && u[0].freeMs <= 10000);
            QVERIFY(u[1].window == 300 && u[1].used == 12 && u[1].max == 30 && u[1].who == "Ip"_L1);
            QVERIFY(u[1].freeMs > 280 * 1000 && u[1].freeMs < 290 * 1000); // those of others are older than ten seconds
        }
        {
            App app;                             // after a restart
            QCOMPARE(app.limits()[u"text"_s].toString(), u"18 searches left"_s);
            QVERIFY(!app.limits()[u"low"_s].toBool());
            const QVariantList groups = app.limits()[u"groups"_s].toList();
            QCOMPARE(groups.size(), 2);
            const QVariantMap row = groups[0].toMap()[u"rows"_s].toList()[1].toMap();
            QVERIFY(row[u"span"_s] == u"5 min"_s && row[u"used"_s] == 12 && row[u"max"_s] == 30 && row[u"next"_s].toString().startsWith(u"4:"_s));
        }
        // Full, and with an account: the time until the next one.
        site.headers = {{"X-Rate-Limit-Rules", "Account,Ip"}, {"X-Rate-Limit-Account", "30:300:1800"}, {"X-Rate-Limit-Account-State", "3:300:0"}, {"X-Rate-Limit-Ip", "30:300:1800"}, {"X-Rate-Limit-Ip-State", "30:300:0"}};
        RateLimiter full;
        const FakeReply reply(QNetworkRequest(), {}, 200, site.headers, nullptr);
        full.update(&reply);
        QVERIFY(std::abs(full.usage()[0].freeMs - full.waitMs()) < 1000);
        RateLimiter again;
        again.restore(full.toJson());
        QVERIFY(again.waitMs() > 290 * 1000 && again.usage().size() == 2 && again.usage()[0].who == "Account"_L1);
        again = {};
        again.restore({{"rules"_L1, QJsonArray{QJsonArray{5, 10, u"Ip"_s}}}, {"sent"_L1, QJsonArray{1000, QDateTime::currentMSecsSinceEpoch() + 99999}}});
        QCOMPARE(again.usage()[0].used, 0);      // long ago, or from a clock that was wrong
        QDir(cacheDir()).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
    }
    void backgroundLeavesRoom()
    {
        RateLimiter limit;
        const QList<std::pair<QByteArray, QByteArray>> headers{{"X-Rate-Limit-Rules", "Ip"}, {"X-Rate-Limit-Ip", "15:60:300,30:300:1800"}, {"X-Rate-Limit-Ip-State", "0:60:0,15:300:0"}};
        const FakeReply reply(QNetworkRequest(), {}, 200, headers, nullptr);
        limit.update(&reply);                    // 15 in the last five minutes, none in the last
        QCOMPARE(limit.waitMs(), 0);
        QVERIFY(limit.waitMs(0.8) > 60 * 1000);
    }
    void cacheOverview()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir(cacheDir()).removeRecursively();
        auto write = [](const QString &name, const QByteArray &data) { QFile f(cacheDir() + u'/' + name); return f.open(QIODevice::WriteOnly) && f.write(data) == data.size(); };
        auto row = [](const App &app, const QString &name) {
            for (const QVariant &g : app.cache()[u"groups"_s].toList())
                for (const QVariant &r : g.toMap()[u"rows"_s].toList()) if (r.toMap()[u"name"_s] == name) return r.toMap();
            return QVariantMap();
        };
        {
            App app;
            QCOMPARE(row(app, u"Prices"_s)[u"size"_s].toString(), u"empty"_s);
            QCOMPARE(row(app, u"Searches"_s)[u"size"_s].toString(), u"empty"_s);
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        // One quote that still counts and one that is too old.
        QVERIFY(write(u"quotes.json"_s, QJsonDocument(QJsonObject{{"L|a|1"_L1, QJsonArray{1.5, 3, now - 1000}}, {"L|b|1"_L1, QJsonArray{1.5, 3, now - 3 * 3600 * 1000LL}}}).toJson()));
        QVERIFY(QDir(cacheDir()).mkpath(u"pictures/data8/1"_s));
        QVERIFY(write(u"pictures/data8/1/a.d"_s, QByteArray(1500, 'x')));
        QVERIFY(write(u"pictures/data8/1/b.d"_s, QByteArray(500, 'x')));
        QVERIFY(write(u"leagues.json"_s, "{}"));
        {
            QFile f(cacheDir() + u"/leagues.json"_s);
            QVERIFY(f.open(QIODevice::ReadWrite) && f.setFileTime(QDateTime::currentDateTime().addSecs(-3 * 3600 - 60), QFileDevice::FileModificationTime));
        }
        App app;
        QCOMPARE(row(app, u"Pictures"_s)[u"size"_s].toString(), u"2.0 kB"_s);
        QVERIFY(row(app, u"Pictures"_s)[u"detail"_s].toString().startsWith(u"2 pictures"_s));
        QVERIFY(row(app, u"Gems and jewel pairs"_s)[u"detail"_s].toString().startsWith(u"1 prices"_s));
        QVERIFY(row(app, u"Leagues"_s)[u"detail"_s].toString().contains(u"3 h ago"_s));

        app.openSettings();
        app.openCache();
        QVERIFY(app.cacheVisible() && !app.settingsVisible());
        QVERIFY(!app.cacheArea().isEmpty());
        app.openSettings();                      // and back
        QVERIFY(!app.cacheVisible() && app.settingsVisible());
        QDir(cacheDir()).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
    }
    void hotkeyNames()
    {
        QCOMPARE(GameLink::label(u"Ctrl+Prior"_s), u"Ctrl+Page Up"_s);
        QCOMPARE(GameLink::label(u"Alt+space"_s), u"Alt+Space"_s);
        QCOMPARE(GameLink::label(u"Ctrl+odiaeresis"_s), u"Ctrl+Ö"_s);
        QCOMPARE(GameLink::label(u"Ctrl+grave"_s), u"Ctrl+`"_s);
        QCOMPARE(GameLink::label(u"Ctrl+Shift+D"_s), u"Ctrl+Shift+D"_s);
        for (const QString &k : {u"G"_s, u"1"_s, u"space"_s, u"Return"_s, u"odiaeresis"_s, u"KP_Add"_s, u"dead_circumflex"_s, u"Cyrillic_ef"_s}) QVERIFY2(GameLink::isTypingKey(k), qPrintable(k));
        for (const QString &k : {u"Tab"_s, u"F6"_s, u"Pause"_s, u"Insert"_s, u"Home"_s}) QVERIFY2(!GameLink::isTypingKey(k), qPrintable(k));
    }
    void unzipping()
    {
        // A zip made by Python: "a/b.txt" deflated and "c.txt" stored.
        const QByteArray zip = QByteArray::fromBase64("UEsDBBQAAAAIADqZnl0v+vhICwAAAHgAAAAHAAAAYS9iLnR4dMtIzcnJV8igOwkAUEsDBBQAAAAAADqZnl0L+UNWBgAAAAYAAAAFAAAAYy50eHRzdG9yZWRQSwECFAMUAAAACAA6mZ5dL/r4SAsAAAB4AAAABwAAAAAAAAAAAAAAgAEAAAAAYS9iLnR4dFBLAQIUAxQAAAAAADqZnl0L+UNWBgAAAAYAAAAFAAAAAAAAAAAAAACAATAAAABjLnR4dFBLBQYAAAAAAgACAGgAAABZAAAAAAA=");
        const auto files = GameFont::unzip(zip);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.value(u"b.txt"_s), QByteArray("hello ").repeated(20));
        QCOMPARE(files.value(u"c.txt"_s), QByteArray("stored"));
        QByteArray broken = zip;
        broken[45] = char(broken[45] ^ 0x55);
        QVERIFY(GameFont::unzip(broken).isEmpty());
        QVERIFY(GameFont::unzip(zip.left(zip.size() / 2)).isEmpty());
        QVERIFY(GameFont::unzip("nonsense").isEmpty());
    }
    void liveSearch()
    {
        if (!qEnvironmentVariableIsSet("LIVE_API")) QSKIP("set LIVE_API=1 to query the real trade site");
        QNetworkAccessManager nam;
        PriceDb prices(&nam);
        TradeData data(&nam);
        QSignalSpy ready(&data, &TradeData::changed);
        data.load();
        QVERIFY(!ready.isEmpty() || ready.wait(20000));
        prices.setLeague(data.leagues.first());
        QSignalSpy updated(&prices, &PriceDb::updated);
        QVERIFY(prices.size() || updated.wait(30000));
        TradeApi api(&nam, &prices);
        api.setLeague(data.leagues.first());
        QSignalSpy ok(&api, &TradeApi::results), bad(&api, &TradeApi::failed);
        QElapsedTimer t;
        t.start();
        api.search(buildSearch(item(u"RareWithImplicit"_s), 10).toJson());
        QVERIFY(ok.wait(15000));
        QVERIFY(bad.isEmpty());
        qInfo("first listings after %lld ms, %d total, %s", t.elapsed(), ok[0][1].toInt(), QJsonDocument::fromVariant(ok[0][0]).toJson(QJsonDocument::Compact).left(600).constData());
        QVERIFY(ok[0][1].toInt() > 0);
    }
};

QTEST_MAIN(Tests)
#include "tests.moc"
