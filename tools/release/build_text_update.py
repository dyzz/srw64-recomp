#!/usr/bin/env python3
"""The text update: the whole text, file by file, for every release's game.

docs/design/text-updates.md. The game's update check reads /latest.json; its `text` section
(web/src/data/text-update.json) names the newest list, web/public/text/text-r<N>.json:

  {"schema": "srw64.text-update.v1", "revision": N, "oldest": "0.5.3", "release": "0.5.4", "date",
   "commit", "notes": {zh, tw, en, ja}, "files": {path: {"hash": 12 hex digits, "bytes": size}}}

and the files the website keeps are web/public/text/files/<hash>.z, zlib-compressed. The paths:

  dialogue/<locale>/<file>.txt   a dialogue file, whole
  locales/<locale>.json          {"entries": {key: target}, "ui": {key: text}}: the locale's
                                 data-text entries and UI labels, all of them (the game takes
                                 only the labels it has)
  library-names.json             the Library's names

Every file is listed: the list is the whole text. A game reads the dialogue files its bundled
text has the same from there, copies those its installed update has, and downloads the rest;
so the website keeps only what differs from some release's bundled text, every locale catalog
and the Library names (the game has those in another form), not all of it.

The list serves the releases from `oldest` to `release`. `release` is the newest release the
commit holds: a game newer than that ships newer text and leaves the list. `oldest` is the first
release with the text update (0.5.3) unless --oldest says later: an older game leaves the list,
and the website no longer keeps what only it would need.

Everything is read from a commit (HEAD by default), so the list is the text as committed.
Before writing, the commit's dialogue files load with no problems and its locale catalogs
compile against the ROM's records (the checks the game and the importer make).

    .venv/bin/python tools/release/build_text_update.py --notes notes.json

notes.json: {"zh": "…", "tw": "…", "en": "…", "ja": "…"}, one line for the About page.
Then deploy the website (docs/guide/release.md, "Text only").
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "src"))

SCHEMA = "srw64.text-update.v1"
SITE = "https://srw64.dreamquest.club"
DATA = ROOT / "web/src/data/text-update.json"
PUBLIC = ROOT / "web/public/text"
PROFILE = "config/recomp/profiles/play-profile.json"
DIALOGUE = "content/dialogue"
LIBRARY = "content/locales/library-names.json"
NOTE_LANGUAGES = ("zh", "tw", "en", "ja")
# A file's name and check: the first hex digits of its SHA-256. About 1200 files, so 48
# bits leave no collision to fear; the list itself is checked whole (its sha256 in latest.json).
HASH_DIGITS = 12
# The first release that reads text updates: the oldest a list can serve.
FIRST_RELEASE = "0.5.3"
# Lists kept on the website: the newest, and the one before for a game that read it just
# before the deploy. Their files stay; the rest go.
KEPT = 2


def git(*args: str, data: bool = False):
    result = subprocess.run(["git", "-C", str(ROOT), *args], check=True, capture_output=True)
    return result.stdout if data else result.stdout.decode()


def blobs(revision: str, prefix: str) -> dict[str, str]:
    """{path: blob id} for the files under `prefix` at `revision`."""
    listed = git("ls-tree", "-r", "-z", revision, "--", prefix)
    found = {}
    for row in listed.split("\0"):
        if row:
            meta, path = row.split("\t", 1)
            found[path] = meta.split()[2]
    return found


def show(revision: str, path: str) -> bytes:
    return git("show", f"{revision}:{path}", data=True)


def version_key(version: str) -> tuple[int, ...]:
    return tuple(int(part) for part in version.split("."))


def short_hash(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()[:HASH_DIGITS]


def release(commit: str) -> str:
    """The newest release tag the commit holds, as a version."""
    tag = git("describe", "--tags", "--abbrev=0", "--match", "v[0-9]*.[0-9]*.[0-9]*", commit).strip()
    return tag[1:]


def releases(oldest: str, newest: str) -> list[str]:
    """The release tags from `oldest` to `newest`, oldest first."""
    tags = [tag for tag in git("tag", "--list", "v[0-9]*.[0-9]*.[0-9]*").split() if tag[1:].replace(".", "").isdigit()]
    found = [tag for tag in tags if version_key(oldest) <= version_key(tag[1:]) <= version_key(newest)]
    return sorted(found, key=lambda tag: version_key(tag[1:]))


def text_files(revision: str) -> dict[str, bytes]:
    """{path in the list: bytes} for the text at `revision`."""
    profile = json.loads(show(revision, PROFILE))
    files: dict[str, bytes] = {}
    for path in blobs(revision, DIALOGUE):
        parts = path.split("/")
        if len(parts) >= 4 and parts[2] in profile["locales"] and path.endswith(".txt"):
            files["dialogue/" + "/".join(parts[2:])] = show(revision, path)
    catalogs = {locale: json.loads(show(revision, source)) for locale, source in profile["locales"].items()}
    ja = catalogs["ja"]
    for locale, catalog in catalogs.items():
        # The labels as the game sees them: Japanese under the locale's own, and for Korean
        # English's between (docs/design/korean.md).
        below = catalogs[catalog["fallback"]]["ui"] if "fallback" in catalog else {}
        slim = {"entries": dict(sorted((row["key"], row["target"]) for row in catalog["entries"])),
                "ui": dict(sorted({**ja["ui"], **below, **catalog["ui"]}.items()))}
        files[f"locales/{locale}.json"] = (json.dumps(slim, ensure_ascii=False, indent=1) + "\n").encode()
    try:
        files["library-names.json"] = show(revision, LIBRARY)
    except subprocess.CalledProcessError:
        pass
    return files


def path_locale(path: str) -> str:
    """The locale of "dialogue/<locale>/…" and "locales/<locale>.json", else ""."""
    if path.startswith("dialogue/"):
        return path.split("/")[1]
    if path.startswith("locales/"):
        return path[len("locales/"):-len(".json")]
    return ""


def check(commit: str, rom: Path) -> None:
    """The commit's text as the game would read it: no problem anywhere, or no update."""
    from srw64_native.catalog import compile_locale, source_catalog
    from srw64_native.dialogue_text import load
    sources, hashes, _ = source_catalog(ROOT, rom)
    profile = json.loads(show(commit, PROFILE))
    problems = []
    with tempfile.TemporaryDirectory() as scratch:
        tree = Path(scratch)
        for path in blobs(commit, DIALOGUE):
            target = tree / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(show(commit, path))
        for locale in profile["locales"]:
            _, _, found = load([tree / DIALOGUE / locale], sources)
            problems += [f"{locale}/{problem}" for problem in found]
    for locale, source in profile["locales"].items():
        try:
            compile_locale(json.loads(show(commit, source)), sources, hashes)
        except ValueError as error:
            problems.append(f"{locale}: {error}")
    if problems:
        raise SystemExit("The text has problems; no update:\n  " + "\n  ".join(map(str, problems[:40])))


def build(commit: str, revision: int, date: str, notes: dict, oldest: str) -> tuple[bytes, dict[str, bytes]]:
    """The list's bytes and {hash: compressed file} for the files the website keeps."""
    newest = release(commit)
    served = releases(oldest, newest)
    if not served:
        raise SystemExit(f"No release from {oldest} to {newest}: a list serves releases that read text updates")
    # What each served release ships, as the game finds it: its dialogue files.
    shipped = [{path: data for path, data in text_files(tag).items() if path.startswith("dialogue/")} for tag in served]
    # A language no served release has (zh-Hant-HK before the release that brings it) is
    # left out: no program could read it, and the website would keep every file of it.
    known = set().union(*(json.loads(show(tag, PROFILE))["locales"] for tag in served))
    rows, stored, seen = {}, {}, {}
    for path, data in sorted(text_files(commit).items()):
        if (locale := path_locale(path)) and locale not in known:
            continue
        digest = short_hash(data)
        if seen.setdefault(digest, data) != data:
            raise SystemExit(f"Two files share the hash {digest}; use more digits")
        rows[path] = {"hash": digest, "bytes": len(data)}
        if not path.startswith("dialogue/") or any(files.get(path) != data for files in shipped):
            stored[digest] = zlib.compress(data, 9)
    about = {"schema": SCHEMA, "revision": revision, "oldest": served[0][1:], "release": newest, "date": date,
             "commit": git("rev-parse", commit).strip(), "notes": notes, "files": rows}
    return (json.dumps(about, ensure_ascii=False, indent=1) + "\n").encode(), stored


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--commit", default="HEAD", help="the text to list (default HEAD)")
    parser.add_argument("--notes", type=Path, help='JSON {"zh","tw","en","ja"}: the one-line note the About page shows')
    parser.add_argument("--revision", type=int, help="default: one more than the listed one, else 1")
    parser.add_argument("--date", default=datetime.date.today().isoformat())
    parser.add_argument("--oldest", default=FIRST_RELEASE, help=f"the oldest release the list serves (default {FIRST_RELEASE})")
    parser.add_argument("--rom", type=Path, default=ROOT / "rom.z64", help="the JP ROM, for the checks")
    parser.add_argument("--dry-run", action="store_true", help="list what would go in, write nothing")
    args = parser.parse_args()
    if not args.rom.is_file():
        raise SystemExit(f"No ROM at {args.rom}: the checks need it")
    check(args.commit, args.rom)
    if args.dry_run:
        data, stored = build(args.commit, 0, args.date, {}, args.oldest)
        about = json.loads(data)
        print(f"{len(about['files'])} files, {len(stored)} kept on the website ({sum(map(len, stored.values()))} bytes compressed), "
              f"for releases {about['oldest']} to {about['release']}")
        return 0
    if not args.notes:
        raise SystemExit("--notes is required")
    notes = json.loads(args.notes.read_text(encoding="utf-8"))
    if set(notes) != set(NOTE_LANGUAGES) or not all(isinstance(v, str) and v.strip() for v in notes.values()):
        raise SystemExit(f"--notes needs a line for each of {', '.join(NOTE_LANGUAGES)}")
    listed = json.loads(DATA.read_text()) if DATA.exists() else {}
    revision = args.revision or listed.get("revision", 0) + 1
    data, stored = build(args.commit, revision, args.date, notes, args.oldest)
    (PUBLIC / "files").mkdir(parents=True, exist_ok=True)
    name = f"text-r{revision}.json"
    (PUBLIC / name).write_bytes(data)
    for digest, packed in stored.items():
        (PUBLIC / "files" / f"{digest}.z").write_bytes(packed)
    # The newest lists stay, with every file one of them names.
    lists = sorted(PUBLIC.glob("text-r*.json"), key=lambda path: int(path.stem.removeprefix("text-r")), reverse=True)
    kept = set()
    for path in lists[:KEPT]:
        kept |= {row["hash"] for row in json.loads(path.read_text(encoding="utf-8"))["files"].values()}
    for path in lists[KEPT:]:
        path.unlink()
    for path in (PUBLIC / "files").glob("*.z"):
        if path.stem not in kept:
            path.unlink()
    DATA.write_text(json.dumps({"revision": revision, "date": args.date, "url": f"{SITE}/text/{name}", "bytes": len(data),
                                "sha256": hashlib.sha256(data).hexdigest()}, indent=2) + "\n")
    packed = sum(len(value) for value in stored.values())
    about = json.loads(data)
    print(f"{PUBLIC / name}: r{revision}, {len(about['files'])} files, {len(stored)} kept on the website ({packed} bytes compressed), "
          f"for releases {about['oldest']} to {about['release']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
