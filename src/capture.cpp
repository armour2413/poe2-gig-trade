#include "capture.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QProcess>
#include <QRect>
#include <QStandardPaths>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

QImage captureKWin(QString *error)
{
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return {};
    fcntl(fds[1], F_SETPIPE_SZ, 1 << 20);
    QDBusMessage call = QDBusMessage::createMethodCall(u"org.kde.KWin"_s, u"/org/kde/KWin/ScreenShot2"_s, u"org.kde.KWin.ScreenShot2"_s, u"CaptureActiveWindow"_s);
    const QVariantMap options{{u"include-cursor"_s, false}, {u"include-decoration"_s, false}, {u"include-shadow"_s, false}, {u"native-resolution"_s, true}};
    call << options << QVariant::fromValue(QDBusUnixFileDescriptor(fds[1]));
    QDBusPendingCall pending = QDBusConnection::sessionBus().asyncCall(call, 3000);
    call = {}; // drops the message's duplicate of the write end, or we would never see EOF
    close(fds[1]);

    pending.waitForFinished();
    if (pending.isError()) {
        if (error) *error = pending.error().message();
        close(fds[0]);
        return {};
    }
    const QVariantMap r = pending.reply().arguments().value(0).isValid() ? qdbus_cast<QVariantMap>(pending.reply().arguments().at(0)) : QVariantMap();
    const int w = r.value(u"width"_s).toInt(), h = r.value(u"height"_s).toInt(), stride = r.value(u"stride"_s).toInt();
    const auto format = QImage::Format(r.value(u"format"_s).toUInt());
    QByteArray data;
    const qsizetype want = qsizetype(stride) * h;
    data.resize(std::max<qsizetype>(want, 0));
    qsizetype got = 0;
    QElapsedTimer t;
    t.start();
    while (got < want && t.elapsed() < 2000) {
        pollfd p{fds[0], POLLIN, 0};
        if (poll(&p, 1, 500) <= 0) continue;
        const ssize_t n = read(fds[0], data.data() + got, size_t(want - got));
        if (n <= 0) break;
        got += n;
    }
    close(fds[0]);
    if (w <= 0 || h <= 0 || got < want) { if (error) *error = u"KWin returned an incomplete screenshot"_s; return {}; }
    return QImage(reinterpret_cast<const uchar *>(data.constData()), w, h, stride, format).convertToFormat(QImage::Format_RGB32);
}

QImage captureGrim(const QRect &a)
{
    if (QStandardPaths::findExecutable(u"grim"_s).isEmpty()) return {};
    QProcess p;
    p.start(u"grim"_s, {u"-t"_s, u"ppm"_s, u"-g"_s, u"%1,%2 %3x%4"_s.arg(a.x()).arg(a.y()).arg(a.width()).arg(a.height()), u"-"_s});
    if (!p.waitForFinished(3000) || p.exitCode()) return {};
    return QImage::fromData(p.readAllStandardOutput(), "PPM");
}

bool looksBlank(const QImage &image)
{
    if (image.isNull()) return true;
    const QRgb first = image.pixel(image.width() / 2, image.height() / 2) & 0xffffff;
    for (int y = 0; y < image.height(); y += image.height() / 24 + 1)
        for (int x = 0; x < image.width(); x += image.width() / 24 + 1)
            if ((image.pixel(x, y) & 0xffffff) != first) return false;
    return true;
}

bool areasChanged(const QImage &before, const QImage &after, const QVector<QRect> &areas)
{
    if (before.size() != after.size()) return true;
    for (const QRect &area : areas) {
        const QRect r = area & before.rect();
        qint64 diff = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x) diff += std::abs(qGray(before.pixel(x, y)) - qGray(after.pixel(x, y)));
        if (diff > qint64(r.width()) * r.height() * 6) return true;
    }
    return false;
}
