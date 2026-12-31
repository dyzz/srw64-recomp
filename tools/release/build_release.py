#!/usr/bin/env python3
"""Build the release downloads from one commit, apart from the shared worktree.

Checks the commit out into OUTPUT/src (a detached git worktree), links the local
ROM and assets/ into it, clones the pinned upstream sources and built tools from
this checkout's build/recomp (copy-on-write), then regenerates everything the
game build reads from that commit alone: the CPU code, the RT64 patches, the
frontend adapter, the audio microcode, the fonts and the two model packs. Other
sessions' uncommitted work in the main worktree never reaches the build.

Writes to OUTPUT:
  Marchwind64-<version>-macos14-arm64.zip  the app (Original images; HD when a pack is installed)
  Marchwind64-HD-<hd version>.zip          the HD pack, only when it changed: unzip as hd/ into the
                                           user directory or beside the game
  release.json, release-notes.md (hd-release-notes.md with a new pack), logs/
Publishing is a separate, manual step: release.json holds the gh commands.

The HD pack has version numbers of its own (1.0, 1.1 …) and its own GitHub
release (tag hd-<hd version>, not marked latest). The pack is always built; when its
content_sha256 (prepare_hd_bundle.py) is the one the website lists (web/src/data/release.json
in the built commit, written by web/scripts/sync-release.mjs), the release keeps that
pack and nothing is zipped. Otherwise it gets the next version, written into its
hd.json, and the game's update check offers it to players with an older pack."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import tomllib
import zipfile

ROOT = Path(__file__).resolve().parents[2]
DEPS = ROOT / "build/macos-deps/14.0-arm64/prefix"
NOTES = ROOT / "tools/release/release-notes.md"
HD_NOTES = ROOT / "tools/release/hd-release-notes.md"
REPO = "dyzz/srw64-recomp"
GITHUB_FILE_LIMIT = 2 * 1024 ** 3
HD_NOTICE = ROOT / "tools/release/hd-notice.txt"
# Built once by make recomp-bootstrap / recomp-scan; they depend on the pinned
# toolchain and the ROM, not on the project's sources.
CLONED = ("upstream", "tool-build", "cpu-scan")
CLONED_ASSETS = ("fonts", "hd-ai", "models")
# --attach: the other platforms' packages and their lines in the notes.
ATTACH_NAMES = {"linux": "Marchwind64-{version}-linux-x64.tar.gz", "windows": "Marchwind64-{version}-windows-x64.zip",
                "android": "Marchwind64-{version}-android-arm64.apk", "switch": "Marchwind64-{version}-switch.zip"}
PACKAGE_ROWS = {
    "macos": "应用本体。Apple Silicon，macOS 14 起。首次启动时选择你的 ROM。",
    "linux": "应用本体。Linux x64（含 Steam Deck），glibc 2.35 起，Vulkan。解压后运行 `marchwind64.sh`；"
             "ROM 放在 `~/.local/share/srw64-recomp/rom.z64` 或 `marchwind64.sh` 旁边。Steam Deck 上可用 `add-to-steam.sh` 加入 Steam，详见包内 README.txt。",
    "windows": "应用本体。Windows 10（2004）／11，x64，D3D12 或 Vulkan。解压后双击 `Marchwind64.exe`；"
               "ROM 命名为 `rom.z64` 放在它旁边（或 `%LOCALAPPDATA%\\SRW64Recomp\\rom.z64`），都没有时启动后会让你选择。",
    "android": "应用本体（试验）。arm64，Android 9 起，Vulkan 1.1。在设备上安装 APK，首次启动时选择 ROM；"
               "HD 包下载后用 Marchwind64 打开 zip 即可导入。",
    "switch": "应用本体（试验）。Nintendo Switch 自制系统（Atmosphère＋hbmenu），只支持应用模式（按住 R 启动任意游戏进 hbmenu）。"
              "解压到 SD 卡根目录，把 ROM 命名为 `rom.z64` 放进 `/switch/Marchwind64/`；首次启动在主机上导入约半分钟。详见包内 README.txt。",
}
PACKAGE_EN = {
    "macos": "The app. Apple Silicon, macOS 14 or later. Choose your ROM on first launch.",
    "linux": "The app. Linux x64 (Steam Deck too), glibc 2.35 or later, Vulkan. Extract and run `marchwind64.sh`; "
             "put the ROM at `~/.local/share/srw64-recomp/rom.z64` or next to `marchwind64.sh`. On Steam Deck, "
             "`add-to-steam.sh` adds it to Steam; see README.txt inside.",
    "windows": "The app. Windows 10 (2004) / 11, x64, D3D12 or Vulkan. Extract and double-click `Marchwind64.exe`; "
               "put the ROM next to it as `rom.z64` (or at `%LOCALAPPDATA%\\SRW64Recomp\\rom.z64`), or choose it when asked.",
    "android": "The app (experimental). arm64, Android 9 or later, Vulkan 1.1. Install the APK and choose the ROM on first "
               "launch; open the downloaded HD zip with Marchwind64 to import it.",
    "switch": "The app (experimental). A Nintendo Switch with custom firmware (Atmosphère and hbmenu), application mode only "
              "(hold R while starting any game to open hbmenu). Extract to the SD card's root and put the ROM in "
              "`/switch/Marchwind64/` as `rom.z64`; the first launch imports it on the console in about half a minute. "
              "See README.txt inside.",
}
PLATFORM_OF = lambda name: next(p for p in ("macos", "linux", "windows", "android", "switch") if p in name)  # noqa: E731


def render_notes(template: str, version: str, commit: str, packages: list[str], artifacts: dict, hd: dict) -> str:
    """release-notes.md from its template: the packages (by name, in order), their sizes and checksums, and the
    HD pack, a direct link to its own release's zip whether or not this release made it (never attached twice)."""
    mib = lambda size: f"{size / 1048576:.0f} MB"  # noqa: E731
    rows = lambda table: "\n".join(f"| `{name}` | {mib(artifacts[name]['bytes'])} | {table[PLATFORM_OF(name)]} |"  # noqa: E731
                                    for name in packages)
    checksums = [f"{artifacts[name]['sha256']}  {name}" for name in packages]
    if hd.get("sha256"):
        checksums.append(f"{hd['sha256']}  {hd['name']}")
    # The Switch's HD pack (prepare-hd's format), beside the HD pack in its release.
    switch = hd.get("switch") or {}
    if switch.get("sha256"):
        checksums.append(f"{switch['sha256']}  {switch['name']}")
    switch_row = (lambda text: f"| [`{switch['name']}`]({switch['url']}) | {mib(switch['bytes'])} | {text} |\n" if switch else "")  # noqa: E731
    changed = hd.get("changed", False)
    return template.format(
        version=version, tag=f"v{version}", commit=commit, short=commit[:7],
        hd_version=hd["version"], hd_url=hd["github"], hd_download=hd["url"], hd_name=hd["name"], hd_size=mib(hd["bytes"]),
        hd_status="这是新版 HD 包。" if changed else "HD 包没有变化，已经装了的不用重新下载。",
        hd_status_en="This is a new HD pack." if changed else "It has not changed: if you have it, there is nothing to download.",
        package_rows=rows(PACKAGE_ROWS), package_rows_en=rows(PACKAGE_EN), checksums="\n".join(checksums),
        switch_hd_row=switch_row(f"Switch 版的 HD 图片包（HD {hd['version']}），解压到 SD 卡根目录。"),
        switch_hd_row_en=switch_row(f"The HD images for the Switch (HD {hd['version']}): extract to the SD card's root."))


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


class Steps:
    def __init__(self, logs: Path):
        self.logs, self.count = logs, 0
        logs.mkdir(parents=True)

    def run(self, name: str, command: list[str], cwd: Path, env: dict | None = None) -> None:
        self.count += 1
        log = self.logs / f"{self.count:02d}-{name}.log"
        started = time.monotonic()
        print(f"[{self.count:02d}] {name}", flush=True)
        with log.open("w") as stream:
            result = subprocess.run(command, cwd=cwd, env=env, stdout=stream, stderr=subprocess.STDOUT)
        if result.returncode:
            raise SystemExit(f"{name} failed ({result.returncode}); see {log}")
        print(f"     {time.monotonic() - started:.0f} s", flush=True)


def zip_folder(steps: Steps, name: str, parent: Path, folder: str, archive: Path, contents: bool = False) -> None:
    # Signature and symlinks survive; extended attributes (quarantine, provenance) stay out.
    # With contents, the folder's entries are the archive's top level, not the folder.
    steps.run(name, ["/usr/bin/ditto", "-c", "-k", "--norsrc", "--noextattr", *([] if contents else ["--keepParent"]),
                     folder, str(archive)], parent)


def next_hd_version(listed: str) -> str:
    """The website's HD version with its last number one up; 1.0 for the first."""
    parts = listed.split(".")
    if not listed or not all(part.isdigit() for part in parts):
        return "1.0"
    return ".".join([*parts[:-1], str(int(parts[-1]) + 1)])


def version_key(version: str) -> tuple[int, ...]:
    """0.5.10 after 0.5.9, 0.5.6 the same as 0.5.6.0."""
    parts = [int(part) for part in version.split(".")]
    while parts and not parts[-1]:
        parts.pop()
    return tuple(parts)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--commit", default="HEAD")
    parser.add_argument("--version", default=tomllib.loads((ROOT / "pyproject.toml").read_text())["project"]["version"])
    parser.add_argument("--output", type=Path, help="new directory (default build/release/<version>-<commit>)")
    parser.add_argument("--keep-source", action="store_true", help="keep OUTPUT/src and its build after success")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--hd-version", help="the version for a changed HD pack (default: the listed one's last number "
                        "one up, 1.0 → 1.1; give 2.0 for a large change)")
    parser.add_argument("--switch-hd", nargs="?", const=True, metavar="ZIP",
                        help="also the HD pack in the Switch's format, Marchwind64-HD-<HD version>-switch.zip, published "
                             "beside the HD pack in its release: made here (tools/release/switch/prepare-hd, about 7 "
                             "minutes), or ZIP, one made before (the file already on the net disks), if it holds this "
                             "release's HD pack")
    parser.add_argument("--attach", action="append", default=[], metavar="PLATFORM=FILE",
                        help="another platform's package built elsewhere: linux=…, windows=… or android=… "
                             "(the build workflow); copied in as Marchwind64-<version>-<platform> and "
                             "listed in release.json and the notes")
    parser.add_argument("--render-notes", type=Path, metavar="DIR",
                        help="only rewrite DIR/release-notes.md from DIR/release.json and the template in this checkout "
                             "(for `gh release edit --notes-file`), building nothing")
    args = parser.parse_args()
    if args.render_notes:
        record = json.loads((args.render_notes / "release.json").read_text())
        (args.render_notes / "release-notes.md").write_text(render_notes(
            NOTES.read_text(), record["version"], record["commit"], list(record["artifacts"]), record["artifacts"], record["hd"]))
        print(args.render_notes / "release-notes.md")
        return 0

    commit = subprocess.check_output(["git", "rev-parse", "--verify", f"{args.commit}^{{commit}}"], cwd=ROOT, text=True).strip()
    output = (args.output or ROOT / f"build/release/{args.version}-{commit[:7]}").absolute()
    if output.exists():
        raise SystemExit(f"{output} exists; choose another --output")
    for needed in [ROOT / "rom.z64", ROOT / "assets", DEPS, *(ROOT / "build/recomp" / name for name in CLONED)]:
        if not needed.exists():
            raise SystemExit(f"Missing {needed}: prepare the main checkout first (make all, macOS dependencies)")
    python = sys.executable
    steps = Steps(output / "logs")
    source = output / "src"
    steps.run("checkout", ["git", "worktree", "add", "--detach", str(source), commit], ROOT)
    (source / "rom.z64").symlink_to(ROOT / "rom.z64")
    # assets/ is untracked apart from its README. The art, font and model sources are
    # cloned (compile_art refuses paths that resolve outside the checkout); the rest is linked.
    for entry in sorted((ROOT / "assets").iterdir()):
        target = source / "assets" / entry.name
        if target.exists():
            continue
        if entry.name in CLONED_ASSETS:
            steps.run(f"clone-assets-{entry.name}", ["/bin/cp", "-cR", str(entry), str(target)], ROOT)
        else:
            target.symlink_to(entry)
    # The docs' screenshots are not in git (.gitignore *.png); test_docs checks their links.
    if (ROOT / "docs/native/images").is_dir() and not (source / "docs/native/images").exists():
        (source / "docs/native/images").symlink_to(ROOT / "docs/native/images")
    work = source / "build/recomp"
    work.mkdir(parents=True)
    for name in CLONED:
        steps.run(f"clone-{name}", ["/bin/cp", "-cR", str(ROOT / "build/recomp" / name), str(work / name)], ROOT)
    # RT64 as pinned, before this commit's prepare_rt64.py applies its own patches: edits
    # another session has in the main checkout's RT64 must neither reach the release nor
    # stop it (prepare_rt64 refuses changes it does not know).
    rt64 = work / "upstream/RT64"
    steps.run("pristine-rt64", ["git", "checkout", "--", "."], rt64)
    steps.run("pristine-rt64-submodules", ["git", "submodule", "foreach", "--recursive", "git checkout -- ."], rt64)
    # This checkout's modules, never the main worktree's (the editable install points there).
    env = {**os.environ, "PYTHONPATH": f"{source / 'src'}:{source / 'tools'}"}
    for key in [k for k in env if k.startswith("SRW64_")]:
        del env[key]
    steps.run("generate-cpu", [python, "tools/recomp/toolchain/generate_cpu.py"], source, env)
    steps.run("prepare-rt64", [python, "tools/recomp/toolchain/prepare_rt64.py"], source, env)
    steps.run("prepare-frontend", [python, "tools/recomp/toolchain/prepare_frontend.py", "--fetch"], source, env)
    steps.run("audio-microcode", [str(work / "tool-build/RSPRecomp"), "config/recomp/audio-probe.toml"], source, env)
    steps.run("fonts", [python, "tools/content/prepare_fonts.py"], source, env)
    steps.run("tests", [python, "-m", "unittest", "discover", "-s", "tests"], source, env)

    build = work / "macos14-app-build"
    steps.run("configure", ["cmake", "-S", "src/host", "-B", str(build), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER=/usr/bin/clang", "-DCMAKE_CXX_COMPILER=/usr/bin/clang++",
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0", "-DCMAKE_OSX_ARCHITECTURES=arm64",
        f"-DCMAKE_PREFIX_PATH={DEPS}", "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local",
        f"-DSDL2_DIR={DEPS}/lib/cmake/SDL2", f"-DICU_ROOT={DEPS}", f"-Dharfbuzz_DIR={DEPS}/lib/cmake/harfbuzz",
        "-DSRW64_ENABLE_RT64=ON", "-DSRW64_METAL_SOURCE_SHADERS=ON", f"-DPython3_EXECUTABLE={python}"], source, env)
    steps.run("build", ["cmake", "--build", str(build), "--target", "srw64-gfx-host", "--parallel", str(args.jobs)], source, env)
    # librashader for the RetroArch filters, loaded at run time (docs/native/bezels-and-filters.md).
    steps.run("librashader", [python, "tools/recomp/toolchain/fetch_librashader.py"], source, env)
    steps.run("filters", [python, "tools/content/fetch_filters.py"], source, env)
    librashader = source / "build/recomp/thirdparty/librashader/darwin"
    # ICU's data cut to what the game uses (1.1 of 31.6 MB) for the bundled libicudata.
    icu_subset = work / "icudt-subset.dat"
    steps.run("icu-data", [python, "tools/release/icu_data.py", "subset", "--out", str(icu_subset),
        "--archives", str(DEPS.parents[1] / "sources")], source, env)
    app_dir = output / "app"
    app_dir.mkdir()
    steps.run("package", [python, "tools/release/package_macos.py", "--binary", str(build / "srw64-gfx-host"),
        "--icu-data", str(icu_subset),
        "--runtime-library", str(librashader / "librashader.dylib"), "--license-file", str(librashader / "LICENSE.md"),
        "--output", str(app_dir / "Marchwind64.app"), "--version", args.version, "--minimum-macos", "14.0",
        "--search-dir", str(DEPS / "lib"), "--runtime-library", str(DEPS / "lib/libSDL3.dylib"),
        "--fonts", str(source / "build/fonts"), "--dialogue", str(source / "content/dialogue")], source, env)
    # Beside the app, RecompLauncher's description of the program and its settings
    # (docs/guide/release.md): the zip's top level is the app and that file.
    shutil.copyfile(source / "tools/release/recomplauncher.json", app_dir / "recomplauncher.json")
    app_zip = output / f"Marchwind64-{args.version}-macos14-arm64.zip"
    zip_folder(steps, "zip-app", output, "app", app_zip, contents=True)

    # The HD pack, from this commit's tools and manifests and the local assets.
    steps.run("marker-pack", [python, "tools/recomp/model5600/prepare_native_marker.py",
                              "--output", str(work / "native-marker/assets")], source, env)
    steps.run("model-pack", [python, "tools/models/build_native_models.py", "--output", str(work / "native-models/assets")], source, env)
    pack_dir = output / "pack"
    pack_dir.mkdir()
    steps.run("hd-pack", [python, "tools/release/prepare_hd_bundle.py", "--output", str(pack_dir / "hd")], source, env)
    # The public pack is the whole HD folder, the same as the self-use one (user, 2026-09-28).
    if (source / HD_NOTICE.relative_to(ROOT)).is_file():
        shutil.copyfile(source / HD_NOTICE.relative_to(ROOT), pack_dir / "hd/NOTICE.txt")
    hd_about = json.loads((pack_dir / "hd/hd.json").read_text())
    listed = json.loads((source / "web/src/data/release.json").read_text()).get("hd") or {}
    hd_zip = None
    if listed.get("content_sha256") == hd_about["content_sha256"]:
        hd = {**listed, "changed": False}
        print(f"     HD unchanged: keeps HD {hd['version']}", flush=True)
    else:
        # Checked before anything is zipped: this release has to be able to draw its own pack.
        if version_key(hd_about["needs"]) > version_key(args.version):
            raise SystemExit(f"the HD pack needs {hd_about['needs']}, and this is {args.version}: see NEEDS in prepare_hd_bundle.py")
        hd_version = args.hd_version or next_hd_version(listed.get("version", ""))
        hd_about["version"] = hd_version
        (pack_dir / "hd/hd.json").write_text(json.dumps(hd_about, indent=2) + "\n")
        hd_zip = output / f"Marchwind64-HD-{hd_version}.zip"
        zip_folder(steps, "zip-hd", pack_dir, "hd", hd_zip)
        tag = f"hd-{hd_version}"
        hd = {"version": hd_version, "tag": tag, "needs": hd_about["needs"], "content_sha256": hd_about["content_sha256"], "commit": commit,
              "github": f"https://github.com/{REPO}/releases/tag/{tag}", "name": hd_zip.name, "bytes": hd_zip.stat().st_size,
              "sha256": sha256(hd_zip), "url": f"https://github.com/{REPO}/releases/download/{tag}/{hd_zip.name}", "changed": True}

    # The Switch's HD pack: this release's HD folder in the GPU formats the console reads
    # (BC7, prepare-hd at this commit), as switch/Marchwind64/hd/ to unzip at the SD card's root.
    switch_hd = None
    if isinstance(args.switch_hd, str):
        given = Path(args.switch_hd)
        with zipfile.ZipFile(given) as archive:
            about = json.loads(archive.read("switch/Marchwind64/hd/hd.json"))
        if about.get("content_sha256") != hd_about["content_sha256"]:
            raise SystemExit(f"{given} is not this release's HD pack")
        switch_hd = output / f"Marchwind64-HD-{hd['version']}-switch.zip"
        shutil.copyfile(given, switch_hd)
    elif args.switch_hd:
        steps.run("switch-hd", ["cargo", "run", "--release", "--manifest-path", "tools/release/switch/prepare-hd/Cargo.toml",
                                "--target-dir", str(ROOT / "build/recomp/prepare-hd-target"), "--",
                                "--pack", str(pack_dir / "hd")], source)
        prepared = source / "build/recomp/switch-romfs/hd"
        if json.loads((prepared / "hd.json").read_text()).get("content_sha256") != hd_about["content_sha256"]:
            raise SystemExit(f"{prepared} is not this release's HD pack")
        steps.run("switch-hd-pack", [sys.executable, "tools/release/switch/pack_hd.py", str(prepared)], source)
        switch_hd = output / f"Marchwind64-HD-{hd['version']}-switch.zip"
        with zipfile.ZipFile(switch_hd, "w") as archive:
            for path in sorted(prepared.rglob("*")):
                if path.is_file():   # the pictures are zstd frames already; the models and the padding deflate
                    archive.write(path, "switch/Marchwind64/hd/" + path.relative_to(prepared).as_posix(), zipfile.ZIP_DEFLATED)
    if switch_hd:
        if switch_hd.stat().st_size >= GITHUB_FILE_LIMIT:
            raise SystemExit(f"{switch_hd.name} is {switch_hd.stat().st_size / 2**30:.2f} GiB: a GitHub release takes files under 2 GiB")
        hd["switch"] = {"name": switch_hd.name, "bytes": switch_hd.stat().st_size, "sha256": sha256(switch_hd),
                        "url": f"https://github.com/{REPO}/releases/download/{hd.get('tag', 'hd-' + hd['version'])}/{switch_hd.name}"}

    # Packages of the other platforms, under the release's names, between the app and the HD pack.
    attached = []
    for item in args.attach:
        platform, _, source_file = item.partition("=")
        if platform not in ATTACH_NAMES or not Path(source_file).is_file():
            raise SystemExit(f"--attach {item}: expected linux=FILE, windows=FILE, android=FILE or switch=FILE")
        target = output / ATTACH_NAMES[platform].format(version=args.version)
        shutil.copyfile(source_file, target)
        attached.append((platform, target))
    packages = [("macos", app_zip), *attached]
    artifacts = {path.name: {"bytes": path.stat().st_size, "sha256": sha256(path)} for _, path in packages}
    record = {"schema": "srw64.release-build.v1", "version": args.version, "tag": f"v{args.version}", "commit": commit,
              "artifacts": artifacts, "hd": hd, "hd_pack": hd_about,
              # Not run here. --target pins the tag to the built commit.
              "publish": ["gh", "release", "create", f"v{args.version}", "--repo", REPO,
                          "--target", commit, "--title", f"Marchwind64 {args.version}",
                          "--notes-file", str(output / "release-notes.md"), *[str(path) for _, path in packages]]}
    if hd_zip:
        # Published first, so the app's notes link to it; never the repository's latest release.
        record["publish_hd"] = ["gh", "release", "create", hd["tag"], "--repo", REPO, "--target", commit, "--latest=false",
                                "--title", f"Marchwind64 HD {hd['version']}", "--notes-file", str(output / "hd-release-notes.md"),
                                str(hd_zip), *([str(switch_hd)] if switch_hd else [])]
    elif switch_hd:
        # The HD pack is unchanged: its release takes the Switch's pack (again) beside it.
        record["publish_switch_hd"] = ["gh", "release", "upload", hd.get("tag", f"hd-{hd['version']}"), "--repo", REPO, "--clobber", str(switch_hd)]
    (output / "release.json").write_text(json.dumps(record, indent=2, ensure_ascii=False) + "\n")
    notes = source / NOTES.relative_to(ROOT)
    if notes.is_file():
        (output / "release-notes.md").write_text(render_notes(notes.read_text(), args.version, commit,
                                                              [path.name for _, path in packages], artifacts, hd))
    hd_notes = source / HD_NOTES.relative_to(ROOT)
    if hd_zip and hd_notes.is_file():
        checksum = f"{hd['sha256']}  {hd_zip.name}" + (f"\n{hd['switch']['sha256']}  {switch_hd.name}" if switch_hd else "")
        switch_rows = (f"| `{switch_hd.name}` | {hd['switch']['bytes'] / 1048576:.0f} MB |\n" if switch_hd else "")
        text = hd_notes.read_text().format(hd_version=hd["version"], hd_zip=hd_zip.name, hd_size=f"{hd['bytes'] / 1048576:.0f} MB",
                                           checksum=checksum, commit=commit, version=args.version,
                                           switch_hd_zip=switch_hd.name if switch_hd else "", switch_rows=switch_rows)
        (output / "hd-release-notes.md").write_text(text)
    if not args.keep_source:
        subprocess.run(["git", "worktree", "remove", "--force", str(source)], cwd=ROOT, check=True)
    print(json.dumps(record["artifacts"], indent=2))
    print(f"HD {hd['version']}: " + (f"new, {hd_zip.name}" if hd_zip else "unchanged"))
    print(f"Ready in {output}. Nothing was published.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
