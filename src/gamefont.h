#pragma once
#include <QObject>
class QNetworkAccessManager;

// Fontin, the game's interface font. Its licence allows using it but not passing it on, so it can't
// ship with the program: it is fetched once from its designer's site and kept in the user's data folder.
class GameFont : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString body READ body NOTIFY changed)
    Q_PROPERTY(QString caps READ caps NOTIFY changed)
public:
    using QObject::QObject;
    void load(QNetworkAccessManager *nam);
    QString body() const { return m_body; }
    QString caps() const { return m_caps; }
    static QString folder();
    static QHash<QString, QByteArray> unzip(const QByteArray &zip); // file name -> contents; empty if damaged
signals:
    void changed();
private:
    bool use();
    QString m_body = QStringLiteral("serif"), m_caps = QStringLiteral("serif");
};
