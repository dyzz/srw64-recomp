#!/usr/bin/env python3
"""Plays every kind of rule in tools/achievements/srw64-recomp.json in the real game, docs/design/achievements.md §4.

The host runs with the library's Test Mode (RL_ACH_TEST), so nothing reaches RecompLauncher or an
account. Each case is a mini stage loaded at runtime (mini_stage.load from the title menu,
reached with title.reset after each case) on the scene its rule names, with the protagonist (`route`) and story variables
it needs; its turn-1 event wins (3D4A), so clears go through the game's own clear code, and
recruits are registered with 3D5A in the closing event or in the stage, as the original scripts do.
Gated rules get their wrong cases first (wrong stage, wrong variable), which must stay silent.
Parts and kills have no script command (parts drop in battle only), so the last cases write those
records in the intermission: they check the rule's addresses and comparisons, not how a player
gets there.

Every case's new unlocks must be exactly the expected ones.

    .venv/bin/python tools/achievements/check_live.py [--only NAME ...] [--out DIR]

Another machine's game (the Windows desktop): start it there with RL_ACH_TEST on this list and
RL_ACH_TEST_LOG at <remote-dir>\\rl.log, attach to it (a run directory with debug.json), then

    check_live.py --attach RUN --ssh HOST --remote-dir 'D:\\dir'

The stage files go over with scp and the log is read with ssh.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from recomp.debug.session import HostError, Session, run_keys  # noqa: E402

LIST = ROOT / "tools/achievements/srw64-recomp.json"
BRAD, MANAMI, ARK, SELAIN = 0, 1, 2, 3          # mini-stage `route` values
PARTS, PILOTS, PILOT_SIZE = 0x8015E990, 0x80172F40, 0x4C
UNITS, UNIT_SIZE, FUNDS = 0x8016A210, 0x54, 0x8010F5F4
CHAPTERS = 0x8010F5EF

OPENING = [{"op": "3DD0"}, {"op": "3D32", "args": [4]}, {"op": "3D4D"}, {"op": "3D65", "args": [17, 31]},
           {"op": "3D3B", "args": [1]}, {"op": "3D45", "args": [0]}, {"op": "3D38", "args": [20]}]


def join(person, unit=999):
    return [{"op": "3D5A", "args": [person, 0, unit, 500]}, {"op": "3D38", "args": [20]}]


def setvar(n, value):
    return [{"op": "3E13", "args": [n, value]}, {"op": "3D38", "args": [20]}]


def stage(name, slot, route=ARK, story_vars=None, in_stage=(), at_end=(), win_turn=1):
    """A one-turn stage on `slot`: the opening deploys group 0, turn 1 wins, the end goes to the intermission."""
    doc = {"schema": "srw64.mini-stage.v1", "name": f"ach-{name}", "note": "tools/achievements/check_live.py",
           "slot": slot, "map": 20, "route": route, "deployments_from": "base:stage_auxiliary:001e4268",
           "events": [{"name": "opening", "type": 12, "header": [0, 0, 0, 0], "commands": OPENING + list(in_stage)},
                      {"name": "turn-1", "type": 0, "header": [0, win_turn, 0, 0],
                       "commands": [{"op": "3DD0"}, {"op": "3D38", "args": [60]}, {"op": "3D4A"}]},
                      {"name": "ending", "type": 14, "header": [0, 0, 0, 0],
                       "commands": [{"op": "3DD0"}, *at_end, {"op": "3D4B", "args": [4]}]}]}
    if story_vars:
        doc["story_vars"] = {str(k): v for k, v in story_vars.items()}
    return doc


def cases():
    """(name, stage source or None, writes before the clear, writes in the intermission, expected titles)."""
    c = []
    add = lambda name, doc, expect, before=(), after=(): c.append((name, doc, list(before), list(after), set(expect)))
    # Stage clears. Direct entry starts at one chapter cleared; "Sortie!" wants the first clear.
    add("first-clear", stage("first-clear", 2), ["Sortie!"], before=[(CHAPTERS, "00")])
    add("s14-two", stage("s14-two", 14, ARK, at_end=join(999, 55) + join(999, 54)), ["The Two Halves Meet", "Flux"])
    add("s14-ark", stage("s14-ark", 14, ARK, at_end=join(999, 55) + join(999, 54) + join(999, 58)),
        ["Beyond 50%", "No One Left Behind"], before=[(PARTS + 2 * 3, "01")])     # Psycoframe held; the three kept
    add("s14-selain", stage("s14-selain", 14, SELAIN), ["Amid the Gunsmoke"])
    add("s9-brad", stage("s9-brad", 9, BRAD), ["Hot-Blooded Fighter"])
    add("s9-manami", stage("s9-manami", 9, MANAMI), ["Launch, Simurgh!"])
    for scene, title in ((28, "Reunion with the Master"), (30, "Daybreak"), (49, "House Divided"),
                         (61, "Turning Point"), (138, "Fall of the Galactic Empire"), (101, "Shadow over Axis"),
                         (89, "Wake from the Nightmare"), (134, "Devil Axis Stopped"), (105, "Screaming Space"),
                         (129, "Death Match on Lantau"), (80, "Hunting the Hunter"), (90, "Into the Muge Universe"),
                         (103, "Stay and Defend the Earth"), (82, "Desperate Measures")):
        add(f"s{scene}", stage(f"s{scene}", scene), [title])
    add("final-oz", stage("final-oz", 106, story_vars={10: 1}), ["The Future in Our Hands", "Soldier of OZ", "Real Robot Front"])
    add("final-ia", stage("final-ia", 106, story_vars={10: 0, 11: 0}), ["Freedom Fighters"])
    add("final-cp", stage("final-cp", 106, story_vars={10: 0, 11: 1}), ["Complete Pacifism"])
    add("final-brad", stage("final-brad", 106, BRAD, {10: 1}), ["Super Robot Spirit"])
    # Recruits. Brad, outside every rival's join stage and with their variables unset: the plain
    # recruits fire; the rivals, Rosamia and Kyral (all registered here too) must not.
    plain = [51, 9, 185, 56, 154, 266, 186, 182, 140, 54, 57, 284, 116, 115, 58, 53]
    gated = [29, 30, 31, 32, 59, 10, 52]                                           # Gato counts at S49 only
    at_end = [x for p in plain + gated for x in join(p)] + join(999, 264)          # Minerva X: the unit alone
    at_end += setvar(46, 0)                                                        # Schwarz counts at S137 only
    add("recruits", stage("recruits", 41, BRAD, {13: 0, 14: 0, 15: 0, 21: 0}, at_end=at_end),
        ["Across Enemy Lines", "Neo Sweden's Champion", "Pilot of the Bastole", "Four Survives", "Expert of Justice",
         "Taurus Pilot", "Changed Allegiance", "Fairy of the Byston Well", "Roze and the Zeron", "Elpeo Ple",
         "Sisters Reunited", "Quess Comes Home", "Double Spazer", "Kirika Joins", "From the Neo Zeon Side",
         "Gundam Mk-II Returns", "Minerva X"])
    add("rosamia", stage("rosamia", 41, ARK, {15: 0}, in_stage=join(59) + setvar(15, 1) + join(206)),
        ["Cyber Newtype", "Greimkaiser"])
    add("ehrlich", stage("ehrlich", 123, ARK, at_end=join(29)), ["Together from Here On"])
    add("rish", stage("rish", 40, SELAIN, {14: 2}, in_stage=join(30)), ["Sigroon"])
    add("kurtz", stage("kurtz", 124, BRAD, {21: 0}, at_end=setvar(21, 1) + join(31) + setvar(21, 2)),
        ["Time to Settle It"])
    add("aisha", stage("aisha", 57, MANAMI, {13: 2}, at_end=join(32)), ["A Partner from the Stars"])
    add("kyral", stage("kyral", 104, ARK, in_stage=join(10)), ["Mandala Gundam"])
    # The second set. Gato in S49's end events, Schwarz's variable in S137's, units by their numbers
    # (God Gundam H as a registered unit only checks the rule: in play it is Domon's morale).
    add("gato", stage("gato", 49, ARK, at_end=join(52)), ["Nightmare of Solomon"])
    add("schwarz", stage("schwarz", 137, ARK, at_end=setvar(46, 0)), ["The Shadow Lives"])
    add("units", stage("units", 41, ARK, at_end=join(999, 323) + join(999, 79) + join(999, 2) + join(999, 121)),
        ["Red Qubeley", "Neue Ziel", "Meikyo Shisui", "Endless Waltz"])
    add("meteor", stage("meteor", 41, ARK, at_end=[x for u in (116, 121, 125, 129, 131) for x in join(999, u)]),
        ["Operation Meteor"])
    add("full-tune", None, ["Full Tune"], after=[("unit-full", "")])
    add("ugly-duckling", None, ["Ugly Duckling"], after=[("unit-15", "")])
    add("ace-bonus", None, ["Ace Bonus"], after=[("pilot-kills", "0014")])
    add("veteran", None, ["Veteran"], after=[("pilot-level", "3C")])
    add("war-chest", None, ["War Chest"], after=[(FUNDS, "004C4B40")])
    # GAME OVER through the debug interface's game_over (what 3D4C does), on a map that never wins.
    add("game-over", stage("game-over", 20, ARK, win_turn=40), ["Mission Failed"], before=[("game-over", "")])
    # Parts and kills, written in the intermission one at a time.
    add("two-haros", None, ["Two Haros"], after=[(PARTS + 2 * 2, "02")])
    add("new-z", None, ["Super Alloy New Z"], after=[(PARTS + 2 * 14, "01")])
    add("every-part", None, ["Hangar Full of Parts"], after=[(PARTS + 2 * n, "01") for n in range(18) if n not in (2, 14)])
    add("ace", None, ["Ace of Aces"], after=[("pilot-kills", "0064")])
    return c


class Log:
    def __init__(self, path, ssh=None):
        self.path, self.ssh, self.seen = path, ssh, 0

    def text(self) -> str:
        if self.ssh:
            return subprocess.run(["ssh", self.ssh, f"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
                                   f"if (Test-Path -LiteralPath '{self.path}') {{ Get-Content -LiteralPath '{self.path}' -Encoding UTF8 }}"],
                                  capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
        return self.path.read_text(errors="replace") if self.path.exists() else ""

    def new(self) -> list[str]:
        lines = self.text().splitlines()
        fresh, self.seen = lines[self.seen:], len(lines)
        return fresh


def unlocked(lines):
    return {m.group(1) for line in lines if (m := re.search(r'Unlocked #\d+ "(.+?)"', line))}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="*", help="case names to run (default: all, in order)")
    parser.add_argument("--out", type=Path, default=ROOT / "build/recomp/achievements-live")
    parser.add_argument("--binary", help="host binary (default: this checkout's build)")
    parser.add_argument("--attach", help="a running game's run directory instead of launching one")
    parser.add_argument("--ssh", help="the host the attached game runs on (ssh name)")
    parser.add_argument("--remote-dir", help="a folder there for the stage files and the log (rl.log)")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    remote = bool(args.ssh)
    if remote and not (args.attach and args.remote_dir):
        parser.error("--ssh needs --attach and --remote-dir")
    log_path = args.out / "rl.log"
    if not args.attach:
        log_path.unlink(missing_ok=True)
    titles = {a["title"] for a in json.loads(LIST.read_text())["achievements"]}
    todo = [c for c in cases() if not args.only or c[0] in args.only]
    for _, _, _, _, expect in todo:
        assert expect <= titles, expect - titles
    if args.attach:
        s = Session.attach(args.attach)
    else:
        binary = args.binary or str(ROOT / "build/recomp/gfx-build/srw64-gfx-host")
        s = Session.launch(language="en", images="original", binary=binary,
                           env={"RL_ACH_TEST": str(LIST), "RL_ACH_TEST_LOG": str(log_path)})
    print("RUN", s.run, flush=True)
    log = Log(args.remote_dir.rstrip("\\") + "\\rl.log", args.ssh) if remote else Log(log_path)
    if remote:
        subprocess.run(["ssh", args.ssh, f"New-Item -ItemType Directory -Force '{args.remote_dir}\\stages' | Out-Null"], check=True,
                       capture_output=True)

    def word(address, size=1):
        return int.from_bytes(bytes.fromhex(s.client.call("memory.read", address=address, size=size)["hex"]), "big")

    def write(address, hex_):
        if address == "game-over":
            s.client.call("game_over", timeout_ms=90000)
            return
        if address in ("pilot-kills", "pilot-level"):                   # the first pilot in the table
            pilot = next((PILOTS + k * PILOT_SIZE for k in range(100) if word(PILOTS + k * PILOT_SIZE)), None)
            if pilot is None:                                           # a stage that registered units alone
                pilot = PILOTS
                s.client.call("memory.write", address=pilot, hex="0100" + "0024")   # in use, Kamille (36)
            address = pilot + (0x14 if address == "pilot-kills" else 5)
        elif address in ("unit-full", "unit-15"):                       # the first unit's five levels
            unit = next(UNITS + k * UNIT_SIZE for k in range(140) if word(UNITS + k * UNIT_SIZE))
            hex_ = f"{word(unit + 0x51) if address == 'unit-full' else 15:02x}" * 5
            address = unit + 0x4C
        s.client.call("memory.write", address=address, hex=hex_)

    def press(name):
        run_keys(s.client, [{"press": name}])

    failures = []
    try:
        def to_title():
            for _ in range(15):                                         # never press on the menu itself
                try:
                    s.wait(title_major=3, timeout=4); time.sleep(1); return
                except HostError:
                    # title.reset off the intermission lands on the original's debug menu
                    # (mode 1), cursor on TITLE: A picks it. Elsewhere START goes on.
                    press("z" if word(0x8015DA02) == 1 else "return")
            raise HostError("never reached the title menu")

        s.wait(timeout=300, vi=300)
        to_title()
        log.new()
        for name, doc, before, after, expect in todo:
            try:
                started = time.monotonic()
                if doc is not None:
                    path = args.out / f"{name}.json"
                    path.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n")
                    if remote:
                        # The other machine's host has no compiler: send it the compiled image.
                        image = args.out / f"{name}.image.json"
                        subprocess.run([sys.executable, str(ROOT / "tools/recomp/script_lab/mini_stage.py"), "compile",
                                        str(path), "--out", str(image)], check=True, capture_output=True)
                        path = image
                        there = args.remote_dir.rstrip("\\") + "\\stages\\" + path.name
                        subprocess.run(["scp", "-q", str(path), f"{args.ssh}:{there.replace(chr(92), '/')}"], check=True)
                        path = there
                    if (s.client.call("status").get("intro") or {}).get("title_major") != 3:
                        # mini_stage.load does not take the intermission (only the title or the map).
                        s.client.call("title.reset"); time.sleep(2); to_title()
                    _, cursor = s.events("mini_stage")
                    s.client.call("mini_stage.load", path=str(path))
                    # Writes go in once the new stage's map is up, well before its turn-1 event wins
                    # (the stage never reports `ready`: that wants an idle map).
                    deadline = time.monotonic() + 120
                    while True:
                        fresh, _ = s.events("mini_stage", since=cursor)
                        if any(e.get("action") == "map" for e in fresh) and word(0x8015DA02) == 3:
                            break
                        if time.monotonic() > deadline:
                            raise HostError(f"{name}: the stage never came up")
                        time.sleep(.3)
                    for address, hex_ in before:
                        write(address, hex_)
                    deadline = time.monotonic() + 240                       # win, the clear, the end event
                    while name != "game-over":
                        st = s.client.call("status")
                        if st["intermission_page"].get("visible") and time.monotonic() - started > 5:
                            break
                        if time.monotonic() > deadline:
                            raise HostError(f"{name}: never reached the intermission")
                        d = st.get("dialogue") or {}
                        if d.get("active") and not d.get("skipping"):
                            run_keys(s.client, [{"down": "e"}, {"press": "return", "hold_ms": 120}, {"up": "e"}])
                        elif word(0x8015DA02) != 3:
                            press("z")
                        time.sleep(.8)
                for address, hex_ in after:
                    write(address, hex_)
                    time.sleep(1.5)
                time.sleep(4)
                lines = log.new()
                got = unlocked(lines)
                ok = got == expect
                extra = [l for l in lines if "eaderboard" in l or "PROBLEM" in l]
                print(f"{'OK  ' if ok else 'FAIL'} {name} ({time.monotonic() - started:.0f}s): {sorted(got)}"
                      + ("" if ok else f" expected {sorted(expect)}"), *extra, sep="\n    ", flush=True)
                if not ok:
                    failures.append(name)
            except HostError as error:                                  # go on with the next case
                print(f"FAIL {name}: {error}", *log.new(), sep="\n    ", flush=True)
                failures.append(name)
    finally:
        tail = log.new()
        if tail:
            print("log after the last case:", *tail, sep="\n    ")
        try:
            if not args.attach:                                         # an attached game stays for a look
                s.quit()
        except Exception as error:   # noqa: BLE001
            print("quit:", error)
    print(f"{len(todo) - len(failures)}/{len(todo)} cases passed" + (f"; failed: {', '.join(failures)}" if failures else ""))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
