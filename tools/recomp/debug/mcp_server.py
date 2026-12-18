#!/usr/bin/env python3
"""MCP server for debugging the native host (docs/guide/debug-interface.md).

Standard library only: MCP over stdio is newline-delimited JSON-RPC 2.0, and
the project environment has no MCP package. Registered for Claude Code in the
repository's .mcp.json.
"""
from __future__ import annotations

import base64
import json
import re
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))  # tools/, home of the recomp package
from recomp.debug.session import EVENT_LOGS, HostError, Session, run_keys  # noqa: E402

PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
INSTRUCTIONS = """Drive the SRW64 native host (Marchwind64) for debugging. Start with srw64_attach to reach a running game
(the player's own, with Options → About → AI debug interface on or started with --debug; a Deck or phone attached
with attach.py; or a srw64ctl.py session), or srw64_launch to build and start a separate development session.
Then read srw64_status and take srw64_screenshot. Two input layers:
- srw64_keys: the classic game keyboard, fixed whatever the player bound (Z=A, X=B, Enter=START, arrows, E=R, Q=L,
  I/K=C-up/down, WASD stick, F5 reload dialogue text, F6 images, F7 language, Esc as the player's Esc: B where there is something to cancel, else the quit question). Goes through the same path as real keys,
  window focus not required. Reading controls: E+Z fast-forward, E+Enter skip, I/K text size.
- srw64_pad: a virtual controller (Steam Deck names; View opens the settings, L2/R2 are host keys).
- srw64_ui_tree / srw64_click / srw64_type / srw64_ui_key / srw64_menu: the shared SDL/RmlUi UI that
  replaces game screens (name page, settings window, menu bar), by generic keyboard and mouse.
Coordinates are points from the window's top-left; use srw64_ui_tree to find controls.
srw64_launch sessions run in their own directory under build/recomp/debug/ and never touch play saves; a player's
game reached with srw64_attach is their real game: saving or changing settings there is for real."""

WINDOW = {"description": "\"game\" (default), \"key\", a window number, or a title substring", "type": ["string", "integer"]}
TOOLS = [
    {"name": "srw64_launch", "description": "Build if needed and start a debug session of the game (interactive window, isolated run directory). Replaces the current session handle; an earlier game keeps running until quit or until this server exits.",
     "inputSchema": {"type": "object", "properties": {
         "language": {"type": "string", "enum": ["ja", "zh-Hans", "zh-Hant", "zh-Hant-HK", "en", "ko"]},
         "images": {"type": "string", "enum": ["original", "hd"]},
         "audio": {"type": "boolean", "description": "play the game's sound (off by default); recordings then carry it"},
         "rules": {"description": "\"fixed\" (default: corrections on), \"original\", \"all\", or a list of rule ids", "type": ["string", "array"]},
         "save": {"type": "string", "description": "path of a 32 KiB SRAM to start from"},
         "mini_stage": {"type": "string", "description": "mini stage definition to substitute for the first stage (F8 on the title menu)"},
         "reuse_build": {"type": "boolean", "description": "skip the rebuild when nothing changed since the last debug run"}}}},
    {"name": "srw64_attach", "description": "Use a running game. Without run: the newest one that answers among the player's "
                                            "games with the debug interface on (found in their user folder), the last attach.py "
                                            "(Deck, phone) and the last srw64ctl launch. run: a run directory (<user folder>/sessions/<id>/run).",
     "inputSchema": {"type": "object", "properties": {"run": {"type": "string"}}}},
    {"name": "srw64_status", "description": "VI, window, locale, image mode, rules, title/intro state, the dialogue reader (page, text size, speed, history, skip) with its boxes, the name page, the Link Battler page, recent native notices (banners), native UI windows and focus, held keys.",
     "inputSchema": {"type": "object", "properties": {"history": {"type": "boolean", "description": "include the full dialogue history"}}}},
    {"name": "srw64_keys", "description": "Game keyboard. Either {press, hold_ms} or a list of steps: {press|down|up: \"e+z\", hold_ms}, {wait_ms}, {release_all: true}. Keys: z x space return up down left right q e i k j l w a s d escape f6 f7 f8 f5 f12.",
     "inputSchema": {"type": "object", "properties": {
         "press": {"type": "string"}, "hold_ms": {"type": "integer"},
         "steps": {"type": "array", "items": {"type": "object"}}}}},
    {"name": "srw64_pad", "description": "A virtual controller merged into the real one every frame (controller hints, native pages, and the host keys View, L2, R2). Names follow the Steam Deck and press what its default bindings give (x: C-left, y: battle animation, l3: language, r3: Original/HD, r4: 2x speed; pause: the pause, no Deck button): a b x y menu view l1 r1 l2 r2 l3 r3 r4 pause up down left right ls_up ls_down ls_left ls_right rs_up rs_down rs_left rs_right; combine with +. {press, hold_ms} or {down} / {up} / {release_all: true}.",
     "inputSchema": {"type": "object", "properties": {
         "press": {"type": "string", "description": "e.g. \"r2\" or \"r1+menu\""}, "hold_ms": {"type": "integer", "minimum": 0, "maximum": 10000},
         "down": {"type": "string"}, "up": {"type": "string"}, "release_all": {"type": "boolean"}}}},
    {"name": "srw64_buttons", "description": "N64 controller buttons directly, below the keyboard layer (a b z start up down left right l r c_up c_down c_left c_right), held for vis frames.",
     "inputSchema": {"type": "object", "required": ["buttons"], "properties": {
         "buttons": {"type": "string", "description": "e.g. \"r+start\""}, "vis": {"type": "integer", "minimum": 1, "maximum": 600}}}},
    {"name": "srw64_record", "description": "Record the next seconds of play as an MP4 with the game's sound (every present, scaled to width, on a steady 30 fps timeline) and return its path, the presents seen and the longest gap between two. Play continues meanwhile; send input from another call if needed.",
     "inputSchema": {"type": "object", "properties": {
         "seconds": {"type": "number", "description": "1 to 120"},
         "width": {"type": "integer", "description": "video width in pixels (default 960)"}}, "required": ["seconds"]}},
    {"name": "srw64_screenshot", "description": "Capture the next presented frame with the native overlays (name page) drawn on top, or render another window such as the settings panel.",
     "inputSchema": {"type": "object", "properties": {"window": WINDOW, "overlays": {"type": "boolean"}}}},
    {"name": "srw64_ui_tree", "description": "Visible native windows and their views: class, frame (points, top-left origin), text, enabled, focused.",
     "inputSchema": {"type": "object", "properties": {"window": WINDOW}}},
    {"name": "srw64_click", "description": "Click a native control by its text (button title, field text, label) or at x/y points.",
     "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}, "x": {"type": "number"}, "y": {"type": "number"},
         "window": WINDOW, "button": {"type": "string", "enum": ["left", "right"]}, "count": {"type": "integer"}}}},
    {"name": "srw64_type", "description": "Type text into the focused native text field (click the field first). marked=true leaves it as an input-method composition; unmark=true commits the composition.",
     "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}, "marked": {"type": "boolean"},
         "unmark": {"type": "boolean"}, "window": WINDOW}}},
    {"name": "srw64_ui_key", "description": "Send a key to the native UI (e.g. return, tab, escape, delete, arrows, a-z, f7) with optional modifiers.",
     "inputSchema": {"type": "object", "required": ["key"], "properties": {"key": {"type": "string"},
         "modifiers": {"type": "array", "items": {"type": "string", "enum": ["cmd", "shift", "option", "control"]}}, "window": WINDOW}}},
    {"name": "srw64_menu", "description": "Press a menu bar item by title path, or list a menu (empty path lists the bar).",
     "inputSchema": {"type": "object", "properties": {"path": {"type": "array", "items": {"type": "string"}}}}},
    {"name": "srw64_mouse", "description": "Real mouse events into the game window's SDL queue, as a player's mouse makes them: the mouse on the original's screens (map cursor, clicks, wheel; status.mouse) and right-click back on our pages. action move/down/up/click/wheel at x/y window points; button left/right/middle/x1/x2; amount = wheel steps, positive away from the player; amount_x = sideways steps, positive to the right (L / R on the original's pages).",
     "inputSchema": {"type": "object", "properties": {
         "action": {"type": "string", "enum": ["move", "down", "up", "click", "wheel"]},
         "x": {"type": "number"}, "y": {"type": "number"},
         "button": {"type": "string", "enum": ["left", "right", "middle", "x1", "x2"]},
         "amount": {"type": "number"}, "amount_x": {"type": "number"}}}},
    {"name": "srw64_window", "description": "Resize the game window (640..2560 x 480..1600 points), bring it to the front (needed only to exercise physical-focus behaviour or real mouse events), or press its close button (the game then exits as a player closing the window would).",
     "inputSchema": {"type": "object", "properties": {"width": {"type": "integer"}, "height": {"type": "integer"}, "front": {"type": "boolean"},
         "close": {"type": "boolean"}}}},
    {"name": "srw64_settings", "description": "Change rules (preset or id list), language, image mode, the interface size, the UI modes, the refresh rate (original 30, 60 or the display's: RT64 interpolation), the frame-rate readout or the 2x game speed directly.",
     "inputSchema": {"type": "object", "properties": {"rules": {"type": ["string", "array"]},
         "refresh_rate": {"type": "string", "enum": ["original", "60", "display"]}, "show_fps": {"type": "boolean"}, "game_speed": {"type": "integer", "enum": [1, 2]},
         "locale": {"type": "string", "enum": ["ja", "zh-Hans", "zh-Hant", "zh-Hant-HK", "en", "ko"]}, "images": {"type": "string", "enum": ["original", "hd"]},
         "battle_ui": {"type": "string", "enum": ["native", "hd", "original"]},
         "ui_size": {"type": "string", "enum": ["standard", "large", "largest"]},
         "aspect": {"type": "string", "enum": ["auto", "4:3"]},
         "intermission_ui": {"type": "string", "enum": ["native", "original"]},
         "name_entry_ui": {"type": "string", "enum": ["native", "original"]},
         "title_ui": {"type": "string", "enum": ["native", "original"]},
         "dialogue_hints": {"type": "string", "enum": ["off", "auto", "always"]}}}},
    {"name": "srw64_choice_show", "description": "Open a choice box on demand (for a recording of the moment of choosing): an injected event of optional dialogue lines (text ids; line_op 3D3E-3D43, default 3D3E) and one 3D44 [slot 0/1, options 1-8, text_id of the option text whose <BR> lines are the options], run at the next idle frame of the player's phase on the tactical map; then srw64_choice_pick answers it. Waits timeout_ms (default 10000).",
     "inputSchema": {"type": "object", "required": ["text_id"], "properties": {"text_id": {"type": "integer"}, "options": {"type": "integer"}, "slot": {"type": "integer"}, "lines": {"type": "array", "items": {"type": "integer"}}, "line_op": {"type": "string"}, "timeout_ms": {"type": "integer"}}}},
    {"name": "srw64_dialogue_show", "description": "Say dialogue lines on the tactical map on demand: an injected event of the given text ids (one 3D3E each; line_op 3D3E-3D43), run at the next idle frame of the player's phase. For a screenshot or recording of a line the stage's own events do not reach. Waits timeout_ms (default 10000).",
     "inputSchema": {"type": "object", "required": ["lines"], "properties": {"lines": {"type": "array", "items": {"type": "integer"}}, "line_op": {"type": "string"}, "timeout_ms": {"type": "integer"}}}},
    {"name": "srw64_title_return", "description": "Back to the title screen as F10 asks: the original's Z+START reset, taken on the tactical map, in the intermission or on the world map; elsewhere refused with a notice (quick_load in srw64_status says usable_title). srw64_status mode is the game's mode byte (3/B/11/16/22 tactical map, 4 intermission, C scene loading, D world map, 2 battle animation).",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "srw64_title_reset", "description": "Straight to the title at the next frame from wherever the game is (the map, a story playing, the intermission; not the battle animation): the map's own reset without its fade, for a recording script that loads the next stage right away. It lands on the original debug menu (mode 1) with the cursor on TITLE: press A (keys z), then START through the logo (srw64_wait title_major 3) and srw64_mini_stage_load.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "srw64_quote_force", "description": "The next generic battle quotes are the given battle text records instead of the random draw, once each: the speaker and the context (attacking, being hit, evading...) follow from each record's own segment, so other speakers and contexts are untouched; a conditional quote in the slot gives way. text_id one record, text_ids several (a whole exchange: the attack, being hit, the counter; 8 at most); 4294967295 clears them. The reply's served_ids are the records already forced since the last clear. For a recording that must show particular lines.",
     "inputSchema": {"type": "object", "properties": {"text_id": {"type": "integer"}, "text_ids": {"type": "array", "items": {"type": "integer"}}, "slot": {"type": "string", "enum": ["attack", "hit"]}}}},
    {"name": "srw64_choice_pick", "description": "Answer the open choice box (3D44; srw64_status choice: options, text_id, cursor, phase): moves its cursor to the option index (from 0) and presses A. Fails while no choice is open or its window is not up yet.",
     "inputSchema": {"type": "object", "required": ["index"], "properties": {"index": {"type": "integer"}}}},
    {"name": "srw64_mini_stage_load", "description": "Load a mini stage file (compiled image or source definition) at run time and enter it: from the title menu like dropping the file on the window, or from the tactical or world map, where it replaces the running stage at the next frame (no title, no restart). The image's route, story_vars and last_choice set the protagonist, story variables and the last choice before the opening runs; a stage without a route plays as Ark. route (0 Brad, 1 Manami, 2 Ark, 3 Selain) overrides the stage's own.",
     "inputSchema": {"type": "object", "required": ["path"], "properties": {"path": {"type": "string"}, "route": {"type": "integer"}}}},
    {"name": "srw64_viewer_start", "description": "Start one battle animation in the Battle Viewer from the title (docs/design/battle-viewer.md): choice {attacker: {unit, pilot, ...}, defender: {unit, pilot, ...}, scene: [left, right], song} as the viewer page sends it, a side optionally with copilot (character number: Lawrence 24, Aisha 32, Cham 183...; the quotes conditioned on a co-pilot) (pilot is the character number and must be one with battle quotes, e.g. Domon is 4, not Bunny 5: a character without a voice part is refused, since its quote would never close), or raw writes [{side, offset, hex}] into the demo's participant records; optional song; route (0 Brad, 1 Manami, 2 Ark, 3 Selain) writes the route variable first so the protagonist's and partner's portraits draw (a fresh boot has none); record {width, fps, ffmpeg} records the animation alone (from its first to its last frame, black trimmed at both ends), finished by srw64_record_stop once battle_viewer.running is false. State is in srw64_status (battle_viewer).",
     "inputSchema": {"type": "object", "properties": {"choice": {"type": "object"}, "writes": {"type": "array", "items": {"type": "object"}}, "song": {"type": "integer"}, "route": {"type": "integer"}, "record": {"type": "object"}}}},
    {"name": "srw64_drop", "description": "Drop a file or folder on the game window (SDL_DROPFILE), as dragging it from the desktop does: a .srw64mod file or a MOD folder installs and opens the MOD manager (docs/design/mod-packages.md). The path is on the machine the game runs on.",
     "inputSchema": {"type": "object", "required": ["path"], "properties": {"path": {"type": "string"}}}},
    {"name": "srw64_game_over", "description": "End the stage in GAME OVER, as the script command 3D4C does, at the next idle frame of the player's phase on the tactical map (no event running); waits for it (timeout_ms, default 10000) and says why not otherwise. For tests of the retry and the turn autosave.",
     "inputSchema": {"type": "object", "properties": {"timeout_ms": {"type": "integer"}}}},
    {"name": "srw64_victory", "description": "Win the stage, as the script command 3D4A does (the result screens, then the stage's end event): an event of that one command run by the original script engine at the next idle frame of the player's phase on the tactical map (no event running); waits until the engine has taken it (timeout_ms, default 10000) and says why not otherwise.",
     "inputSchema": {"type": "object", "properties": {"timeout_ms": {"type": "integer"}}}},
    {"name": "srw64_memory", "description": "Read guest RAM as hex (address such as 0x8015F950, size up to 0x10000). A view while the game runs, not a snapshot.",
     "inputSchema": {"type": "object", "required": ["address"], "properties": {"address": {"type": "integer"}, "size": {"type": "integer"}}}},
    {"name": "srw64_memory_write", "description": "Write bytes (hex) into guest RAM at an address, between the game's own writes, for probes such as forcing a battle background. Debug sessions only; at most 4096 bytes.",
     "inputSchema": {"type": "object", "required": ["address", "hex"], "properties": {"address": {"type": "integer"}, "hex": {"type": "string"}}}},
    {"name": "srw64_record_start", "description": "Start recording the game window and its sound (width in pixels, default 960; fps, default 30) while other calls drive the game; the frames go on a steady timeline by the VI they were presented at. With an ffmpeg on the host (ffmpeg path, its SRW64_FFMPEG, or one on its PATH) the host encodes the MP4 itself and only that file comes back (encode, default true; lockstep, default true, makes the game wait for a slow encoder instead of dropping frames). Stop with srw64_record_stop.",
     "inputSchema": {"type": "object", "properties": {"width": {"type": "integer"}, "fps": {"type": "integer"}, "encode": {"type": "boolean"}, "ffmpeg": {"type": "string"}, "lockstep": {"type": "boolean"}}}},
    {"name": "srw64_record_stop", "description": "Stop the recording started by srw64_record_start, encode it as an MP4 with the game's sound (optional path) and return where it was written.",
     "inputSchema": {"type": "object", "properties": {"path": {"type": "string"}}}},
    {"name": "srw64_wait", "description": "Wait until conditions hold: vi (at least), dialogue_active, choice_active, intro_active, name_page, link_page, intermission_page, battle_page, parts_page, ability_page, swap_page, save_page, title_major (3 = main menu), text (in the active dialogue), event {log, kind, count}.",
     "inputSchema": {"type": "object", "properties": {"until": {"type": "object"}, "timeout_s": {"type": "number"}}}},
    {"name": "srw64_events", "description": "Rows of an event log from a cursor. Logs: " + ", ".join(EVENT_LOGS) + ".",
     "inputSchema": {"type": "object", "required": ["log"], "properties": {"log": {"type": "string", "enum": list(EVENT_LOGS)},
         "since": {"type": "integer"}, "kinds": {"type": "array", "items": {"type": "string"}}}}},
    {"name": "srw64_log", "description": "The run's console.log (stdout and stderr), newest lines last: the last `lines` (default 80) "
        "that contain `grep` (a substring; several separated by |), without the per-frame SRW64_GFX task lines unless asked. "
        "Works for a game on another machine too (a Deck, a phone, a Switch: there the log's tail comes from the game's memory).",
     "inputSchema": {"type": "object", "properties": {"lines": {"type": "integer"}, "grep": {"type": "string"},
         "frames": {"type": "boolean", "description": "keep the SRW64_GFX task lines"}}}},
    {"name": "srw64_perf", "description": "The performance and start-up lines the game wrote (SRW64_PERF every 5 s where it measures, "
        "SRW64_BOOT, SRW64_SHADERS, SRW64_STALL): the last `count` perf lines (default 6) as text and with their key=value "
        "fields, and every boot, shader and stall line.",
     "inputSchema": {"type": "object", "properties": {"count": {"type": "integer"}}}},
    {"name": "srw64_quit", "description": "Quit the game normally and return the run report summary.",
     "inputSchema": {"type": "object", "properties": {}}},
]


class Server:
    def __init__(self):
        self.session: Session | None = None

    def need(self) -> Session:
        if self.session is None:
            try:
                self.session = Session.attach()
            except HostError as error:
                raise HostError(f"{error}. Call srw64_launch first.") from error
        return self.session

    def call_tool(self, name: str, args: dict) -> list[dict]:
        if name == "srw64_launch":
            self.session = Session.launch(**{k: args[k] for k in ("language", "images", "rules", "save", "mini_stage", "reuse_build", "audio") if k in args})
            return text({"run": str(self.session.run), "status": self.session.client.call("status")})
        if name == "srw64_record":
            seconds = float(args["seconds"])
            if not 1 <= seconds <= 120:
                raise HostError("seconds must be 1 to 120")
            return text(self.need().record(seconds, width=int(args.get("width", 960)), fps=int(args.get("fps", 30)), ffmpeg=args.get("ffmpeg")))
        if name == "srw64_attach":
            self.session = Session.attach(args.get("run"))
            return text({"run": str(self.session.run), "status": self.session.client.call("status")})
        session = self.need()
        client = session.client
        if name == "srw64_status":
            return text(client.call("status", history=bool(args.get("history"))))
        if name == "srw64_keys":
            steps = args.get("steps") or ([{"press": args["press"], **({"hold_ms": args["hold_ms"]} if "hold_ms" in args else {})}]
                                          if "press" in args else None)
            if not steps:
                raise HostError("srw64_keys needs press or steps")
            return text(run_keys(client, steps))
        if name == "srw64_pad":
            return text(client.call("pad", **args))
        if name == "srw64_buttons":
            return text(client.call("buttons", **args))
        if name == "srw64_screenshot":
            result = client.call("screenshot", **args)
            data = base64.b64encode(session.local_file(result["path"]).read_bytes()).decode()
            return [{"type": "image", "data": data, "mimeType": "image/png"}] + text(result)
        if name == "srw64_ui_tree":
            return text(client.call("ui.tree", **args))
        if name == "srw64_click":
            return text(client.call("ui.click", **args))
        if name == "srw64_type":
            return text(client.call("ui.type", **args))
        if name == "srw64_ui_key":
            return text(client.call("ui.key", **args))
        if name == "srw64_menu":
            return text(client.call("menu", **args))
        if name == "srw64_mouse":
            return text(client.call("mouse", **args))
        if name == "srw64_window":
            return text(client.call("window", **args))
        if name == "srw64_settings":
            return text(client.call("settings", **args))
        if name == "srw64_mini_stage_load":
            return text(client.call("mini_stage.load", path=args["path"], **({"route": int(args["route"])} if args.get("route") is not None else {})))
        if name == "srw64_choice_pick":
            return text(client.call("choice.pick", index=int(args["index"])))
        if name == "srw64_choice_show":
            return text(client.call("choice.show", **args))
        if name == "srw64_dialogue_show":
            return text(client.call("dialogue.show", **args))
        if name == "srw64_title_return":
            return text(client.call("title.return"))
        if name == "srw64_title_reset":
            return text(client.call("title.reset"))
        if name == "srw64_quote_force":
            return text(client.call("quote.force", **args))
        if name == "srw64_viewer_start":
            return text(client.call("viewer.start", **args))
        if name == "srw64_drop":
            return text(client.call("ui.drop", path=args["path"]))
        if name == "srw64_game_over":
            return text(client.call("game_over", **args))
        if name == "srw64_victory":
            return text(client.call("victory", **args))
        if name == "srw64_memory":
            return text(client.call("memory.read", address=int(args["address"]), size=int(args.get("size", 4))))
        if name == "srw64_memory_write":
            return text(client.call("memory.write", address=int(args["address"]), hex=str(args["hex"])))
        if name == "srw64_record_start":
            return text(session.record_start(int(args.get("width", 960)), int(args.get("fps", 30)), args.get("encode"), args.get("ffmpeg"), args.get("lockstep")))
        if name == "srw64_record_stop":
            return text(session.record_stop(args.get("path")))
        if name == "srw64_wait":
            return text(session.wait(timeout=float(args.get("timeout_s", 30)), **args.get("until", {})))
        if name == "srw64_events":
            rows, cursor = session.events(args["log"], int(args.get("since", 0)), args.get("kinds"))
            return text({"rows": rows, "next": cursor})
        if name in ("srw64_log", "srw64_perf"):
            path = session.local_file(str(Path(session.host_run()) / "console.log")) if not session.local() \
                else Path(session.host_run()) / "console.log"
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
            if name == "srw64_log":
                if not args.get("frames"):
                    lines = [line for line in lines if not line.startswith("SRW64_GFX task")]
                if args.get("grep"):
                    wanted = [part for part in str(args["grep"]).split("|") if part]
                    lines = [line for line in lines if any(part in line for part in wanted)]
                return text("\n".join(lines[-int(args.get("lines", 80)):]))
            perf = [line for line in lines if line.startswith("SRW64_PERF")][-int(args.get("count", 6)):]
            return text({"perf": [{"line": line, "fields": perf_fields(line)} for line in perf],
                         "boot": [line for line in lines if line.startswith(("SRW64_BOOT", "SRW64_SHADERS"))],
                         "stalls": [line for line in lines if line.startswith("SRW64_STALL")]})
        if name == "srw64_quit":
            report = session.quit()
            self.session = None
            keys = ("status", "exit_code", "interactive", "rule_fixes", "native_log_path")
            return text({k: report[k] for k in keys if k in report} or report)
        raise HostError(f"unknown tool {name!r}")

    def handle(self, message: dict) -> dict | None:
        """One JSON-RPC message in; the response, or None for notifications."""
        method, ident = message.get("method"), message.get("id")
        if ident is None:
            return None  # notifications such as notifications/initialized
        try:
            if method == "initialize":
                wanted = (message.get("params") or {}).get("protocolVersion")
                result = {"protocolVersion": wanted if wanted in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0],
                          "capabilities": {"tools": {}},
                          "serverInfo": {"name": "srw64", "version": "0.1.0"},
                          "instructions": INSTRUCTIONS}
            elif method == "ping":
                result = {}
            elif method == "tools/list":
                result = {"tools": TOOLS}
            elif method == "tools/call":
                params = message.get("params") or {}
                try:
                    result = {"content": self.call_tool(params.get("name", ""), params.get("arguments") or {}), "isError": False}
                except (HostError, ValueError, KeyError, OSError) as error:
                    result = {"content": text(f"{type(error).__name__}: {error}"), "isError": True}
            else:
                return {"jsonrpc": "2.0", "id": ident, "error": {"code": -32601, "message": f"unknown method {method}"}}
        except Exception as error:  # a protocol bug must not kill the server
            return {"jsonrpc": "2.0", "id": ident, "error": {"code": -32603, "message": str(error)}}
        return {"jsonrpc": "2.0", "id": ident, "result": result}


def perf_fields(line: str) -> dict:
    """The key=value words of a performance line (lists=21.0/s, list=14.62ms(...), cpu=0:100%), as text."""
    return dict(re.findall(r"(\w+)=((?:[^\s(]|\([^)]*\))+)", line))


def text(value) -> list[dict]:
    return [{"type": "text", "text": value if isinstance(value, str) else json.dumps(value, ensure_ascii=False, indent=1)}]


def main() -> int:
    # MCP messages are UTF-8 whatever the console code page is (Windows: cp936, cp932...).
    sys.stdin.reconfigure(encoding="utf-8")
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    server = Server()
    for line in sys.stdin:
        if not line.strip():
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            response = {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "parse error"}}
        else:
            response = server.handle(message)
        if response is not None:
            sys.stdout.write(json.dumps(response, ensure_ascii=False) + "\n")
            sys.stdout.flush()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
