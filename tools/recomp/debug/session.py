#!/usr/bin/env python3
"""Debug sessions of the native host (docs/guide/debug-interface.md).

A session is an interactive graphics run of the host with SRW64_DEBUG=1 in its
own directory under build/recomp/debug/. It never touches the play history or
the remembered settings of build/recomp/profile-play. The host answers
JSON-RPC 2.0 requests, one per line, on the loopback port <run>/debug.json names,
after a first line that presents the token written there.
"""
from __future__ import annotations

from datetime import datetime, timezone
import base64
import json
import math
import shlex
import shutil
import os
import signal
from pathlib import Path, PurePath, PurePosixPath, PureWindowsPath
import socket
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[3]
DEBUG_DIR = ROOT / "build/recomp/debug"
CURRENT = DEBUG_DIR / "current"
PROFILE = ROOT / "config/recomp/profiles/play-profile.json"
EVENT_LOGS = {"dialogue": "dialogue-events.jsonl", "intro": "intro-events.jsonl", "name": "name-entry-events.jsonl",
              "rules": "rule-fixes-events.jsonl", "images": "image-mode-events.jsonl", "control": "control-events.jsonl",
              "script": "script-inject-events.jsonl", "mini_stage": "mini-stage-events.jsonl",
              "settings": "settings-window-events.jsonl", "refunds": "upgrade-refund-events.jsonl",
              "link": "link-events.jsonl", "intermission": "intermission-events.jsonl", "parts": "parts-page-events.jsonl", "ability": "ability-page-events.jsonl", "swap": "swap-page-events.jsonl", "save": "save-page-events.jsonl",
              "unit_name": "unit-name-events.jsonl", "mouse": "mouse-events.jsonl"}


class HostError(RuntimeError):
    """The host refused a request or could not be reached."""


def has_endpoint(run: Path) -> bool:
    """Whether a run directory says where its host listens (it removes debug.json at exit)."""
    return (run / "debug.json").exists() or (run / "debug.tcp").exists()


def player_data() -> Path:
    """The released game's user directory on this machine (default_user_dir, runtime.cpp)."""
    if sys.platform == "darwin":
        return Path.home() / "Library/Application Support/SRW64Recomp"
    if os.name == "nt":
        return Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData/Local") / "SRW64Recomp"
    return Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share") / "srw64-recomp"


def running_games() -> list[Path]:
    """Run directories that say where a game listens, newest first: the last srw64ctl launch
    or attach.py run, and the player's own games with the debug interface on (Options →
    About, or --debug). A crashed game leaves its debug.json; connecting tells."""
    runs = [Path(CURRENT.read_text().strip())] if CURRENT.exists() else []
    runs += [path.parent for path in player_data().glob("sessions/*/run/debug.json")]

    def started(run: Path) -> float:
        return max((f.stat().st_mtime for f in (run / "debug.json", run / "debug.tcp") if f.exists()), default=0.0)
    return sorted({run for run in runs if has_endpoint(run)}, key=started, reverse=True)


class Client:
    """Line-delimited JSON-RPC to a run's host (src/host/debug_transport.hpp).

    <run>/debug.json gives the loopback port and the token the first line presents. An
    Android run (tools/release/android/attach.py) has debug.tcp instead: the local port adb
    forwards to the app's abstract socket, which takes no token."""

    def __init__(self, run: Path, timeout: float = 30.0):
        self.run = Path(run)
        self.timeout = timeout
        self._socket: socket.socket | None = None
        self._buffer = b""
        self._next_id = 0

    def endpoint(self) -> tuple[tuple[str, int], str | None]:
        path = self.run / "debug.json"
        if path.exists():
            try:
                data = json.loads(path.read_text())
                if data.get("transport") == "tcp":
                    return (data["host"], int(data["port"])), data["token"]
            except (OSError, ValueError, KeyError) as error:
                raise HostError(f"cannot read {path}: {error}") from error
        tcp = self.run / "debug.tcp"
        if tcp.exists():
            return ("127.0.0.1", int(tcp.read_text().strip())), None
        raise HostError(f"{self.run} has no debug endpoint (not a debug run, or the game has ended)")

    def _connect(self) -> socket.socket:
        if self._socket is None:
            address, token = self.endpoint()
            connection = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            connection.settimeout(self.timeout)
            try:
                connection.connect(address)
            except OSError as error:
                connection.close()
                raise HostError(f"cannot reach the host of {self.run} at {address[0]}:{address[1]}: {error}") from error
            self._socket = connection
            if token is not None:
                try:
                    self._exchange({"jsonrpc": "2.0", "id": 0, "method": "auth", "params": {"token": token}})
                except HostError as error:
                    raise HostError(f"the host refused the token in {self.run / 'debug.json'}: {error}") from error
        return self._socket

    def close(self) -> None:
        if self._socket is not None:
            self._socket.close()
            self._socket = None
            self._buffer = b""

    def _exchange(self, request: dict) -> dict:
        connection = self._socket
        try:
            connection.sendall(json.dumps(request, ensure_ascii=False).encode() + b"\n")
            while b"\n" not in self._buffer:
                chunk = connection.recv(65536)
                if not chunk:
                    raise HostError("the host closed the connection (did the game exit?)")
                self._buffer += chunk
        except OSError as error:
            self.close()
            raise HostError(f"lost the host connection: {error}") from error
        except HostError:
            self.close()
            raise
        line, self._buffer = self._buffer.split(b"\n", 1)
        response = json.loads(line)
        if "error" in response:
            if request["method"] == "auth":
                self.close()
            raise HostError(response["error"].get("message", "host error"))
        return response["result"]

    def call(self, method: str, **params) -> dict:
        self._connect()
        self._next_id += 1
        return self._exchange({"jsonrpc": "2.0", "id": self._next_id, "method": method, "params": params})


def rule_fixes(rules) -> str:
    """The SRW64_RULE_FIXES value for a preset name, an id list or None (the play default)."""
    sys.path.insert(0, str(ROOT / "src"))
    from srw64_native import rule_settings
    if rules is None:
        return ",".join(rule_settings.DEFAULT)
    if isinstance(rules, str):
        if rules in rule_settings.PRESETS:
            return ",".join(rule_settings.PRESETS[rules])
        return ",".join(rule_settings.parse(rules))
    return ",".join(rule_settings.parse(",".join(rules)))


def host_path(path: str | Path, windows: bool = False) -> PurePath:
    """A path as the host names it on its own machine: a Windows one (a drive letter or
    backslashes, which Path does not split here) or a POSIX one (a Deck, a phone)."""
    path = str(path)
    windows = windows or "\\" in path or bool(PureWindowsPath(path).drive)
    return PureWindowsPath(path) if windows else PurePosixPath(path)


class Session:
    def __init__(self, run: Path, process: subprocess.Popen | None = None):
        self.run = Path(run)
        self.process = process
        self.lease: int | None = None
        self.client = Client(self.run)

    def remote(self) -> dict | None:
        """A run on another machine (tools/release/linux/attach.py): its host and run directory."""
        path = self.run / "remote.json"
        return json.loads(path.read_text()) if path.exists() else None

    def local(self) -> bool:
        """Whether the host writes into this run directory, rather than on a Deck (remote.json,
        tools/release/linux/attach.py) or a phone (debug.tcp, tools/release/android/attach.py)."""
        return not (self.run / "remote.json").exists() and not (self.run / "debug.tcp").exists()

    def host_run(self) -> str:
        """The run directory as the host names it (on its own machine)."""
        if self.local():
            return str(self.run)
        if not hasattr(self, "_host_run"):
            self._host_run = self.client.call("status")["run"]
        return self._host_run

    def remote_relative(self, path: str | Path) -> PurePath:
        """A path the host named, relative to its run directory (just the name if outside it)."""
        run = host_path(self.host_run())
        named = host_path(path, windows=isinstance(run, PureWindowsPath))
        try:
            return named.relative_to(run)
        except ValueError:
            return PurePosixPath(named.name)

    def local_file(self, path: str | Path) -> Path:
        """A file the host wrote, here. Another machine's comes over the connection (the
        host's file.read, limited to its run directory) into remote-files/, under the same
        relative path as in the host's run directory."""
        if self.local():
            return Path(path)
        target = self.run / "remote-files" / Path(*self.remote_relative(path).parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        # A phone's file comes whole through adb, as fast as the cable: the connection's
        # 4 MiB base64 parts take minutes over a recording's raw frames (gigabytes).
        if (self.run / "debug.tcp").exists() and self._adb_copy(str(path), target):
            return target
        with open(target, "wb") as out:
            offset = 0
            while True:
                part = self.client.call("file.read", path=str(path), offset=offset, size=4 << 20)
                data = base64.b64decode(part["data"])
                out.write(data)
                offset += len(data)
                if part["eof"] or not data:
                    break
        return target

    def _adb_copy(self, path: str, target: Path) -> bool:
        """The phone's file (the app's own, read as the app) into target; False when adb
        cannot, and the caller takes it over the connection."""
        package = "org.srw64.game"   # tools/release/android/attach.py PACKAGE
        try:
            size = subprocess.run(["adb", "shell", "run-as", package, "stat", "-c", "%s", path],
                                  capture_output=True, text=True, timeout=30)
            if size.returncode or not size.stdout.strip().isdigit():
                return False
            with open(target, "wb") as out:
                copied = subprocess.run(["adb", "exec-out", "run-as", package, "cat", path], stdout=out, timeout=3600)
            return copied.returncode == 0 and target.stat().st_size == int(size.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            return False

    # -- lifecycle ---------------------------------------------------------------

    @classmethod
    def launch(cls, language: str | None = None, images: str | None = None, rules=None, save: str | None = None,
               mini_stage: str | None = None, campaign: str | None = None, campaigns: bool = False,
               reuse_build: bool = False, audio: bool = False, binary: str | None = None,
               resolution_scale: int | None = None,
               timeout: float = 900.0, env: dict | None = None,
               detach: bool = False, dump_textures: bool = False) -> "Session":
        """Build if needed and start a session; returns once the host listens.

        The game quits when this process exits, however it ends (a finished or
        failed check, a timeout, kill -9), so check scripts leave no windows behind.
        detach keeps it running for later commands, as `srw64ctl.py launch` does.
        """
        DEBUG_DIR.mkdir(parents=True, exist_ok=True)
        # SRW64_HOST_BINARY: a built host for every launch that names none (the GL-only
        # srw64-gl-host of docs/design/psv-port.md, say), so the check scripts run on it.
        binary = binary or os.environ.get("SRW64_HOST_BINARY") or None
        run = DEBUG_DIR / datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
        command = [sys.executable, str(ROOT / "tools/recomp/run/run_host_probe.py"), "--graphics", "--interactive",
                   "--profile", str(PROFILE), "--output", str(run)]
        if language:
            command += ["--language", language]
        if images:
            command += ["--images", images]
        if save:
            command += ["--save-from", str(Path(save).resolve())]
        if audio:
            command.append("--audio")
        if binary:
            command += ["--binary", str(Path(binary).resolve())]
        if resolution_scale:
            command += ["--resolution-scale", str(resolution_scale)]
        if dump_textures:
            command.append("--dump-textures")   # RT64 writes <run>/textures/<hash>.{tmem,tile.json,rice.json}
        if reuse_build:
            previous = cls.previous_run()
            if previous is not None:
                command += ["--reuse-build-from", str(previous)]
        environment = dict(os.environ, **(env or {}), SRW64_DEBUG="1", SRW64_RULE_FIXES=rule_fixes(rules))
        environment.pop("SRW64_MINI_STAGE", None)
        environment["SRW64_MINI_STAGE_COMPILER"] = shlex.join([sys.executable, str(ROOT / "tools/recomp/script_lab/mini_stage.py")])
        environment.pop("SRW64_NATIVE_NAME_ENTRY", None)
        if mini_stage:
            sys.path.insert(0, str(ROOT / "tools"))
            from recomp.script_lab.mini_stage import compile_stage
            image = run.parent / (run.name + ".mini-stage.json")
            image.write_text(json.dumps(compile_stage(json.loads(Path(mini_stage).read_text())), ensure_ascii=False) + "\n")
            environment["SRW64_MINI_STAGE"] = str(image)
        environment.pop("SRW64_CAMPAIGN", None)
        if campaign:
            # A campaign source compiled here; it plays from its own save library in the
            # run, as the launcher's --campaign does. One written stage by stage
            # (srw64.campaign.v2, tools/mods/stage.py) becomes a folder: its image and,
            # beside it, the story image the host reads its events from.
            sys.path.insert(0, str(ROOT / "tools"))
            sys.path.insert(0, str(ROOT / "tools" / "mods"))
            import stage
            if stage.is_source(Path(campaign).parent):
                folder = run.parent / (run.name + ".campaign")
                stage.compile_into(Path(campaign).parent, folder)
                image = folder / "campaign.json"
            else:
                from recomp.script_lab.mini_stage import compile_campaign
                image = run.parent / (run.name + ".campaign.json")
                image.write_text(json.dumps(compile_campaign(Path(campaign)), ensure_ascii=False) + "\n")
            environment["SRW64_CAMPAIGN"] = str(image)
            environment["SRW64_SAVE_LIBRARY"] = str(run / "campaign-saves")
        for key in ("SRW64_CAMPAIGN_DIRS", "SRW64_CAMPAIGN_SAVES", "SRW64_MOD_ENTRY"):
            environment.pop(key, None)
        if campaigns:
            # The MOD manager's extra scenarios: every campaign under config/recomp/campaigns
            # that has a mod.json is built into a package folder in the run's mods folder
            # (tools/mods/pack.py), plus a save library for the main game (switching needs
            # one to come back to) and one folder per campaign.
            sys.path.insert(0, str(ROOT / "tools"))
            from mods.pack import build_package
            installed = run.parent / (run.name + ".mods")
            for source in sorted((ROOT / "config/recomp/campaigns").glob("*/mod.json")):
                build_package(source.parent, installed, archive=False)
            environment["SRW64_MODS_DIR"] = str(installed)
            environment["SRW64_CAMPAIGN_SAVES"] = str(run.parent / (run.name + ".campaign-saves"))
            # The title's MOD entry (frontend.cpp mod_entry_shown; shown unless SRW64_MOD_ENTRY=0).
            environment["SRW64_MOD_ENTRY"] = "1"
            if not campaign:
                environment["SRW64_SAVE_LIBRARY"] = str(run.parent / (run.name + ".saves"))
        # MOD packages (mod_library.hpp): a debug run keeps its own folder beside the run,
        # never the player's, unless the caller names one.
        if not (env or {}).get("SRW64_MODS_DIR"):
            environment["SRW64_MODS_DIR"] = str(run.parent / (run.name + ".mods"))
        environment.pop("SRW64_DEBUG_OWNER_FD", None)
        owner = lease = None
        if not detach:
            # Only this process holds the write end and never writes, so the host
            # side reads end-of-file exactly when this process is gone.
            owner, lease = os.pipe()
            environment["SRW64_DEBUG_OWNER_FD"] = str(owner)
        log = open(run.parent / (run.name + ".launch.log"), "w")
        process = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=True, pass_fds=() if owner is None else (owner,))
        if owner is not None:
            os.close(owner)
        session = cls(run, process)
        session.lease = lease  # open until this process exits
        deadline = time.monotonic() + timeout
        while not has_endpoint(run):
            if process.poll() is not None:
                raise HostError(f"the host exited before listening; see {log.name}")
            if time.monotonic() > deadline:
                raise HostError(f"no debug endpoint after {timeout:.0f} s; see {log.name}")
            time.sleep(0.2)
        CURRENT.write_text(str(run) + "\n")
        return session

    def enter_mini_stage(self, timeout: float = 90.0) -> dict:
        """Enter via the current native title control, using observed states.

        No original-name-entry override, fixed-VI input recording or save needed.
        """
        self.wait(vi=600, timeout=timeout)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            state = self.client.call("status")
            if not state.get("mini_stage", {}).get("available"):
                raise HostError("Launch with mini_stage or campaign before entering it")
            if state["intro"].get("title_major") == 3:
                break
            self.client.call("keys", press="return", hold_ms=100)
            time.sleep(0.5)
        else:
            raise HostError("Title menu was not reached")
        self.client.call("screenshot", path=str(self.run / "mini-menu.png"))
        self.client.call("ui.click", id="mini-enter")
        while time.monotonic() < end:
            state = self.client.call("status")
            if state.get("name_page", {}).get("visible"):
                raise HostError("Direct mini-stage entry exposed a name page")
            if state.get("mini_stage", {}).get("ready"):
                self.client.call("screenshot", path=str(self.run / "mini-ready.png"))
                (self.run / "direct-entry.json").write_text(json.dumps(state, ensure_ascii=False, indent=2) + "\n")
                return state
            time.sleep(0.1)
        raise HostError("Mini stage did not become ready")

    @classmethod
    def previous_run(cls) -> Path | None:
        """The newest finished debug run with a report, for build reuse."""
        runs = sorted((p for p in DEBUG_DIR.glob("*Z") if (p / "report.json").exists()), reverse=True) if DEBUG_DIR.exists() else []
        return runs[0] if runs else None

    @classmethod
    def attach(cls, run: str | Path | None = None) -> "Session":
        """The given run, or the newest running game that answers (running_games())."""
        if run is None:
            for candidate in running_games():
                probe = Client(candidate, timeout=3)
                try:
                    probe.call("methods")
                except HostError:
                    continue
                finally:
                    probe.close()
                return cls(candidate)
            raise HostError("no running game with the debug interface: turn it on in Options → About, or start the "
                            "game with --debug (a development session: srw64ctl launch)")
        session = cls(Path(run))
        if not has_endpoint(session.run):
            raise HostError(f"{session.run} has no debug endpoint (not a debug run, or the game has ended)")
        return session

    def alive(self) -> bool:
        if self.process is not None:
            return self.process.poll() is None
        try:
            self.client.call("methods")
            return True
        except HostError:
            return False

    def record(self, seconds: float, path: str | Path | None = None, width: int = 960, fps: int = 30, ffmpeg: str | None = None) -> dict:
        """An MP4 of the next `seconds` of play, as presented (the host reads every present
        back, scaled to `width`). Frames go on a steady `fps` timeline: each tick shows the
        latest present by then, so a stalled stretch plays as a held frame. The game's sound
        is the audio track. Needs ffmpeg."""
        self.record_start(width, fps, ffmpeg=ffmpeg)
        try:
            time.sleep(seconds)
        except BaseException:
            self.client.call("record.stop")
            raise
        return self.record_stop(path, fps)

    def record_start(self, width: int = 960, fps: int = 30, encode: bool | None = None, ffmpeg: str | None = None,
                     lockstep: bool | None = None) -> dict:
        """Start a recording that `record_stop` ends, for input sent in between. The host puts the
        presents on a steady `fps` timeline by their VI and, with an ffmpeg of its own (`ffmpeg`,
        its SRW64_FFMPEG, or one on its PATH), encodes the MP4 itself (`encode`, the default); in
        lockstep (the default while encoding) the game waits for a slow encoder instead of dropping
        frames. Without an encoder the raw frames come back and `record_stop` encodes them here."""
        params: dict = {"width": width, "fps": fps}
        if encode is not None:
            params["encode"] = encode
        if ffmpeg:
            params["ffmpeg"] = ffmpeg
        if lockstep is not None:
            params["lockstep"] = lockstep
        self._recording = self.client.call("record.start", **params)
        return self._recording

    def record_stop(self, path: str | Path | None = None, fps: int = 30) -> dict:
        started, self._recording = getattr(self, "_recording", None), None
        result = self.client.call("record.stop")
        local = self.local()
        if result.get("mp4"):   # encoded on the host: only the MP4 comes over
            directory = Path(result["mp4"]).parent if local else host_path(result["mp4"]).parent
            if path:
                target = Path(path)
            elif local:
                target = Path(result["mp4"]).parent.with_suffix(".mp4")
            else:
                target = self.run / "remote-files" / Path(*self.remote_relative(str(directory)).parts).with_suffix(".mp4")
            target.parent.mkdir(parents=True, exist_ok=True)
            source = self.local_file(result["mp4"])
            if source.resolve() != target.resolve():
                shutil.move(str(source), str(target))
            if local:
                shutil.rmtree(directory, ignore_errors=True)
            else:
                self.client.call("file.remove", path=str(directory))
                try:
                    source.parent.rmdir()
                except OSError:
                    pass
            emitted = result["frames"] + (result.get("held") or 0)   # unique presents plus the holds between them
            return {"path": str(target), "seconds": round(emitted / max(1, result["fps"]), 2), "presents": result["presents"],
                    "frames": emitted, "unique": result["frames"], "held": result.get("held"), "same_tick": result.get("same_tick"), "dropped": result.get("dropped"),
                    "size": [result["width"], result["height"]], "fps": result["fps"],
                    "trimmed": [result.get("trimmed_lead", 0), result.get("trimmed_tail", 0)],   # black frames dropped at the ends (trim_black)
                    "audio_seconds": round(result["audio_frames"] / result["audio_rate"], 2) if result.get("audio_rate") else None}
        if local:
            directory = Path(started["directory"]) if started else Path(result["frames_path"]).parent
            target = Path(path) if path else directory.with_suffix(".mp4")
        else:  # the host's own name for it (perhaps a Windows path), sent back as is to remove it
            directory = started["directory"] if started else str(host_path(result["frames_path"]).parent)
            # The Switch (no ffmpeg there; its paths are "/switch/Marchwind64/…"): the raw
            # frames, gigabytes, stay where they are rather than coming over the connection.
            if str(directory).replace("sdmc:", "", 1).startswith("/switch/"):
                return {"kept": directory, "frames_path": result["frames_path"], "times_path": result["times_path"],
                        "audio_path": result.get("audio_path"), "frames": result["frames"],
                        "size": [result["width"], result["height"]], "fps": fps,
                        "note": "raw frames left on the host (no ffmpeg there); fetch them yourself to encode"}
            relative = self.remote_relative(directory)
            target = Path(path) if path else self.run / "remote-files" / Path(*relative.parts).with_suffix(".mp4")
        target.parent.mkdir(parents=True, exist_ok=True)
        w, h, count = result["width"], result["height"], result["frames"]
        frames_path, times_path = self.local_file(result["frames_path"]), self.local_file(result["times_path"])
        # "seconds" a line, or "seconds vi" (the VI the present happened at: a steady timeline).
        rows = [line.split() for line in times_path.read_text().splitlines() if line.strip()][:count]
        if rows and len(rows[0]) > 1 and result.get("first_vi") is not None:
            times = [(int(row[1]) - int(rows[0][1])) / 60 + float(rows[0][0]) for row in rows]
        else:
            times = [float(row[0]) for row in rows]
        if not times:
            raise HostError("no frames were presented while recording")
        size = w * h * 3
        command = ["ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}",
                   "-r", str(fps), "-i", "-"]
        audio_path = None
        if result.get("audio_frames") and result.get("audio_rate"):
            audio_path = self.local_file(result["audio_path"])
            # The video's first tick is the first one with a present; the sound starts at its first block.
            offset = result["audio_start"] - math.ceil(times[0] * fps) / fps
            command += ["-itsoffset", f"{offset:.4f}", "-f", "s16le", "-ar", str(result["audio_rate"]), "-ac", "2",
                        "-i", str(audio_path), "-map", "0:v", "-map", "1:a", "-c:a", "aac", "-b:a", "192k", "-shortest"]
        command += ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "20", str(target)]
        encoder = subprocess.Popen(command, stdin=subprocess.PIPE)
        with open(frames_path, "rb") as frames:
            shown, frame = -1, b""
            for tick in range(int(times[-1] * fps) + 1):
                wanted = shown
                while wanted + 1 < len(times) and times[wanted + 1] <= tick / fps:
                    wanted += 1
                if wanted != shown and wanted >= 0:
                    frames.seek(wanted * size)
                    frame, shown = frames.read(size), wanted
                if frame:
                    encoder.stdin.write(frame)
        encoder.stdin.close()
        if encoder.wait() != 0:
            raise HostError(f"ffmpeg could not encode {target}")
        frames_path.unlink(missing_ok=True)
        times_path.unlink(missing_ok=True)
        if audio_path:
            audio_path.unlink(missing_ok=True)
        elif local:
            Path(result.get("audio_path", directory / "audio.s16")).unlink(missing_ok=True)
        if local:
            directory.rmdir()
        else:
            self.client.call("file.remove", path=str(directory))
            try:
                frames_path.parent.rmdir()  # the copies' folder in remote-files/, now empty
            except OSError:
                pass
        gaps = [b - a for a, b in zip(times, times[1:])]
        return {"path": str(target), "seconds": round(times[-1], 2), "presents": count, "size": [w, h], "fps": fps,
                "longest_gap_ms": round(max(gaps) * 1000) if gaps else None,
                "audio_seconds": round(result["audio_frames"] / result["audio_rate"], 2) if audio_path else None}

    def quit(self, timeout: float = 30.0) -> dict:
        try:
            self.client.call("quit")
        except HostError:
            pass
        self.client.close()
        if remote := self.remote():
            # The report stays on that machine; the local forward is no longer needed.
            (self.run / "debug.json").unlink(missing_ok=True)
            if remote.get("forward_pid"):
                try:
                    os.kill(int(remote["forward_pid"]), signal.SIGTERM)
                except OSError:
                    pass
            return {"status": "quit sent", "host": remote["host"], "run": remote["run"]}
        deadline = time.monotonic() + timeout
        report = self.run / "report.json"
        while time.monotonic() < deadline:
            if self.process is not None and self.process.poll() is not None and report.exists():
                break
            if self.process is None and report.exists():
                break
            time.sleep(0.2)
        return json.loads(report.read_text()) if report.exists() else {"status": "report not written yet"}

    # -- reading -----------------------------------------------------------------

    def events(self, log: str, since: int = 0, kinds: list[str] | None = None) -> tuple[list[dict], int]:
        """Rows of one event log from line `since`, and the cursor for the next call."""
        if log not in EVENT_LOGS:
            raise HostError(f"unknown log {log!r}; known: {', '.join(EVENT_LOGS)}")
        path = self.run / EVENT_LOGS[log]
        if not self.local():
            try:
                path = self.local_file(f"{self.host_run()}/{EVENT_LOGS[log]}")
            except HostError:
                return [], since
        if not path.exists():
            return [], since
        lines = path.read_text().splitlines()
        rows = []
        for line in lines[since:]:
            try:
                row = json.loads(line)
            except json.JSONDecodeError:
                break  # a line being written; the next call picks it up
            if not kinds or row.get("kind") in kinds or row.get("action") in kinds:
                rows.append(row)
        return rows, len(lines)

    def wait(self, timeout: float = 30.0, poll: float = 0.1, **until) -> dict:
        """Poll status until every condition holds; returns the matching status."""
        deadline = time.monotonic() + timeout
        while True:
            status = self.client.call("status")
            if satisfied(status, until, self):
                return status
            if time.monotonic() > deadline:
                raise HostError(f"timed out waiting for {until}; last VI {status.get('vi')}")
            time.sleep(poll)


def satisfied(status: dict, until: dict, session: Session | None = None) -> bool:
    """Conditions: vi (at least), dialogue_active, choice_active (a 3D44 choice box), intro_active, name_page (visible),
    link_page (visible), intermission_page (visible), battle_page (visible), parts_page (visible), ability_page (visible), swap_page (visible), save_page (visible), title_major, text (substring of the
    active dialogue), event ({log, kind})."""
    dialogue = status.get("dialogue") or {}
    intro = (status.get("intro") or {}).get("step") or {}
    checks = {
        "vi": lambda value: status.get("vi", 0) >= value,
        "dialogue_active": lambda value: bool(dialogue.get("active")) == value,
        "choice_active": lambda value: bool((status.get("choice") or {}).get("active")) == value,
        "intro_active": lambda value: bool(intro.get("active")) == value,
        "name_page": lambda value: bool((status.get("name_page") or {}).get("visible")) == value,
        "link_page": lambda value: bool((status.get("link_page") or {}).get("visible")) == value,
        "intermission_page": lambda value: bool((status.get("intermission_page") or {}).get("visible")) == value,
        "title_major": lambda value: (status.get("intro") or {}).get("title_major") == value,
        "text": lambda value: any(value in box.get("text", "") for box in dialogue.get("boxes", []) if box.get("active")),
        "battle_page": lambda value: bool((status.get("battle_page") or {}).get("visible")) == value,
        "parts_page": lambda value: bool((status.get("parts_page") or {}).get("visible")) == value,
        "ability_page": lambda value: bool((status.get("ability_page") or {}).get("visible")) == value,
        "swap_page": lambda value: bool((status.get("swap_page") or {}).get("visible")) == value,
        "save_page": lambda value: bool((status.get("save_page") or {}).get("visible")) == value,
    }
    for key, value in until.items():
        if key == "event":
            if session is None:
                return False
            rows, _ = session.events(value["log"], 0, [value["kind"]] if value.get("kind") else None)
            if len(rows) < value.get("count", 1):
                return False
            continue
        if key not in checks:
            raise HostError(f"unknown wait condition {key!r}")
        if not checks[key](value):
            return False
    return True


def run_keys(client: Client, steps: list[dict]) -> list[dict]:
    """Game keyboard steps: {"press": "e+return", "hold_ms": 150}, {"down": "e+z"},
    {"up": "e+z"}, {"release_all": true} or {"wait_ms": 500}. Returns each step's result."""
    results = []
    for step in steps:
        if not isinstance(step, dict) or not step:
            raise HostError(f"a key step must be an object, got {step!r}")
        if "wait_ms" in step:
            wait = step["wait_ms"]
            if not isinstance(wait, (int, float)) or not 0 <= wait <= 60000:
                raise HostError("wait_ms must be 0..60000")
            time.sleep(wait / 1000)
            results.append({"waited_ms": wait})
            continue
        unknown = set(step) - {"press", "down", "up", "release_all", "hold_ms"}
        if unknown:
            raise HostError(f"unknown key step fields: {', '.join(sorted(unknown))}")
        results.append(client.call("keys", **step))
    return results
