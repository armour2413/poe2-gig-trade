#include "changelog.h"
#include <QFile>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

QVariantList Changelog::parse(const QString &markdown)
{
    struct Group { QString title; QStringList items; };
    struct Entry { QString version, date; QList<Group> groups; };
    QList<Entry> entries;
    static const QRegularExpression head(u"^## (\\S+) \\((\\d{4}-\\d\\d-\\d\\d)\\)$"_s);
    for (const QString &raw : markdown.split(u'\n')) {
        const QString line = raw.trimmed();
        if (const auto m = head.match(line); m.hasMatch()) { entries << Entry{m.captured(1), m.captured(2), {}}; continue; }
        if (entries.isEmpty() || line.isEmpty()) continue;
        QList<Group> &groups = entries.last().groups;
        if (line.startsWith("### "_L1)) { groups << Group{line.mid(4), {}}; continue; }
        if (groups.isEmpty()) continue;
        QStringList &items = groups.last().items;
        if (line.startsWith("- "_L1)) items << line.mid(2);
        else if (!items.isEmpty()) items.last() += u' ' + line; // a wrapped line
    }
    QVariantList out;
    for (const Entry &e : std::as_const(entries)) {
        QVariantList groups;
        for (const Group &g : e.groups) groups << QVariantMap{{u"title"_s, g.title}, {u"items"_s, QStringList(g.items).replaceInStrings(u"`"_s, QString())}};
        out << QVariantMap{{u"version"_s, e.version}, {u"date"_s, e.date}, {u"groups"_s, groups}};
    }
    return out;
}

QVariantList Changelog::bundled()
{
    QFile f(u":/CHANGELOG.md"_s);
    return f.open(QIODevice::ReadOnly) ? parse(QString::fromUtf8(f.readAll())) : QVariantList();
}
