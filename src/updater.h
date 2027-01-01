#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QProcessEnvironment>
#include <QUrl>

// Replaces the AppImage the app runs from with a newer release from GitHub. Builds that are not an AppImage are left alone.
class Updater : public QObject {
    Q_OBJECT
public:
    struct Release { QString version; QUrl url; QByteArray sha256; qint64 size = 0; };
    Updater(QNetworkAccessManager *nam, const QString &version, QObject *parent = nullptr);
    void check();
    bool canUpdate() const { return !m_file.isEmpty(); }
    QString file() const { return m_file; }
    QString note() const { return m_note; }      // what it is doing, for the settings
    static QList<int> order(const QString &version); // "1.0.1b-4" as numbers to compare; empty if it isn't a version
    // The release in GitHub's answer, if it is newer and complete. Downloads must start with `from`.
    static Release newer(const QByteArray &json, const QString &version, const QString &from);
    static QProcessEnvironment cleanEnvironment(); // without what belongs to the running AppImage
signals:
    void changed();
    void blocked(const QString &version);        // newer, but the file can't be replaced
    void installed(const QString &version);      // in place; takes effect with the next start
private:
    void download(const Release &r);
    void tryOut(const Release &r);
    void give(const QString &note) { m_note = note; emit changed(); }
    void fail(const QString &why);
    QNetworkAccessManager *m_nam;
    QString m_version, m_file, m_note;
    QFile m_new;
    bool m_busy = false;
};
