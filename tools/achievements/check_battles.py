#!/usr/bin/env python3
"""Plays the battle achievements (ids 28-34, 37 and 38) in real exchanges, docs/design/achievements.md §6.

Like check_live.py: the host runs the list in the library's Test Mode (RL_ACH_TEST), each case is
a mini stage loaded from the title menu, and its new unlocks must be exactly the expected ones.
Here the unlocks come from fights: the units stand next to each other and one enemy, the attack
goes through the map's own menus (unit menu, 攻撃, the weapon list, the target) to the
confirmation page, and the page starts it. What the rules read is the participant table at
8018B6E8 the frame the exchange is paid out (main state 24, substate 9).

The game settles an exchange before its confirmation page, so a case may fix the settled result
there before starting it: the blow lands (the defender's +0x26 from MISS to a hit), the defender
has 1 HP left (a kill), or the attacker's settled damage (+0x14) is 65,535. Those writes
stand in for luck and levels; the table, the weapon, the payout and the timing are the game's.

    .venv/bin/python tools/achievements/check_battles.py [--only NAME ...]
    check_battles.py --attach RUN --ssh HOST --remote-dir 'D:\\path\\to\\live'
"""
from __future__ import annotations

import argparse
import json
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools/achievements"))
from check_live import LIST, Log, unlocked  # noqa: E402
from recomp.debug.session import HostError, Session, run_keys  # noqa: E402

CELLS, CELL = 0x8018B6E8, 0x5C
MAP_STATE, SUBSTATE = 0x80172EB0, 0x80172EB2
PILOTS, PILOT_SIZE = 0x80172F40, 0x4C
WEAPON_ROW = 0x80227210              # the attack list's highlighted weapon instance
HIT, MISS = 0xFF, 0x16
ARK = 2

OPENING = [{"op": "3DD0"}, {"op": "3D32", "args": [4]}, {"op": "3D4D"}, {"op": "3D65", "args": [17, 31]},
           {"op": "3D3B", "args": [1]}, {"op": "3D45", "args": [0]}, {"op": "3D45", "args": [1]},
           {"op": "3D38", "args": [30]}]

# Templates from the original deployment blocks; the cases move them and raise their levels.
KOJI, TETSUYA, DUKE, RYOMA = "001e93fc", "001ea35c", "001ff428", "001e8054"
DOMON, RAIN, BRAD, KURTZ = "001f0814", "001fc618", "001e5128", "001e5144"
GUNCANNON, MASTER = "001e3fe0", "001eb85c"
MAXTER, ROSE, DRAGON, BOLT = "001f0600", "001f0638", "001f061c", "001f0654"   # チボデー ジョルジュ サイ・サイシー アルゴ
DOMON_PERSON, GOD, GOD_H = 4, 1, 2
MORALE = {"meikyo": {DOMON_PERSON: 129}}   # person → morale after the stage loads (the rest get 150)
HEERO = "001e6700"                   # ヒイロ in the Wing Gundam: バスターライフル MAP (478)
BUSTER_MAP = 478
ENEMY_ROSTER = 0x8015E100 + 0x258    # 0x14 an entry, +0xC the unit record (+4 HP)
LEADER = (10, 10)                    # the attacker; the enemy stands on its left, partners around it


def ally(template, x, y, **fields):
    return {"template": "base:stage_deployments:" + template, "group": 0, "x": x, "y": y, "faction": 0,
            "level_offset": 30, **fields}


def enemy(template=GUNCANNON, **fields):
    return {"template": "base:stage_deployments:" + template, "group": 1, "x": LEADER[0] - 1, "y": LEADER[1],
            "faction": 1, "level_offset": 0, "behavior": 0, **fields}


def stage(name, units, slot=41, extra=()):
    return {"schema": "srw64.mini-stage.v1", "name": f"ach-{name}", "note": "tools/achievements/check_battles.py",
            "slot": slot, "map": 20, "route": ARK, "deployments": units,
            "events": [{"name": "opening", "type": 12, "header": [0, 0, 0, 0],
                        "commands": OPENING + list(extra) + [{"op": "3D47"}, {"op": "3D48"}]},
                       {"name": "ending", "type": 14, "header": [0, 0, 0, 0],
                        "commands": [{"op": "3DD0"}, {"op": "3D4B", "args": [4]}]}]}


x, y = LEADER
HEROES = [ally(HEERO, x, y), ally(KOJI, x + 6, y + 4)]
MAZINGERS = [ally(KOJI, x, y), ally(TETSUYA, x + 1, y), ally(DUKE, x, y + 1), ally(RYOMA, x + 1, y + 1, unit=177)]


def cases():
    """(name, stage, weapon to pick (None: the list's first), what to fix on the page, animation, expected).

    Expected is what the case unlocks in a fresh game; what the game unlocked before is left out (Log.expected)."""
    return [
        # Opened and cancelled on the page: settled, never paid out.
        ("cancelled", stage("cancelled", MAZINGERS + [enemy()]), 1225, "cancel", False, set()),
        # Double Burning Fire (Z leads, Great beside it) that misses, then one that lands.
        ("dbf-miss", stage("dbf-miss", MAZINGERS[:2] + [enemy()]), 1222, "miss", False, set()),
        ("dbf-hit", stage("dbf-hit", MAZINGERS[:2] + [enemy()]), 1222, "hit", False, {"Combination Attack"}),
        # The named ones, each a kill: Final Dynamic Special with the animation playing.
        ("fds", stage("fds", MAZINGERS + [enemy()]), 1225, "kill", True, {"Final Dynamic Special", "Combination Attack"}),
        ("sekiha", stage("sekiha", [ally(DOMON, x, y, unit=2), ally(RAIN, x + 1, y), enemy()],
                         extra=[{"op": "3D6F", "args": [19]}]), 1216, "kill", False,
         {"Sekiha Love Love Tenkyoken", "Meikyo Shisui", "Combination Attack"}),   # God Gundam H in the unit table
        # Domon in the plain God Gundam at 129 morale: the kill takes him over 130, and the end of his
        # action (801D61C8 → 801FF1BC → 801FEDF4) turns unit 1 into 2, Hyper Mode.
        ("meikyo", stage("meikyo", [ally(DOMON, x, y), enemy()]), None, "kill", False, {"Meikyo Shisui"}),
        # The five Shuffle Alliance units in their S forms and Hyper Mode, all joined up around the leader.
        ("shuffle", stage("shuffle", [ally(DOMON, x, y, unit=GOD_H), ally(MAXTER, x + 1, y, unit=10),
                                      ally(ROSE, x, y + 1, unit=12), ally(DRAGON, x + 1, y + 1, unit=14),
                                      ally(BOLT, x + 2, y, unit=16), enemy()],
                          extra=[{"op": "3D6F", "args": [19]}]), 1217, "kill", False,
         {"Shuffle Alliance", "Meikyo Shisui", "Combination Attack"}),
        # Tenryu Mametsujin wants both pilots at level 35 or above.
        ("tenryu", stage("tenryu", [ally(BRAD, x, y, level_offset=40), ally(KURTZ, x + 1, y, level_offset=40), enemy()]), 1219, "kill", False,
         {"Tenryu Mametsujin", "Combination Attack"}),
        # Damage the game settled, raised on the page.
        ("overkill", stage("overkill", [ally(KOJI, x, y), enemy()]), None, 65535, False, {"Overkill"}),
        # Master Asia on S29 (the rule wants that stage): withdrawn as his 30% event does (3D46), then shot down.
        ("master-asia-withdraws", stage("master-asia-withdraws", [ally(KOJI, x, y), enemy(MASTER)], slot=29,
                                        extra=[{"op": "3D46", "args": [18, 0]}, {"op": "3D38", "args": [30]}]),
         None, "none", False, set()),
        ("master-asia", stage("master-asia", [ally(KOJI, x, y), enemy(MASTER)], slot=29), None, "kill", False,
         {"Undefeated of the East"}),
        # The host's event (achievement_kills.hpp). The line MAP shot to the left over four, then five,
        # enemies at 1 HP.
        ("map-four", stage("map-four", HEROES + [enemy(x=x - 1 - i) for i in range(4)]), BUSTER_MAP, ("map", 4), False, set()),
        ("map-five", stage("map-five", HEROES + [enemy(x=x - 1 - i) for i in range(5)]), BUSTER_MAP, ("map", 5), False,
         {"Clean Sweep"}),
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="*")
    parser.add_argument("--out", type=Path, default=ROOT / "build/recomp/achievements-battles")
    parser.add_argument("--binary")
    parser.add_argument("--attach")
    parser.add_argument("--ssh")
    parser.add_argument("--remote-dir")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    remote = bool(args.ssh)
    log_path = args.out / "rl.log"
    titles = {a["title"] for a in json.loads(LIST.read_text())["achievements"]}
    todo = [c for c in cases() if not args.only or c[0] in args.only]
    for c in todo:
        assert c[5] <= titles, c[5] - titles
    if args.attach:
        s = Session.attach(args.attach)
    else:
        log_path.unlink(missing_ok=True)
        s = Session.launch(language="en", images="original",
                           binary=args.binary or str(ROOT / "build/recomp/gfx-build/srw64-gfx-host"),
                           env={"RL_ACH_TEST": str(LIST), "RL_ACH_TEST_LOG": str(log_path)})
    print("RUN", s.run, flush=True)
    log = Log(args.remote_dir.rstrip("\\") + "\\rl.log", args.ssh) if remote else Log(log_path)
    if remote:
        subprocess.run(["ssh", args.ssh, f"New-Item -ItemType Directory -Force '{args.remote_dir}\\stages' | Out-Null"],
                       check=True, capture_output=True)

    call = s.client.call

    def mem(address, size):
        return bytes.fromhex(call("memory.read", address=address, size=size)["hex"])

    def u8(address):
        return mem(address, 1)[0]

    def u16(address):
        return int.from_bytes(mem(address, 2), "big")

    def u32(address):
        return int.from_bytes(mem(address, 4), "big")

    def write(address, data: bytes):
        call("memory.write", address=address, hex=data.hex())

    def buttons(*names):
        for name in names:
            call("buttons", buttons=name, vis=6)
            time.sleep(.7)

    def page():
        return call("status")["battle_page"]

    def wait_page(serial=0, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            p = page()
            if p.get("visible") and p["serial"] > serial and not p.get("spirit_running"):
                return p
            time.sleep(.15)
        raise HostError("the battle page never opened")

    def idle(timeout=60):
        deadline = time.monotonic() + timeout
        while u8(MAP_STATE) != 5:
            if time.monotonic() > deadline:
                raise HostError(f"map not idle (state {u8(MAP_STATE)})")
            time.sleep(.2)

    def cursor_on(tx, ty):
        idle()
        for address, tile in ((0x80102308, tx), (0x8010230C, ty), (0x80172EB4, tx), (0x80172EB8, ty)):
            write(address, struct.pack(">f", float(tile * 16 + 32)))
        time.sleep(.7)

    def to_title():
        for _ in range(15):
            try:
                s.wait(title_major=3, timeout=4); time.sleep(1); return
            except HostError:
                run_keys(s.client, [{"press": "z" if u8(0x8015DA02) == 1 else "return"}])
        raise HostError("never reached the title menu")

    def load(name, doc):
        path = args.out / f"{name}.json"
        path.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n")
        if remote:
            image = args.out / f"{name}.image.json"
            subprocess.run([sys.executable, str(ROOT / "tools/recomp/script_lab/mini_stage.py"), "compile", str(path),
                            "--out", str(image)], check=True, capture_output=True)
            there = args.remote_dir.rstrip("\\") + "\\stages\\" + image.name
            subprocess.run(["scp", "-q", str(image), f"{args.ssh}:{there.replace(chr(92), '/')}"], check=True)
            path = there
        if (call("status").get("intro") or {}).get("title_major") != 3:
            call("title.reset"); time.sleep(2); to_title()
        call("mini_stage.load", path=str(path))
        deadline, retried = time.monotonic() + 120, False
        while True:                      # the opening deploys and hands the map to the player
            try:
                st = call("status")
                if (st.get("mini_stage") or {}).get("ready") and u8(0x8015DA02) == 3 and u8(MAP_STATE) == 5:
                    break
            except HostError:
                pass
            if time.monotonic() > deadline and not retried:
                call("title.reset"); time.sleep(2); to_title()
                call("mini_stage.load", path=str(path))
                deadline, retried = time.monotonic() + 120, True
            elif time.monotonic() > deadline:
                raise HostError(f"{name}: the stage never came up")
            time.sleep(.5)
        time.sleep(1)
        for k in range(100):             # morale for every combination attack
            if u16(PILOTS + k * PILOT_SIZE + 2) != 0xFFFF and u8(PILOTS + k * PILOT_SIZE):
                write(PILOTS + k * PILOT_SIZE + 0x20, (150).to_bytes(2, "big"))   # u16

    def pilot_slot(person):
        for k in range(100):
            if u8(PILOTS + k * PILOT_SIZE) and u16(PILOTS + k * PILOT_SIZE + 2) == person:
                return PILOTS + k * PILOT_SIZE
        raise HostError(f"person {person} not in the pilot table")

    def attack(weapon):
        """Unit menu → 攻撃 → the weapon → the enemy on the left; returns the confirmation page."""
        cursor_on(*LEADER)
        buttons("a")
        if u8(MAP_STATE) != 8:
            buttons("a")                 # the first press can land before the map takes input
        buttons("down", "a")
        if u8(MAP_STATE) != 0x17:
            raise HostError(f"no attack list (state {u8(MAP_STATE):#x})")
        listed = []                      # 7 rows a page: down wraps within the page, right turns it
        for _ in range(4):
            first = u16(u32(WEAPON_ROW) + 2)
            for _ in range(8):
                number = u16(u32(WEAPON_ROW) + 2)
                listed.append(number)
                if weapon is None or number == weapon:
                    break
                buttons("down")
                if u16(u32(WEAPON_ROW) + 2) == first:
                    break
            if weapon is None or listed[-1] == weapon:
                break
            buttons("right")
            if u16(u32(WEAPON_ROW) + 2) in listed:
                break
        if weapon is not None and listed[-1] != weapon:
            raise HostError(f"weapon {weapon} not in the list {listed}")
        buttons("a", "left", "a")
        return wait_page()

    def open_unit_menu():
        cursor_on(*LEADER)
        buttons("a")
        if u8(MAP_STATE) != 8:
            buttons("a")

    def low_hp(count):
        """The first `count` enemies (the roster's order is the stage's) at 1 HP."""
        for k in range(count):
            record = u32(ENEMY_ROSTER + k * 0x14 + 0xC)
            write(record + 4, (1).to_bytes(2, "big"))

    def map_shot(count):
        """攻撃 → the MAP weapon → aimed left → fired; no confirmation page."""
        low_hp(count)
        open_unit_menu()
        buttons("down", "a")
        for _ in range(8):
            if u16(u32(WEAPON_ROW) + 2) == BUSTER_MAP:
                break
            buttons("down")
        else:
            raise HostError("no MAP weapon in the list")
        buttons("a", "left", "a")

    def follow(defender, seconds):
        """(main state, substate, cell 0 handle, unit, weapon, damage, result on cell 1, defender HP) at
        each change of state until the map is idle again."""
        deadline = time.monotonic() + seconds
        trace, last = [], None
        while time.monotonic() < deadline:
            state = mem(MAP_STATE, 3)
            key = (state[0], state[2])
            if key != last:
                row = mem(CELLS, 2 * CELL)
                trace.append((key[0], key[1], row[0:2].hex(), row[4:8].hex(), row[8:12].hex(),
                              int.from_bytes(row[0x14:0x16], "big"), row[CELL + 0x26],
                              u16(u32(defender + 4) + 4) if u32(defender + 4) >> 24 == 0x80 else None))
                last = key
            if key[0] == 5 and len(trace) > 1:
                break
            time.sleep(.03)
        return trace

    failures = []
    try:
        s.wait(timeout=300, vi=300)
        if u8(0x8015DA02) in (3, 4):     # left on a map or the intermission by an earlier run
            call("title.reset"); time.sleep(2)
        to_title()                       # a fresh game: press through the intro (title.reset there
                                         # leaves the first load "entering" for good)
        log.new()
        for name, doc, weapon, fix, animation, expect in todo:
            started = time.monotonic()
            try:
                load(name, doc)
                if fix == "none":                # the stage alone (its opening does the work)
                    time.sleep(4)
                    got = unlocked(log.new())
                    expect = log.expected(expect); ok = got == expect
                    print(f"{'OK  ' if ok else 'FAIL'} {name}: {sorted(got)} status {u8(0x8015DE90 + 18)}", flush=True)
                    if not ok:
                        failures.append(name)
                    continue
                if isinstance(fix, tuple):       # a MAP shot, then until the map is idle
                    map_shot(fix[1])
                    trace = follow(CELLS + CELL, 120)
                    time.sleep(4)
                    got = unlocked(log.new())
                    expect = log.expected(expect); ok = got == expect
                    print(f"{'OK  ' if ok else 'FAIL'} {name} ({time.monotonic() - started:.0f}s): {sorted(got)} "
                          f"{[(a, b) for a, b, *_ in trace]}" + ("" if ok else f" expected {sorted(expect)}"), flush=True)
                    if not ok:
                        failures.append(name)
                    continue
                watch = {}
                for person, value in MORALE.get(name, {}).items():
                    write(pilot_slot(person) + 0x20, value.to_bytes(2, "big"))
                    watch[person] = pilot_slot(person)
                if name == "meikyo":             # before the fight: the plain form, nothing unlocked
                    early = unlocked(log.new())
                    if early:
                        raise HostError(f"unlocked before the fight: {sorted(early)}")
                p = attack(weapon)
                attacker, defender = CELLS, CELLS + CELL
                picked = u16(u32(attacker + 8) + 2)
                if weapon is not None and picked != weapon:
                    raise HostError(f"page has weapon {picked}, not {weapon}")
                foe = u32(defender + 4)
                settled = {"damage": u16(attacker + 0x14), "result": hex(u8(defender + 0x26)), "foe_hp": u16(foe + 4)}
                if watch:                        # the form on the page, before the action ends
                    settled["unit_before"] = u16(u32(attacker + 4) + 2)
                if fix == "cancel":
                    buttons("b")
                    settled["trace"] = follow(defender, 20)
                else:
                    if fix == "miss":
                        write(defender + 0x26, bytes([MISS])); write(attacker + 0x14, b"\0\0")
                    elif u8(defender + 0x26) == MISS or not u16(attacker + 0x14):
                        write(defender + 0x26, bytes([HIT]))
                        write(attacker + 0x14, max(1, p["attacker"]["damage"]).to_bytes(2, "big"))
                    if fix == "kill":            # and under 65,535, so it never takes Overkill too
                        write(foe + 4, (1).to_bytes(2, "big"))
                        write(attacker + 0x14, min(u16(attacker + 0x14), 65534).to_bytes(2, "big"))
                    elif isinstance(fix, int):
                        write(attacker + 0x14, fix.to_bytes(2, "big"))
                    if bool(page()["animation"]) != animation:
                        call("ui.click", id="battle-animation"); time.sleep(.4)
                    call("ui.click", id="battle-confirm")
                    settled["trace"] = follow(defender, 240 if animation else 90)
                time.sleep(4)
                if name == "meikyo":
                    settled["morale"] = u16(watch[DOMON_PERSON] + 0x20)
                    settled["unit"] = u16(u32(attacker + 4) + 2)
                lines = log.new()
                got = unlocked(lines)
                expect = log.expected(expect); ok = got == expect
                if name == "meikyo":             # and the form really changed at the end of the action
                    ok = ok and settled["unit_before"] == GOD and settled["unit"] == GOD_H
                print(f"{'OK  ' if ok else 'FAIL'} {name} ({time.monotonic() - started:.0f}s): {sorted(got)} {settled}"
                      + ("" if ok else f" expected {sorted(expect)}"), flush=True)
                if not ok:
                    failures.append(name)
                    call("screenshot", path=(args.remote_dir + "\\" if remote else str(s.run) + "/") + f"{name}.png")
            except HostError as error:
                print(f"FAIL {name}: {error}", *log.new(), sep="\n    ", flush=True)
                failures.append(name)
                try:
                    call("screenshot", path=(args.remote_dir + "\\" if remote else str(s.run) + "/") + f"{name}.png")
                except HostError:
                    pass
    finally:
        tail = log.new()
        if tail:
            print("log after the last case:", *tail, sep="\n    ")
        if not args.attach:
            try:
                s.quit()
            except Exception as error:  # noqa: BLE001
                print("quit:", error)
    print(f"{len(todo) - len(failures)}/{len(todo)} cases passed" + (f"; failed: {', '.join(failures)}" if failures else ""))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
