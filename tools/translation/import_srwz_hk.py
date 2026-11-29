#!/usr/bin/env python3
"""Take Super Robot Wars Z's Hong Kong tables into zh-Hant-HK (src/srw64_native/zh_hant_hk.py).

Super Robot Wars Z (our Chinese translation of it, the srwz-zh repository) settled its
Taiwan and Hong Kong text with the user in 2026-11. This copies, from one commit of it
(its files as committed, not the working tree's), with that commit and the file hashes:

  regional.json  its Hong Kong words (config/zh-hant/regional-terms.json, the "hk" of each
                 rule) and Hong Kong characters (config/zh-hant/hk-characters.json); our own
                 rules (group srw64) stay
  names.json     one row per Japanese name of content/translation/zh-Hant/names.json:
                   srwz     Super Robot Wars Z's Hong Kong name (config/zh-hant/regional-names.json)
                   derived  our Taiwan name with the Hong Kong names and works in it
                            (アムロ in アムロ・レイ, ガンダム in Zガンダム), in Hong Kong characters
                   tw       our Taiwan name in Hong Kong characters, nothing found
                 Rows researched or decided since (any other basis) are kept as they are.

Without --write it only reports what an import would change, in four kinds:

  unchanged  the same Hong Kong name (a row looked into keeps its checked, alt and note)
  derived    a srwz/derived/tw row nobody looked into takes a new name: written as is
  review     a row looked into (checked, alt or note) would take a new name: written with the
             old name and what was found under "review", and without "checked", so nobody
             takes the new name for one already checked; look again, then set checked and
             drop review
  conflict   Super Robot Wars Z names a kept row (researched or decided) differently, or one
             of our srw64 rules is for the same word as one of its rules: ours stays

and refuses to write when a kept row would be lost (its Japanese is no longer a Taiwan name).

    PYTHONPATH=src:tools .venv/bin/python tools/translation/import_srwz_hk.py --srwz PATH/TO/srwz-zh
    PYTHONPATH=src:tools .venv/bin/python tools/translation/import_srwz_hk.py --srwz PATH/TO/srwz-zh --write
"""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
from dataclasses import dataclass, field
from datetime import date
from pathlib import Path

from srw64_native.zh_hant import HELD, HOLD, NAME_SECTIONS, SYSTEM_SECTIONS, TERMS, Converter, characters
from srw64_native.zh_hant_hk import NAMES, REGIONAL, fires

ROOT = Path(__file__).resolve().parents[2]
FILES = ("config/zh-hant/regional-terms.json", "config/zh-hant/hk-characters.json", "config/zh-hant/regional-names.json")
TAIWAN = "content/translation/zh-Hant/names.json"
OURS = {"srwz", "derived", "tw"}
# What a row looked into carries; a new name moves them under "review".
LOOKED = ("checked", "alt", "note")
KINDS = ("unchanged", "derived", "review", "conflict")
# A recomputed row's keys, in the order the file has them.
ORDER = ("ja", "zh_hant", "group", "spellings", *LOOKED, "zh_hant_hk", "basis", "source", "review")


def dump(document) -> str:
    return json.dumps(document, ensure_ascii=False, indent=1) + "\n"


def git(repo: Path, *args: str, text: bool = True):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=text).stdout


@dataclass
class Upstream:
    """The three tables of one srwz-zh commit, read from the commit itself."""
    commit: str
    files: dict[str, bytes]
    commit_date: str = ""
    worktree_differs: list[str] = field(default_factory=list)

    @classmethod
    def read(cls, repo: Path, rev: str = "HEAD") -> "Upstream":
        commit = git(repo, "rev-parse", "--verify", rev + "^{commit}").strip()
        files = {name: git(repo, "show", f"{commit}:{name}", text=False) for name in FILES}
        differs = [name for name in FILES if not (repo / name).is_file() or (repo / name).read_bytes() != files[name]]
        return cls(commit, files, git(repo, "show", "-s", "--format=%cI", commit).strip(), differs)

    def json(self, name: str):
        return json.loads(self.files[name].decode("utf-8"))

    def source(self, today: str | None = None) -> dict:
        source = {"repository": "Super-Robot-Wars-Z/srwz-zh", "commit": self.commit}
        if self.commit_date:
            source["commit_date"] = self.commit_date
        source["date"] = today or date.today().isoformat()
        source["files"] = {name: hashlib.sha256(self.files[name]).hexdigest() for name in FILES}
        return source


def rule_key(rule: dict) -> tuple:
    return rule.get("group"), rule["sc"], tuple(rule.get("jp", ())), tuple(rule.get("jp_not", ()))


def regional(upstream: Upstream, source: dict, previous: dict) -> tuple[dict, dict]:
    """The new regional.json, and what changes in it."""
    terms, chars = upstream.json(FILES[0]), upstream.json(FILES[1])
    rules = []
    for rule in terms["rules"]:
        row = {"group": rule["group"], "sc": rule["sc"], "tw": rule["tw"], "hk": rule["hk"]}
        for key in ("jp", "jp_not", "note"):
            if key in rule:
                row[key] = rule[key]
        rules.append(row)
    # Ours (group srw64): words Super Robot Wars Z's text never had (界面 介面, 手柄 手掣).
    own = [rule for rule in previous.get("terms", []) if rule.get("group") == "srw64"]
    theirs = {(rule["sc"], tuple(rule.get("jp", ()))): rule for rule in rules}
    old = {rule_key(rule): rule for rule in previous.get("terms", []) if rule.get("group") != "srw64"}
    new = {rule_key(rule): rule for rule in rules}
    old_chars, new_chars = previous.get("characters", {}), chars["map"]
    changes = {
        "rules_added": [new[k] for k in new if k not in old],
        "rules_removed": [old[k] for k in old if k not in new],
        "rules_changed": [{"was": old[k], "now": new[k]} for k in new if k in old and old[k] != new[k]],
        "characters_changed": {c: [old_chars.get(c), new_chars.get(c)] for c in sorted(set(old_chars) | set(new_chars))
                               if old_chars.get(c) != new_chars.get(c)},
        "conflicts": [{"ours": rule, "theirs": theirs[(rule["sc"], tuple(rule.get("jp", ())))]} for rule in own
                      if (rule["sc"], tuple(rule.get("jp", ()))) in theirs
                      and theirs[(rule["sc"], tuple(rule.get("jp", ())))]["hk"] != rule["hk"]],
    }
    document = {"schema": "srw64.zh-hant-hk-regional.v1",
                "about": "Hong Kong words and characters for zh-Hant-HK (src/srw64_native/zh_hant_hk.py), from Super Robot Wars Z "
                         "(tools/translation/import_srwz_hk.py). terms: a mainland word (sc) becomes hk where the record's Japanese has "
                         "one of jp and none of jp_not; tw is Taiwan's, for reference. Group srw64 rules are ours, kept on import. characters: Taiwan form -> Hong Kong form.",
                "source": source, "sources": terms.get("sources", {}), "terms": rules + own,
                "characters": new_chars, "left_out": chars.get("left_out", {})}
    return document, changes


def names(root: Path, upstream: Upstream, source: dict, table: dict, previous: dict) -> tuple[dict, dict]:
    """The new names.json, and each row's kind (KINDS) with what changes."""
    taiwan = json.loads((root / TAIWAN).read_text())
    sections = json.loads((root / TERMS).read_text())["sections"]
    hans_of: dict[str, str] = {}
    for section in NAME_SECTIONS + SYSTEM_SECTIONS:
        for ja, hans in sections.get(section, {}).items():
            hans_of.setdefault(ja.strip(), hans.strip())
    by_ja = {ja: row for row in upstream.json(FILES[2])["names"] for ja in row["ja"]}
    hk_map = str.maketrans(table["characters"])
    # A Taiwan name is Traditional already: only its characters change for Hong Kong. Running
    # s2tw over it again would read a transliteration's 里 as the simplified 裡 (奇里 奇裏).
    hk_chars = lambda text: text.translate(hk_map)
    # A name without a Taiwan name is the one Taiwan's converter writes (phrases.json included).
    converter = Converter(root)
    tw_of = {row["ja"]: row["zh_hant"] or converter.names.get(row["ja"]) or characters(hans_of.get(row["ja"], ""))
             for row in taiwan["entries"]}
    found = {ja: by_ja[ja]["hk"]["to"] for ja in tw_of if ja in by_ja}
    # Rows researched or decided since stand as they are, and name the rows built on them too.
    found.update({ja: row["zh_hant_hk"] for ja, row in previous.items() if row.get("basis") not in OURS and ja in tw_of})
    # The Hong Kong names inside a longer Taiwan name, longest first.
    parts = sorted(((ja, tw_of[ja], hk) for ja, hk in found.items() if len(ja) > 1 and tw_of[ja] and tw_of[ja] != hk),
                   key=lambda r: (-len(r[1]), r[1]))
    people = {ja.strip() for section in ("pilots", "pilot_full_names", "character_list", "default_names")
              for ja in sections.get(section, {})}
    rules = sorted(table["terms"], key=lambda r: (-len(r["sc"]), r["sc"], not r.get("jp")))
    entries, report = [], {kind: [] for kind in KINDS}
    report["new"], report["lost"] = [], []
    for row in taiwan["entries"]:
        ja, tw = row["ja"], tw_of[row["ja"]]
        keep = previous.get(ja)
        if keep and keep.get("basis") not in OURS:
            entries.append(keep)
            theirs = by_ja.get(ja, {}).get("hk", {}).get("to")
            if theirs and theirs != keep["zh_hant_hk"]:
                report["conflict"].append({"ja": ja, "ours": keep["zh_hant_hk"], "basis": keep["basis"],
                                           "theirs": theirs, "source": by_ja[ja]["id"]})
            else:
                report["unchanged"].append({"ja": ja, "zh_hant_hk": keep["zh_hant_hk"], "basis": keep["basis"]})
            continue
        out = {"ja": ja, "zh_hant": tw, "group": row.get("group")}
        if row.get("spellings"):
            out["spellings"] = row["spellings"]
        if ja in found:
            out.update(zh_hant_hk=found[ja], basis="srwz", source=by_ja[ja]["id"])
        else:
            held: list[str] = []
            text, hans = tw, hans_of.get(ja, "")
            for part_ja, part_tw, hk in parts:
                # A person's name only as a whole part of a full name (アムロ in アムロ・レイ, not
                # アラン in バイアラン); a robot's name (ガンダム in Zガンダム) anywhere.
                whole = part_ja in ja.split("・") or (len(part_ja) >= 4 and part_ja in ja and part_ja not in people)
                if whole and part_tw in text:
                    held.append(hk)
                    text = text.replace(part_tw, chr(HOLD + len(held) - 1))
            # The rules apply as the converter applies them (zh_hant_hk.fires): one of their jp
            # words in the name's Japanese, none of their jp_not words.
            for rule in rules:
                if rule.get("tw") and rule["sc"] in hans and rule["tw"] in text and rule["tw"] != rule["hk"] and fires(rule, ja):
                    held.append(rule["hk"])
                    text = text.replace(rule["tw"], chr(HOLD + len(held) - 1))
            # Taiwan writes 砲 for the mainland's 炮 (names.json words); Hong Kong keeps 炮.
            if "炮" in hans:
                text = text.replace("砲", "炮")
            hk = HELD.sub(lambda m: held[ord(m.group()) - HOLD], hk_chars(text))
            changed = held or hk != hk_chars(tw)
            out.update(zh_hant_hk=hk, basis="derived" if changed else "tw")
        entries.append(out)
        if not keep:
            report["new"].append({"ja": ja, "zh_hant_hk": out["zh_hant_hk"], "basis": out["basis"]})
            continue
        review = keep.get("review")
        if out["zh_hant_hk"] == keep["zh_hant_hk"]:
            # The same name: what was found about it still holds (a pending review too).
            for key in LOOKED + ("review",):
                if key in keep:
                    out[key] = keep[key]
            report["unchanged"].append({"ja": ja, "zh_hant_hk": out["zh_hant_hk"], "basis": out["basis"]})
        elif review and out["zh_hant_hk"] == review["was"]:
            # Back to the name that was checked: its findings hold again.
            out.update({key: review[key] for key in LOOKED if key in review})
            report["unchanged"].append({"ja": ja, "zh_hant_hk": out["zh_hant_hk"], "basis": out["basis"], "restored": True})
        elif review or any(key in keep for key in LOOKED):
            # A new name for a row looked into: the old name and its findings wait for a look.
            out["review"] = review or {"was": keep["zh_hant_hk"], "was_basis": keep["basis"],
                                       **{key: keep[key] for key in LOOKED if key in keep}}
            report["review"].append({"ja": ja, "was": out["review"]["was"], "now": out["zh_hant_hk"], "basis": out["basis"],
                                     "checked": out["review"].get("checked")})
        else:
            report["derived"].append({"ja": ja, "was": keep["zh_hant_hk"], "now": out["zh_hant_hk"], "basis": out["basis"]})
        entries[-1] = {key: out[key] for key in ORDER if key in out}
    taiwan_ja = {row["ja"] for row in taiwan["entries"]}
    report["lost"] = [{"ja": ja, "zh_hant_hk": row["zh_hant_hk"], "basis": row["basis"]}
                      for ja, row in previous.items() if ja not in taiwan_ja and (row.get("basis") not in OURS or row.get("checked"))]
    document = {"schema": "srw64.zh-hant-hk-names.v1",
                "about": "Hong Kong names for zh-Hant-HK (src/srw64_native/zh_hant_hk.py), one row per Japanese name of "
                         "content/translation/zh-Hant/names.json; zh_hant is the Taiwan name for reference. basis: srwz = "
                         "Super Robot Wars Z's Hong Kong name (source = its row id); derived = the Taiwan name with the Hong Kong "
                         "names and works in it; tw = the Taiwan name in Hong Kong characters (nothing found yet); hk_dub, "
                         "hk_release, hk_common, official_tc = researched (source = where); decided = the user's choice. "
                         "checked: the date a srwz/derived/tw row was looked into and kept. review: an import gave a row looked "
                         "into a new name; was is the name looked into, with its checked, alt and note of then; look again, then "
                         "set checked and drop review. tools/translation/import_srwz_hk.py rewrites srwz, derived and tw rows and "
                         "keeps the others.",
                "source": source, "entries": entries}
    return document, report


def plan(root: Path, upstream: Upstream, today: str | None = None) -> dict:
    """Everything an import would write and report, nothing written."""
    source = upstream.source(today)
    kept = root / REGIONAL
    old_regional = json.loads(kept.read_text()) if kept.exists() else {}
    table, rules = regional(upstream, source, old_regional)
    path = root / NAMES
    old_names = json.loads(path.read_text()) if path.exists() else {}
    previous = {row["ja"]: row for row in old_names.get("entries", [])}
    document, report = names(root, upstream, source, table, previous)
    return {"source": source, "was": old_names.get("source"), "regional": table, "names": document,
            "rules": rules, "report": report, "worktree_differs": upstream.worktree_differs}


def summary(result: dict, limit: int = 40) -> str:
    report, rules, was, now = result["report"], result["rules"], result["was"] or {}, result["source"]
    lines = [f"srwz-zh {was.get('commit', '(none)')[:12]} -> {now['commit'][:12]} ({now.get('commit_date', '')})"]
    for name, digest in now["files"].items():
        if (was.get("files") or {}).get(name) != digest:
            lines.append(f"  changed file: {name}")
    if result["worktree_differs"]:
        lines.append("  note: srwz-zh's working tree differs from the commit in " + ", ".join(result["worktree_differs"])
                     + " (the commit's files are what is read)")
    lines.append("names: " + ", ".join(f"{kind} {len(report[kind])}" for kind in KINDS + ("new", "lost")))
    for kind, title in (("review", "review (looked into, would take a new name)"), ("conflict", "conflict (kept, srwz differs)"),
                        ("derived", "derived (new name, never looked into)"), ("new", "new"), ("lost", "lost (kept row would go)")):
        rows = report[kind]
        if not rows:
            continue
        lines.append(f"{title}:")
        for row in rows[:limit]:
            if kind == "conflict":
                lines.append(f"  {row['ja']}: ours {row['ours']} ({row['basis']}), srwz {row['theirs']} ({row['source']})")
            elif "was" in row:
                lines.append(f"  {row['ja']}: {row['was']} -> {row['now']} ({row['basis']})"
                             + (f", checked {row['checked']}" if row.get("checked") else ""))
            else:
                lines.append(f"  {row['ja']}: {row['zh_hant_hk']} ({row['basis']})")
        if len(rows) > limit:
            lines.append(f"  ... {len(rows) - limit} more (--report FILE has all)")
    counts = {key: len(value) for key, value in rules.items()}
    lines.append("regional: " + ", ".join(f"{key.replace('_', ' ')} {n}" for key, n in counts.items()))
    for row in rules["rules_changed"][:limit]:
        lines.append(f"  rule {row['was']['sc']}: {row['was']['hk']} -> {row['now']['hk']}")
    for row in rules["rules_added"][:limit]:
        lines.append(f"  + rule {row['sc']} {row['hk']}")
    for row in rules["rules_removed"][:limit]:
        lines.append(f"  - rule {row['sc']} {row['hk']}")
    for row in rules["conflicts"]:
        lines.append(f"  srw64 rule {row['ours']['sc']} {row['ours']['hk']} kept, srwz has {row['theirs']['hk']}")
    for char, (old, new) in list(rules["characters_changed"].items())[:limit]:
        lines.append(f"  character {char}: {old} -> {new}")
    return "\n".join(lines)


def write(root: Path, result: dict) -> None:
    path = root / NAMES
    path.parent.mkdir(parents=True, exist_ok=True)
    (root / REGIONAL).write_text(dump(result["regional"]), encoding="utf-8")
    path.write_text(dump(result["names"]), encoding="utf-8")


def main(argv: list[str] | None = None, root: Path = ROOT) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--srwz", type=Path, required=True, help="a checkout of the srwz-zh repository")
    parser.add_argument("--rev", default="HEAD", help="the srwz-zh commit to read (default HEAD; its committed files)")
    parser.add_argument("--write", action="store_true", help="write regional.json and names.json (default: only report)")
    parser.add_argument("--report", type=Path, help="write the whole report as JSON to this file")
    parser.add_argument("--allow-lost", action="store_true", help="write even if a kept row would be lost")
    args = parser.parse_args(argv)
    result = plan(root, Upstream.read(args.srwz, args.rev))
    print(summary(result))
    if args.report:
        args.report.write_text(dump({key: result[key] for key in ("source", "was", "report", "rules", "worktree_differs")}),
                               encoding="utf-8")
    if not args.write:
        print("preview only: nothing written (--write to import)")
        return 0
    if result["report"]["lost"] and not args.allow_lost:
        print("not written: kept rows would be lost (see lost above; --allow-lost to write anyway)", file=sys.stderr)
        return 1
    write(root, result)
    print("written: " + REGIONAL + ", " + NAMES + "; then run tools/translation/make_zh_hant.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
