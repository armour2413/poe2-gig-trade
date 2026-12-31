#include "gamefont.h"
#include "net.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFontDatabase>
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>
#include <zlib.h>

using namespace Qt::StringLiterals;

static const QString kUrl = u"https://www.exljbris.com/dl/fontin2_pc.zip"_s;
static const QByteArray kSha256 = "d5dae334a8a01fe0ee817bb94a1a567d0128827818f72418735e1f1fc0738d62";

QString GameFont::folder() { return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/poe2-gig-trade/fonts"_s; }

bool GameFont::use()
{
    for (const QString &dir : QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, u"poe2-gig-trade/fonts"_s, QStandardPaths::LocateDirectory))
        for (const QFileInfo &f : QDir(dir).entryInfoList({u"*.ttf"_s, u"*.otf"_s}, QDir::Files)) QFontDatabase::addApplicationFont(f.filePath());
    const QStringList families = QFontDatabase::families(); // includes fonts installed on the system
    if (!families.contains(u"Fontin"_s)) return false;
    m_body = u"Fontin"_s;
    m_caps = families.contains(u"Fontin SmallCaps"_s) ? u"Fontin SmallCaps"_s : m_body;
    emit changed();
    return true;
}

void GameFont::load(QNetworkAccessManager *nam)
{
    if (use()) return;
    QNetworkReply *r = nam->get(apiRequest(QUrl(kUrl)));
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        const QByteArray zip = r->readAll();
        if (r->error()) { qWarning("could not download the game's font (%s); trying again next start", qPrintable(r->errorString())); return; }
        if (QCryptographicHash::hash(zip, QCryptographicHash::Sha256).toHex() != kSha256) { qWarning("the font download is not the expected file; ignoring it"); return; }
        QDir().mkpath(folder());
        const auto files = unzip(zip);
        for (auto it = files.begin(); it != files.end(); ++it) {
            QSaveFile f(folder() + u'/' + it.key());
            if (f.open(QIODevice::WriteOnly)) { f.write(it.value()); f.commit(); }
        }
        if (use()) qInfo("installed the game's font in %s", qPrintable(folder()));
    });
}

QHash<QString, QByteArray> GameFont::unzip(const QByteArray &zip)
{
    QHash<QString, QByteArray> out;
    const auto *d = reinterpret_cast<const uchar *>(zip.constData());
    const qint64 size = zip.size();
    auto u16 = [&](qint64 at) { return at >= 0 && at + 2 <= size ? qFromLittleEndian<quint16>(d + at) : quint16(0); };
    auto u32 = [&](qint64 at) { return at >= 0 && at + 4 <= size ? qFromLittleEndian<quint32>(d + at) : quint32(0); };
    qint64 end = size - 22;
    while (end >= 0 && u32(end) != 0x06054b50) --end;
    if (end < 0) return out;
    qint64 at = u32(end + 16);
    for (int i = 0, n = u16(end + 10); i < n; ++i) {
        if (u32(at) != 0x02014b50) return {};
        const int method = u16(at + 10), nameLen = u16(at + 28);
        const quint32 crc = u32(at + 16);
        const qint64 packed = u32(at + 20), full = u32(at + 24), local = u32(at + 42);
        const QString name = QString::fromLatin1(zip.mid(at + 46, nameLen));
        at += 46 + nameLen + u16(at + 30) + u16(at + 32);
        if (name.endsWith(u'/')) continue;
        const qint64 data = local + 30 + u16(local + 26) + u16(local + 28);
        if (data + packed > size || full > 16 * 1024 * 1024) return {};
        QByteArray body;
        if (method == 0) body = zip.mid(data, packed);
        else if (method == 8) {
            body.resize(full);
            z_stream z{};
            if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return {};
            z.next_in = const_cast<uchar *>(d + data);
            z.avail_in = uInt(packed);
            z.next_out = reinterpret_cast<uchar *>(body.data());
            z.avail_out = uInt(full);
            const int result = inflate(&z, Z_FINISH);
            inflateEnd(&z);
            if (result != Z_STREAM_END || qint64(z.total_out) != full) return {};
        } else return {};
        if (crc32(0, reinterpret_cast<const uchar *>(body.constData()), uInt(body.size())) != crc) return {};
        out.insert(name.section(u'/', -1), body); // never a path, so nothing can land outside the folder
    }
    return out;
}
