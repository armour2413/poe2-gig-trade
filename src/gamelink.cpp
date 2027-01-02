#include "gamelink.h"
#include <QHash>
#include <QImage>
#include <QSocketNotifier>
#include <QElapsedTimer>
#include <QTimer>
#include <QVector>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#undef Bool
#undef None
#undef KeyPress
#undef KeyRelease
#undef FocusIn
#undef FocusOut

using namespace Qt::StringLiterals;

struct Hotkey { QString name, combo; unsigned mods; KeyCode code; };

struct GameLinkPrivate {
    Display *dpy = nullptr;
    Window root = 0, game = 0;
    Atom clientList = 0, activeWindow = 0, netName = 0, utf8 = 0;
    int xi = 0;
    bool watching = false;
    QString title;
    QVector<Hotkey> keys;
    KeyCode escape = 0;
    QTimer *release = nullptr;                   // runs while a copy or paste waits for keys to be let go
    QVector<KeySym> chord;                       // what to press together with Ctrl, one after the other
    QElapsedTimer waited;
};

static bool isDown(Display *dpy, std::initializer_list<KeySym> syms)
{
    char held[32];
    XQueryKeymap(dpy, held);
    return std::any_of(syms.begin(), syms.end(), [&](KeySym s) { const KeyCode c = XKeysymToKeycode(dpy, s); return c && (held[c / 8] >> (c % 8) & 1); });
}

static int s_lastError = 0;
static int onError(Display *, XErrorEvent *e) { s_lastError = e->error_code; return 0; }

// Num Lock and Caps Lock are part of the modifier state, so each grab needs all variants.
static const unsigned kLocks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};

GameLink::GameLink(const QString &title, QObject *parent) : QObject(parent), d(new GameLinkPrivate)
{
    d->title = title;
    d->dpy = XOpenDisplay(nullptr);
    if (!d->dpy) return;
    // Our connection is separate from Qt's, but the error handler is process-wide. Windows can
    // vanish between two calls, and Xlib's default reaction to that is to exit.
    XSetErrorHandler(onError);
    d->root = DefaultRootWindow(d->dpy);
    d->clientList = XInternAtom(d->dpy, "_NET_CLIENT_LIST", False);
    d->activeWindow = XInternAtom(d->dpy, "_NET_ACTIVE_WINDOW", False);
    d->netName = XInternAtom(d->dpy, "_NET_WM_NAME", False);
    d->utf8 = XInternAtom(d->dpy, "UTF8_STRING", False);
    d->escape = XKeysymToKeycode(d->dpy, XK_Escape);
    int ev, err;
    if (!XQueryExtension(d->dpy, "XInputExtension", &d->xi, &ev, &err)) d->xi = 0;
    XSelectInput(d->dpy, d->root, PropertyChangeMask);
    auto *n = new QSocketNotifier(ConnectionNumber(d->dpy), QSocketNotifier::Read, this);
    connect(n, &QSocketNotifier::activated, this, &GameLink::process);
    // Xlib may have read events into its queue during another call; the notifier won't see those.
    auto *poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, &GameLink::process);
    poll->start(500);
    QTimer::singleShot(0, this, &GameLink::rescan);
    d->release = new QTimer(this);
    d->release->setInterval(5);
    connect(d->release, &QTimer::timeout, this, [this] {
        if (isDown(d->dpy, {XK_Shift_L, XK_Shift_R, XK_c, XK_f, XK_v}) && d->waited.elapsed() < 2000) return;
        d->release->stop();
        sendKeys();
    });
}

GameLink::~GameLink()
{
    if (d->dpy) { grabKeys(false); XCloseDisplay(d->dpy); }
    delete d;
}

bool GameLink::isValid() const { return d->dpy; }
bool GameLink::gameFound() const { return d->game; }

// X's names are case-sensitive ("Tab", "space"); the config file can be edited by hand.
static KeySym symOf(const QString &name)
{
    const QString lower = name.toLower();
    if (name.size() == 1) return XStringToKeysym(lower.toLatin1().constData());
    for (const QString &n : {name, lower, lower.left(1).toUpper() + lower.mid(1)})
        if (const KeySym s = XStringToKeysym(n.toLatin1().constData())) return s;
    return NoSymbol;
}

QString GameLink::keyName(int keycode) const
{
    if (!d->dpy || keycode < 8 || keycode > 255) return {};
    // Without modifiers: Shift+1 is the key "1", not "!", and Shift+Tab is still Tab.
    const KeySym s = XkbKeycodeToKeysym(d->dpy, KeyCode(keycode), 0, 0);
    if (!s || IsModifierKey(s)) return {};
    const QString name = QString::fromLatin1(XKeysymToString(s));
    return name.size() == 1 ? name.toUpper() : name;
}

bool GameLink::isTypingKey(const QString &name)
{
    const KeySym s = symOf(name);
    return s < 0xff00 || (s >= 0x01000000 && s < 0x01110000) || s == XK_Return || s == XK_BackSpace || s == XK_Delete || IsKeypadKey(s);
}

QString GameLink::label(const QString &combo)
{
    static const QHash<KeySym, QString> names{
        {XK_space, u"Space"_s}, {XK_Return, u"Enter"_s}, {XK_BackSpace, u"Backspace"_s}, {XK_Prior, u"Page Up"_s}, {XK_Next, u"Page Down"_s},
        {XK_Print, u"Print"_s}, {XK_KP_Insert, u"Num 0"_s}, {XK_KP_End, u"Num 1"_s}, {XK_KP_Down, u"Num 2"_s}, {XK_KP_Next, u"Num 3"_s},
        {XK_KP_Left, u"Num 4"_s}, {XK_KP_Begin, u"Num 5"_s}, {XK_KP_Right, u"Num 6"_s}, {XK_KP_Home, u"Num 7"_s}, {XK_KP_Up, u"Num 8"_s},
        {XK_KP_Prior, u"Num 9"_s}, {XK_KP_Delete, u"Num ."_s}, {XK_KP_Enter, u"Num Enter"_s}, {XK_KP_Add, u"Num +"_s},
        {XK_KP_Subtract, u"Num -"_s}, {XK_KP_Multiply, u"Num *"_s}, {XK_KP_Divide, u"Num /"_s}};
    QStringList parts = combo.split(u'+', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return combo;
    QString &key = parts.last();
    const KeySym s = symOf(key);
    if (names.contains(s)) key = names[s];
    else if (s > 0x20 && s < 0x100) key = QString(QChar(ushort(s))).toUpper(); // these are Latin-1
    else key.replace(u'_', u' ');
    return parts.join(u'+');
}

bool GameLink::addHotkey(const QString &name, const QString &combo)
{
    if (!d->dpy) return false;
    Hotkey k{name, combo, 0, 0};
    for (const QString &part : combo.split(u'+', Qt::SkipEmptyParts)) {
        const QString p = part.trimmed();
        if (!p.compare("ctrl"_L1, Qt::CaseInsensitive)) k.mods |= ControlMask;
        else if (!p.compare("alt"_L1, Qt::CaseInsensitive)) k.mods |= Mod1Mask;
        else if (!p.compare("shift"_L1, Qt::CaseInsensitive)) k.mods |= ShiftMask;
        else {
            const KeySym s = symOf(p);
            k.code = s ? XKeysymToKeycode(d->dpy, s) : 0;
        }
    }
    if (!k.code) return false;
    grabKeys(false);
    d->keys << k;
    grabKeys(true);
    return true;
}

void GameLink::clearHotkeys()
{
    grabKeys(false);
    d->keys.clear();
}

QStringList GameLink::takenHotkeys() const
{
    // A grab on the root window wins over ours on the game window, silently. Probe for one.
    QStringList taken;
    if (!d->dpy) return taken;
    for (const Hotkey &k : d->keys) {
        XSync(d->dpy, False);
        s_lastError = 0;
        XGrabKey(d->dpy, k.code, k.mods, d->root, False, GrabModeAsync, GrabModeAsync);
        XSync(d->dpy, False);
        if (s_lastError == BadAccess) taken << k.combo;
        else XUngrabKey(d->dpy, k.code, k.mods, d->root);
    }
    XSync(d->dpy, False);
    return taken;
}

void GameLink::grabKeys(bool on)
{
    if (!d->dpy || !d->game) return;
    auto each = [&](KeyCode code, unsigned mods, bool grab) {
        for (unsigned lock : kLocks) {
            if (grab) XGrabKey(d->dpy, code, mods | lock, d->game, False, GrabModeAsync, GrabModeAsync);
            else XUngrabKey(d->dpy, code, mods | lock, d->game);
        }
    };
    for (const Hotkey &k : d->keys) each(k.code, k.mods, on);
    if (d->escape) each(d->escape, 0, on && d->watching);
    XSync(d->dpy, False);
}

static QString windowTitle(GameLinkPrivate *d, Window w)
{
    Atom type;
    int format;
    unsigned long n, left;
    unsigned char *data = nullptr;
    QString out;
    if (XGetWindowProperty(d->dpy, w, d->netName, 0, 256, False, d->utf8, &type, &format, &n, &left, &data) == Success && data) out = QString::fromUtf8(reinterpret_cast<char *>(data));
    if (data) XFree(data);
    if (out.isEmpty()) {
        char *name = nullptr;
        if (XFetchName(d->dpy, w, &name) && name) out = QString::fromLatin1(name);
        if (name) XFree(name);
    }
    return out;
}

void GameLink::rescan()
{
    Atom type;
    int format;
    unsigned long n = 0, left;
    unsigned char *data = nullptr;
    Window found = 0;
    if (XGetWindowProperty(d->dpy, d->root, d->clientList, 0, 4096, False, XA_WINDOW, &type, &format, &n, &left, &data) == Success && data) {
        auto *list = reinterpret_cast<Window *>(data);
        for (unsigned long i = 0; i < n && !found; ++i) if (windowTitle(d, list[i]) == d->title) found = list[i];
    }
    if (data) XFree(data);
    if (found == d->game) {
        // The game sets its title after mapping; look again shortly.
        if (!found) QTimer::singleShot(3000, this, [this] { if (!d->game) rescan(); });
        return;
    }
    d->game = found;
    grabKeys(true);
    emit gameChanged();
    if (!found) QTimer::singleShot(3000, this, [this] { if (!d->game) rescan(); });
}

bool GameLink::gameActive() const
{
    if (!d->dpy || !d->game) return false;
    Atom type;
    int format;
    unsigned long n = 0, left;
    unsigned char *data = nullptr;
    Window active = 0; // stays 0 when a Wayland window is active
    if (XGetWindowProperty(d->dpy, d->root, d->activeWindow, 0, 1, False, XA_WINDOW, &type, &format, &n, &left, &data) == Success && data && n) active = *reinterpret_cast<Window *>(data);
    if (data) XFree(data);
    return active == d->game;
}

QRect GameLink::geometry() const
{
    if (!d->dpy || !d->game) return {};
    XWindowAttributes a;
    if (!XGetWindowAttributes(d->dpy, d->game, &a)) return {};
    int x = 0, y = 0;
    Window child;
    XTranslateCoordinates(d->dpy, d->game, d->root, 0, 0, &x, &y, &child);
    return {x, y, a.width, a.height};
}

QPoint GameLink::cursor() const
{
    Window r, c;
    int x = 0, y = 0, wx, wy;
    unsigned mask;
    if (d->dpy) XQueryPointer(d->dpy, d->root, &r, &c, &x, &y, &wx, &wy, &mask);
    return {x, y};
}

void GameLink::requestInputPermission()
{
    // KWin asks the user once before an X11 program may send input. A zero-length mouse move
    // brings the question up at startup, where it doesn't get in the way of playing.
    if (d->dpy) { XTestFakeRelativeMotionEvent(d->dpy, 0, 0, CurrentTime); XFlush(d->dpy); }
}

void GameLink::copyItem()
{
    if (!d->dpy || d->release->isActive()) return;
    // With a hotkey like Ctrl+Shift+G or Alt+C the game would see Ctrl+Shift+C, or no new press of C at all.
    // Releasing the keys for the user doesn't work: KWin ignores that for keys held on the real keyboard.
    if (!isDown(d->dpy, {XK_Shift_L, XK_Shift_R, XK_c})) { d->chord = {XK_c}; sendKeys(); return; }
    d->chord = {XK_c};
    d->waited.start();
    d->release->start();
}

void GameLink::paste(bool search)
{
    if (!d->dpy || d->release->isActive()) return;
    d->chord = search ? QVector<KeySym>{XK_f, XK_v} : QVector<KeySym>{XK_v};
    d->waited.start();
    d->release->start();
}

void GameLink::sendKeys()
{
    // Our passive grab turned active on the key press; release it or the game never sees Ctrl+C.
    XUngrabKeyboard(d->dpy, CurrentTime);
    auto key = [&](KeySym s, bool press) { XTestFakeKeyEvent(d->dpy, XKeysymToKeycode(d->dpy, s), press, CurrentTime); };
    // Only Ctrl+C. Alt must stay untouched: it is also the game's "pin popups" key, and pressing it
    // leaves the item's tooltip stuck on screen.
    const bool ctrl = isDown(d->dpy, {XK_Control_L, XK_Control_R});
    if (!ctrl) key(XK_Control_L, true);
    const KeySym first = d->chord.first();
    key(first, true);
    key(first, false);
    XFlush(d->dpy);
    if (d->chord.size() > 1) {
        // The search field needs a frame or two to take the focus. Nothing may be pasted into another window.
        QTimer::singleShot(80, this, [this, ctrl] {
            if (gameActive()) for (const bool press : {true, false}) XTestFakeKeyEvent(d->dpy, XKeysymToKeycode(d->dpy, d->chord.last()), press, CurrentTime);
            if (!ctrl) QTimer::singleShot(20, this, [this] { XTestFakeKeyEvent(d->dpy, XKeysymToKeycode(d->dpy, XK_Control_L), False, CurrentTime); XFlush(d->dpy); });
            XFlush(d->dpy);
        });
        return;
    }
    // The game drops a release that follows the press too closely, which would leave Ctrl held down.
    if (!ctrl) QTimer::singleShot(20, this, [this] {
        XTestFakeKeyEvent(d->dpy, XKeysymToKeycode(d->dpy, XK_Control_L), False, CurrentTime);
        XFlush(d->dpy);
    });
    if (first == XK_c) emit copySent();
}

void GameLink::watchDismiss(bool on)
{
    if (!d->dpy || d->watching == on) return;
    grabKeys(false);
    d->watching = on;
    grabKeys(true);
    if (d->xi) {
        // Raw events reach us without taking the click away from the game.
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {};
        if (on) XISetMask(bits, XI_RawButtonPress);
        XIEventMask m{XIAllMasterDevices, int(sizeof bits), bits};
        XISelectEvents(d->dpy, d->root, &m, 1);
    }
    XFlush(d->dpy);
}

void GameLink::focusWindow(quintptr w)
{
    if (!d->dpy || !w) return;
    XSetInputFocus(d->dpy, Window(w), RevertToParent, CurrentTime);
    XFlush(d->dpy);
}

void GameLink::focusGame() { focusWindow(d->game); }

bool GameLink::showWindow(const QString &windowClass)
{
    if (!d->dpy) return false;
    Atom type;
    int format;
    unsigned long n = 0, left;
    unsigned char *data = nullptr;
    Window found = 0;
    if (XGetWindowProperty(d->dpy, d->root, d->clientList, 0, 4096, False, XA_WINDOW, &type, &format, &n, &left, &data) == Success && data) {
        auto *list = reinterpret_cast<Window *>(data);
        for (unsigned long i = 0; i < n && !found; ++i) {
            XClassHint hint{};
            if (!XGetClassHint(d->dpy, list[i], &hint)) continue;
            if (hint.res_class && windowClass == QLatin1String(hint.res_class)) found = list[i];
            if (hint.res_name) XFree(hint.res_name);
            if (hint.res_class) XFree(hint.res_class);
        }
    }
    if (data) XFree(data);
    if (!found) return false;
    // Window managers keep programs from taking the focus, but follow a request made for the user, as a taskbar does (2).
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = found;
    e.xclient.message_type = d->activeWindow;
    e.xclient.format = 32;
    e.xclient.data.l[0] = 2;
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(d->dpy, d->root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(d->dpy);
    return true;
}

QImage GameLink::grabWindow() const
{
    const QRect g = geometry();
    if (g.isEmpty()) return {};
    XImage *x = XGetImage(d->dpy, d->game, 0, 0, unsigned(g.width()), unsigned(g.height()), AllPlanes, ZPixmap);
    if (!x) return {};
    QImage out;
    if (x->bits_per_pixel == 32) out = QImage(reinterpret_cast<uchar *>(x->data), x->width, x->height, x->bytes_per_line, QImage::Format_RGB32).copy();
    XDestroyImage(x);
    return out;
}

void GameLink::process()
{
    if (!d->dpy) return;
    while (XPending(d->dpy)) {
        XEvent e;
        XNextEvent(d->dpy, &e);
        if (e.type == PropertyNotify && e.xproperty.atom == d->clientList) {
            rescan();
        } else if (e.type == PropertyNotify && e.xproperty.atom == d->activeWindow) {
            if (gameActive()) emit gameActivated();
            else emit gameDeactivated();
        } else if (e.type == 2 /* KeyPress */) {
            const unsigned mods = e.xkey.state & (ControlMask | Mod1Mask | ShiftMask);
            if (d->watching && e.xkey.keycode == d->escape && !mods) { emit escapePressed(); continue; }
            if (d->release->isActive()) continue; // the key repeats while it is held
            for (const Hotkey &k : std::as_const(d->keys))
                if (k.code == e.xkey.keycode && k.mods == mods) { emit hotkey(k.name); break; }
        } else if (e.type == GenericEvent && e.xcookie.extension == d->xi && XGetEventData(d->dpy, &e.xcookie)) {
            const int button = e.xcookie.evtype == XI_RawButtonPress ? static_cast<XIRawEvent *>(e.xcookie.data)->detail : 0;
            XFreeEventData(d->dpy, &e.xcookie);
            if (button >= 1 && button <= 3) emit clicked(cursor());
            else if (button == 4 || button == 5) emit scrolled(cursor());
        }
    }
}
