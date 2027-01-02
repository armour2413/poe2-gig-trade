#pragma once
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QProcess>
#include <QTimer>

// Signing in to the trade site, which then allows more complex searches. It happens on the site itself, in the user's
// own Firefox with a profile that exists only for that: the app never sees a password, and never reads the cookies of
// the profile that is used for browsing. All it takes is the site's session.
class Account : public QObject {
    Q_OBJECT
public:
    explicit Account(QNetworkAccessManager *nam, QObject *parent = nullptr);
    ~Account() override;
    void load();                                 // the session of last time, and whether it still counts
    void signIn();
    void cancel();
    void signOut();                              // forgets the session here; the site isn't told
    void check();                                // ask the site whether the session still counts, now and then at most
    bool signedIn() const { return !m_session.isEmpty(); }
    bool signingIn() const { return m_signingIn; }
    QByteArray session() const { return m_session; }
    QString name() const { return m_name; }
    QString note() const { return m_note; }      // why it didn't work
    static QString path();
    static QString windowClass() { return QStringLiteral("poe2-gig-trade-sign-in"); }
    static QNetworkRequest withSession(QNetworkRequest request, const QByteArray &session);

    struct Browser { QString program; QStringList arguments; QString profile; }; // no program: there is none
    static Browser findBrowser();
    static QByteArray sessionIn(const QString &profile);
    static QByteArray unpack(const QByteArray &mozLz4); // Firefox's own format; empty if it is broken
signals:
    void changed();
    void notify(const QString &text);
private:
    void look();
    void ask(const QByteArray &session);
    void answered(const QByteArray &session, int status, const QByteArray &body);
    void closeBrowser();
    void browserClosed();
    void finish(const QString &note);
    void save() const;
    QNetworkAccessManager *m_nam;
    QByteArray m_session, m_found;               // in use; in the browser
    QString m_name, m_note, m_profile;
    QProcess m_browser;
    QTimer m_look;
    QElapsedTimer m_asked;
    int m_turn = 0;
    bool m_signingIn = false, m_asking = false, m_last = false; // the last try, as the browser is closed
};
