#include "app.h"
#include "capture.h"
#include "gamefont.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCommandLineParser>
#include <QDesktopServices>
#include <QFile>
#include <QIcon>
#include <QJsonDocument>
#include <QLockFile>
#include <QMenu>
#include <QPainter>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlNetworkAccessManagerFactory>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QUrl>
#include <linux/close_range.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

static QIcon trayIcon()
{
    QPixmap p(64, 64);
    p.fill(Qt::transparent);
    QPainter g(&p);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(QPen(QColor(0xd9, 0xb8, 0x6c), 6));
    g.setBrush(QColor(0x15, 0x16, 0x1a));
    g.drawEllipse(6, 6, 52, 52);
    g.setPen(QPen(QColor(0xd9, 0xb8, 0x6c), 7, Qt::SolidLine, Qt::RoundCap));
    g.drawLine(24, 20, 24, 44);
    g.drawLine(24, 20, 38, 26);
    g.drawLine(38, 26, 24, 34);
    return QIcon(p);
}

// Offline helpers, also used by the tests: poe2-gig-trade --item file / --ocr image
static int runTool(App &app, const QString &itemFile, const QString &ocrFile, int uiHeight)
{
    QTextStream out(stdout);
    if (!itemFile.isEmpty()) {
        QFile f(itemFile);
        if (!f.open(QIODevice::ReadOnly)) { out << "cannot read " << itemFile << "\n"; return 1; }
        const auto item = ItemParser(app.statDb(), app.catalog()).parse(QString::fromUtf8(f.readAll()).remove(u'\r'));
        if (!item) { out << "not an item\n"; return 1; }
        const SearchSpec s = buildSearch(*item, app.config.range);
        out << item->rarity << " | " << item->name << " | " << item->base << " | " << item->tradeCategory << " | ilvl " << item->ilvl << "\n";
        for (const Filter &x : s.filters) {
            out << (x.enabled ? "[x] " : "[ ] ") << x.label << (x.hasValue ? (x.isMin ? "  >= " : "  <= ") + QString::number(x.bound) : QString()) << (x.tag.isEmpty() ? QString() : "  (" + x.tag + ")");
            for (const int t : x.tiers) out << "  T" << t;
            out << "\n";
        }
        for (const QString &u : item->unknownMods) out << "??? " << u << "\n";
        const Price *p = item->rarity == "Unique"_L1 ? app.prices().findUnique(item->name, item->base) : app.prices().find(item->base);
        if (p) out << "poe.ninja: " << app.prices().format(p->div) << "\n";
        out << QJsonDocument(s.toJson()).toJson(QJsonDocument::Compact) << "\n";
        return 0;
    }
    const QImage image(ocrFile);
    if (image.isNull()) { out << "cannot read " << ocrFile << "\n"; return 1; }
    const auto rows = app.readPanel(image, uiHeight ? uiHeight : image.height());
    const QVariantList priced = app.priceRewards(rows);
    for (const RewardRow &r : rows) {
        QString price;
        for (const auto &v : priced) if (v.toMap()["name"].toString() == r.name && v.toMap()["y"].toInt() == r.rect.center().y()) price = v.toMap()["price"].toString() + (v.toMap()["best"].toBool() ? u"  <- best"_s : QString());
        out << r.qty << "x " << (r.name.isEmpty() ? u"? \""_s + r.raw + u'"' : r.name) << "   " << (price.isEmpty() ? u"-"_s : price) << "\n";
    }
    return rows.isEmpty();
}

// The pictures of items are downloaded once and then kept: a changed one gets another address.
class PictureLoader : public QNetworkAccessManager {
public:
    explicit PictureLoader(QObject *parent) : QNetworkAccessManager(parent)
    {
        auto *cache = new QNetworkDiskCache(this);
        cache->setCacheDirectory(cacheDir() + u"/pictures"_s);
        cache->setMaximumCacheSize(30 * 1024 * 1024);
        setCache(cache);
    }
protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *data) override
    {
        QNetworkRequest r(request);
        r.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
        r.setTransferTimeout(15000);
        return QNetworkAccessManager::createRequest(op, r, data);
    }
};
struct Pictures : QQmlNetworkAccessManagerFactory {
    QNetworkAccessManager *create(QObject *parent) override { return new PictureLoader(parent); }
};

int main(int argc, char **argv)
{
    // The game is an X11 client under XWayland. Being one too gives us its coordinates, its
    // clipboard and an overlay that needs no compositor support.
    qputenv("QT_QPA_PLATFORM", qEnvironmentVariableIsSet("P2GT_PLATFORM") ? qgetenv("P2GT_PLATFORM") : QByteArray("xcb"));
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
    // Never compete with the game for the GPU; this UI is a few rectangles and some text.
    qputenv("QT_QUICK_BACKEND", "software");
    QApplication qt(argc, argv);
    QApplication::setApplicationName(u"poe2-gig-trade"_s);
    QApplication::setDesktopFileName(u"poe2-gig-trade"_s);
    QApplication::setApplicationVersion(QStringLiteral(APP_VERSION));
    QApplication::setQuitOnLastWindowClosed(false);

    QCommandLineParser cli;
    cli.setApplicationDescription(u"Fast Path of Exile 2 price checks"_s);
    cli.addHelpOption();
    cli.addVersionOption();
    const QCommandLineOption itemOpt(u"item"_s, u"Print the search for a copied item saved in <file>."_s, u"file"_s);
    const QCommandLineOption ocrOpt(u"ocr"_s, u"Read the expedition panel from a screenshot."_s, u"image"_s);
    const QCommandLineOption heightOpt(u"ui-height"_s, u"Game window height the screenshot was cropped from."_s, u"px"_s);
    cli.addOptions({itemOpt, ocrOpt, heightOpt});
    cli.process(qt);

    App app;
    app.config.load();
    if (cli.isSet(itemOpt) || cli.isSet(ocrOpt)) {
        app.loadDatabases();
        if (app.catalog().bases.isEmpty()) {
            QObject::connect(&app, &App::leaguesChanged, &qt, &QCoreApplication::quit);
            QTimer::singleShot(20000, &qt, &QCoreApplication::quit);
            qt.exec();
        }
        return runTool(app, cli.value(itemOpt), cli.value(ocrOpt), cli.value(heightOpt).toInt());
    }

    QLockFile lock(cacheDir() + u"/lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) { qWarning("poe2-gig-trade is already running (see the tray icon)."); return 1; }

    QSystemTrayIcon tray(trayIcon());
    QMenu menu;
    menu.addAction(u"Settings"_s, &app, &App::openSettings);
    menu.addAction(u"Saved strings"_s, &app, &App::openStrings);
    menu.addAction(u"What's new"_s, &app, &App::openChangelog);
    QMenu *leagueMenu = menu.addMenu(u"League"_s);
    menu.addAction(u"Open config file"_s, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(Config::path())); });
    menu.addAction(u"Quit"_s, &qt, &QCoreApplication::quit);
    tray.setContextMenu(&menu);
    tray.show();
    QObject::connect(&app, &App::notify, &tray, [&](const QString &t) { qWarning("%s", qPrintable(t)); tray.showMessage(u"poe2-gig-trade"_s, t, QSystemTrayIcon::Information, 6000); });
    QObject::connect(&app, &App::leaguesChanged, &menu, [&] {
        tray.setToolTip(u"poe2-gig-trade: %1 price check, %2 expedition, %3 settings"_s.arg(app.keys()[u"price"_s].toString(), app.keys()[u"expedition"_s].toString(), app.keys()[u"settings"_s].toString()));
        leagueMenu->clear();
        for (const QString &l : app.leagues()) {
            QAction *a = leagueMenu->addAction(l, [&app, l] { app.selectLeague(l); });
            a->setCheckable(true);
            a->setChecked(l == app.league());
        }
    }, Qt::QueuedConnection);

    GameFont font;

    Pictures pictures;
    QQmlApplicationEngine engine;
    engine.setNetworkAccessManagerFactory(&pictures);
    engine.rootContext()->setContextProperty(u"gameFont"_s, &font);
    engine.rootContext()->setContextProperty(u"app"_s, &app);
    engine.load(QUrl(u"qrc:/qml/Main.qml"_s));
    if (engine.rootObjects().isEmpty()) return 1;

    app.loadDatabases();
    font.load(app.network());
    QString error;
    if (!app.start(&error)) { qCritical("%s", qPrintable(error)); return 1; }
    qInfo("ready: %s = price check, %s = expedition", qPrintable(app.config.priceKey), qPrintable(app.config.expeditionKey));
    bool restart = false;
    QObject::connect(&app, &App::restartWanted, &qt, [&] { restart = true; qt.quit(); });
    const int code = qt.exec();
    if (!restart) return code;
    // Become the new version in place. That frees the hotkeys and everything else at the same moment; closing all
    // files also lets go of the old AppImage.
    qInfo("restarting %s", qPrintable(app.appFile()));
    lock.unlock();
    for (const char *name : {"APPIMAGE", "APPDIR", "ARGV0", "OWD"}) qunsetenv(name);
    const QByteArray file = QFile::encodeName(app.appFile());
    argv[0] = const_cast<char *>(file.constData());
    close_range(3, ~0u, CLOSE_RANGE_CLOEXEC);
    execv(file.constData(), argv);
    qCritical("can't start %s", file.constData());
    return 1;
}
