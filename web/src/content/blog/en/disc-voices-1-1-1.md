---
title: "Disc battle voices tool 1.1.1: the right speed, and Shin's lines on their own voices"
date: 2026-12-04
summary: Version 1.1.0 of the disc battle voices tool played IMPACT, Z and MX voices at 22050 Hz, about 8% slow and low. Version 1.1.1 plays them at 24000 Hz and gives 178 lines from Shin Super Robot Wars their right voice. Please build your package again with the new tool.
---

The [tool](https://github.com/dyzz/srw64-recomp-disc-voice-mod) that builds battle voices from your own discs is now at version 1.1.1. In 1.1.0 some discs' voices played at the wrong speed because I got their sample rate wrong. Thanks to the player who reported and measured it on [GitHub](https://github.com/dyzz/srw64-recomp-disc-voice-mod/issues/1).

## Speed

- **IMPACT, Z and MX** store their voices at 24000 Hz. Version 1.1.0 played them at 22050 Hz, about 8% slow and lower in pitch. Version 1.1.1 plays them at 24000 Hz. With all seventeen discs, about 4,970 lines come from these three, so this is the biggest change.
- **Z's original release** has about 1,080 clips that already play slow in the game itself. The PlayStation 2 the Best reprint shortened them to 92% of their length. The tool shortens the original's clips by the same amount, so the original disc alone gives the same voices as the Best.
- **GC** has one clip stored at 44100 Hz (a soldier's "このっ!!"). It used to play too slow; it is now read at its own rate.

## Shin Super Robot Wars

- In Shin Super Robot Wars, many characters' recordings are a few numbers off from the voice numbers in the battle script, so the original game itself plays some lines with another line's voice. Version 1.1.1 checked every line with speech recognition, and 178 lines now use the clip where that line is actually spoken.
- Five lines were never recorded on the disc. Version 1.1.0 gave them a click or a different line; they are now left out.
- Shin now voices 1,466 lines instead of 1,514. All seventeen discs together voice 8,644 lines instead of 8,649, still about 76%.

The voices from every other disc are exactly the same as in 1.1.0.

## How to update

Download the new tool from GitHub and build the `.srw64mod` again with the same command as before. Drag it onto the game window to install; it replaces the old 1.1.0. The package is for your own use; please do not share it.
