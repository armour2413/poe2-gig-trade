#include "updater.h"
#include "net.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <cstdio>
#include <memory>
#include <unistd.h>

using namespace Qt::StringLiterals;

static const QString kLatest = u"https://api.github.com/repos/armour2413/poe2-gig-trade/releases/latest"_s;
static const QString kDownloads = u"https://github.com/armour2413/poe2-gig-trade/releases/download/"_s;
static const QString kAsset = u"poe2-gig-trade-x86_64.AppImage"_s;

Updater::Updater(QNetworkAccessManager *nam, const QString &version, QObject *parent) : QObject(parent), m_nam(nam), m_version(version)
{
    const QFileInfo f(qEnvironmentVariable("APPIMAGE")); // set by the AppImage's own start code
    if (f.isFile()) m_file = f.canonicalFilePath();
}

QList<int> Updater::order(const QString &version)
{
    static const QRegularExpression re(u"^v?(\\d{1,6})\\.(\\d{1,6})\\.(\\d{1,6})([a-z]?)-(\\d{1,6})$"_s);
    const auto m = re.match(version);
    if (!m.hasMatch()) return {};
    return {m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt(), m.captured(4).isEmpty() ? 0 : m.captured(4)[0].unicode(), m.captured(5).toInt()};
}

Updater::Release Updater::newer(const QByteArray &json, const QString &version, const QString &from)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    QString tag = o["tag_name"_L1].toString();
    const auto theirs = order(tag), ours = order(version);
    if (theirs.isEmpty() || ours.isEmpty() || !(ours < theirs) || o["draft"_L1].toBool() || o["prerelease"_L1].toBool()) return {};
    for (const QJsonValue &v : o["assets"_L1].toArray()) {
        const QString url = v["browser_download_url"_L1].toString(), digest = v["digest"_L1].toString();
        if (v["name"_L1].toString() != kAsset || !url.startsWith(from) || !digest.startsWith("sha256:"_L1) || digest.size() != 71) continue;
        if (tag.startsWith(u'v')) tag.remove(0, 1);
        return {tag, QUrl(url), digest.mid(7).toLatin1().toLower(), v["size"_L1].toInteger()};
    }
    return {};
}

QProcessEnvironment Updater::cleanEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &name : {u"APPIMAGE"_s, u"APPDIR"_s, u"ARGV0"_s, u"OWD"_s}) env.remove(name);
    return env;
}

void Updater::fail(const QString &why)
{
    qWarning("update: %s", qPrintable(why));
    if (m_new.isOpen()) m_new.close();
    if (!m_new.fileName().isEmpty()) m_new.remove();
    m_busy = false;
    give(u"Update failed, trying again next start"_s);
}

void Updater::check()
{
    if (!canUpdate() || m_busy) return;
    m_busy = true;
    const QString other = qEnvironmentVariable("P2GT_UPDATE_URL"); // to try updates without publishing any
    QNetworkRequest req = apiRequest(QUrl(other.isEmpty() ? kLatest : other));
    req.setRawHeader("Accept", "application/vnd.github+json");
    QNetworkReply *r = m_nam->get(req);
    connect(r, &QNetworkReply::finished, this, [this, r, other] {
        r->deleteLater();
        m_busy = false;
        // Offline, or GitHub is down: nothing to bother anyone with.
        if (r->error()) { qInfo("update: can't ask GitHub (%s)", qPrintable(r->errorString())); return; }
        const Release found = newer(r->readAll(), m_version, other.isEmpty() ? kDownloads : QString());
        if (found.version.isEmpty()) { qInfo("update: none"); give(u"Up to date"_s); return; }
        qInfo("update: %s is available", qPrintable(found.version));
        if (access(QFile::encodeName(QFileInfo(m_file).path()).constData(), W_OK)) {
            give(found.version + u" is available"_s);
            emit blocked(found.version);
            return;
        }
        download(found);
    });
}

void Updater::download(const Release &release)
{
    m_busy = true;
    give(u"Downloading %1…"_s.arg(release.version));
    const QFileInfo now(m_file);
    m_new.setFileName(now.path() + u"/."_s + now.fileName() + u".new"_s); // the same folder, so that it can be swapped in one step
    if (!m_new.open(QIODevice::WriteOnly | QIODevice::Truncate)) { fail(u"can't write "_s + m_new.fileName()); return; }
    QNetworkRequest req = apiRequest(release.url);
    req.setTransferTimeout(30000);
    QNetworkReply *r = m_nam->get(req);
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto take = [this, r, hash, release] {
        const QByteArray part = r->readAll();
        hash->addData(part);
        if (m_new.write(part) != part.size() || m_new.size() > release.size) r->abort();
    };
    connect(r, &QNetworkReply::readyRead, this, take);
    connect(r, &QNetworkReply::finished, this, [this, r, hash, release, take] {
        r->deleteLater();
        if (!r->error()) take();
        if (r->error()) { fail(u"download: "_s + r->errorString()); return; }
        if (m_new.size() != release.size || hash->result().toHex() != release.sha256) { fail(u"the download is not the file GitHub announced"_s); return; }
        if (!m_new.flush() || fsync(m_new.handle())) { fail(u"can't write "_s + m_new.fileName()); return; }
        m_new.close();
        m_new.setPermissions(QFile::permissions(m_file) | QFile::ExeOwner);
        tryOut(release);
    });
}

// It must at least start on this computer, or the app would be gone for good.
void Updater::tryOut(const Release &release)
{
    auto *p = new QProcess(this);
    QProcessEnvironment env = cleanEnvironment();
    env.insert(u"P2GT_PLATFORM"_s, u"offscreen"_s);
    p->setProcessEnvironment(env);
    auto *limit = new QTimer(p);
    limit->setSingleShot(true);
    connect(limit, &QTimer::timeout, p, &QProcess::kill);
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) { p->deleteLater(); fail(u"the new version doesn't start"_s); } // otherwise finished() follows
    });
    connect(p, &QProcess::finished, this, [this, p, release](int code, QProcess::ExitStatus status) {
        p->deleteLater();
        const QString said = QString::fromUtf8(p->readAllStandardOutput()).trimmed();
        if (status != QProcess::NormalExit || code || !said.endsWith(u' ' + release.version)) { fail(u"the new version doesn't work here: "_s + said); return; }
        // Takes the place of the running one in a single step; that keeps its old contents until it ends.
        if (std::rename(QFile::encodeName(m_new.fileName()).constData(), QFile::encodeName(m_file).constData())) { fail(u"can't replace "_s + m_file); return; }
        qInfo("update: installed %s", qPrintable(release.version));
        m_busy = false;
        m_version = release.version;
        give(release.version + u" is installed"_s);
        emit installed(release.version);
    });
    limit->start(30000);
    p->start(m_new.fileName(), {u"--version"_s});
}
