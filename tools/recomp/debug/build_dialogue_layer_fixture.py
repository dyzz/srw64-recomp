#!/usr/bin/env python3
"""Build an isolated, offline text-update/MOD/player fixture. Never installs or publishes it."""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "src"))
from srw64_native.dialogue_text import catalog_line, compile_entry, parse  # noqa: E402


def marked_file(path: Path, marker: str, keys: set[str] | None = None) -> str:
    entries, problems = parse(path.read_text(encoding="utf-8"))
    if problems:
        raise ValueError(str(problems))
    text: list[str] = []
    for original in entries:
        if keys is not None and original.key not in keys:
            continue
        entry = copy.deepcopy(original)
        source = "<STOP>".join("<BR>".join(catalog_line(line) for line in page.source)
                               for page in entry.pages) + "<END>"
        if compile_entry(entry, None if entry.key.startswith("intro:") else source) is None:
            continue
        text.append("@" + (entry.key if entry.key.startswith("intro:") else str(int(entry.key.split("_")[1]))))
        for n, page in enumerate(entry.pages):
            if n:
                text.append("---")
            text.extend(("> * " if page.source_options else "> ") + line for line in page.source)
            text.extend(("* " if option else "\\") + marker + line
                        for line, option in zip(page.target, page.target_options, strict=True))
    return "\n".join(text) + "\n"


def build(output: Path, version: str) -> None:
    # Refuse any existing destination; the tool cannot overwrite a real game/user folder.
    output.mkdir(parents=True, exist_ok=False)
    files: dict[str, dict[str, str | int]] = {}
    pack = output / "text/r900001"
    for locale in ("en", "zh-Hant"):
        # The same actual story/battle records the native regression selects.
        parts = [marked_file(ROOT / f"content/dialogue/{locale}/intro.txt", "[QA-UPDATE] ")]
        for category, key in (("story", "base:t00_17350"), ("battle", "base:t00_05799")):
            for path in sorted((ROOT / f"content/dialogue/{locale}/{category}").glob("*.txt")):
                value = marked_file(path, "[QA-UPDATE] ", {key})
                if value.strip():
                    parts.append(value)
                    break
        relative = f"dialogue/{locale}/qa-layer.txt"
        data = "\n".join(parts).encode("utf-8")
        target = pack / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        files[relative] = {"hash": hashlib.sha256(data).hexdigest()[:12], "bytes": len(data)}
    manifest = {"schema": "srw64.text-update.v1", "revision": 900001,
                "oldest": version, "release": version, "date": "2026-11-30",
                "notes": {"en": "OFFLINE QA ONLY: parent-language dialogue layers"}, "files": files}
    (pack / "text.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (pack / "kept.json").write_text(json.dumps({"version": version, "files": list(files)}) + "\n", encoding="utf-8")
    for locale in ("zh-Hant-HK", "ko"):
        # Override only intro:5506, so the other pages still exercise fallback inheritance.
        for base, marker in ((output / "player/dialogue", "[QA-PLAYER] "),
                             (output / "mods/qa.dialogue-layers/dialogue", "[QA-MOD] ")):
            target = base / locale / "qa-layer.txt"
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(marked_file(ROOT / f"content/dialogue/{locale}/intro.txt", marker, {"intro:5506"}), encoding="utf-8")
    mod = {"schema": "srw64.mod.v1", "id": "qa.dialogue-layers", "version": "0.1.0",
           "name": {"en": "Offline dialogue layer QA"}, "authors": ["QA"],
           "license": "CC-BY-NC-4.0", "game": ">=0.5.3"}
    (output / "mods/qa.dialogue-layers/mod.json").write_text(json.dumps(mod, indent=2) + "\n", encoding="utf-8")
    print(output)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--version", required=True, help="Exact SRW64_VERSION of the private test build")
    args = parser.parse_args()
    if not args.version or any(not part.isdigit() for part in args.version.split(".")):
        parser.error("--version must be a numeric dotted program version")
    build(args.out, args.version)


if __name__ == "__main__":
    main()
