#!/usr/bin/env python3
"""Builds data/tiers.json: the value range of every modifier tier, per item class (T1 is the best).

    curl -O https://repoe-fork.github.io/poe2/mods.min.json -O https://repoe-fork.github.io/poe2/mods_by_base.min.json
    python3 tools/mod-tiers.py mods.min.json mods_by_base.min.json data/tiers.json data/corruptions.json

The second file lists what a Vaal Orb can add to each item class.

Layout: { class: { "# to maximum Life": [[tier, [low, high], ...], ...] } }. Tier 0 marks one line of a two-line
modifier: the value alone can't tell it from a plain one, so it only serves to spot ambiguity.
"""
import collections, json, re, sys

RANGE = re.compile(r"\((-?[\d.]+)-(-?[\d.]+)\)|(?<![\d)])([+-]?\d+(?:\.\d+)?)")

def split(text):
    ranges = []
    def sub(m):
        lo, hi = (float(m[1]), float(m[2])) if m[1] else (float(m[3]),) * 2
        ranges.append(sorted((lo, hi)))
        return "#"
    text = re.sub(r"\[(?:[^\]|]*\|)?([^\]|]*)\]", r"\1", text)          # [EnergyShield|Energy Shield]
    return RANGE.sub(sub, text).replace("+#", "#"), ranges

def num(v): return int(v) if v == int(v) else v

def main(mods, by_base, out, corruptions):
    mods, by_base = json.load(open(mods)), json.load(open(by_base))
    result, added = {}, {}
    for cls, groups in by_base.items():
        families = collections.defaultdict(dict)
        for tags, g in groups.items():
            if "demigods" in tags: continue
            for ids in g["mods"].get("corrupted", {}).values():
                for i in ids:
                    text = re.sub(r"\[(?:[^\]|]*\|)?([^\]|]*)\]", r"\1", mods[i].get("text") or "")
                    if text and "\n" not in text: added.setdefault(cls, set()).add(text)
            for kind in ("prefix", "suffix"):
                for family, ids in g["mods"].get(kind, {}).items():
                    for i, level in ids.items():
                        text = mods[i].get("text")
                        if not text: continue
                        lines = [split(l) for l in text.split("\n")]
                        families[kind, family, tuple(t for t, _ in lines)][i] = (level, [r for _, r in lines])
        table = collections.defaultdict(list)
        for (_, _, texts), entries in families.items():
            for tier, (level, ranges) in enumerate(sorted(entries.values(), key=lambda e: (-e[0], [[-r[1] for r in l] for l in e[1]])), 1):
                for text, r in zip(texts, ranges):
                    row = [tier if len(texts) == 1 else 0] + [[num(a), num(b)] for a, b in r]
                    if r and row not in table[text]: table[text].append(row)
        if table: result[cls] = dict(sorted(table.items()))
    json.dump(result, open(out, "w"), separators=(",", ":"), sort_keys=True)
    json.dump({c: sorted(t) for c, t in added.items()}, open(corruptions, "w"), separators=(",", ":"), sort_keys=True)
    print(len(result), "classes,", sum(map(len, result.values())), "texts")

if __name__ == "__main__": main(*sys.argv[1:5])
