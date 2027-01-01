#include "item.h"
#include "modinfo.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

// ================================================================ StatDb

static Stat statFromJson(const QJsonObject &o)
{
    Stat s;
    s.ref = o["ref"].toString();
    s.better = o["better"].toInt(1);
    s.dp = o["dp"].toBool();
    const QJsonObject trade = o["trade"].toObject();
    s.inverted = trade["inverted"].toBool();
    s.option = trade["option"].toBool();
    const QJsonObject ids = trade["ids"].toObject();
    for (auto it = ids.begin(); it != ids.end(); ++it)
        for (const auto v : it.value().toArray()) s.ids[it.key()] << v.toString();
    for (const auto v : o["matchers"].toArray()) {
        const QJsonObject m = v.toObject();
        StatMatcher sm{m["string"].toString(), m["advanced"].toString(), m["negate"].toBool(), {}};
        if (m.contains("value"_L1)) sm.value = m["value"].toDouble();
        s.matchers.push_back(sm);
    }
    return s;
}

bool StatDb::loadBundled(const QByteArray &ndjson)
{
    m_groups.clear();
    m_byText.clear();
    for (const QByteArray &line : ndjson.split('\n')) {
        if (line.trimmed().isEmpty()) continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        StatGroup g;
        if (o.contains("stats"_L1)) {
            const QJsonObject r = o["resolve"].toObject();
            g.strategy = r["strat"].toString();
            for (const auto t : r["test"].toArray()) g.test.push_back(t);
            for (const auto s : o["stats"].toArray()) g.stats.push_back(statFromJson(s.toObject()));
        } else if (o.contains("matchers"_L1)) {
            g.stats.push_back(statFromJson(o));
        } else continue;
        const int idx = int(m_groups.size());
        for (const Stat &s : g.stats)
            for (const StatMatcher &m : s.matchers) {
                m_byText.insert(m.text, idx);
                if (!m.advanced.isEmpty()) m_byText.insert(m.advanced, idx);
            }
        m_groups.push_back(std::move(g));
    }
    return !m_groups.empty();
}

void StatDb::loadTradeStats(const QByteArray &json)
{
    static const QRegularExpression markup(u"\\[(?:[^\\]|]*\\|)?([^\\]]*)\\]"_s);
    m_trade.clear();
    for (const auto g : QJsonDocument::fromJson(json).object()["result"].toArray())
        for (const auto e : g.toObject()["entries"].toArray()) {
            const QJsonObject o = e.toObject();
            QString text = o["text"].toString();
            text.replace(markup, u"\\1"_s);
            m_trade.insert(o["type"].toString() + u'\n' + text.trimmed(), o["id"].toString());
        }
}

static bool categoryMatches(const QString &category, const QString &expected)
{
    static const QSet<QString> armour{u"Body Armour"_s, u"Boots"_s, u"Gloves"_s, u"Helmet"_s, u"Focus"_s, u"Buckler"_s, u"Shield"_s, u"Targe"_s, u"CrestShield"_s};
    static const QSet<QString> weapon{u"Staff"_s, u"Warstaff"_s, u"Wand"_s, u"Sceptre"_s, u"Bow"_s, u"Crossbow"_s, u"Claw"_s, u"Dagger"_s, u"Spear"_s, u"Flail"_s, u"Talisman"_s, u"TrapTool"_s, u"Fishing Rod"_s,
        u"One Hand Axe"_s, u"One Hand Mace"_s, u"One Hand Sword"_s, u"Two Hand Axe"_s, u"Two Hand Mace"_s, u"Two Hand Sword"_s};
    if (expected == "ARMOUR"_L1) return armour.contains(category);
    if (expected == "WEAPON"_L1) return weapon.contains(category);
    return expected == category;
}

bool StatDb::find(const QString &text, const QString &type, const QString &category, const QString &rarity,
                  const QString &refName, Hit *out) const
{
    const auto it = m_byText.constFind(text);
    if (it == m_byText.constEnd()) return false;
    const StatGroup &g = m_groups[size_t(*it)];
    auto matcherOf = [&](const Stat &s) -> const StatMatcher * {
        for (const StatMatcher &m : s.matchers) if (m.text == text || m.advanced == text) return &m;
        return nullptr;
    };
    QVector<int> usable;
    for (int i = 0; i < g.stats.size(); ++i) if (g.stats[i].ids.contains(type)) usable << i;
    if (usable.isEmpty()) return false;

    int pick = -1;
    auto test = [&](int i) { return i < g.test.size() ? g.test[i] : QJsonValue(); };
    if (usable.size() == 1) {
        pick = usable[0];
    } else if (g.strategy == "trivial-merge"_L1) {
        out->owned = g.stats[usable[0]];
        bool have = matcherOf(out->owned);
        for (int i : usable) {
            const Stat &s = g.stats[i];
            if (!matcherOf(s)) continue;
            if (!have) { out->owned = s; have = true; continue; }
            for (auto id = s.ids.begin(); id != s.ids.end(); ++id)
                for (const QString &v : id.value()) if (!out->owned.ids[id.key()].contains(v)) out->owned.ids[id.key()] << v;
        }
        const StatMatcher *m = matcherOf(out->owned);
        if (!m) return false;
        out->ownedMatcher = *m;
        return true;
    } else {
        auto exact = [&](int i) {
            const QJsonValue t = test(i);
            if (g.strategy == "only-type"_L1) return t.isObject() && t.toObject().contains(type) && categoryMatches(category, t.toObject()[type].toString());
            if (g.strategy == "with-ref"_L1) return t.isString() && t.toString() == refName;
            return t.isString() && categoryMatches(category, t.toString());
        };
        for (int i : usable) if (exact(i) && matcherOf(g.stats[i])) { pick = i; break; }
        if (pick < 0) for (int i : usable) if (test(i).isString() && test(i).toString() == rarity && matcherOf(g.stats[i])) { pick = i; break; }
        if (pick < 0) for (int i : usable) if (!test(i).isString() && !test(i).isObject() && matcherOf(g.stats[i])) { pick = i; break; }
    }
    if (pick < 0) return false;
    const StatMatcher *m = matcherOf(g.stats[pick]);
    if (!m) return false;
    out->owned = g.stats[pick];
    out->ownedMatcher = *m;
    return true;
}

bool StatDb::findTradeText(const QString &text, const QString &type, bool local, Hit *out) const
{
    auto get = [&](const QString &t) {
        QString id = local ? m_trade.value(type + u'\n' + t + u" (Local)"_s) : QString();
        return id.isEmpty() ? m_trade.value(type + u'\n' + t) : id;
    };
    QString id = get(text);
    bool negate = false;
    if (id.isEmpty()) {
        QString flipped = text;
        if (flipped.contains(u" reduced "_s)) flipped.replace(u" reduced "_s, u" increased "_s);
        else if (flipped.contains(u" less "_s)) flipped.replace(u" less "_s, u" more "_s);
        else return false;
        id = get(flipped);
        negate = true;
    }
    if (id.isEmpty()) return false;
    out->owned = {};
    out->owned.ref = text;
    out->owned.ids[type] = {id};
    out->ownedMatcher = {text, {}, negate, {}};
    return true;
}

// ================================================================ ItemCatalog

void ItemCatalog::load(const QByteArray &itemsJson, const QByteArray &staticJson)
{
    bases.clear();
    uniquesByBase.clear();
    tagByName.clear();
    QSet<QString> all;
    for (const auto g : QJsonDocument::fromJson(itemsJson).object()["result"].toArray()) {
        const QString id = g.toObject()["id"].toString();
        for (const auto e : g.toObject()["entries"].toArray()) {
            const QJsonObject o = e.toObject();
            const QString type = o["type"].toString(), name = o["name"].toString();
            if (type.isEmpty()) continue;
            if (id == "gem"_L1) {
                for (const auto &p : {u"Skill: "_s, u"Support: "_s, u"Spirit: "_s}) all.insert(p + type);
                continue;
            }
            bases.insert(type);
            if (!name.isEmpty()) { uniquesByBase.insert(type, name); all.insert(name); }
            else if (id == "currency"_L1 || id == "map"_L1 || id == "sanctum"_L1) all.insert(type);
        }
    }
    for (const auto g : QJsonDocument::fromJson(staticJson).object()["result"].toArray())
        for (const auto e : g.toObject()["entries"].toArray()) {
            const QJsonObject o = e.toObject();
            const QString text = o["text"].toString(), id = o["id"].toString();
            if (text.isEmpty() || id.isEmpty() || id == "sep"_L1) continue;
            tagByName.insert(text, id);
            all.insert(text);
        }
    // Generic rewards of the runeshape panel; recognised so they are not mistaken for something else.
    for (const char *k : {"Wand", "Staff", "Sceptre", "Quarterstaff", "Bow", "Crossbow", "Spear", "Talisman", "One Hand Mace", "Two Hand Mace", "Quiver",
                          "Shield", "Buckler", "Focus", "Helmet", "Body Armour", "Gloves", "Boots", "Ring", "Amulet", "Belt", "Jewellery", "Jewel", "Charm", "Flask", "Weapon", "Armour"})
        all.insert(u"Unique "_s + QLatin1String(k));
    all.insert(u"Rare Unique Item"_s);
    all.insert(u"Random Currency"_s);
    names = QStringList(all.begin(), all.end());
    names.sort();
}

int StatDb::betterOf(const QString &tradeId) const
{
    for (const StatGroup &g : m_groups)
        for (const Stat &s : g.stats)
            for (const QStringList &ids : s.ids)
                if (ids.contains(tradeId)) return s.inverted ? -s.better : s.better;
    return 0;
}

QStringList ItemCatalog::uniquesOn(const QString &base) const
{
    QStringList names = uniquesByBase.values(base);
    names.removeDuplicates();
    names.removeAll(u"INCOMPLETE"_s); // a leftover in the trade site's own list
    names.sort();
    return names;
}

QString ItemCatalog::baseIn(const QString &magicName) const
{
    const QStringList words = magicName.split(u' ', Qt::SkipEmptyParts);
    for (int len = int(words.size()); len > 0; --len)
        for (int i = 0; i + len <= words.size(); ++i) {
            const QString candidate = words.mid(i, len).join(u' ');
            if (bases.contains(candidate)) return candidate;
        }
    return {};
}

// ================================================================ ItemParser

struct ClassInfo { QString category, trade; };

static ClassInfo classInfo(const QString &itemClass)
{
    static const QHash<QString, ClassInfo> map{
        {u"Helmets"_s, {u"Helmet"_s, u"armour.helmet"_s}}, {u"Body Armours"_s, {u"Body Armour"_s, u"armour.chest"_s}},
        {u"Gloves"_s, {u"Gloves"_s, u"armour.gloves"_s}}, {u"Boots"_s, {u"Boots"_s, u"armour.boots"_s}},
        {u"Shields"_s, {u"Shield"_s, u"armour.shield"_s}}, {u"Tower Shields"_s, {u"Shield"_s, u"armour.towershield"_s}},
        {u"Targes"_s, {u"Targe"_s, u"armour.targe"_s}}, {u"Crest Shields"_s, {u"CrestShield"_s, u"armour.crestshield"_s}},
        {u"Bucklers"_s, {u"Buckler"_s, u"armour.buckler"_s}}, {u"Foci"_s, {u"Focus"_s, u"armour.focus"_s}},
        {u"Quivers"_s, {u"Quiver"_s, u"armour.quiver"_s}},
        {u"Amulets"_s, {u"Amulet"_s, u"accessory.amulet"_s}}, {u"Rings"_s, {u"Ring"_s, u"accessory.ring"_s}}, {u"Belts"_s, {u"Belt"_s, u"accessory.belt"_s}},
        {u"Claws"_s, {u"Claw"_s, u"weapon.claw"_s}}, {u"Daggers"_s, {u"Dagger"_s, u"weapon.dagger"_s}},
        {u"One Hand Swords"_s, {u"One Hand Sword"_s, u"weapon.onesword"_s}}, {u"One Hand Axes"_s, {u"One Hand Axe"_s, u"weapon.oneaxe"_s}},
        {u"One Hand Maces"_s, {u"One Hand Mace"_s, u"weapon.onemace"_s}}, {u"Spears"_s, {u"Spear"_s, u"weapon.spear"_s}}, {u"Flails"_s, {u"Flail"_s, u"weapon.flail"_s}},
        {u"Two Hand Swords"_s, {u"Two Hand Sword"_s, u"weapon.twosword"_s}}, {u"Two Hand Axes"_s, {u"Two Hand Axe"_s, u"weapon.twoaxe"_s}},
        {u"Two Hand Maces"_s, {u"Two Hand Mace"_s, u"weapon.twomace"_s}}, {u"Quarterstaves"_s, {u"Warstaff"_s, u"weapon.warstaff"_s}},
        {u"Bows"_s, {u"Bow"_s, u"weapon.bow"_s}}, {u"Crossbows"_s, {u"Crossbow"_s, u"weapon.crossbow"_s}}, {u"Talismans"_s, {u"Talisman"_s, u"weapon.talisman"_s}},
        {u"Wands"_s, {u"Wand"_s, u"weapon.wand"_s}}, {u"Sceptres"_s, {u"Sceptre"_s, u"weapon.sceptre"_s}}, {u"Staves"_s, {u"Staff"_s, u"weapon.staff"_s}},
        {u"Traps"_s, {u"TrapTool"_s, u"weapon.trap"_s}}, {u"Trap Tools"_s, {u"TrapTool"_s, u"weapon.trap"_s}}, {u"Fishing Rods"_s, {u"Fishing Rod"_s, u"weapon.rod"_s}},
        {u"Life Flasks"_s, {u"Flask"_s, u"flask.life"_s}}, {u"Mana Flasks"_s, {u"Flask"_s, u"flask.mana"_s}}, {u"Charms"_s, {u"Charm"_s, u"flask.charm"_s}},
        {u"Jewels"_s, {u"Jewel"_s, u"jewel"_s}}, {u"Relics"_s, {u"Sanctum Relic"_s, u"sanctum.relic"_s}},
        {u"Waystones"_s, {u"Map"_s, u"map.waystone"_s}}, {u"Tablet"_s, {u"TowerAugment"_s, u"map.tablet"_s}}, {u"Tablets"_s, {u"TowerAugment"_s, u"map.tablet"_s}},
    };
    return map.value(itemClass);
}

bool ItemParser::looksLikeItem(const QString &text)
{
    return text.startsWith("Item Class: "_L1) || text.startsWith("Rarity: "_L1);
}

static double num(QString s)
{
    static const QRegularExpression re(u"[+-]?[\\d,]+(?:\\.\\d+)?"_s);
    const auto m = re.match(s);
    return m.hasMatch() ? m.captured().remove(u',').toDouble() : 0;
}

// "36-61 (augmented)" -> average
static double averageDamage(const QString &s)
{
    static const QRegularExpression re(u"([\\d,]+)-([\\d,]+)"_s);
    const auto m = re.match(s);
    if (!m.hasMatch()) return num(s);
    return (m.captured(1).remove(u',').toDouble() + m.captured(2).remove(u',').toDouble()) / 2;
}

static bool parseProperty(Item &it, const QString &line)
{
    const int colon = int(line.indexOf(": "_L1));
    if (colon < 0) return false;
    const QString key = line.left(colon), val = line.mid(colon + 2);
    if (key == "Item Level"_L1) it.ilvl = int(num(val));
    else if (key == "Quality"_L1 || key.startsWith("Quality ("_L1)) it.quality = int(num(val));
    else if (key == "Stack Size"_L1) it.stack = std::max(1, int(num(val)));
    else if (key == "Level"_L1) it.gemLevel = int(num(val));
    else if (key == "Area Level"_L1) it.areaLevel = int(num(val));
    else if (key == "Waystone Tier"_L1) it.tier = int(num(val));
    else if (key == "Armour"_L1) it.ar = num(val);
    else if (key == "Evasion Rating"_L1 || key == "Evasion"_L1) it.ev = num(val);
    else if (key == "Energy Shield"_L1) it.es = num(val);
    else if (key == "Runic Ward"_L1) it.ward = num(val);
    else if (key == "Block chance"_L1 || key == "Block Chance"_L1) it.block = num(val);
    else if (key == "Spirit"_L1) it.spirit = num(val);
    else if (key == "Physical Damage"_L1) it.phys = averageDamage(val);
    else if (key == "Fire Damage"_L1) it.fire = averageDamage(val);
    else if (key == "Cold Damage"_L1) it.cold = averageDamage(val);
    else if (key == "Lightning Damage"_L1) it.lightning = averageDamage(val);
    else if (key == "Chaos Damage"_L1) it.chaos = averageDamage(val);
    else if (key == "Elemental Damage"_L1) {
        for (const QString &part : val.split(u", "_s)) {
            if (part.contains("(fire)"_L1)) it.fire = averageDamage(part);
            else if (part.contains("(cold)"_L1)) it.cold = averageDamage(part);
            else if (part.contains("(lightning)"_L1)) it.lightning = averageDamage(part);
        }
    }
    else if (key == "Critical Hit Chance"_L1) it.crit = num(val);
    else if (key == "Attacks per Second"_L1) it.aps = num(val);
    else if (key == "Reload Time"_L1) it.reload = num(val);
    else if (key == "Sockets"_L1) {
        const int n = int(val.count(u'S') + val.count(u'J')), g = int(val.count(u'G'));
        it.sockets = n;
        it.gemSockets = g;
    }
    else if (key == "Requires"_L1 || key == "Radius"_L1 || key == "Limited to"_L1 || key == "Note"_L1 || key == "Charm Slots"_L1 || key == "Monster Level"_L1
             || key == "Revives Available"_L1 || key == "Item Rarity"_L1 || key == "Pack Size"_L1 || key == "Magic Monsters"_L1 || key == "Rare Monsters"_L1
             || key == "Monster Rarity"_L1 || key == "Monster Effectiveness"_L1 || key == "Waystone Drop Chance"_L1) {}
    else return false;
    return true;
}

namespace {
struct Rolled { QString text; double value; QString literal; bool decimal; bool hasBounds; double lo, hi; };
}

bool ItemParser::parseStat(const Item &item, const QString &line, const QString &type, Mod *out) const
{
    static const QRegularExpression re(u"(?<value>(?<![\\d)])[+-]?\\d+(?:\\.\\d+)?)(?:\\((?<min>.[^)-]*)(?:-(?<max>[^)]+))?\\))?"_s);
    QString src = line;
    static const QString unscalable = u" \u2014 Unscalable Value"_s;
    if (src.endsWith(unscalable)) src.chop(unscalable.size());
    src.remove("()"_L1).remove("(...)"_L1);

    // Replace every number by '#', remembering the value and its "(min-max)" range.
    QVector<Rolled> rolls;
    QStringList pieces;
    QString shown;
    int pos = 0;
    for (auto it = re.globalMatch(src); it.hasNext();) {
        const auto m = it.next();
        Rolled r{{}, m.captured("value").toDouble(), m.captured("value"), m.captured("value").contains(u'.'), false, 0, 0};
        QString tail;
        const QString mn = m.captured("min");
        if (!mn.isEmpty()) {
            const QString mx = m.captured("max").isEmpty() ? mn : m.captured("max");
            bool a = false, b = false;
            r.lo = mn.toDouble(&a);
            r.hi = mx.toDouble(&b);
            r.hasBounds = a && b;
            r.decimal = r.decimal || mn.contains(u'.') || mx.contains(u'.');
            if (!r.hasBounds) tail = u'(' + mn + u'-' + mx + u')';
        }
        pieces << src.mid(pos, m.capturedStart() - pos);
        shown += pieces.last() + r.literal + tail;
        r.text = tail;
        rolls << r;
        pos = int(m.capturedEnd());
    }
    pieces << src.mid(pos);
    shown += pieces.last();

    const bool local = item.isWeapon() || item.isArmour();
    const int n = int(rolls.size());
    const int combos = n <= 4 ? 1 << n : 1;
    // Stats can contain fixed numbers, so try literal digits first and free up rolls one by one.
    QVector<int> order;
    for (int mask = 0; mask < combos; ++mask) order << (n <= 4 ? mask : 0);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) { return qPopulationCount(quint32(a)) > qPopulationCount(quint32(b)); });

    QStringList types{type};
    if (type != "explicit"_L1 && type != "implicit"_L1 && type != "skill"_L1 && type != "rune"_L1 && type != "enchant"_L1) types << u"explicit"_s;
    if (type == "explicit"_L1 && item.category == "Sanctum Relic"_L1) types.prepend(u"sanctum"_s);

    for (int pass = 0; pass < 2; ++pass)
        for (const QString &t : types)
            for (int mask : order) {
                QString text = pieces[0];
                for (int i = 0; i < n; ++i) text += ((mask >> i & 1) ? rolls[i].literal : u"#"_s) + rolls[i].text + pieces[i + 1];
                StatDb::Hit hit;
                const bool ok = pass == 0 ? m_stats.find(text, t, item.category, item.rarity, item.name.isEmpty() ? item.base : item.name, &hit)
                                          : m_stats.findTradeText(text, t, local, &hit);
                if (!ok) continue;
                out->text = shown;
                out->stat = hit.owned;
                out->matcher = hit.ownedMatcher;
                out->known = true;
                double v = 0, lo = 0, hi = 0;
                int used = 0;
                bool bounds = true;
                for (int i = 0; i < n; ++i) {
                    if (mask >> i & 1) continue;
                    v += rolls[i].value;
                    lo += rolls[i].hasBounds ? std::min(rolls[i].lo, rolls[i].hi) : rolls[i].value;
                    hi += rolls[i].hasBounds ? std::max(rolls[i].lo, rolls[i].hi) : rolls[i].value;
                    bounds = bounds && rolls[i].hasBounds;
                    out->decimal = out->decimal || rolls[i].decimal;
                    ++used;
                }
                if (used) {
                    if (used == 3) { v = lo = hi = rolls[0].value; } else { v /= used; lo /= used; hi /= used; }
                } else if (hit.ownedMatcher.value && !hit.owned.option) {
                    v = lo = hi = *hit.ownedMatcher.value;
                    bounds = false;
                    used = 1;
                }
                if (used) {
                    if (hit.ownedMatcher.negate) { v = -v; std::swap(lo, hi); lo = -lo; hi = -hi; }
                    out->hasRoll = true;
                    out->hasBounds = bounds && lo != hi;
                    out->value = v;
                    out->lo = std::min(lo, v); // rolls can sit outside the range (legacy, quality)
                    out->hi = std::max(hi, v);
                    out->decimal = out->decimal || hit.owned.dp;
                }
                return true;
            }
    out->text = shown;
    return false;
}

void ItemParser::parseMods(Item &item, const QStringList &input, const QString &headerType, const QString &generation, int tier, bool strict) const
{
    static const QHash<QString, QString> suffixes{{u" (implicit)"_s, u"implicit"_s}, {u" (enchant)"_s, u"enchant"_s}, {u" (rune)"_s, u"rune"_s}, {u" (added rune)"_s, u"rune"_s},
        {u" (fractured)"_s, u"fractured"_s}, {u" (crafted)"_s, u"crafted"_s}, {u" (desecrated)"_s, u"desecrated"_s}, {u" (augmented)"_s, QString()}};
    QStringList lines;
    QString type = headerType;
    bool reminder = false;
    for (QString l : input) {
        // "(Reminder text ...)" can span lines.
        if (l.startsWith(u'(')) reminder = true;
        if (reminder) { if (l.endsWith(u')')) reminder = false; continue; }
        for (auto it = suffixes.begin(); it != suffixes.end(); ++it)
            if (l.endsWith(it.key())) { l.chop(it.key().size()); if (!it.value().isEmpty()) type = it.value(); }
        if (!l.isEmpty()) lines << l;
    }
    for (int start = 0; start < lines.size(); ++start) {
        bool done = false;
        for (int end = start; end < lines.size() && !done; ++end) {
            const QString text = lines.mid(start, end - start + 1).join(u'\n');
            Mod mod;
            mod.type = text.startsWith("Grants Skill: "_L1) ? u"skill"_s : type;
            mod.generation = generation;
            mod.tier = tier;
            if (!parseStat(item, text, mod.type, &mod)) continue;
            // A plain copy doesn't state tiers, but the value gives most of them away.
            if (!mod.tier && mod.hasRoll && !mod.matcher.negate && (item.rarity == "Rare"_L1 || item.rarity == "Magic"_L1) && mod.type != "implicit"_L1 && mod.type != "rune"_L1 && mod.type != "enchant"_L1)
                if (const auto t = ModInfo::instance().tierOf(item.itemClass, mod.text)) {
                    mod.tier = t->tier;
                    if (!mod.hasBounds && t->lo < t->hi && mod.value >= t->lo && mod.value <= t->hi) { mod.lo = t->lo; mod.hi = t->hi; mod.hasBounds = true; }
                }
            item.mods << mod;
            start = end;
            done = true;
        }
        if (!done && strict) item.unknownMods << lines[start];
    }
}

std::optional<Item> ItemParser::parse(const QString &input) const
{
    if (!looksLikeItem(input)) return {};
    Item it;
    it.raw = input;
    QVector<QStringList> sections(1);
    for (QString l : input.split(u'\n')) {
        l = l.trimmed();
        if (l == "--------"_L1) sections.push_back({});
        else if (!l.isEmpty()) sections.last() << l;
    }

    QStringList names;
    for (const QString &l : sections[0]) {
        if (l.startsWith("Item Class: "_L1)) it.itemClass = l.mid(12);
        else if (l.startsWith("Rarity: "_L1)) it.rarity = l.mid(8);
        else if (!l.startsWith("You cannot use"_L1)) names << l;
    }
    if (names.isEmpty()) return {};
    const ClassInfo info = classInfo(it.itemClass);
    it.category = info.category;
    it.tradeCategory = info.trade;

    for (const QStringList &s : sections) {
        if (s.isEmpty()) continue;
        const QString &f = s.first();
        if (f == "Corrupted"_L1) it.corrupted = true;
        else if (f == "Twice Corrupted"_L1) it.corrupted = it.twiceCorrupted = true;
        else if (f == "Mirrored"_L1) it.mirrored = true;
        else if (f == "Sanctified"_L1) it.sanctified = true;
        else if (f == "Fractured Item"_L1) it.fractured = true;
        else if (f.startsWith("Unidentified"_L1)) { it.unidentified = true; it.unidTier = int(num(f)); }
    }

    static const QRegularExpression prefix(u"^(Superior|Exceptional) "_s);
    if ((it.rarity == "Rare"_L1 || it.rarity == "Unique"_L1) && names.size() > 1) {
        it.name = names[0];
        it.base = names[1];
    } else {
        it.base = names.last();
    }
    if (!m_catalog.bases.contains(it.base)) it.base.remove(prefix);
    if (it.rarity == "Magic"_L1 && !m_catalog.bases.contains(it.base))
        if (const QString b = m_catalog.baseIn(it.base); !b.isEmpty()) { it.name = names.last(); it.base = b; }
    static const QRegularExpression tierRe(u"\\(Tier (\\d+)\\)"_s);
    if (const auto m = tierRe.match(it.base); m.hasMatch()) it.tier = m.captured(1).toInt();
    static const QRegularExpression levelRe(u"\\(Level (\\d+)\\)"_s);
    if (const auto m = levelRe.match(it.base); m.hasMatch()) it.gemLevel = m.captured(1).toInt();

    // Properties
    bool headed = false;
    for (int i = 1; i < sections.size(); ++i) {
        for (const QString &l : sections[i]) {
            if (l.startsWith(u'{')) { headed = true; break; }
            parseProperty(it, l);
        }
        if (it.isGem() && i == 1) continue;
    }
    if (it.isGem() || it.rarity == "Currency"_L1 || it.category.isEmpty()) return it;

    // Modifiers
    static const QRegularExpression header(u"^\\{\\s*(?<type>[^\"\u2014(]+?)(?:\\s+\"(?<name>[^\"]*)\")?(?:\\s*\\(Tier: (?<tier>\\d+)\\))?(?:\\s*\\(Rank: \\d+\\))?\\s*(?:\u2014.*)?\\}$"_s);
    static const QRegularExpression tagged(u"\\((?:implicit|enchant|rune|added rune|fractured|crafted|desecrated)\\)$"_s);
    bool sawIlvl = false;
    for (int i = 1; i < sections.size(); ++i) {
        const QStringList &s = sections[i];
        if (s.isEmpty()) continue;
        Item scratch;
        if (parseProperty(scratch, s.first())) { sawIlvl = sawIlvl || s.first().startsWith("Item Level: "_L1); continue; }
        if (s.first().startsWith(u'{')) {
            for (int k = 0; k < s.size();) {
                const auto m = header.match(s[k]);
                QString t = m.captured("type").trimmed(), type = u"explicit"_s, gen;
                if (t.startsWith("Fractured "_L1)) { type = u"fractured"_s; t = t.mid(10); }
                if (t.startsWith("Desecrated "_L1)) { if (type == "explicit"_L1) type = u"desecrated"_s; t = t.mid(11); }
                if (t.startsWith("Crafted "_L1)) { if (type == "explicit"_L1) type = u"crafted"_s; t = t.mid(8); }
                if (t.startsWith("Prefix"_L1)) gen = u"prefix"_s;
                else if (t.startsWith("Suffix"_L1)) gen = u"suffix"_s;
                else if (t.contains("Unique"_L1)) gen = u"unique"_s;
                else if (t.startsWith("Implicit"_L1)) type = u"implicit"_s;
                else if (t.contains("Enhancement"_L1)) type = u"enchant"_s;
                QStringList body;
                for (++k; k < s.size() && !s[k].startsWith(u'{'); ++k) body << s[k];
                parseMods(it, body, type, gen, m.captured("tier").toInt(), true);
            }
            continue;
        }
        const bool typed = std::any_of(s.begin(), s.end(), [](const QString &l) { return tagged.match(l).hasMatch(); });
        if (typed) parseMods(it, s, u"explicit"_s, {}, 0, true);
        else if (s.first().startsWith("Grants Skill: "_L1)) parseMods(it, s, u"skill"_s, {}, 0, false);
        else if (!headed && sawIlvl) parseMods(it, s, u"explicit"_s, {}, 0, false); // plain Ctrl+C: flavour text simply does not match
    }
    return it;
}
