---
title: "Disc battle voices tool 1.1.3: lines in the wrong character's voice, and more of Garalia"
date: 2026-12-25
summary: Version 1.1.3 of the disc battle voices tool fixes Alpha and Alpha Gaiden lines that played in another character's voice, and fills in six of Garalia's silent attack lines with her own recordings. Please build your package again with the new tool.
---

The [tool](https://github.com/dyzz/srw64-recomp-disc-voice-mod) that builds battle voices from your own discs is now at version 1.1.3. Thanks to the player who reported the problem on [GitHub](https://github.com/dyzz/srw64-recomp/issues/45) and helped listen to and choose the voices.

## What changed

- **Wrong voices**: 15 lines from Alpha and 9 from Alpha Gaiden played in another character's voice. Garalia's "そこだ!", for example, was spoken by Chum. These lines now use the right character's own recording, or are left out.
- **Garalia's attack lines**: six of them had no voice, because none of the supported discs has her saying those exact words. They now use lines of her own with a similar meaning or tone, and so does "そこだ!".
- **Lines left out**: three of Show's, two of Garalia's and one of Ciela's used to play in someone else's voice. The discs have no suitable recording by the right character, so they are now silent.

All seventeen discs together still voice 8,644 lines, about 76%. Only 14 lines differ from 1.1.2; the rest are exactly the same.

## How to update

Download the new tool from GitHub and build the `.srw64mod` again with the same command as before. Drag it onto the game window to install; it replaces the old version. The package is for your own use; please do not share it.
