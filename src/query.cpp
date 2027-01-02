#include "query.h"
#include "modinfo.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

static double roundTo(double v, bool decimal, bool up)
{
    const double a = std::abs(v), k = !decimal || a >= 100 ? 1 : a < 10 ? 100 : 10;
    return (up ? std::ceil(v * k - 1e-6) : std::floor(v * k + 1e-6)) / k;
}

namespace {
struct PseudoRule { const char *id, *label; bool enabled; QVector<std::pair<QString, double>> refs; QString required; };

const QVector<PseudoRule> &pseudoRules()
{
    static const QVector<PseudoRule> rules{
        {"pseudo.pseudo_total_elemental_resistance", "+#% total Elemental Resistance", true, {
            {u"#% to all Elemental Resistances"_s, 3}, {u"#% to All Resistances"_s, 3}, {u"#% to Fire Resistance"_s, 1}, {u"#% to Cold Resistance"_s, 1}, {u"#% to Lightning Resistance"_s, 1},
            {u"#% to Fire and Lightning Resistances"_s, 2}, {u"#% to Fire and Cold Resistances"_s, 2}, {u"#% to Cold and Lightning Resistances"_s, 2},
            {u"#% to Fire and Chaos Resistances"_s, 1}, {u"#% to Cold and Chaos Resistances"_s, 1}, {u"#% to Lightning and Chaos Resistances"_s, 1}}, {}},
        {"pseudo.pseudo_total_chaos_resistance", "+#% total Chaos Resistance", true, {
            {u"#% to Chaos Resistance"_s, 1}, {u"#% to All Resistances"_s, 1}, {u"#% to Fire and Chaos Resistances"_s, 1}, {u"#% to Cold and Chaos Resistances"_s, 1}, {u"#% to Lightning and Chaos Resistances"_s, 1}}, {}},
        {"pseudo.pseudo_total_life", "+# total maximum Life", true, {
            {u"# to maximum Life"_s, 1}, {u"# to Strength"_s, 2}, {u"# to all Attributes"_s, 2}, {u"# to Strength and Intelligence"_s, 2}, {u"# to Strength and Dexterity"_s, 2}}, u"# to maximum Life"_s},
        {"pseudo.pseudo_total_mana", "+# total maximum Mana", false, {
            {u"# to maximum Mana"_s, 1}, {u"# to Intelligence"_s, 2}, {u"# to all Attributes"_s, 2}, {u"# to Strength and Intelligence"_s, 2}, {u"# to Dexterity and Intelligence"_s, 2}}, u"# to maximum Mana"_s},
        {"pseudo.pseudo_total_strength", "+# total Strength", false, {
            {u"# to Strength"_s, 1}, {u"# to all Attributes"_s, 1}, {u"# to Strength and Intelligence"_s, 1}, {u"# to Strength and Dexterity"_s, 1}}, {}},
        {"pseudo.pseudo_total_dexterity", "+# total Dexterity", false, {
            {u"# to Dexterity"_s, 1}, {u"# to all Attributes"_s, 1}, {u"# to Dexterity and Intelligence"_s, 1}, {u"# to Strength and Dexterity"_s, 1}}, {}},
        {"pseudo.pseudo_total_intelligence", "+# total Intelligence", false, {
            {u"# to Intelligence"_s, 1}, {u"# to all Attributes"_s, 1}, {u"# to Dexterity and Intelligence"_s, 1}, {u"# to Strength and Intelligence"_s, 1}}, {}},
        {"pseudo.pseudo_increased_energy_shield", "#% increased maximum Energy Shield", false, {{u"#% increased maximum Energy Shield"_s, 1}}, {}},
        {"pseudo.pseudo_total_energy_shield", "+# total maximum Energy Shield", false, {{u"# to maximum Energy Shield"_s, 1}}, {}},
        {"pseudo.pseudo_increased_movement_speed", "#% increased Movement Speed", true, {{u"#% increased Movement Speed"_s, 1}}, {}},
    };
    return rules;
}

const QSet<QString> localArmour{
    u"# to Armour"_s, u"# to Evasion Rating"_s, u"# to maximum Energy Shield"_s, u"# to maximum Runic Ward"_s, u"#% increased Armour"_s, u"#% increased Evasion Rating"_s, u"#% increased Energy Shield"_s,
    u"#% increased Armour and Energy Shield"_s, u"#% increased Armour and Evasion"_s, u"#% increased Evasion and Energy Shield"_s, u"#% increased Armour, Evasion and Energy Shield"_s, u"#% increased Runic Ward"_s, u"#% increased Block chance"_s};
const QSet<QString> localWeapon{
    u"Adds # to # Physical Damage"_s, u"#% increased Physical Damage"_s, u"#% increased Attack Speed"_s, u"#% to Critical Hit Chance"_s,
    u"Adds # to # Lightning Damage"_s, u"Adds # to # Cold Damage"_s, u"Adds # to # Fire Damage"_s, u"#% increased Spirit"_s};

// Which weapon or armour total a local modifier goes into.
bool feeds(const QString &ref, const QString &key)
{
    static const QHash<QString, QStringList> words{
        {u"pdps"_s, {u"Physical Damage"_s}}, {u"edps"_s, {u"Lightning Damage"_s, u"Cold Damage"_s, u"Fire Damage"_s}}, {u"aps"_s, {u"Attack Speed"_s}}, {u"crit"_s, {u"Critical Hit Chance"_s}},
        {u"spirit"_s, {u"Spirit"_s}}, {u"ar"_s, {u"Armour"_s}}, {u"ev"_s, {u"Evasion"_s}}, {u"es"_s, {u"Energy Shield"_s}}, {u"ward"_s, {u"Runic Ward"_s}}, {u"block"_s, {u"Block"_s}}};
    const QStringList w = words.value(key);
    return std::any_of(w.begin(), w.end(), [&](const QString &x) { return ref.contains(x); });
}

// Mods that roll high tiers without anybody paying for them.
bool isFiller(const QString &ref)
{
    static const QStringList words{u"Light Radius"_s, u"Accuracy Rating"_s, u"Attribute Requirements"_s, u"Stun Threshold"_s, u"Thorns"_s, u"Stun Buildup"_s,
        u"Life per Enemy Killed"_s, u"Mana per Enemy Killed"_s, u"per enemy killed"_s, u"Stun Recovery"_s, u"Ailment Threshold"_s, u"Freeze Buildup"_s};
    return std::any_of(words.begin(), words.end(), [&](const QString &w) { return ref.contains(w, Qt::CaseInsensitive); });
}

// How many modifiers could still be added, and how many fit on an item like this. The game names the kind of each one; none
// of them named means that the text doesn't tell.
std::pair<int, int> emptyModifiers(const Item &item)
{
    static const QRegularExpression header(u"^\\{[^\"\\n]*?(Prefix|Suffix) Modifier"_s, QRegularExpression::MultilineOption);
    static const QRegularExpression allowed(u"^([+-]\\d+)(?:\\([^)\\n]*\\))? (Prefix|Suffix) Modifiers? allowed"_s, QRegularExpression::MultilineOption);
    const int each = item.rarity == "Magic"_L1 ? 1 : item.category == "Jewel"_L1 ? 2 : 3;
    int room[2] = {each, each}, used[2] = {0, 0};
    for (auto it = allowed.globalMatch(item.raw); it.hasNext();) { const auto m = it.next(); room[m.captured(2) == "Suffix"_L1] += m.captured(1).toInt(); }
    for (auto it = header.globalMatch(item.raw); it.hasNext();) ++used[it.next().captured(1) == "Suffix"_L1];
    if (used[0] + used[1] == 0) return {0, 0};
    return {std::max(0, room[0] - used[0]) + std::max(0, room[1] - used[1]), std::max(0, room[0]) + std::max(0, room[1])};
}

} // namespace

int normalSockets(const QString &trade)
{
    static const QSet<QString> two{u"armour.chest"_s, u"weapon.twoaxe"_s, u"weapon.twomace"_s, u"weapon.twosword"_s, u"weapon.crossbow"_s, u"weapon.bow"_s, u"weapon.warstaff"_s, u"weapon.staff"_s, u"weapon.talisman"_s, u"weapon.trap"_s};
    return two.contains(trade) ? 2 : 1;
}

SearchSpec buildSearch(const Item &item, double range)
{
    SearchSpec spec;
    spec.item = item;
    QVector<Filter> &out = spec.filters;
    const bool unique = item.rarity == "Unique"_L1, normal = item.rarity == "Normal"_L1, magic = item.rarity == "Magic"_L1;
    const bool endgame = item.tradeCategory.startsWith("map."_L1), jewel = item.category == "Jewel"_L1;

    auto toggle = [&](const QString &key, const QString &label, bool on) {
        Filter f;
        f.kind = Filter::Toggle; f.key = key; f.label = label; f.enabled = on;
        out << f;
    };
    auto prop = [&](const QString &group, const QString &key, const QString &label, double value, bool on, bool decimal = false, bool exact = false) {
        Filter f;
        f.kind = Filter::Property; f.group = group; f.key = key; f.label = label; f.enabled = on;
        f.hasValue = true; f.decimal = decimal; f.value = decimal ? std::round(value * 100) / 100 : std::round(value);
        f.bound = exact ? f.value : roundTo(value * (1 - range / 100), decimal, false);
        out << f;
    };

    if (item.isGem()) {
        spec.searchable = true;
        prop(u"misc_filters"_s, u"gem_level"_s, u"Gem level"_s, item.gemLevel, item.gemLevel >= 19, false, true);
        if (item.quality) prop(u"type_filters"_s, u"quality"_s, u"Quality"_s, item.quality, item.quality >= 16, false, true);
        if (item.gemSockets) prop(u"misc_filters"_s, u"gem_sockets"_s, u"Sockets"_s, item.gemSockets, item.gemSockets >= 3, false, true);
        return spec;
    }
    if (item.tradeCategory.isEmpty()) {
        spec.searchable = true;
        if (item.gemLevel && item.rarity == "Currency"_L1) return spec; // uncut gems: the level is part of the name
        if (item.areaLevel) prop(u"misc_filters"_s, u"area_level"_s, u"Area level"_s, item.areaLevel, true, false, true);
        return spec;
    }
    spec.searchable = true;

    // --- what kind of item to look for
    const bool baseMatters = normal || endgame || item.unidentified || item.category == "Charm"_L1 || item.category == "Sanctum Relic"_L1 || item.category == "Flask"_L1;
    // One click for what the item is worth to a crafter: FilterModel ticks the base, the item level and its good modifiers.
    const bool craftable = magic && !baseMatters && !jewel && !item.corrupted && !item.mirrored && item.ilvl;
    if (craftable) toggle(u"craft"_s, u"Search base"_s, false);
    if (!unique) toggle(u"base"_s, item.base, baseMatters);
    if (item.category == "Map"_L1 && item.tier) prop(u"map_filters"_s, u"map_tier"_s, u"Waystone tier"_s, item.tier, true, false, true), out.last().boundMax = item.tier;
    if (item.unidentified) toggle(u"unidentified"_s, u"Unidentified"_s, true);

    // --- weapon and armour totals, normalised to 20% quality like the trade site does
    const double q20 = item.corrupted || item.mirrored ? 1.0 : (1 + std::max(20, item.quality) / 100.0) / (1 + item.quality / 100.0);
    const QString eq = u"equipment_filters"_s;
    if (item.isWeapon()) {
        const double pdps = item.phys * item.aps * q20, edps = (item.fire + item.cold + item.lightning) * item.aps;
        const double total = pdps + edps;
        if (total > 0) {
            const bool physical = pdps / total >= 0.67, elemental = edps / total >= 0.67;
            if (pdps > 0 && edps > 0) prop(eq, u"dps"_s, u"Total DPS"_s, total, !unique && !physical && !elemental);
            if (pdps > 0) prop(eq, u"pdps"_s, u"Physical DPS"_s, pdps, !unique && physical);
            if (edps > 0) prop(eq, u"edps"_s, u"Elemental DPS"_s, edps, !unique && elemental);
        }
        if (item.aps > 0) prop(eq, u"aps"_s, u"Attacks per second"_s, item.aps, false, true);
        if (item.crit > 0) prop(eq, u"crit"_s, u"Critical hit chance"_s, item.crit, false, true);
        if (item.spirit > 0) prop(eq, u"spirit"_s, u"Spirit"_s, item.spirit, !unique);
    }
    if (item.isArmour()) {
        const bool on = !unique && !normal;
        if (item.ar > 0) prop(eq, u"ar"_s, u"Armour"_s, item.ar * q20, on);
        if (item.ev > 0) prop(eq, u"ev"_s, u"Evasion"_s, item.ev * q20, on);
        if (item.es > 0) prop(eq, u"es"_s, u"Energy shield"_s, item.es * q20, on);
        if (item.ward > 0) prop(eq, u"ward"_s, u"Runic ward"_s, item.ward * q20, false);
        if (item.block > 0) prop(eq, u"block"_s, u"Block chance"_s, item.block, false);
    }

    // --- modifiers: merge identical stats
    struct Merged { Mod mod; bool used = false; QVector<int> tiers; QVector<Mod> from = {}; }; // from: if there are several
    QVector<Merged> mods, inTotals, elemental;    // the last: behind the elemental DPS
    const auto mark = [](Filter &f, const QVector<int> &tiers) {
        f.tiers << tiers;
        std::sort(f.tiers.begin(), f.tiers.end());
    };
    for (const Mod &m : item.mods) {
        // Jewel modifiers have a single tier, so naming it says nothing.
        const QVector<int> tiers = m.tier && !unique && !jewel ? QVector<int>{m.tier} : QVector<int>();
        // Local modifiers are part of a total above; show there what it is made of.
        if (!unique && !endgame && ((item.isWeapon() && localWeapon.contains(m.stat.ref)) || (item.isArmour() && localArmour.contains(m.stat.ref))))
            for (Filter &f : out) if (f.kind == Filter::Property && feeds(m.stat.ref, f.key)) mark(f, tiers);
        const bool inTotal = !unique && !endgame && ((item.isWeapon() && localWeapon.contains(m.stat.ref)) || (item.isArmour() && localArmour.contains(m.stat.ref)));
        const bool element = inTotal && item.isWeapon() && feeds(m.stat.ref, u"edps"_s);
        if (inTotal && !element && (!craftable || m.type == "implicit"_L1 || m.type == "rune"_L1 || m.type == "enchant"_L1)) continue;
        // Fractured/desecrated/crafted mods are searched as the plain modifier where one exists.
        Mod mod = m;
        QString type = mod.type;
        if ((type == "fractured"_L1 || type == "desecrated"_L1 || type == "crafted"_L1) && mod.stat.ids.contains(u"explicit"_s)) type = u"explicit"_s;
        if (!mod.stat.ids.contains(type)) type = mod.stat.ids.contains(u"sanctum"_s) ? u"sanctum"_s : u"explicit"_s;
        mod.type = type;
        if (element) { elemental << Merged{mod, false, tiers}; continue; }
        if (inTotal) { inTotals << Merged{mod, false, tiers}; continue; }
        auto same = std::find_if(mods.begin(), mods.end(), [&](const Merged &x) {
            return x.mod.stat.ref == mod.stat.ref && x.mod.type == type && x.mod.hasRoll && mod.hasRoll && !mod.stat.option && x.mod.matcher.negate == mod.matcher.negate; });
        if (same == mods.end()) { mods << Merged{mod, false, tiers}; continue; }
        same->tiers << tiers;
        if (same->from.isEmpty()) same->from << same->mod;
        same->from << mod;
        Mod &t = same->mod;
        t.value += mod.value; t.lo += mod.lo; t.hi += mod.hi;
        t.hasBounds = t.hasBounds || mod.hasBounds;
        t.tier = t.tier && mod.tier ? std::min(t.tier, mod.tier) : std::max(t.tier, mod.tier);
        const double v = mod.matcher.negate ? -t.value : t.value;
        t.text = mod.stat.ref.contains(u"# to #"_s) ? t.text : QString(mod.matcher.text).replace(u'#', (mod.text.startsWith(u'+') ? u"+"_s : QString()) + QString::number(v, 'g', 6));
    }

    const auto line = [&](const Merged &x) {
        const Mod &m = x.mod;
        Filter f;
        f.label = QString(m.text).replace(u'\n', u' ');
        f.ids = m.stat.ids.value(m.type);
        if (f.ids.isEmpty()) return f;
        if (m.type != "explicit"_L1) f.tag = m.type;
        // Tiers below the second are what one rolls over, not what one buys.
        f.craft = craftable && m.type == "explicit"_L1 && m.tier <= 2;
        mark(f, x.tiers);
        if (m.stat.option && m.matcher.value)
            for (QString &id : f.ids) if (!id.contains(u'|')) id += u'|' + QString::number(int(*m.matcher.value));
        if (m.hasRoll) {
            const double neg = m.matcher.negate ? -1 : 1;
            const double pct = m.hasBounds && ((m.stat.better > 0 && m.value >= m.hi) || (m.stat.better < 0 && m.value <= m.lo)) && unique ? 0 : range;
            // Uniques: tolerance is a share of the roll range. Others: of the value, but never below the tier.
            const double delta = unique ? (m.hi - m.lo) * pct / 100 : std::abs(m.value) * pct / 100;
            double bound = m.stat.better >= 0 ? std::max(m.value - delta, m.lo) : std::min(m.value + delta, m.hi);
            if (m.stat.better == 0) bound = m.value;
            const bool canonicalMin = m.stat.better >= 0;
            f.hasValue = true;
            f.decimal = m.decimal;
            f.value = m.value * neg;
            f.isMin = canonicalMin == (neg > 0);
            f.bound = roundTo(bound * neg, m.decimal, !f.isMin);
            f.sign = neg * (m.stat.inverted ? -1 : 1);
            if (m.hasBounds && m.hi > m.lo && m.stat.better)
                f.goodness = m.stat.better > 0 ? (m.value - m.lo) / (m.hi - m.lo) : (m.hi - m.value) / (m.hi - m.lo);
        }
        return f;
    };

    // One by one, where the item has the same modifier twice, such as a prefix and a suffix.
    const auto partsOf = [&](const Merged &x) {
        QVector<Filter> parts;
        for (const Mod &m : x.from.isEmpty() ? QVector<Mod>{x.mod} : x.from) {
            Filter p = line(x.from.isEmpty() ? x : Merged{m, false, m.tier && !unique && !jewel ? QVector<int>{m.tier} : QVector<int>()});
            p.part = true;
            if (!p.ids.isEmpty()) parts << p;
        }
        return parts;
    };

    // The trade site has no DPS of a single element, but it does know the modifiers.
    for (qsizetype i = 0; i < out.size(); ++i) {
        if (out[i].key != "edps"_L1) continue;
        QVector<Filter> parts;
        for (const Merged &x : std::as_const(elemental)) parts << partsOf(x);
        out[i].parts = int(parts.size());
        for (const Filter &p : std::as_const(parts)) out.insert(++i, p);
    }

    // --- pseudo totals
    if (!unique && !endgame && item.category != "Sanctum Relic"_L1 && item.category != "Jewel"_L1 && item.category != "Charm"_L1 && item.category != "Flask"_L1) {
        for (const PseudoRule &rule : pseudoRules()) {
            double value = 0;
            bool any = false, required = rule.required.isEmpty(), onlyImplicit = true;
            QVector<Merged *> sources;
            for (Merged &m : mods)
                for (const auto &[ref, mult] : rule.refs)
                    if (m.mod.stat.ref == ref && m.mod.hasRoll) {
                        value += m.mod.value * mult;
                        any = true;
                        required = required || ref == rule.required;
                        onlyImplicit = onlyImplicit && m.mod.type == "implicit"_L1;
                        sources << &m;
                    }
            if (!any || !required || value <= 0) continue;
            Filter f;
            for (Merged *m : sources) { m->used = true; mark(f, m->tiers); }
            f.label = QString::fromLatin1(rule.label).replace(u'#', QString::number(std::round(value)));
            f.ids = {QString::fromLatin1(rule.id)};
            f.hasValue = true;
            f.value = std::round(value);
            f.bound = QByteArray(rule.id).endsWith("movement_speed") ? f.value : roundTo(value * (1 - range / 100), false, false);
            f.enabled = rule.enabled && !onlyImplicit;
            // The modifiers behind the total. Even a single one is a different search: a total also finds other elements.
            QVector<Filter> parts;
            for (const Merged *m : sources) parts << partsOf(*m);
            f.parts = int(parts.size());
            out << f << parts;
        }
    }

    // --- everything else, one line per modifier
    int autoMods = item.isWeapon() || item.isArmour() ? 2 : 3;
    for (const Merged &x : mods) {
        if (x.used) continue;
        const Mod &m = x.mod;
        Filter f = line(x);
        if (f.ids.isEmpty()) continue;
        if (unique) {
            f.enabled = false;
        } else if (item.category == "Map"_L1) {
            f.enabled = false;
        } else {
            // Ticking everything finds nothing. Pick what usually carries the price, and few of it.
            const bool key = m.stat.ref.contains("to Level of all"_L1);
            f.enabled = m.type == "explicit"_L1 && (key || (m.tier > 0 && m.tier <= 2 && autoMods > 0 && !isFiller(m.stat.ref)));
            if (f.enabled && !key) --autoMods;
        }
        // The lines of uniques are sorted below, and their modifiers don't come twice.
        const QVector<Filter> parts = unique || x.from.isEmpty() ? QVector<Filter>() : partsOf(x);
        f.parts = int(parts.size());
        if (f.parts) f.craft = false;             // "Search base" picks the good ones among them
        out << f << parts;
    }

    for (const Merged &x : std::as_const(inTotals)) {
        Filter f = line(x);
        f.craftOnly = true;
        if (!f.ids.isEmpty()) out << f;
    }

    auto stats = [&] { QVector<Filter *> v; for (Filter &f : out) if (f.kind == Filter::StatFilter) v << &f; return v; };
    auto anyOn = [&] { return std::any_of(out.begin(), out.end(), [](const Filter &f) { return f.enabled && f.kind != Filter::Toggle; }); };
    if (unique) {
        // Rolled mods first; fixed ones stay available because some uniques come in variants.
        std::stable_sort(out.begin(), out.end(), [](const Filter &a, const Filter &b) {
            auto rank = [](const Filter &f) { return f.kind != Filter::StatFilter ? 0 : f.goodness >= 0 ? 1 : 2; };
            return rank(a) < rank(b); });
        QVector<Filter *> rolled;
        for (Filter *f : stats()) if (f->goodness >= 0) rolled << f;
        if (rolled.size() <= 3) for (Filter *f : rolled) f->enabled = true;
    } else if (!normal && item.category != "Map"_L1 && !anyOn()) {
        // Nothing stood out: search for the item's explicit mods instead of "any ring".
        int left = 3;
        for (Filter *f : stats()) if (left && !f->part && !f->craftOnly && !isFiller(f->label) && f->tag != "implicit"_L1 && f->tag != "rune"_L1 && f->tag != "skill"_L1) { f->enabled = true; --left; }
    }

    // --- jewels: there is hardly ever one with the same modifiers, so look for those that share all but one
    if (jewel && !unique) {
        int mods = 0;
        for (Filter *f : stats()) if ((f->enabled = f->tag.isEmpty() && !f->part)) ++mods;
        if (mods >= 3) prop({}, u"match"_s, u"Mods in common"_s, mods - 1, true, false, true);
    }

    // --- tablets: a used one is worth less, whatever else is on it. Last, so that it doesn't count as one of the picks above.
    if (item.category == "TowerAugment"_L1)
        for (Filter *f : stats())
            if (f->hasValue && (f->label.contains("uses remaining"_L1) || f->label.contains("use remaining"_L1))) { f->enabled = true; f->bound = f->value; }

    // --- item state
    if (item.ilvl && !unique && item.category != "Map"_L1 && item.category != "Sanctum Relic"_L1 && item.category != "TowerAugment"_L1) {
        const int useful = std::min(item.ilvl, 82);
        prop(u"type_filters"_s, u"ilvl"_s, u"Item level"_s, item.ilvl, normal && item.ilvl >= 75, false, true);
        out.last().bound = useful;
    }
    // Room for more modifiers, as long as they can still be added.
    if ((magic || item.rarity == "Rare"_L1) && !item.unidentified && !item.corrupted && !item.mirrored && !item.sanctified && (jewel || item.isWeapon() || item.tradeCategory.startsWith("armour"_L1) || item.tradeCategory.startsWith("accessory"_L1)))
        if (const auto [empty, most] = emptyModifiers(item); empty > 0) {
            prop({}, u"empty"_s, u"Empty modifiers"_s, empty, false, false, true);
            out.last().most = most;
            out.last().craft = craftable;
        }
    if (item.sockets) prop(eq, u"rune_sockets"_s, u"Sockets"_s, item.sockets, item.sockets > normalSockets(item.tradeCategory), false, true);
    if (item.quality > 20) prop(u"type_filters"_s, u"quality"_s, u"Quality"_s, item.quality, normal || magic, false, true);
    if (item.corrupted) toggle(u"corrupted"_s, u"Corrupted"_s, false);
    if (item.mirrored) toggle(u"mirrored"_s, u"Mirrored"_s, true);
    if (item.sanctified) toggle(u"sanctified"_s, u"Sanctified"_s, true);
    return spec;
}

QJsonObject SearchSpec::toJson() const
{
    QMap<QString, QJsonObject> groups;
    auto option = [&](const QString &g, const QString &k, const QString &v) { groups[g][k] = QJsonObject{{"option"_L1, v}}; };
    QJsonArray andFilters, statGroups;
    QJsonObject query;
    const bool unique = item.rarity == "Unique"_L1;
    bool useBase = unique || item.tradeCategory.isEmpty(), wantCorrupted = false, craft = false;
    int ticked = 0, match = 0;
    // The site adds up what an item has of the same modifier. Two that are ticked one by one are a search for their sum.
    QVector<Filter> wanted;
    for (const Filter &f : filters) {
        if (f.part && f.enabled && f.hasValue) {
            const auto same = std::find_if(wanted.begin(), wanted.end(), [&](const Filter &x) { return x.part && x.enabled && x.hasValue && x.ids == f.ids && x.isMin == f.isMin && x.sign == f.sign; });
            if (same != wanted.end()) { same->bound += f.bound; continue; }
        }
        wanted << f;
    }
    for (const Filter &f : std::as_const(wanted)) {
        if (f.kind == Filter::StatFilter && f.enabled) ++ticked;
        if (f.key == "match"_L1 && f.enabled) match = int(f.bound);
    }
    const bool some = match > 0 && match < ticked;    // any `match` of the ticked modifiers
    QJsonArray any;

    for (const Filter &f : std::as_const(wanted)) {
        if (f.kind == Filter::Toggle) {
            if (!f.enabled) continue;
            if (f.key == "base"_L1) useBase = true;
            else if (f.key == "craft"_L1) craft = true;
            else if (f.key == "corrupted"_L1) wantCorrupted = true;
            else if (f.key == "unidentified"_L1) option(u"misc_filters"_s, u"identified"_s, u"false"_s);
            else if (f.key == "mirrored"_L1) option(u"misc_filters"_s, u"mirrored"_s, u"true"_s);
            else if (f.key == "sanctified"_L1) option(u"misc_filters"_s, u"sanctified"_s, u"true"_s);
            continue;
        }
        if (!f.enabled) continue;
        if (!withCorruption.isEmpty() && f.kind == Filter::StatFilter && f.ids.value(0).startsWith("enchant."_L1)) continue; // its own corruption
        if (f.kind == Filter::Property) {
            if (f.key == "match"_L1) continue;
            if (f.key == "empty"_L1) { andFilters << QJsonObject{{"id"_L1, u"pseudo.pseudo_number_of_empty_affix_mods"_s}, {"value"_L1, QJsonObject{{"min"_L1, f.bound}}}}; continue; }
            QJsonObject v{{"min"_L1, f.bound}};
            if (f.boundMax > 0) v["max"_L1] = f.boundMax;
            groups[f.group][f.key] = v;
            continue;
        }
        QJsonObject value;
        if (f.hasValue) value[f.isMin == (f.sign > 0) ? "min"_L1 : "max"_L1] = f.bound * f.sign;
        QJsonArray list;
        for (const QString &id : f.ids) {
            QJsonObject o{{"id"_L1, id}};
            if (!value.isEmpty()) o["value"_L1] = value;
            list << o;
        }
        if (some) for (const auto &x : std::as_const(list)) any << x;
        else if (list.size() == 1) andFilters << list[0];
        else statGroups << QJsonObject{{"type"_L1, "count"_L1}, {"value"_L1, QJsonObject{{"min"_L1, 1}}}, {"filters"_L1, list}};
    }

    if (unique && !item.name.isEmpty()) query["name"_L1] = item.name;
    if (useBase) query["type"_L1] = item.base;
    else if (!item.tradeCategory.isEmpty()) option(u"type_filters"_s, u"category"_s, item.tradeCategory);
    if (!item.tradeCategory.isEmpty() && item.rarity != "Currency"_L1 && !(brief && unique))
        option(u"type_filters"_s, u"rarity"_s, unique ? u"unique"_s : item.rarity == "Normal"_L1 ? u"normal"_s
                                                : craft || (item.category == "Jewel"_L1 && item.rarity == "Magic"_L1) ? u"magic"_s : u"nonunique"_s);
    if (!item.tradeCategory.isEmpty() || item.isGem()) {
        // A clean item is not worth what a corrupted one is; the reverse is a fair comparison.
        if (corrupted) option(u"misc_filters"_s, u"corrupted"_s, *corrupted ? u"true"_s : u"false"_s);
        else if (!item.corrupted) option(u"misc_filters"_s, u"corrupted"_s, u"false"_s);
        else if (wantCorrupted) option(u"misc_filters"_s, u"corrupted"_s, u"true"_s);
    }
    if (!item.tradeCategory.isEmpty() && !unique && !item.mirrored) option(u"misc_filters"_s, u"mirrored"_s, u"false"_s);
    if (!brief) option(u"trade_filters"_s, u"collapse"_s, u"true"_s);
    if (craft && !item.fractured) option(u"misc_filters"_s, u"fractured_item"_s, u"false"_s);
    if (minSockets) groups[u"equipment_filters"_s][u"rune_sockets"_s] = QJsonObject{{"min"_L1, minSockets}};
    if (!withCorruption.isEmpty()) {
        QJsonArray list;
        for (const QString &id : withCorruption) list << QJsonObject{{"id"_L1, id}};
        statGroups << QJsonObject{{"type"_L1, "count"_L1}, {"value"_L1, QJsonObject{{"min"_L1, 1}}}, {"filters"_L1, list}};
    }

    if (some) statGroups << QJsonObject{{"type"_L1, "count"_L1}, {"value"_L1, QJsonObject{{"min"_L1, match}}}, {"filters"_L1, any}};
    statGroups.prepend(QJsonObject{{"type"_L1, "and"_L1}, {"filters"_L1, andFilters}});
    QJsonObject jsonFilters;
    for (auto it = groups.begin(); it != groups.end(); ++it) jsonFilters[it.key()] = QJsonObject{{"filters"_L1, it.value()}};
    query["status"_L1] = QJsonObject{{"option"_L1, listing}};
    query["stats"_L1] = statGroups;
    query["filters"_L1] = jsonFilters;
    return {{"query"_L1, query}, {"sort"_L1, QJsonObject{{"price"_L1, "asc"_L1}}}};
}

QVector<ModPair> jewelPairs(const SearchSpec &spec)
{
    if (spec.item.category != "Jewel"_L1 || spec.item.rarity == "Unique"_L1) return {};
    QVector<int> rows;
    for (int i = 0; i < spec.filters.size(); ++i)
        if (const Filter &f = spec.filters[i]; f.kind == Filter::StatFilter && f.tag.isEmpty() && !f.part && rows.size() < 5) rows << i;
    if (rows.size() < 3) return {};
    // "15% increased Attack Speed" -> "Attack Speed"
    auto name = [](QString s) {
        static const QRegularExpression numbers(u"[+-]?\\d+(\\.\\d+)?%?\\s*"_s), lead(u"^(increased|to|of)\\s+"_s);
        s = s.remove(numbers).remove(lead).simplified();
        if (!s.isEmpty()) s[0] = s[0].toUpper();
        return s;
    };
    QVector<ModPair> out;
    for (int a = 0; a < rows.size(); ++a)
        for (int b = a + 1; b < rows.size(); ++b) {
            SearchSpec s = spec;
            for (Filter &f : s.filters) f.enabled = false;
            for (const int row : {rows[a], rows[b]}) { s.filters[row].enabled = true; s.filters[row].hasValue = false; }
            QStringList ids{s.filters[rows[a]].ids.join(u','), s.filters[rows[b]].ids.join(u',')};
            ids.sort();
            const QString kind = spec.item.rarity == "Magic"_L1 ? u"magic"_s : u"rare"_s;
            out << ModPair{rows[a], rows[b], name(spec.filters[rows[a]].label) + u" + "_s + name(spec.filters[rows[b]].label),
                           u"pair|"_s + kind + (spec.item.corrupted ? u"|corrupted|"_s : u"|"_s) + (spec.item.mirrored ? u"mirrored|"_s : QString()) + spec.listing + u'|' + ids.join(u'+'), s.toJson()};
        }
    return out;
}
