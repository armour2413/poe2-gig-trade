#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

// The user's own strings (mostly search regexes), kept apart from the settings in strings.json.
struct SavedString { QString name, text; QStringList groups; };

class SavedStrings {
public:
    static QString path();
    // One line, as the game's fields take it. Spaces inside stay: they matter in a regex.
    static QString clean(const QString &text);
    void load();
    bool put(int index, const QString &name, const QString &text, const QString &groups = {}); // index -1 adds one; false if there is no text or it can't be written
    bool remove(int index);
    QStringList groups() const;                  // all that are in use, by name
    // "Maps, items" as a list. A group that exists already keeps its spelling.
    static QStringList splitGroups(const QString &text, const QStringList &known);
    const QVector<SavedString> &all() const { return m_all; }
private:
    bool write(const QVector<SavedString> &list);
    QVector<SavedString> m_all;
};
