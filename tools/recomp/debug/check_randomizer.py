#!/usr/bin/env python3
"""Verify the randomizer in the running game (docs/design/randomizer.md).

Attaches (--run RUN) to a game at the title whose srw64.randomizer package is on, with an
empty save library, or launches one. The expected numbers are worked out here on their own
from the ROM and the seed, not read from the host.

1. New game, the third page: the die rolled again, skills as --skills says; the story starts and the
   story variables 176-199 hold the choices.
2. The first map: every pilot of ours has the spirits and skills of the seed.
3. GAME OVER and its retry, the turn autosave from the title: the same pilots.
4. The stage won, the intermission's autosave loaded from the title: the same.
5. The package off, the same save: the original's stats, and what a level adds to them is
   what it added to the randomized ones, stat by stat. On again: the randomized ones.
6. A new game rolled anew: others."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from recomp.debug.session import HostError, Session, run_keys

ROOT = Path(__file__).resolve().parents[3]
PILOTS, PILOT_SIZE = 0x80172F40, 0x4C
VARIABLES = 0x8015E818 + 2 * 22
MODE, MAP_STATE, PHASE = 0x8015DA02, 0x80172EB0, 0x8010F5E8
STATS = ("melee", "ranged", "evade", "hit", "reaction", "skill")

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--run", help="attach to this run instead of launching")
parser.add_argument("--started", action="store_true", help="with --run: the new game has already begun")
parser.add_argument("--skills", choices=("keep", "full"), default="full")
parser.add_argument("--rom", type=Path, default=ROOT / "rom.z64")
args = parser.parse_args()
rom = args.rom.read_bytes()

# --- What the seed gives, by docs/design/randomizer.md -------------------------------------
M = (1 << 64) - 1


def mix(x: int) -> int:
    x = (x + 0x9E3779B97F4A7C15) & M
    x = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & M
    x = ((x ^ (x >> 27)) * 0x94D049BB133111EB) & M
    return x ^ (x >> 31)


class Stream:
    def __init__(self, seed: int, use: int, record: int = 0):
        self.state = mix(mix(mix(seed) ^ use) ^ record)

    def below(self, n: int) -> int:
        self.state = (self.state + 0x9E3779B97F4A7C15) & M
        return mix(self.state) % n


def signed(at: int) -> int:
    return int.from_bytes(rom[at:at + 2], "big", signed=True)


PILOT_MAP, SPIRIT_MAP = 0x800CA9C4 - 0x80075610, 0x800CA6F4 - 0x80075610
RECORD = {p: signed(PILOT_MAP + 2 * p) for p in range(360)}
SPIRIT = {p: signed(SPIRIT_MAP + 2 * p) for p in range(360)}
WHO = sorted({RECORD[p] for p in range(360) if RECORD[p] >= 0 and SPIRIT[p] >= 0})


def stats(seed: int, record: int) -> list[int]:
    base = list(rom[0x7A1A0 + record * 16 + 1:0x7A1A0 + record * 16 + 7])
    lacking = sum(base) > 780
    rest = 1200 - sum(base) if lacking else sum(base) - 360
    if record not in WHO or not 360 <= sum(base) <= 1200:
        return base
    numbers = Stream(seed, 1, record)
    while True:
        cuts = sorted([0, rest] + [numbers.below(rest + 1) for _ in range(5)])
        parts = [b - a for a, b in zip(cuts, cuts[1:])]
        if max(parts) <= 140:
            return [200 - x if lacking else 60 + x for x in parts]


def spirits(seed: int, record: int) -> list[int]:
    pool, numbers = list(range(30)), Stream(seed, 2, record)
    for n in range(6):
        k = n + numbers.below(30 - n)
        pool[n], pool[k] = pool[k], pool[n]
    return pool[:6]


def skills(seed: int, how: str = args.skills) -> tuple[dict[int, int], dict[int, list[bytes]]]:
    """Record -> its skill byte, and its three rows of ten levels."""
    bits = {r: rom[0x7A1A0 + r * 16 + 15] for r in WHO}
    levels = {r: [rom[0x7B1B0 + r * 30 + row * 10:0x7B1B0 + r * 30 + row * 10 + 10] for row in range(3)] for r in WHO}
    for row, (use, mask) in enumerate(((3, 0x7C), (4, 1), (5, 2))):
        # On keep, who has Newtype, Enhanced or Holy Warrior stays out of the first row's draw.
        who = [r for r in WHO if r < 256 and not (how == "keep" and row == 0 and bits[r] & 0x38)]
        held, numbers = [(bits[r] & mask, levels[r][row]) for r in who], Stream(seed, use)
        for n in range(len(held), 1, -1):
            k = numbers.below(n)
            held[n - 1], held[k] = held[k], held[n - 1]
        for r, h in zip(who, held):
            bits[r] = bits[r] & ~mask | h[0]
            levels[r][row] = h[1]
    return bits, levels


# --- The game --------------------------------------------------------------------------------
if args.run:
    s = Session.attach(args.run)
else:
    work = ROOT / "build/recomp/randomizer-check" / time.strftime("%Y%m%dT%H%M%S")
    (work / "saves").mkdir(parents=True)
    shutil.copytree(ROOT / "config/recomp/mods/randomizer", work / "mods/srw64.randomizer")
    manifest = json.loads((work / "mods/srw64.randomizer/mod.json").read_text())
    manifest["game"] = "*"   # a development build still calls itself the last release
    (work / "mods/srw64.randomizer/mod.json").write_text(json.dumps(manifest, ensure_ascii=False))
    s = Session.launch(language="zh-Hans", images="original",
                       env={"SRW64_SAVE_LIBRARY": str(work / "saves"), "SRW64_MODS_DIR": str(work / "mods")})
out = Path(s.run)
print("RUN", s.run, flush=True)
checks = []


def check(name: str, passed, state="") -> None:
    checks.append({"check": name, "passed": bool(passed), "state": state})
    (out / "randomizer-checks.json").write_text(json.dumps(checks, ensure_ascii=False, indent=2) + "\n")
    print(name, "PASS" if passed else "FAIL", json.dumps(state, ensure_ascii=False)[:500], flush=True)
    assert passed, name


def status() -> dict:
    return s.client.call("status")


def mem(address: int, size: int) -> bytes:
    return bytes.fromhex(s.client.call("memory.read", address=address, size=size)["hex"])


def keys(*names: str, pause: float = .35, hold: int = 80) -> None:
    for name in names:
        run_keys(s.client, [{"press": name, "hold_ms": hold}])
        time.sleep(pause)


def shot(name: str) -> None:
    taken = s.client.call("screenshot")
    shutil.copy(s.local_file(taken["path"]), out / f"{name}.png")


def until(test, timeout: float, what: str, press: tuple[str, ...] = (), every: float = .3):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if value := test():
            return value
        if press:
            keys(*press)
        time.sleep(every)
    shot("stuck")
    st = status()
    raise AssertionError(f"timed out: {what} " + json.dumps({k: st.get(k) for k in ("vi", "intro", "dialogue", "name_page", "save_page", "title_page", "quick_load")}, ensure_ascii=False)[:900])


def idle() -> bool:
    return mem(MODE, 1)[0] in (3, 0xB, 0x11) and mem(MAP_STATE, 1)[0] == 5 and mem(PHASE, 1)[0] == 1 and status()["quick_load"]["stage"] == "idle"


def pilots() -> dict[int, dict]:
    raw, out = mem(PILOTS, 100 * PILOT_SIZE), {}
    for i in range(100):
        p = raw[i * PILOT_SIZE:(i + 1) * PILOT_SIZE]
        if p[0]:
            out[int.from_bytes(p[2:4], "big")] = {
                "level": p[5], "spirits": list(p[0x0B:0x0B + min(p[0x0A], 6)]), "bits": p[0x36] & 0x7F, "skills": list(p[6:9]),
                "stats": [int.from_bytes(p[0x22 + 2 * k:0x24 + 2 * k], "big") for k in range(6)]}
    return out


def same(a: dict, b: dict) -> bool:
    return bool(a) and all(all(a[p][k] == b[p][k] for k in ("stats", "spirits", "bits", "skills")) for p in a if p in b) and set(a) & set(b) != set()


def title() -> None:
    """The title's menu: START past the logo, the demo and "press START"."""
    until(lambda: status()["intro"].get("title_major") == 3, 120, "the title menu", press=("return",), every=2)
    time.sleep(2)


def back_to_title() -> None:
    s.client.call("title.return")
    until(lambda: status()["quick_load"]["stage"] == "idle" and mem(MODE, 1)[0] in (1, 7), 60, "the title")
    title()


def load_list() -> None:
    """The title's load list. A busy machine can lose a press: two of the three stop on
    CONTINUE, which does nothing without a suspend save, and one more reaches LOAD."""
    def shown() -> bool:
        end = time.monotonic() + 5
        while time.monotonic() < end:
            page = status()["save_page"]
            if page.get("visible") and page.get("screen") == "slots":
                return True
            time.sleep(.3)
        return False
    keys("right", "right", "right", pause=1.5)
    for again in ((), (), ("right",)):
        keys(*again, "return", pause=1.5)
        if shown():
            return
    shot("stuck")
    raise AssertionError("no load list")


def load(kind: str) -> None:
    """The newest autosave of a kind, from the title's load list."""
    load_list()
    for _ in range(24):
        page = status()["save_page"]
        row = page["slots"][page["cursor"] % 2]   # two rows a page
        if page["cursor"] >= 2 and row.get("kind") == kind:
            break
        keys("down")
    else:
        raise AssertionError(f"no {kind} autosave in the list")
    keys("z", pause=.8)
    keys("z", pause=2)


def loaded_intermission() -> None:
    """A press too many would open the intermission's own save page: only on the title's list."""
    def shown() -> bool:
        now = status()
        if now["save_page"].get("visible") and now["save_page"].get("context") == "title":
            keys("z")
        return now["intermission_page"].get("visible", False)
    until(shown, 90, "the loaded intermission", every=1.5)


def seed_of(word: bytes) -> int:
    return int.from_bytes(word, "big") & 0x7FFFFFF


def new_game(name: str) -> None:
    title()
    keys("return", pause=2)
    until(lambda: status()["name_page"].get("visible"), 240, "the protagonist page", press=("e+return", "z"), every=.5)
    time.sleep(1)
    keys("return", pause=1.5)
    until(lambda: status()["name_page"].get("person") == 2 and status()["name_page"].get("active"), 20, "the review")
    keys("return", pause=1)
    check("third page", status()["name_page"].get("visible"), "the review's confirmation does not start the story")
    keys("down", "down", *(["right"] if args.skills == "full" else []), pause=.3)   # skills: from keep
    keys("down", "z", pause=.3)                      # the die, rolled
    shot(f"rolling-{name}")
    time.sleep(1)
    shot(f"page-{name}")
    s.client.call("ui.click", id="next")
    until(lambda: not status()["name_page"].get("visible"), 30, "the story")


def reach_map() -> None:
    # The state bytes can read as idle before the stage loads: our pilots are there after.
    until(lambda: idle() and pilots(), 420, "the first map's idle", press=("e+return", "z"), every=.4)
    time.sleep(1)


def matches(seed: int, where: str, found: dict) -> None:
    (bits, levels), wrong = skills(seed), []
    for p, now in found.items():
        if SPIRIT[p] < 0:
            continue
        if now["spirits"] != spirits(seed, SPIRIT[p])[:len(now["spirits"])]:
            wrong.append((p, "spirits", now["spirits"], spirits(seed, SPIRIT[p])))
        if (r := RECORD[p]) < 256:
            # A skill's level: how many of its nine thresholds the pilot's level has reached.
            # Without the skill it stays 0 (800A7F8C); one record has a shield row and no skill.
            held = bits[r] & 0x7F
            reached = [sum(0 < at <= now["level"] for at in row[:9]) if held & mask else 0
                       for row, mask in zip(levels[r], (0x7C, 1, 2))]
            if now["bits"] != held or now["skills"] != reached:
                wrong.append((p, "skills", [now["bits"], now["skills"]], [held, reached]))
    check(where, found and not wrong, wrong or {p: [now["level"], now["spirits"], now["bits"], now["stats"]] for p, now in found.items()})


for _ in range(30):   # a first start is still making its pipelines
    try:
        status()
        break
    except HostError:
        s.client.close()
        time.sleep(2)
s.wait(vi=300, timeout=300)
if not args.started:
    new_game("first")
word = mem(VARIABLES, 6)
value, seed = int.from_bytes(word, "big"), seed_of(word)
check("variables", seed_of(word) < 100000000 and value >> 27 & 0xF == 1 | 2 | ("off", "keep", "full").index(args.skills) << 2, word.hex())
reach_map()
check("variables after the reset", mem(VARIABLES, 6) == word, mem(VARIABLES, 6).hex())
first = pilots()
matches(seed, "first map", first)
shot("map")

s.client.call("game_over")
time.sleep(3)
until(idle, 240, "the map after the retry", press=("z",), every=1)
check("retry", same(first, pilots()) and mem(VARIABLES, 6) == word)

back_to_title()
load("turn")
until(idle, 90, "the turn autosave's map")
check("turn autosave", same(first, pilots()) and mem(VARIABLES, 6) == word)

s.client.call("victory")
until(lambda: status()["intermission_page"].get("visible"), 600, "the intermission", press=("e+return", "z"), every=.5)
time.sleep(2)
after = pilots()
matches(seed, "intermission", after)

back_to_title()
load("intermission")
loaded_intermission()
check("intermission autosave", same(after, pilots()) and mem(VARIABLES, 6) == word)


def package(name: str) -> None:
    """On the title: the MOD page's switch of the package, off or on."""
    s.client.call("ui.click", id="mod-open")
    time.sleep(1.2)
    s.client.call("ui.click", id="mod-page:installed")
    time.sleep(.8)
    s.client.call("ui.click", id="mod-toggle:srw64.randomizer")
    time.sleep(1.5)
    shot(name)
    s.client.call("ui.click", id="settings-close")
    time.sleep(1)


def load_intermission() -> dict:
    load("intermission")
    loaded_intermission()
    return pilots()


back_to_title()
package("package-off")
plain = load_intermission()
bad = []
for p, was in plain.items():
    if SPIRIT[p] < 0:
        continue
    record = RECORD[p]
    base = list(rom[0x7A1A0 + record * 16 + 1:0x7A1A0 + record * 16 + 7])
    original = [rom[0x7CFB0 + SPIRIT[p] * 12 + 2 * n + 1] for n in range(6)]
    grown = [now - b for now, b in zip(was["stats"], base)]
    random_grown = [now - b for now, b in zip(after[p]["stats"], stats(seed, record))]
    if grown != random_grown or was["spirits"] != original[:len(was["spirits"])]:
        bad.append((p, was, base, after[p], stats(seed, record)))
check("package off: the original numbers", plain and not bad and not same(plain, after), bad or {p: was["stats"] for p, was in plain.items()})
check("package off: the save keeps its choices", mem(VARIABLES, 6) == word)
back_to_title()
package("package-on")
check("package on again", same(after, load_intermission()))
back_to_title()
new_game("second")
reach_map()
other = pilots()
second = seed_of(mem(VARIABLES, 6))
check("another roll", second != seed, [seed, second])
matches(second, "another seed", other)
check("another seed gives others", not same(first, other))
print("ALL", len(checks), "PASS", flush=True)
s.quit()
