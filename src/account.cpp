#include "account.h"
#include "net.h"
#include "updater.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <sqlite3.h>

using namespace Qt::StringLiterals;

static const QString kSite = u"https://www.pathofexile.com"_s;
static constexpr auto kOwnerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

static QString dataDir() { return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/poe2-gig-trade"_s; }
QString Account::path() { return dataDir() + u"/session.json"_s; }

// It ends up in a header, so nothing but what a session can look like.
static bool isSession(const QByteArray &s)
{
    static const QRegularExpression re(u"^[A-Za-z0-9,-]{16,128}$"_s);
    return !s.endsWith('\n') && re.match(QString::fromLatin1(s)).hasMatch();
}

Account::Account(QNetworkAccessManager *nam, QObject *parent) : QObject(parent), m_nam(nam)
{
    m_look.setInterval(1000);
    connect(&m_look, &QTimer::timeout, this, &Account::look);
    connect(&m_browser, &QProcess::finished, this, &Account::browserClosed);
    connect(&m_browser, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        QDir(m_profile).removeRecursively();
        finish(u"Firefox can't be started."_s);
    });
}

Account::~Account()
{
    m_browser.disconnect(this);
    if (m_browser.state() == QProcess::NotRunning) return;
    m_browser.terminate();
    if (!m_browser.waitForFinished(3000)) { m_browser.kill(); m_browser.waitForFinished(1000); }
    QDir(m_profile).removeRecursively();
}

QNetworkRequest Account::withSession(QNetworkRequest r, const QByteArray &session)
{
    if (session.isEmpty() || r.url().scheme() != "https"_L1 || r.url().host() != "www.pathofexile.com"_L1) return r;
    // By hand, as the cookies the site gives to everyone would otherwise take its place. It must not follow a redirect elsewhere.
    r.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    r.setRawHeader("Cookie", "POESESSID=" + session);
    return r;
}

// ---------------------------------------------------------------- the session

void Account::load()
{
    // Left behind if the app was killed while signing in.
    if (const QString left = findBrowser().profile; !left.isEmpty()) QDir(left).removeRecursively();
    QFile f(path());
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    const QByteArray session = o["session"_L1].toString().toLatin1();
    if (!isSession(session)) return;
    m_session = session;
    m_name = o["name"_L1].toString();
    emit changed();
    check();
}

void Account::save() const
{
    QDir().mkpath(dataDir());
    QSaveFile f(path());
    if (!f.open(QIODevice::WriteOnly) || !f.setPermissions(kOwnerOnly)) { qWarning("cannot write %s", qPrintable(path())); return; }
    f.write(QJsonDocument(QJsonObject{{"session"_L1, QString::fromLatin1(m_session)}, {"name"_L1, m_name}}).toJson());
    f.commit();
}

void Account::signOut()
{
    m_session.clear();
    m_name.clear();
    m_note.clear();
    QFile::remove(path());
    emit changed();
}

void Account::check()
{
    if (m_session.isEmpty() || m_signingIn || (m_asked.isValid() && m_asked.elapsed() < 10 * 60 * 1000)) return;
    ask(m_session);
}

void Account::ask(const QByteArray &session)
{
    if (m_asking) return;
    m_asking = true;
    m_asked.start();
    QNetworkReply *r = m_nam->get(withSession(apiRequest(QUrl(kSite + u"/api/profile"_s)), session));
    connect(r, &QNetworkReply::finished, this, [this, r, session, turn = ++m_turn] {
        r->deleteLater();
        if (turn != m_turn) return;
        m_asking = false;
        answered(session, r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), r->readAll());
    });
}

void Account::answered(const QByteArray &session, int status, const QByteArray &body)
{
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const bool good = status == 200 && !o.isEmpty() && !o.contains("error"_L1);
    if (!m_signingIn) {
        // Anything else, such as being offline, says nothing about the session.
        if (session != m_session || status != 401) return;
        signOut();
        m_note = u"The trade site ended your session. Sign in again."_s;
        emit changed();
        emit notify(u"The trade site signed you out. Searches go on without your account; sign in again from the settings."_s);
        return;
    }
    if (good) {
        m_session = session;
        m_name = o["name"_L1].toString();
        save();
        finish({});
        emit notify(m_name.isEmpty() ? u"Signed in to the trade site."_s : u"Signed in to the trade site as %1."_s.arg(m_name));
        closeBrowser();
    } else if (m_last) finish(status == 401 ? u"The browser was closed before you were signed in."_s : u"The trade site didn't confirm the sign-in."_s);
}

// ---------------------------------------------------------------- the browser

Account::Browser Account::findBrowser()
{
    const QString own = dataDir() + u"/sign-in"_s, home = QDir::homePath();
    const QStringList common{u"--no-remote"_s, u"--new-instance"_s, u"--class"_s, windowClass(), u"--profile"_s};
    // Snaps can't reach hidden folders. Their /usr/bin/firefox only starts the snap.
    if (const QString snap = u"/snap/bin/firefox"_s; QFileInfo(snap).isExecutable()) {
        const QString profile = home + u"/snap/firefox/common/poe2-gig-trade-sign-in"_s;
        return {snap, common + QStringList{profile}, profile};
    }
    for (const QString &name : {u"firefox"_s, u"firefox-bin"_s, u"firefox-esr"_s, u"firefox-developer-edition"_s, u"librewolf"_s})
        if (const QString program = QStandardPaths::findExecutable(name); !program.isEmpty()) return {program, common + QStringList{own}, own};
    if (const QString flatpak = QStandardPaths::findExecutable(u"flatpak"_s); !flatpak.isEmpty())
        for (const QString &id : {u"org.mozilla.firefox"_s, u"io.gitlab.librewolf-community"_s})
            for (const QString &root : {u"/var/lib/flatpak"_s, home + u"/.local/share/flatpak"_s})
                if (QFileInfo::exists(root + u"/app/"_s + id)) return {flatpak, QStringList{u"run"_s, u"--filesystem="_s + own, id} + common + QStringList{own}, own};
    return {};
}

void Account::signIn()
{
    if (m_signingIn || m_browser.state() != QProcess::NotRunning) return;
    const Browser b = findBrowser();
    if (b.program.isEmpty()) { m_note = u"Signing in needs Firefox, and it isn't installed."_s; emit changed(); return; }
    m_profile = b.profile;
    QDir(m_profile).removeRecursively();
    QFile prefs(m_profile + u"/user.js"_s);
    if (!QDir().mkpath(m_profile) || !QFile::setPermissions(m_profile, kOwnerOnly | QFileDevice::ExeOwner) || !prefs.open(QIODevice::WriteOnly)) { m_note = u"Can't write to %1."_s.arg(m_profile); emit changed(); return; }
    // The site's cookie lasts as long as the browser. Firefox keeps such cookies only in the file it restores windows from.
    prefs.write(R"(user_pref("browser.sessionstore.interval", 1000);
user_pref("browser.sessionstore.interval.idle", 1000);
user_pref("browser.sessionstore.privacy_level", 0);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("signon.rememberSignons", false);
user_pref("termsofuse.bypassNotification", true);
)");
    prefs.close();
    m_note.clear();
    m_found.clear();
    m_signingIn = true;
    m_last = false;
    m_asked.invalidate();
    // Through XWayland, as the game: on Wayland nobody could bring it to the front, and it would open behind the game.
    QProcessEnvironment env = Updater::cleanEnvironment();
    env.insert(u"MOZ_ENABLE_WAYLAND"_s, u"0"_s);
    env.insert(u"MOZ_DISABLE_WAYLAND"_s, u"1"_s); // the same for Gentoo's start script
    m_browser.setProcessEnvironment(env);
    m_browser.setStandardOutputFile(QProcess::nullDevice());
    m_browser.setStandardErrorFile(QProcess::nullDevice());
    m_look.start();
    m_browser.start(b.program, b.arguments + QStringList{kSite + u"/login"_s});
    emit changed();
}

void Account::cancel()
{
    if (!m_signingIn) return;
    finish({});
    closeBrowser();
}

// Everyone gets a session, signed in or not, so only the site can tell.
void Account::look()
{
    if (const QByteArray s = sessionIn(m_profile); !s.isEmpty()) m_found = s;
    if (!m_found.isEmpty() && (!m_asked.isValid() || m_asked.elapsed() > 5000)) ask(m_found);
}

void Account::closeBrowser()
{
    if (m_browser.state() == QProcess::NotRunning) return;
    m_browser.terminate();
    QTimer::singleShot(5000, &m_browser, [this, pid = m_browser.processId()] { if (pid && m_browser.processId() == pid) m_browser.kill(); });
}

void Account::browserClosed()
{
    if (m_signingIn) if (const QByteArray s = sessionIn(m_profile); !s.isEmpty()) m_found = s;
    QDir(m_profile).removeRecursively();
    if (!m_signingIn) return;
    m_look.stop();
    m_last = true;
    if (m_found.isEmpty()) { finish(u"The browser was closed before you were signed in."_s); return; }
    m_asking = false;                            // an answer that is under way was asked for too early to count
    ask(m_found);
}

void Account::finish(const QString &note)
{
    m_look.stop();
    m_signingIn = false;
    m_note = note;
    emit changed();
}

// ---------------------------------------------------------------- Firefox's files

QByteArray Account::unpack(const QByteArray &d)
{
    if (!d.startsWith(QByteArray("mozLz40\0", 8)) || d.size() < 12) return {};
    const auto *p = reinterpret_cast<const uchar *>(d.constData());
    const qsizetype end = d.size(), size = p[8] | p[9] << 8 | p[10] << 16 | qsizetype(p[11]) << 24;
    if (size > 64 * 1024 * 1024) return {};
    QByteArray out;
    out.reserve(size);
    qsizetype i = 12;
    auto length = [&](qsizetype n) {             // 15 means that more follows; -1: cut off
        if (n < 15) return n;
        for (;;) {
            if (i >= end) return qsizetype(-1);
            const int more = p[i++];
            n += more;
            if (more != 255) return n;
        }
    };
    while (i < end) {
        const int token = p[i++];
        const qsizetype plain = length(token >> 4);
        if (plain < 0 || plain > end - i || out.size() + plain > size) return {};
        out.append(d.constData() + i, plain);
        i += plain;
        if (i == end) break;                     // the last part is always plain
        if (end - i < 2) return {};
        const qsizetype back = p[i] | p[i + 1] << 8;
        i += 2;
        const qsizetype again = length(token & 15);
        if (again < 0 || back == 0 || back > out.size() || out.size() + again + 4 > size) return {};
        for (qsizetype n = 0; n < again + 4; ++n) out.append(out.at(out.size() - back)); // may overlap
    }
    return out.size() == size ? out : QByteArray();
}

static bool isSite(const QString &host) { return host == ".pathofexile.com"_L1 || host == "pathofexile.com"_L1 || host == "www.pathofexile.com"_L1; }

QByteArray Account::sessionIn(const QString &profile)
{
    for (const QString &name : {u"/sessionstore-backups/recovery.jsonlz4"_s, u"/sessionstore.jsonlz4"_s}) {
        QFile f(profile + name);
        if (!f.open(QIODevice::ReadOnly)) continue;
        for (const auto v : QJsonDocument::fromJson(unpack(f.readAll())).object()["cookies"_L1].toArray()) {
            const QJsonObject c = v.toObject();
            const QByteArray value = c["value"_L1].toString().toLatin1();
            if (c["name"_L1].toString() == "POESESSID"_L1 && isSite(c["host"_L1].toString()) && isSession(value)) return value;
        }
    }
    // One that outlasts the browser is in its database, which is locked while it runs: look at a copy.
    const QString db = profile + u"/cookies.sqlite"_s;
    QTemporaryDir copy(profile + u"/copy-XXXXXX"_s);
    if (!copy.isValid() || !QFile::copy(db, copy.filePath(u"c"_s))) return {};
    QFile::copy(db + u"-wal"_s, copy.filePath(u"c-wal"_s));
    QByteArray out;
    sqlite3 *handle = nullptr;
    sqlite3_stmt *query = nullptr;
    if (sqlite3_open_v2(QFile::encodeName(copy.filePath(u"c"_s)).constData(), &handle, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK
        && sqlite3_prepare_v2(handle, "SELECT host, value FROM moz_cookies WHERE name = 'POESESSID' ORDER BY lastAccessed DESC", -1, &query, nullptr) == SQLITE_OK)
        while (out.isEmpty() && sqlite3_step(query) == SQLITE_ROW) {
            auto text = [&](int column) { return QByteArray(reinterpret_cast<const char *>(sqlite3_column_text(query, column)), sqlite3_column_bytes(query, column)); };
            if (const QByteArray value = text(1); isSite(QString::fromUtf8(text(0))) && isSession(value)) out = value;
        }
    sqlite3_finalize(query);
    sqlite3_close(handle);
    return out;
}
