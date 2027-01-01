#pragma once
#include <QString>
#include <QVariantList>

// CHANGELOG.md, which also decides the version of the app: the topmost entry.
namespace Changelog {
// [{ version, date, groups: [{ title, items: [text] }] }], newest first
QVariantList parse(const QString &markdown);
QVariantList bundled();
}
