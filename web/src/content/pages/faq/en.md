---
title: FAQ
lead: Get started, move saves, update the HD pack or troubleshoot crashes.
---

<span id="install"></span>

## Setup and launch

<span id="rom"></span>

### Which ROM do I need?

Use your own **Japanese Rev 0** ROM of Super Robot Wars 64 (`.z64`, `.v64` or `.n64`). The game reads its content from the ROM, which is not included. [Check the SHA-256](/en/install/#rom).

<span id="rom-location"></span>

### Where do I put the ROM?

Extract the ROM first. Where a filename is required, keep the extension and use `rom.z64`, `rom.v64` or `rom.n64`.

- **Windows** — Next to `Marchwind64.exe` or in `%LOCALAPPDATA%\SRW64Recomp\`. Show file extensions to avoid `rom.z64.z64`.
- **Linux / Steam Deck** — Next to `marchwind64.sh` or in `~/.local/share/srw64-recomp/`.
- **macOS / Android** — Select the file at first launch. No renaming needed.
- **Switch** — In `/switch/Marchwind64/` on the SD card.

### Do I need an emulator? What changes?

No emulator or BIOS is needed. Marchwind64 runs natively and keeps the original story, adding widescreen, fast-forward, dialogue history and autosaves. Disable rule fixes in **Options → Rules**. [System requirements](/en/install/#requirements) · [Android devices](/en/android/)

### How do I use portable mode on Windows?

Create an empty `user-data` folder beside `Marchwind64.exe`. Existing saves and settings are copied in on first launch and synced back on normal exit. Copy the entire game folder to move PCs.

### How do I start or update on Switch?

Hold **R** while launching a game, then choose Marchwind64 in hbmenu. Album mode lacks memory. First import takes about 30 seconds. Some stutter is expected.

Switch has no update alerts. Before extracting the [new release](/en/install/#switch), remove **only** `fonts`, `dialogue`, `stages` and `splash`. Keep `game`, saves and settings.

<span id="saves"></span>

## Save data

### How do I back up or move saves?

**Quit the game and copy the entire `saves` folder** to the matching location on the new device.

- **Windows** — `%LOCALAPPDATA%\SRW64Recomp\saves`
- **Windows portable** — `user-data\saves`
- **macOS** — `~/Library/Application Support/SRW64Recomp/saves`
- **Linux / Steam Deck** — `~/.local/share/srw64-recomp/saves`
- **Android** — Files → Marchwind64 → `saves`
- **Switch** — `/switch/Marchwind64/saves`

### Can I exchange saves with emulators?

Yes. **Options → Saves** exports slots 1 and 2 for ares, Project64, mupen64plus and RetroArch. To import, put the file in `import` and import it from the same menu. Existing slots are preserved. You can also copy `cartridge.sram` directly to or from an ares `.ram` file.

### Are there save states?

No. Autosaves run after a map, before deployment and at the start of each turn. Load them from the title screen. Turn saves restart that turn. **Options → Saves** lets you change the default 3 intermission and 5 turn saves or turn autosaves off.

<span id="hd"></span>

## HD pack

### How do I install HD art?

The optional [HD pack](/en/install/#hd) changes graphics only. See the included notes for credits on AI artwork and upscaled images.

- **Desktop** — Put `hd` in the user data folder or beside the game. The user folder takes priority. On macOS, move the app to Applications in Finder first.
- **Android** — Long-press the app icon, choose **Import HD Pack** and select the ZIP.
- **Switch** — Extract the Switch-specific pack to the root of the SD card.

<span id="hd-update"></span>

### Can I unpack an update over the old HD pack?

**Do not merge folders.** Only download a new pack when its version changes. To update or reinstall manually on desktop:

1. Quit the game and rename `hd` to `hd-old`.
2. Extract the new pack and put its `hd` folder in the original location.
3. Test a battle before deleting `hd-old`. Your saves are unaffected.

### How do I switch graphics?

Press **4**, **F6** or the right stick, or use **Options → General → Images**. The game starts in HD if installed. The separate map unit icon setting is saved.

## Language and controls

### How do I change languages or remap buttons?

**Options → Language** saves your choice of Chinese, English, Japanese or Korean (translated by [테오](https://github.com/jung5441)). **Options → Input** lists shortcuts and lets you remap keys and buttons. On Android without a controller, tap the screen for touch controls.

### How do I quit on Steam Deck?

Choose **Exit Game** from the Steam menu to save and quit.

## Troubleshooting

### Battles crash with HD enabled. What should I try?

Switch to original graphics (**F6** on a keyboard) and retry the same battle. If it works, old files may remain. [Reinstall the HD pack](#hd-update). If it still crashes, [send a problem report](#report).

<span id="gpu"></span>

### Can I use an older GPU? What if the game freezes?

Windows automatically tries Direct3D 11 compatibility mode on older GPUs. Frame interpolation, MSAA and RetroArch filters are unavailable in this mode.

- **Windows** — Install the latest drivers from the GPU maker. Update both GPUs on dual-GPU laptops.
- **Linux** — Update your distribution’s Mesa or NVIDIA drivers. On **Steam Deck**, update SteamOS.

<span id="report"></span>

### How do I report a bug or suggest a translation?

**Bugs** — Export a problem report from **Options → Report** and attach it to a [GitHub issue](https://github.com/dyzz/srw64-recomp/issues) with your version, platform and steps to reproduce. It includes settings and recent logs, excluding ROMs and saves.

**Translations** — Suggest a correction beside the relevant line in [Story](/en/story/) or [Library](/en/library/).
