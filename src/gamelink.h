#pragma once
#include <QObject>
#include <QRect>
#include <QStringList>
#include <functional>

struct GameLinkPrivate;

// Everything that talks to the game's X11 (XWayland) window: finding it, hotkeys that only
// exist while it has focus, pressing its copy key, and noticing clicks outside the overlay.
class GameLink : public QObject {
    Q_OBJECT
public:
    explicit GameLink(const QString &windowTitle, QObject *parent = nullptr);
    ~GameLink() override;
    bool isValid() const;
    bool addHotkey(const QString &name, const QString &combo);
    void clearHotkeys();
    QString keyName(int keycode) const;          // X's name for a physical key, as used in combos; empty for modifiers
    static bool isTypingKey(const QString &keyName); // writes or edits text, so the game needs it on its own
    static QString label(const QString &combo);  // "Ctrl+Prior" -> "Ctrl+Page Up"
    QStringList takenHotkeys() const;            // combos another program has grabbed globally
    bool gameFound() const;
    bool gameActive() const;                     // the game has the focus right now
    QRect geometry() const;                      // game client area in X11 pixels
    QPoint cursor() const;
    void requestInputPermission();               // makes KWin ask now instead of on the first check
    void copyItem();                             // Ctrl+C, honouring a Ctrl already held; waits for Shift and C to be released
    void paste(bool search);                     // Ctrl+V, after Ctrl+F for the search of the open stash or shop
    void watchDismiss(bool on);                  // Escape + clicks + wheel while an overlay is up
    void focusWindow(quintptr window);
    void focusGame();
    bool showWindow(const QString &windowClass);  // to the front, with the keyboard; false if there is none yet
    QImage grabWindow() const;                   // XGetImage fallback for screen capture
signals:
    void hotkey(const QString &name);
    void copySent();
    void escapePressed();
    void clicked(QPoint pos);
    void scrolled(QPoint pos);
    void gameChanged();
    void gameActivated();
    void gameDeactivated();                      // the user switched to another window
private:
    void process();
    void sendKeys();
    void rescan();
    void grabKeys(bool on);
    GameLinkPrivate *d;
};
