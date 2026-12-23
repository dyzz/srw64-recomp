#!/usr/bin/env python3
"""Export the stages for the website's stage pages (web/src/pages/[lang]/library/stage): the
map, who stands where, and when each wave of units arrives.

    .venv/bin/python web/scripts/export_stages.py [scene ...] [--assets assets]

Reads the parsed original data (assets/original-data), the site's own exports
(web/public/gen/editor.json, web/src/data/data-mods.json, web/.data/story) and the HD maps.
Writes web/.data/stages/<scene>.json, and web/public/gen/maps-hd and maps-card/<map>.avif
(all git-ignored). Run export_editor.py, export_library.py and export_story.py first.

How it reads a script (docs/script/stage-script-exploration.md):

- 3D45 <group> places a group of deployment records; the event it stands in is what triggers it.
  Most waves come from a timer (event type 1) that other events start (3D52), so a timer's
  triggers are those of the events that start it.
- The blocks a placement stands in (3E..) and the route sections (3DD1-3DD7) are its
  conditions, worked out by stage_conditions.py.
- Per-stage variables (100-114, 128-139 start at 3) mostly say "this has happened already".
  Such a test becomes "after ..." or "unless ... first", and disappears where it only keeps
  the event from running twice.
- Units that the same event removes again, that stood on a map the opening leaves, or that
  arrive as the stage ends are only seen in a story scene.

What it cannot put into words goes to ``unread`` and is printed, never guessed at.
"""
from __future__ import annotations

import argparse
import json
import sys
from concurrent.futures import ProcessPoolExecutor
from functools import lru_cache
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_conditions import FALSE, HEROES, STORY_VALUES, TRUE, Value, both, either, holds, negate, simplify, substitute, test  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
FRAME = 2                # rings of cells around the map a record's coordinates leave out
HD_CELL = 32
CARD = (480, 270)
SIDES = {0: "ally", 1: "enemy", 2: "third", 3: "ally", 4: "friend"}
LANGS = ("ja", "zh", "en", "ko")
RESERVED = {125, 126, 127}     # copies of the first stages the game never enters
OPENING, DEPLOY, ENDING = 12, 13, 14
SECTIONS = {"3DD1": HEROES[:1], "3DD2": HEROES[1:2], "3DD3": HEROES[2:3], "3DD4": HEROES[3:],
            "3DD5": HEROES[:2], "3DD6": HEROES[2:], "3DD7": ("ark", "brad"), "3DD8": ("selain", "manami")}
STAGE_VARIABLES = set(range(100, 115)) | set(range(128, 140))
FLAGSHIP = 21


def rows(assets: Path, name: str) -> dict[str, dict]:
    return _rows(str(assets), name)


@lru_cache(None)
def _rows(assets: str, name: str) -> dict[str, dict]:
    with open(f"{assets}/original-data/records/{name}.jsonl", encoding="utf-8") as f:
        return {r["key"]: r for r in map(json.loads, f)}


@lru_cache(None)
def read(path: str):
    return json.loads((ROOT / path).read_text(encoding="utf-8"))


def story_values(scene: int, assets: Path, opening: bool = False) -> None:
    """The values each story variable can have in this scene: the 3 all of them start with, and
    what the scenes on the way here and this one write."""
    STORY_VALUES.clear()
    STORY_VALUES.update(_story_values(scene, str(assets), opening))


@lru_cache(None)
def _story_values(scene: int, folder: str, opening: bool) -> dict[int, tuple]:
    assets = Path(folder)
    graph = read("content/stages/status.json")["graph"].values()
    before, fresh = {scene}, {scene}
    while fresh:
        fresh = {int(a) for g in graph for a, to in g.items() if fresh & set(to)} - before
        before |= fresh
    if not any(str(scene) in g or any(scene in to for to in g.values()) for g in graph):
        before = set(range(142))
    events = rows(assets, "stage_events")
    found: dict[int, set] = {n: {3} for n in range(100)}
    for r in rows(assets, "scenarios").values():
        s = r.get("scenario") or {}
        if s.get("scene_index") not in before or not s.get("events"):
            continue
        own = s["scene_index"] == scene
        code = [(e["type"], x) for e in s["events"] for x in events[e["key"]]["script"]["instructions"]]
        asked = {x["operands"][0] for kind, x in code if kind != OPENING and x["opcode"] in (0x3E02, 0x3E03)}
        for kind, x in code:
            if x["opcode"] not in (0x3E13, 0x3E0E, 0x3E0F) or x["operands"][0] >= 100:
                continue
            n = x["operands"][0]
            # What this scene's own opening writes, Event.state already knows; the opening's
            # own tests come before it.
            if own and (kind == ENDING or (kind == OPENING and (opening or n not in asked))):
                continue
            found[n].update((0, 1, 2) if x["opcode"] != 0x3E13 else (x["operands"][1],))
    # Two choices everybody makes: whom to join (scene 26) and OZ (scene 30).
    for n, where in ((7, 26), (10, 30)):
        if where in before and where != scene:
            found[n].discard(3)
    return {n: tuple(sorted(v)) for n, v in found.items()}


def words(row: dict) -> dict:
    return {l: row[l] for l in LANGS if row.get(l)}


class Event:
    """One event of a stage, run symbolically once."""

    def __init__(self, slot: int, kind: int, head: list[int], code: list[dict], unread: list[str], choice: tuple | None):
        self.slot, self.kind, self.head = slot, kind, head
        self.places: list[dict] = []     # groups placed, with condition and map
        self.sorties: list[dict] = []
        self.arms: list[tuple] = []      # (timer, turns, phase, condition)
        self.disarms: list[tuple] = []   # (timer, condition)
        self.areas: list[tuple] = []     # (area slot, on or off, condition)
        self.sets: dict[int, list] = {}  # variable -> [(value or None, condition)]
        self.objectives: list[tuple] = []
        self.converts: list[tuple] = []
        self.switches: list[tuple] = []  # (map, condition)
        self.state: dict[tuple, Value] = {}
        self.wins = FALSE
        self.choice = choice
        acc, blocks, near = Value.of(("acc",)), [], None
        for x in code:
            op, args = x["opcode"], x["operands"]
            del blocks[x["depth"]:]
            here = both(*blocks, either(*(test(("hero",), "=", h) for h in SECTIONS[x["section"]])) if x["section"] in SECTIONS else TRUE)
            opens = None
            variable = lambda n: self.state.get(("var", n), Value.of(("var", n)))
            if op == 0x3D45:
                self.places.append({"group": args[0], "when": here, "changes": len(self.switches), "gone": FALSE, "lost": {}, "near": near, "cleared": False})
            elif op == 0x3D3D:
                self.sorties.append({"group": args[4], "ship": args[3] == 0, "auto": args[3] == 200, "limit": min(args[3], 15), "when": here, "changes": len(self.switches), "near": near, "cleared": False})
            elif op == 0x3D34:
                self.switches.append((args[0], here))
                clears = args[3] == 0
                for p in self.places + self.sorties:
                    if not clears and p["changes"] == len(self.switches) - 1 and not p["cleared"]:
                        p["changes"] += 1        # the units stay as the map changes under them
                    p["cleared"] |= clears
                if args[3] == 0:             # else the units stay where they are
                    for p in self.places:
                        p["gone"] = either(p["gone"], here)
            elif op in (0x3D46, 0x3D4F):
                for p in self.places:
                    if args[0] >= 500 and args[0] - 500 == p["group"]:
                        p["gone"] = either(p["gone"], here)
                    elif args[0] < 500 and not (kind == 2 and head[1] == args[0]):
                        # (An enemy shot down and back in its next form: the old one goes.)
                        p["lost"].setdefault(args[0], []).append(here)
            elif op == 0x3D4A:
                self.wins = either(self.wins, here)
            elif op == 0x3D52:
                self.arms.append((*args, here))
            elif op == 0x3D53:
                self.disarms.append((args[0], here))
            elif op == 0x3D57:
                self.areas.append((args[0], args[1] & 1, here))
            elif op == 0x3D58:
                self.converts.append((args[0], SIDES[args[1]], here))
            elif op == 0x3D65:
                self.objectives.append((5567 + args[0], 5593 + args[1], here))
            elif op == 0x3D44:
                self.choice = (args[2], args[1])
            elif op == 0x3D54:
                near = args[0]
            elif op in (0x3E13, 0x3E0E, 0x3E0F):
                new = args[1] if op == 0x3E13 else variable(args[0]).plus(1 if op == 0x3E0E else -1)
                self.sets.setdefault(args[0], []).append((args[1] if op == 0x3E13 else None, here))
                self.state["var", args[0]] = variable(args[0]).assign(here, new)
            elif op == 0x3E14:
                acc = acc.assign(here, args[0])
            elif op in (0x3E15, 0x3E16, 0x3E17, 0x3E18, 0x3E1B, 0x3E0D, 0x3E06):
                atom = {0x3E15: "count", 0x3E16: "other", 0x3E17: "struck", 0x3E18: "scene", 0x3E1B: "state", 0x3E0D: "kills", 0x3E06: "level"}[op]
                acc = acc.assign(here, Value.of((atom, *args)))
            elif op in (0x3E02, 0x3E03):
                opens = variable(args[0]).test("!=" if op == 0x3E02 else "=", args[1])
                if op == 0x3E03:
                    acc = acc.assign(both(here, opens), args[2])
            elif op == 0x3E04:
                opens = test(("turn",), "<", args[0])
                acc = acc.assign(both(here, opens), args[1])
            elif op in (0x3E08, 0x3E09, 0x3E0A, 0x3E0B, 0x3E0C):
                opens = acc.test({0x3E08: "=", 0x3E09: ">=", 0x3E0A: "!=", 0x3E0B: ">=", 0x3E0C: "<"}[op], args[0])
            elif op in (0x3E10, 0x3E11, 0x3E12):
                opens = test(("choice", *(self.choice or (0, 3))), "=", op - 0x3E10)
            elif op in (0x3E00, 0x3E01, 0x3E05, 0x3E07, 0x3E19, 0x3E1A, 0x3E1C):
                unread.append(f"event {slot}: condition {op:X}")
                opens = TRUE
            if opens is not None:
                blocks.append(opens)


class Stage:
    def __init__(self, scene: int, assets: Path):
        self.scene, self.assets, self.unread, self.dropped = scene, assets, [], []
        events = rows(assets, "stage_events")
        self.source = next(r for r in rows(assets, "scenarios").values() if r.get("scenario", {}).get("scene_index") == scene)["scenario"]
        code = {m["key"]: events[m["key"]]["script"]["instructions"] for m in self.source["events"]}
        # An event that asks for a choice without offering one means the stage's only one.
        offered = {(x["operands"][2], x["operands"][1]) for c in code.values() for x in c if x["opcode"] == 0x3D44}
        choice = next(iter(offered)) if len(offered) == 1 else None
        self.events = []
        for m in self.source["events"]:
            story_values(scene, assets, m["type"] == OPENING)
            self.events.append(Event(m["slot"], m["type"], m["header_parameters"], code[m["key"]], self.unread, choice))
        self.timers = [e for e in self.events if e.kind == 1]
        self.area_events = [e for e in self.events if e.kind == 8]
        self.opening = next((e for e in self.events if e.kind == OPENING), None)
        self.field = rows(assets, "stage_maps")[f"base:stage_maps:{scene:04d}"]["fields"][0]["value"]
        # What each stage variable can be once the opening is over.
        self.start = {n: {3} for n in STAGE_VARIABLES}
        if self.opening:
            for n in self.start:
                value = self.opening.state.get(("var", n))
                if value is not None:
                    self.start[n] = {v if isinstance(v, int) else 3 for _, v in value.alternatives}

    # --- when an event runs -------------------------------------------------
    def own_condition(self, e: Event) -> frozenset:
        """What an event's header asks besides its trigger."""
        if e.kind in (2, 7):
            gate = e.head[0] if e.kind == 2 else e.head[3]
            return test(("var", gate), "!=", 3) if 100 <= gate <= 115 else TRUE
        if e.kind == 9 and e.head[2] < 200:
            return test(("var", e.head[2]), "=", e.head[3])
        if e.kind == 8:
            return test(("area", self.area_events.index(e)), "=", 1)
        return TRUE

    def ways(self, e: Event, seen: tuple = ()) -> list[tuple[dict, frozenset, dict, frozenset]]:
        """The triggers that lead to this event: (trigger, condition, variables as they are
        then, slots of the events on the way)."""
        head = e.head
        if e.slot in seen:
            return []
        mine = frozenset({e.slot})
        if e.kind in (OPENING, DEPLOY):
            return [({"kind": "start"}, TRUE, {}, mine)]
        if e.kind == ENDING:
            return []
        if e.kind == 1:
            out, timer = [], self.timers.index(e)
            for a in self.events:
                for slot, turns, phase, when in a.arms:
                    if slot != timer:
                        continue
                    for trigger, condition, _, path in self.ways(a, (*seen, e.slot)):
                        out.append((self.later(trigger, turns, phase), both(condition, when), a.state, path | mine))
            return out
        trigger: dict = {
            0: lambda: {"kind": "turn", "turn": head[0] + 1, "phase": head[1]},
            2: lambda: {"kind": "downed", "pilot": head[1]},
            3: lambda: {"kind": "hp", "pilot": head[0], "percent": head[1]},
            4: lambda: {"kind": "fought", "pilots": head[:2]},
            5: lambda: {"kind": "fighting", "pilots": head[:2]},
            6: lambda: {"kind": "cleared", "turn": None if head[0] >= 254 else head[0] + 1},
            7: lambda: {"kind": "remaining", "side": "third" if head[0] == 2 else "enemy", "count": head[1]} | ({"phase": head[2]} if head[2] != 4 else {}),
            8: lambda: self.area(head),
            9: lambda: {"kind": "persuaded", "by": head[0], "pilot": head[1]},
        }.get(e.kind, lambda: {"kind": "unread"})()
        if trigger["kind"] == "unread":
            self.unread.append(f"event {e.slot}: trigger type {e.kind}")
        return [(trigger, self.own_condition(e), {}, mine)]

    @staticmethod
    def later(trigger: dict, turns: int, phase: int) -> dict:
        if trigger["kind"] == "start" or (trigger["kind"] == "turn" and "delay" not in trigger):
            turn = trigger.get("turn", 1) + turns
            if turns == 0 and phase == 4:
                return trigger
            return {"kind": "turn", "turn": turn, "phase": phase}
        if turns == 0 and phase == 4:
            return trigger
        delay = dict(trigger.get("delay", {"turns": 0}))
        return trigger | {"delay": {"turns": delay["turns"] + turns, "phase": phase}}

    @staticmethod
    def area(head: list[int]) -> dict:
        mode, who, across, down = head
        need, target = divmod(who, 1000)
        return {"kind": "reach", "leaves": mode == 0xFE, "need": need, **({"side": SIDES[target - 500]} if target >= 500 else {"flagship": True} if target == FLAGSHIP else {"pilot": target}),
                "area": [across // 10 + FRAME, down // 10 + FRAME, across % 10, down % 10]}

    # --- what a condition says ----------------------------------------------
    def setters(self, atom: tuple, op: str, value: int, makes: bool, path: frozenset) -> list[int]:
        """The events (not on the way itself) that make this test true, or false."""
        out = []
        for e in self.events:
            if e.kind in (OPENING, ENDING) or e.slot in path:
                continue
            if atom[0] == "area":
                changed = [v for slot, v, _ in e.areas if slot == atom[1]]
            else:
                changed = [v for v, _ in e.sets.get(atom[1], [])]
            if any(v is None or holds(v, op, value) == makes for v in changed):
                out.append(e.slot)
        return out

    def opened(self, condition: frozenset) -> frozenset:
        """The condition with the variables only the opening sets put as what it set them by."""
        if not self.opening:
            return condition
        state = {a: v for a, v in self.opening.state.items() if a[0] == "var" and len(self.start.get(a[1], ())) > 1
                 and not any(a[1] in e.sets for e in self.events if e.kind not in (OPENING, ENDING))}
        return substitute(condition, state)

    def settle(self, condition: frozenset, path: frozenset) -> frozenset:
        """Per-stage bookkeeping put as what has to have happened; drops tests that only keep
        an event from running twice."""
        clauses = []
        for clause in self.opened(condition):
            new = set()
            possible = True
            for atom, op, value in clause:
                if atom[0] == "area":
                    at_start = {([0] + [v for s, v, _ in (self.opening.areas if self.opening else []) if s == atom[1]])[-1]}
                elif atom[0] == "var" and atom[1] in STAGE_VARIABLES:
                    at_start = self.start[atom[1]]
                else:
                    new.add((atom, op, value))
                    continue
                true = {holds(v, op, value) for v in at_start}
                if len(true) > 1:
                    new.add((atom, op, value))
                elif true == {True}:
                    slots = self.setters(atom, op, value, False, path)
                    own = atom[0] == "var" and any(any(v is None or not holds(v, op, value) for v, _ in e.sets.get(atom[1], [])) for e in self.events if e.slot in path)
                    # Set on the way to this very event: only a "once" switch.
                    if slots and not own:
                        new.add((("event", tuple(slots)), "!=", 1))
                else:
                    slots = self.setters(atom, op, value, True, path)
                    counted = [e.slot for e in self.events if atom[0] == "var" and e.kind not in (OPENING, ENDING) and any(v is None for v, _ in e.sets.get(atom[1], []))]
                    if counted and op == "=" and len(at_start) == 1:
                        # A variable the script counts up: so many of these have happened.
                        new.add((("tally", *counted), ">=", (value - next(iter(at_start))) % 4))
                    elif slots:
                        new.add((("event", tuple(slots)), "=", 1))
                    elif not any(e.slot in path and atom[0] == "var" and atom[1] in e.sets for e in self.events):
                        possible = False
                        self.dropped.append((atom, op, value, sorted(path)))
            if possible:
                clauses.append(frozenset(new))
        return simplify(clauses)

    def stops(self, e: Event, path: frozenset) -> list[int]:
        """Events that call this one's timer off."""
        if e.kind != 1:
            return []
        timer = self.timers.index(e)
        return [x.slot for x in self.events if x.slot not in path and x.kind != ENDING and any(t == timer for t, _ in x.disarms)]

    # --- the stage's waves --------------------------------------------------
    def items(self) -> list[dict]:
        """Every group placed (and where your units come out), with all the ways to it."""
        found: dict[tuple, dict] = {}
        opened = any(e.kind == OPENING and e.places for e in self.events)
        for e in self.events:
            if e.kind == DEPLOY and opened:
                continue
            story_values(self.scene, self.assets, e.kind == OPENING)
            ways = self.ways(e)
            for p in e.places + e.sorties:
                sortie = "ship" in p
                if sortie and p["cleared"]:
                    continue
                # The map it stands on: the event's own changes up to here.
                shown = self.maps_before(e, p["changes"])
                for trigger, condition, state, path in ways:
                    when = self.settle(both(condition, substitute(p["when"], state)), path)
                    if not when:
                        continue
                    # Pilots this placement takes away again before the player moves.
                    lost = () if sortie else tuple(sorted((pilot, sum(1 for c in gone if not both(p["when"], negate(c)))) for pilot, gone in p["lost"].items()))
                    lost = tuple(x for x in lost if x[1])
                    scene_only = not sortie and (not both(p["when"], negate(either(p["gone"], e.wins))))
                    for number, only in shown:
                        full = both(when, only)
                        if not full:
                            continue
                        key = ("sortie", p["group"], p["ship"], p["limit"], number) if sortie else ("group", p["group"], scene_only, lost, number)
                        item = found.setdefault(key, {"key": key, "ways": {}, "order": len(found), "event": e, "lost": dict(lost), "near": p["near"]})
                        name = json.dumps(trigger, sort_keys=True)
                        stops = tuple(self.stops(e, path))
                        old = item["ways"].get(name)
                        item["ways"][name] = (trigger, either(old[1], full) if old else full, tuple(sorted({*stops, *(old[2] if old else ())})), (old[3] if old else ()) + (e.slot,))
        story_values(self.scene, self.assets)
        return list(found.values())

    def maps_before(self, e: Event, changes: int | None) -> list[tuple[int, frozenset]]:
        """The map(s) an event's placement stands on, after so many changes of map in it
        (None: after all of them)."""
        base = [(self.field, TRUE)]
        if e.kind != OPENING and self.opening:
            base = self.maps_before(self.opening, None)
        state = base
        for number, when in e.switches[:changes]:
            # Alternatives of one choice leave each other's branch alone.
            state = [(m, both(c, negate(when))) for m, c in state] + [(number, when)]
        return [(m, c) for m, c in state if c]

    def waves(self) -> list[dict]:
        items = self.items()
        waves: dict[tuple, dict] = {}
        for item in items:
            number, scene_only = item["key"][-1], item["key"][0] == "group" and item["key"][2]
            key = (tuple(sorted(item["ways"])), number, scene_only)
            wave = waves.setdefault(key, {"map": number, "scene": scene_only, "items": []})
            wave["items"].append(item)
        # Your units' way out belongs to the wave of the same trigger; alone it is no wave.
        return [w for w in waves.values()]


def literal_out(literal: tuple) -> dict:
    atom, op, value = literal
    return {"on": atom[0], "of": list(atom[1]) if atom[0] == "event" else list(atom[1:]), "op": op, "value": value}


def export(scene: int, assets: Path) -> dict:
    story_values(scene, assets)
    stage = Stage(scene, assets)
    records = rows(assets, "stage_deployments")
    editor, mods = read("web/public/gen/editor.json"), read("web/src/data/data-mods.json")
    facing = read("content/art/unit-icon-facing.json")["icons"]
    fields = {m["map"]: m for m in editor["maps"]}
    units = {u["id"]: u for u in mods["units"]}
    pilots = {p["id"]: p for p in mods["pilots"]}
    parts = {p["id"]: p for p in editor["parts"]}
    texts = {o["id"]: o for o in editor["objectives"]}

    groups: dict[int, list[dict]] = {}
    for group, keys in stage.source["deployment_group_keys"].items():
        for key in keys:
            d, raw = records[key]["deployment"], records[key]["raw_hex"]
            drop = int(raw[36:40], 16)
            groups.setdefault(int(group), []).append({
                "x": d["x"] + FRAME, "y": d["y"] + FRAME, "pilot": d["actor"], "unit": d["unit"],
                "level": d["level_offset"], "side": SIDES[d["side"]],
                # Yours carry a value there, too, but nobody shoots them down for it.
                "drop": None if drop == 0xFFFF or SIDES[d["side"]] == "ally" else drop})

    def settled(spot: dict, near: int | None) -> dict:
        """Its cell, or whom it appears beside (3D54 noted where that pilot stands)."""
        if spot["x"] >= 0x4000:
            return {"near": near}
        return {"x": spot["x"], "y": spot["y"]}

    waves = []
    for w in stage.waves():
        first = w["items"][0]
        names = sorted(first["ways"], key=lambda n: list(first["ways"]).index(n))
        triggers, parts_out = [], []
        # What all its groups ask is said once, with the trigger; the rest with the group.
        for name in names:
            conditions = [i["ways"][name][1] for i in w["items"]]
            shared = conditions[0] if all(c == conditions[0] for c in conditions) else frozenset({frozenset.intersection(*(frozenset.intersection(*c) for c in conditions))})
            triggers.append({"trigger": first["ways"][name][0], "when": shared, "stops": sorted({s for i in w["items"] for s in i["ways"][name][2]})})
        for item in w["items"]:
            left = []
            for t, name in zip(triggers, names):
                c = item["ways"][name][1]
                common = frozenset() if c == t["when"] else next(iter(t["when"]))
                left.append(TRUE if c == t["when"] else simplify(clause - common for clause in c))
            when = left[0] if all(x == left[0] for x in left) else either(*left)
            part = next((p for p in parts_out if p["when"] == when), None)
            if not part:
                part = {"when": when, "units": [], "sorties": []}
                parts_out.append(part)
            if item["key"][0] == "sortie":
                _, group, ship, limit, _ = item["key"]
                spot = groups.get(group, [None])[0]
                if spot:
                    part["sorties"].append(settled(spot, item["near"]) | {"ship": ship, "limit": limit})
                continue
            lost = dict(item["lost"])
            for u in groups.get(item["key"][1], []):
                if lost.get(u["pilot"], 0) > 0 and not w["scene"]:
                    lost[u["pilot"]] -= 1
                    continue
                part["units"].append(settled(u, item["near"]) | {k: u[k] for k in ("pilot", "unit", "level", "side", "drop")})
        parts_out = [p for p in parts_out if p["units"] or p["sorties"]]
        if not parts_out:
            continue
        slots = {s for i in w["items"] for way in i["ways"].values() for s in way[3]}
        converts = [{"pilot": p, "side": side} for e in stage.events if e.slot in slots and e.kind not in (OPENING, DEPLOY) for p, side, _ in e.converts]
        waves.append({"map": w["map"], "scene": w["scene"], "triggers": triggers, "parts": parts_out, "events": sorted(slots),
                      "converts": [c for i, c in enumerate(converts) if c not in converts[:i]]})
    # What changes side on arrival, or is only seen in a scene, leaves nothing behind.
    for w in waves:
        turned = {c["pilot"] for c in w["converts"]}
        for u in [u for p in w["parts"] for u in p["units"]]:
            if w["scene"] or u["pilot"] in turned:
                u["drop"] = None
    waves = [w for w in waves if any(p["units"] for p in w["parts"]) or any(p["sorties"] for p in w["parts"])]

    def rank(w):
        starts = any(t["trigger"]["kind"] == "start" for t in w["triggers"])
        turns = [t["trigger"].get("turn") or 99 for t in w["triggers"] if t["trigger"]["kind"] == "turn"]
        return (w["scene"], not starts, 0 if starts else min(w["events"]), min(turns, default=99))
    waves.sort(key=rank)
    # A wave that always needs another one first comes after it.
    def needs(w) -> set:
        each = []
        for t in w["triggers"]:
            slots = [set(a[1]) for c in t["when"] for a, op, _ in c if a[0] == "event" and op == "="]
            each.append(set().union(*slots) if len(t["when"]) == 1 and slots else set())
        return set.intersection(*each)
    for _ in waves:
        for i, w in enumerate(waves):
            later = [j for j in range(i + 1, len(waves)) if not w["scene"] and not waves[j]["scene"] and needs(w) & set(waves[j]["events"])]
            if later and not needs(waves[later[-1]]) & set(w["events"]):
                waves.insert(later[-1], waves.pop(i))
                break

    # A wave that can only come after a change of map in mid-stage stands on the new one: it
    # needs the wave of that change, follows its trigger, or waits for a pilot only seen there.
    def crew(which) -> set:
        return {u["pilot"] for w in which for p in w["parts"] for u in p["units"]} - {0}
    fights = [w for w in waves if not w["scene"]]
    for moved in [w for w in fights if any(e.slot in w["events"] and e.switches and e.kind not in (OPENING, DEPLOY) for e in stage.events)]:
        new = crew([moved]) - crew([w for w in fights if w is not moved])
        first = [{k: v for k, v in t["trigger"].items() if k != "delay"} for t in moved["triggers"] if "delay" not in t["trigger"]]
        def follows(w, t) -> bool:
            slots = {s for c in t["when"] for a, op, _ in c if a[0] == "event" and op == "=" for s in a[1]}
            x = t["trigger"]
            return bool(slots & set(moved["events"]) or x.get("pilot") in new or ("delay" in x and {k: v for k, v in x.items() if k != "delay"} in first))
        for w in fights:
            if w is not moved and w["map"] == fights[0]["map"] and all(follows(w, t) for t in w["triggers"]):
                w["map"] = moved["map"]

    # An event a condition speaks of: the wave it brings, else what triggers it.
    brings = {s: i for i, w in enumerate(waves) if not w["scene"] and not any(t["trigger"]["kind"] == "start" for t in w["triggers"]) for s in w["events"]}
    by_slot = {e.slot: e for e in stage.events}
    def event_out(slot: int) -> list[dict]:
        if slot in brings:
            return [{"wave": brings[slot]}]
        return [{"trigger": trigger, "struck": any("struck" == a[0] for _, c in by_slot[slot].disarms for cl in c for a, _, _ in cl)} for trigger, _, _, _ in stage.ways(by_slot[slot])]
    def bare(trigger: dict | None) -> dict:
        return {k: v for k, v in (trigger or {}).items() if k in ("kind", "turn", "phase", "pilot", "percent", "pilots", "side", "count", "area", "by")}
    own_triggers = [[t["trigger"] for t in w["triggers"]] for w in waves]
    def unique(rows_: list) -> list:
        return [r for i, r in enumerate(rows_) if r not in rows_[:i]]
    def condition_out(condition, index: int) -> list[list[dict]]:
        out = []
        for clause in sorted(condition, key=lambda c: sorted(map(repr, c))):
            line = []
            for literal in sorted(clause, key=repr):
                x = literal_out(literal)
                if x["on"] == "tally":
                    x["events"] = unique([e for s in x.pop("of") for e in event_out(s)])
                if x["on"] == "event":
                    # "Unless one of the wave's other triggers came first" goes without saying.
                    # That two who have fought were fighting, too.
                    own = [bare(t) for t in own_triggers[index]] if x["op"] == "!=" else [bare(t) | {"kind": "fighting"} for t in own_triggers[index] if t["kind"] == "fought"]
                    x["events"] = unique([e for s in x.pop("of") for e in event_out(s) if e != {"wave": index} and bare(e.get("trigger")) not in own])
                    if not x["events"]:
                        continue
                line.append(x)
            out.append(unique(line))
        if any(not line for line in out):
            return []
        return unique(out)
    for i, w in enumerate(waves):
        for t in w["triggers"]:
            t["when"] = condition_out(t["when"], i)
            t["stops"] = unique([e for s in t["stops"] for e in event_out(s) if e != {"wave": i}])
            t.update(t.pop("trigger"))
        w["triggers"] = unique(w["triggers"])
        for p in w["parts"]:
            p["when"] = condition_out(p["when"], i)
        del w["events"]

    objectives = []
    for e in stage.events:
        for win, lose, when in e.objectives:
            row = {"win": words(texts[win]), "lose": words(texts[lose])}
            if row not in objectives:
                objectives.append(row)

    everyone = [u for w in waves for p in w["parts"] for u in p["units"]]
    seen = {u["pilot"] for u in everyone}
    choices = set()
    def look(x):
        if isinstance(x, dict):
            for k, v in x.items():
                if k in ("pilot", "by", "near") and isinstance(v, int): seen.add(v)
                elif k == "pilots" and isinstance(v, list): seen.update(v)
            if x.get("on") in ("state", "other", "kills", "level"): seen.update(x["of"])
            if x.get("on") == "other": seen.add(x["value"])
            if x.get("on") == "choice": choices.add(x["of"][0])
            for v in x.values(): look(v)
        elif isinstance(x, list):
            for v in x: look(v)
    look(waves)
    seen.discard(0)
    for p in sorted(seen):
        if p not in pilots and p != FLAGSHIP:
            stage.unread.append(f"pilot {p} has no name")
    story = json.loads((ROOT / f"web/.data/story/scenes/{scene:04d}.json").read_text(encoding="utf-8"))
    lines = {l["id"]: l for e in story["events"] for l in e["lines"] if l["t"] == "choice"}
    for c in choices - set(lines):
        stage.unread.append(f"choice {c}")
    for w in waves:
        box = fields[w["map"]]
        for u in [u for p in w["parts"] for u in p["units"]]:
            if "x" in u and (u["x"] >= box["columns"] or u["y"] >= box["rows"]):
                # Scene 59 places one record off the map (an unused spot); list it, draw nothing.
                print(f"scene {scene}: a unit at {u['x']},{u['y']} is outside map {w['map']}")
                del u["x"], u["y"]
    return {
        "schema": "srw64.web-stage.v1", "scene": scene, "objectives": objectives, "waves": waves, "unread": stage.unread,
        "maps": {str(n): {"columns": fields[n]["columns"], "rows": fields[n]["rows"], "hd": (assets / HD_MAPS.format(n)).exists()} for n in sorted({w["map"] for w in waves})},
        "pilots": {str(p): words(pilots[p]["name"]) for p in sorted(seen) if p in pilots},
        "units": {str(u): {"name": words(units[u]["name"]), "icon": units[u]["icon"], "facing": facing.get(str(units[u]["icon"]), {}).get("facing", "front")} for u in sorted({u["unit"] for u in everyone}) if u in units},
        "parts": {str(p): words(parts[p]) for p in sorted({u["drop"] for u in everyone if u["drop"] is not None})},
        "choices": {str(c): {l: [o.strip() for o in lines[c][l][0].split("\n")] for l in LANGS if lines[c].get(l)} for c in sorted(c for c in choices if c in lines)},
    }


HD_MAPS = "hd-ai/tactical-maps/pack-v1/map-{:03d}/base.png"


def picture(job: tuple) -> None:
    source, target, size, crop, options = job
    image = Image.open(source).convert("RGB")
    if crop:                                     # the middle, as wide as the card shows it
        w, h = image.size
        tall = min(h, w * size[1] // size[0])
        image = image.crop((0, (h - tall) // 2, w, (h + tall) // 2))
    image.resize(size, Image.LANCZOS).save(target, **options)


def export_maps(numbers: set[int], assets: Path) -> None:
    """The HD maps at twice the size a desktop page shows them, and the stage list's cards."""
    fields = {m["map"]: m for m in read("web/public/gen/editor.json")["maps"]}
    gen = ROOT / "web/public/gen"
    jobs = []
    for n in sorted(numbers):
        jobs.append((assets / HD_MAPS.format(n), gen / f"maps-hd/{n}.avif", (fields[n]["columns"] * HD_CELL, fields[n]["rows"] * HD_CELL), False, {"quality": 50, "speed": 4}))
        jobs.append((gen / f"maps/{n}.webp", gen / f"maps-card/{n}.avif", CARD, True, {"quality": 50, "speed": 4}))
    for folder in ("maps-hd", "maps-card"):
        (gen / folder).mkdir(parents=True, exist_ok=True)
    for old in (gen / "maps-hd").glob("*.webp"):         # what this script made before
        old.unlink()
    jobs = [j for j in jobs if j[0].exists() and not (j[1].exists() and j[1].stat().st_mtime >= j[0].stat().st_mtime)]
    with ProcessPoolExecutor(max_workers=6) as pool:
        list(pool.map(picture, jobs))
    for folder in ("maps-hd", "maps-card"):
        print(f"{folder}: {sum(f.stat().st_size for f in (gen / folder).iterdir()) / 1048576:.1f} MB")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("scenes", type=int, nargs="*")
    parser.add_argument("--assets", type=Path, default=ROOT / "assets")
    args = parser.parse_args()
    folder = ROOT / "web/.data/stages"
    folder.mkdir(parents=True, exist_ok=True)
    every = [s["scene"] for s in read("web/.data/story/index.json")["scenes"] if s["scene"] not in RESERVED]
    maps: set[int] = set()
    scenes = args.scenes or every
    with ProcessPoolExecutor(max_workers=min(8, len(scenes))) as pool:
        stages = dict(zip(scenes, pool.map(export, scenes, [args.assets] * len(scenes))))
    for scene, data in stages.items():
        if not data["waves"]:
            print(f"scene {scene}: no units, no page")
            continue
        maps |= {int(n) for n in data["maps"]}
        (folder / f"{scene:04d}.json").write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        for line in data["unread"]:
            print(f"scene {scene}: not read: {line}")
    export_maps(maps, args.assets)


if __name__ == "__main__":
    main()
