#include "savedstrings.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

using namespace Qt::StringLiterals;

QString SavedStrings::path() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/poe2-gig-trade/strings.json"_s; }

QString SavedStrings::clean(const QString &text)
{
    static const QRegularExpression breaks(u"\\s*[\\r\\n\\x{2028}\\x{2029}]+\\s*"_s);
    return text.trimmed().replace(breaks, u" "_s);
}

QStringList SavedStrings::groups() const
{
    QStringList out;
    for (const SavedString &s : m_all) for (const QString &g : s.groups) if (!out.contains(g)) out << g;
    std::sort(out.begin(), out.end(), [](const QString &a, const QString &b) { return QString::localeAwareCompare(a.toLower(), b.toLower()) < 0; });
    return out;
}

QStringList SavedStrings::splitGroups(const QString &text, const QStringList &known)
{
    QStringList out;
    for (const QString &part : text.split(u',')) {
        QString g = clean(part).left(30).trimmed();
        for (const QString &k : known) if (!k.compare(g, Qt::CaseInsensitive)) { g = k; break; }
        if (!g.isEmpty() && !out.contains(g, Qt::CaseInsensitive)) out << g;
    }
    return out;
}

void SavedStrings::load()
{
    m_all.clear();
    QFile f(path());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error || !doc.isArray()) {
        // Edited by hand and broken: the next save must not wipe it.
        const QString aside = path() + u".broken"_s;
        QFile::remove(aside);
        QFile::rename(path(), aside);
        qWarning("%s is not valid; kept as %s", qPrintable(path()), qPrintable(aside));
        return;
    }
    for (const QJsonValue &v : doc.array()) {
        const QString text = clean(v["text"_L1].toString());
        if (text.isEmpty()) continue;
        QStringList in;
        for (const QJsonValue &g : v["groups"_L1].toArray()) in << g.toString();
        m_all << SavedString{v["name"_L1].toString(), text, splitGroups(in.join(u','), groups())};
    }
}

bool SavedStrings::write(const QVector<SavedString> &list)
{
    QJsonArray a;
    for (const SavedString &s : list) a << QJsonObject{{"name"_L1, s.name}, {"text"_L1, s.text}, {"groups"_L1, QJsonArray::fromStringList(s.groups)}};
    QDir().mkpath(QFileInfo(path()).path());
    QSaveFile f(path());
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(a).toJson()) < 0 || !f.commit()) { qWarning("cannot write %s", qPrintable(path())); return false; }
    m_all = list;
    return true;
}

bool SavedStrings::put(int index, const QString &name, const QString &text, const QString &in)
{
    SavedString s{clean(name), clean(text), splitGroups(in, groups())};
    if (s.text.isEmpty() || index < -1 || index >= m_all.size()) return false;
    if (s.name.isEmpty()) s.name = s.text.left(40);
    QVector<SavedString> list = m_all;
    if (index < 0) list << s; else list[index] = s;
    return write(list);
}

bool SavedStrings::remove(int index)
{
    if (index < 0 || index >= m_all.size()) return false;
    QVector<SavedString> list = m_all;
    list.removeAt(index);
    return write(list);
}
