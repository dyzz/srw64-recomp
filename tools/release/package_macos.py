#!/usr/bin/env python3
"""Build-side macOS bundle staging. Never used by the player's application.

Copies only a named executable, its linked dependencies, explicit notices, the
dialogue text, the prepared fonts and, for a full-HD build, the HD folder made by
tools/release/prepare_hd_bundle.py. Never copies the repository, ROM, imported
content cache or saves.
An ad-hoc signature permits local testing; it is NOT Developer ID/notarization.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from language_art import copy_language_art  # noqa: E402

MACHO_MAGIC = {bytes.fromhex(value) for value in (
    "feedface", "cefaedfe", "feedfacf", "cffaedfe", "cafebabe", "bebafeca", "cafebabf", "bfbafeca")}
EXECUTABLE = "srw64-gfx-host"
ICON = Path(__file__).resolve().parents[2] / "src/host/macos/Marchwind64.icns"
# The one ROM the game runs (config/recomp/rom-variants.json), checked before --rom bundles it.
ROM_SHA256 = json.loads((Path(__file__).resolve().parents[2] / "config/recomp/rom-variants.json").read_text())["variants"]["jp"]["sha256"]


def run(command: list[str]) -> str:
    return subprocess.run(command, check=True, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT).stdout


def version_tuple(value: str) -> tuple[int, int, int]:
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", value):
        raise ValueError(f"Invalid numeric version: {value}")
    pieces = [int(item) for item in value.split(".")]
    return tuple((pieces + [0, 0])[:3])


def macho_files(bundle: Path) -> list[Path]:
    files = []
    for path in sorted(bundle.rglob("*")):
        if path.is_symlink():
            if not path.resolve().is_relative_to(bundle.resolve()):
                raise ValueError(f"Bundle symlink escapes: {path}")
            continue
        if path.is_file():
            with path.open("rb") as stream:
                if stream.read(4) in MACHO_MAGIC:
                    files.append(path)
    return files


def load_commands(text: str) -> tuple[list[str], list[str]]:
    """Read LC_RPATH and deployment versions from every Mach-O slice."""
    paths, versions = [], []
    command = ""
    for line in text.splitlines():
        value = line.strip()
        if value.startswith("cmd "):
            command = value[4:]
        elif command == "LC_RPATH" and value.startswith("path "):
            paths.append(value[5:].rsplit(" (offset ", 1)[0])
        elif command == "LC_BUILD_VERSION" and value.startswith("minos "):
            versions.append(value.split()[1])
        elif command == "LC_VERSION_MIN_MACOSX" and value.startswith("version "):
            versions.append(value.split()[1])
    return paths, versions


def check_deployment(files: list[Path], minimum: str) -> None:
    declared = version_tuple(minimum)
    for binary in files:
        _, versions = load_commands(run(["/usr/bin/otool", "-l", str(binary)]))
        if not versions:
            raise ValueError(f"Cannot establish macOS deployment target: {binary}")
        if any(version_tuple(value) > declared for value in versions):
            raise ValueError(f"{binary.name} requires macOS {max(versions, key=version_tuple)}; "
                             f"bundle declares {minimum}. Rebuild with the matching deployment target.")


def strip_external_rpaths(files: list[Path]) -> None:
    for binary in files:
        paths, _ = load_commands(run(["/usr/bin/otool", "-l", str(binary)]))
        # fixup_bundle first rewrites linked dependencies to the embedded copies.
        # Remove build/Homebrew RPATHs rather than leaving loader search paths
        # pointing at the developer's machine. verify_app runs again afterwards.
        for path in dict.fromkeys(paths):
            if not path.startswith(("@loader_path", "@executable_path")):
                run(["/usr/bin/install_name_tool", "-delete_rpath", path, str(binary)])


def sign_bundle(bundle: Path, files: list[Path], identity: str) -> None:
    flags = ["--timestamp=none"] if identity == "-" else ["--timestamp", "--options", "runtime"]
    nested = [path for path in bundle.rglob("*") if path.is_dir() and not path.is_symlink()
              and path.suffix in (".framework", ".bundle", ".xpc", ".app")]
    # Sign inside out. --deep is for final verification, not a substitute for
    # explicitly signing every nested object after install_name_tool changes.
    for path in sorted(files, key=lambda p: len(p.parts), reverse=True):
        run(["/usr/bin/codesign", "--force", "--sign", identity, *flags, str(path)])
    for path in sorted(nested, key=lambda p: len(p.parts), reverse=True):
        run(["/usr/bin/codesign", "--force", "--sign", identity, *flags, str(path)])
    run(["/usr/bin/codesign", "--force", "--sign", identity, *flags, str(bundle)])
    run(["/usr/bin/codesign", "--verify", "--deep", "--strict", str(bundle)])


def replace_icu_data(bundle: Path, data: Path, minimum: str) -> None:
    """ICU's data library rebuilt from the subset the game uses (icu_data.py), same install name."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import icu_data
    found = [path for path in (bundle / "Contents/Frameworks").glob("libicudata.*.dylib") if not path.is_symlink()]
    if len(found) != 1:
        raise ValueError(f"Expected one ICU data library in the bundle, found {len(found)}")
    install_name = run(["/usr/bin/otool", "-D", str(found[0])]).splitlines()[-1].strip()
    major = found[0].name.split(".")[1]
    found[0].unlink()
    icu_data.library(data.read_bytes(), major, found[0], install_name, minimum)


def stage_bundle(binary: Path, output: Path, *, version: str = "0.3.5", minimum: str = "14.0",
                 identity: str = "-", notices: tuple[Path, ...] = (), cmake: str = "cmake",
                 search_dirs: tuple[Path, ...] = (), runtime_libraries: tuple[Path, ...] = (),
                 dialogue: Path | None = None, fonts: Path | None = None, hd: Path | None = None, filters: Path | None = None,
                 rom: Path | None = None, icu_data: Path | None = None) -> Path:
    if sys.platform != "darwin":
        raise ValueError("macOS packaging must run on macOS")
    # A fix release has a fourth number (0.5.4.1): CFBundleVersion takes it whole, as other
    # apps' build numbers do, and CFBundleShortVersionString, at most three, the first three.
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,3}", version):
        raise ValueError(f"Invalid numeric version: {version}")
    short_version = ".".join(version.split(".")[:3])
    version_tuple(minimum)
    binary = binary.resolve(strict=True)
    output = output.absolute()
    if output.suffix != ".app" or any(c in str(output) + str(binary) for c in ";\n\r"):
        raise ValueError("Output must be a .app path without CMake list/control separators")
    if output.exists() or output.is_symlink():
        raise FileExistsError(f"Refusing to overwrite {output}")
    if not binary.is_file():
        raise ValueError("Input must be a compiled Mach-O executable, not a script")
    with binary.open("rb") as stream:
        if stream.read(4) not in MACHO_MAGIC:
            raise ValueError("Input must be a compiled Mach-O executable, not a script")
    resolved_notices = [path.resolve(strict=True) for path in notices]
    if any(not path.is_file() or path.suffix.lower() not in (".txt", ".md", "") for path in resolved_notices):
        raise ValueError("Notices must be explicit plain-text license files")
    searches = [binary.parent, *(path.resolve(strict=True) for path in search_dirs)]
    if any(not path.is_dir() or any(c in str(path) for c in ";\n\r") for path in searches):
        raise ValueError("Dependency search directories must be directories without CMake separators")
    runtime = []
    names = set()
    for path in runtime_libraries:
        source = path.resolve(strict=True)
        if path.suffix != ".dylib" or path.name in names or any(c in str(source) + path.name for c in ";\n\r"):
            raise ValueError("Runtime libraries must have unique dylib names without CMake separators")
        with source.open("rb") as stream:
            if stream.read(4) not in MACHO_MAGIC:
                raise ValueError("Runtime library must be a Mach-O dylib")
        names.add(path.name)
        runtime.append((path.name, source))
        searches.append(source.parent)
    script = Path(__file__).with_suffix(".cmake")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".srw64-stage-", dir=output.parent) as work:
        staged = Path(work) / output.name
        macos = staged / "Contents/MacOS"
        resources = staged / "Contents/Resources"
        macos.mkdir(parents=True)
        resources.mkdir()
        executable = macos / EXECUTABLE
        shutil.copy2(binary, executable)
        executable.chmod(0o755)
        info = {
            "CFBundleExecutable": EXECUTABLE, "CFBundleName": "Marchwind64",
            "CFBundleDisplayName": "Marchwind64", "CFBundleIdentifier": "io.github.dyzz.srw64-recomp",
            "CFBundlePackageType": "APPL", "CFBundleVersion": version, "CFBundleShortVersionString": short_version,
            "LSMinimumSystemVersion": minimum, "NSHighResolutionCapable": True,
            "NSPrincipalClass": "NSApplication", "CFBundleIconFile": "Marchwind64",
        }
        (staged / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
        # The M64 badge on a rounded plate (tools/release/app_icons.py).
        shutil.copyfile(ICON, resources / "Marchwind64.icns")
        if rom is not None:
            # An internal test build only (docs/guide/release.md): the app starts on this ROM
            # without asking, unless the Mac remembers another. Never for distribution.
            source = rom.resolve(strict=True)
            if hashlib.sha256(source.read_bytes()).hexdigest() != ROM_SHA256:
                raise ValueError(f"{rom} is not Super Robot Taisen 64 (Japan, Rev 0)")
            shutil.copyfile(source, resources / "rom.z64")
        (resources / "Distribution.txt").write_text(
            ("Marchwind64 INTERNAL TEST BUILD. It contains the game ROM: do not share it.\n"
             if rom is not None else "Marchwind64 experimental application. ROM not included.\n") +
            "Imported game content and saves remain in your private user directory.\n"
            "Hold Option when launching to choose another ROM, or use --choose-rom.\n"
            "Public distribution requires dependency-license review and Developer ID notarization.\n"
            + ("This build bundles the HD pack prepared on the builder's machine (AI-generated images,\n"
               "see Resources/hd/NOTICE.txt). It is a personal build: do not distribute it.\n"
               if hd is not None else
               "HD images: download a compatible HD pack and put its hd folder in\n"
               "~/Library/Application Support/SRW64Recomp/ or next to this app (see its NOTICE.txt).\n"
               "For manual desktop updates, quit the game and rename hd to hd-old before extracting the new pack. Do not merge folders.\n"),
            encoding="utf-8")
        if dialogue is not None:
            # The dialogue text players can override (docs/guide/dialogue-text.md): text files only.
            source = dialogue.resolve(strict=True)
            for path in sorted(source.rglob("*.txt")):
                target = resources / "dialogue" / path.relative_to(source)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, target)
            # Each stage's metadata and the status rules, beside it in content/ (docs/design/stage-info.md).
            if (source.parent / "stages").is_dir():
                shutil.copytree(source.parent / "stages", resources / "stages")
            # The game's own pictures for a language (the Korean title logo).
            copy_language_art(resources / "art")
        if filters is not None:
            # The built-in RetroArch filters (tools/content/fetch_filters.py), listed by the settings.
            shutil.copytree(filters.resolve(strict=True), resources / "filters", symlinks=False,
                            ignore=shutil.ignore_patterns(".commit"))
        if fonts is not None:
            # HarmonyOS Sans must ship unmodified with its licence (tools/content/prepare_fonts.py).
            source = fonts.resolve(strict=True)
            (resources / "fonts").mkdir()
            for path in sorted(source.iterdir()):
                if path.suffix in (".ttf", ".txt"):
                    shutil.copyfile(path, resources / "fonts" / path.name)
        if hd is not None:
            # The launcher starts in HD when Resources/hd/art is present (src/native/app/launch.cpp).
            source = hd.resolve(strict=True)
            if not (source / "hd.json").is_file() or not (source / "art/rt64.json").is_file():
                raise ValueError(f"Not a prepared HD folder: {source}")
            shutil.copytree(source, resources / "hd", symlinks=False)
        for index, notice in enumerate(resolved_notices):
            licenses = resources / "licenses"
            licenses.mkdir(exist_ok=True)
            shutil.copyfile(notice, licenses / f"{index:02d}-{notice.name}")
        extra_libraries = []
        for name, source in runtime:
            target = macos / name
            shutil.copy2(source, target)
            extra_libraries.append(str(target))
        run([cmake, f"-DBUNDLE:PATH={staged}",
             "-DSEARCH_DIRS:STRING=" + ";".join(str(path) for path in dict.fromkeys(searches)),
             "-DEXTRA_LIBS:STRING=" + ";".join(extra_libraries), "-P", str(script)])
        if icu_data is not None:
            replace_icu_data(staged, icu_data, minimum)
        payloads = macho_files(staged)
        if executable not in payloads:
            raise ValueError("Bundle has no native main executable")
        check_deployment(payloads, minimum)
        strip_external_rpaths(payloads)
        run([cmake, f"-DBUNDLE:PATH={staged}", "-DVERIFY_ONLY:BOOL=ON", "-P", str(script)])
        sign_bundle(staged, payloads, identity)
        if output.exists() or output.is_symlink():
            raise FileExistsError(f"Output appeared during packaging: {output}")
        staged.rename(output)
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--version", default="0.3.5")
    parser.add_argument("--minimum-macos", default="14.0")
    parser.add_argument("--sign-identity", default="-", help="'-' is local ad-hoc testing, not notarization")
    parser.add_argument("--license-file", type=Path, action="append", default=[])
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--search-dir", type=Path, action="append", default=[],
                        help="Build-side directory for resolving dependent @loader_path/@rpath libraries")
    parser.add_argument("--dialogue", type=Path, default=Path(__file__).resolve().parents[2] / "content/dialogue",
                        help="dialogue text directory copied to Contents/Resources/dialogue")
    parser.add_argument("--fonts", type=Path, default=Path(__file__).resolve().parents[2] / "build/fonts",
                        help="prepared fonts (tools/content/prepare_fonts.py) copied to Contents/Resources/fonts")
    parser.add_argument("--filters", type=Path, default=Path(__file__).resolve().parents[2] / "build/filters",
                        help="built-in filters (tools/content/fetch_filters.py) copied to Contents/Resources/filters")
    parser.add_argument("--hd", type=Path, help="HD folder (tools/release/prepare_hd_bundle.py): the app starts in HD")
    parser.add_argument("--rom", type=Path, help="internal test builds only: bundle this ROM, so the app starts without asking for one")
    parser.add_argument("--runtime-library", type=Path, action="append", default=[],
                        help="Explicit Mach-O dylib loaded via dlopen, copied under its supplied basename")
    parser.add_argument("--icu-data", type=Path,
                        help="ICU data subset (tools/release/icu_data.py subset) for the bundled libicudata")
    args = parser.parse_args()
    try:
        result = stage_bundle(args.binary, args.output, version=args.version, minimum=args.minimum_macos,
                              identity=args.sign_identity, notices=tuple(args.license_file), cmake=args.cmake,
                              search_dirs=tuple(args.search_dir), runtime_libraries=tuple(args.runtime_library),
                              dialogue=args.dialogue if args.dialogue.is_dir() else None, fonts=args.fonts, hd=args.hd, rom=args.rom,
                              filters=args.filters if args.filters.is_dir() else None, icu_data=args.icu_data)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        detail = error.stdout if isinstance(error, subprocess.CalledProcessError) else str(error)
        parser.exit(1, f"Bundle staging failed: {detail}\n")
    print(f"Staged {result}; signature={'ad-hoc (local tests only)' if args.sign_identity == '-' else 'Developer-supplied identity'}.")
    if args.rom:
        print("Not notarized. INTERNAL TEST BUILD: the ROM" + (" and the HD folder were" if args.hd else " was")
              + " bundled; never share it. No imported game content or saves were.")
    else:
        print("Not notarized. No ROM, imported game content or saves were bundled"
              + ("; the HD folder was, so keep this build to yourself." if args.hd else "."))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
