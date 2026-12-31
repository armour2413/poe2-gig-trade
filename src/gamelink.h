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
    QStringList takenHotkeys() const;            // combos another program has grabbed globally
    bool gameFound() const;
    bool gameActive() const;                     // the game has the focus right now
    QRect geometry() const;                      // game client area in X11 pixels
    QPoint cursor() const;
    void requestInputPermission();               // makes KWin ask now instead of on the first check
    void copyItem();                             // Ctrl+C, honouring a Ctrl already held
    void watchDismiss(bool on);                  // Escape + clicks + wheel while an overlay is up
    void focusWindow(quintptr window);
    void focusGame();
    QImage grabWindow() const;                   // XGetImage fallback for screen capture
signals:
    void hotkey(const QString &name);
    void escapePressed();
    void clicked(QPoint pos);
    void scrolled(QPoint pos);
    void gameChanged();
    void gameActivated();
    void gameDeactivated();                      // the user switched to another window
private:
    void process();
    void rescan();
    void grabKeys(bool on);
    GameLinkPrivate *d;
};
