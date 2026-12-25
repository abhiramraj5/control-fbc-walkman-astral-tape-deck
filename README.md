# FBC Walkman: Astral Tape Deck (`v0.7.0`)

![Latest Release](https://img.shields.io/badge/release-v0.7.0-e23434)
![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20(x64)-0078d4)
![API](https://img.shields.io/badge/Renderers-DX12%20%2B%20DX11-555555)
![Achievements](https://img.shields.io/badge/Steam%20Achievements-100%25%20Safe-2ea44f)
![License](https://img.shields.io/badge/license-MIT-blue)

**Exclusive `<5m` Walkman Animation & Strict Ordered-Queue Music Player for `SHÜM 1`, `SHÜM 2`, and `Jukebox` (*Control* & *Control Ultimate Edition*)**

**Author:** `razzprime23` | **Download:** [**Latest Release (`v0.7.0`)**](https://github.com/abhiramraj5/control-fbc-walkman-astral-tape-deck/releases/latest) | **License:** [MIT](LICENSE.txt) | **Internal Plugin:** `ControlWalkman.asi`

> *Walk within **`5 m`** of **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** → Jesse's **Walkman put-on animation** triggers automatically → the sleek **single-playlist Ordered Queue** opens right after (`#1 → #2 → #3`, **NO shuffle!**) → hold **`F`** to launch the mission → close with **`X`** or finish the mission to trigger the **take-off animation**! **Ashtray Maze (*Take Control*)** stays 100% untouched.*

---

## What's New in `v0.7.0`

- **Automatic Put-On & Take-Off Walkman Animation (`Stage 2B-2`, real `puppet::Mixer` ABI):**
  - Plays `andro_m09_use_walkman_stand.binanimclip` automatically on approach (`<= 5.0 m` to `SHÜM 1`, `SHÜM 2`, or `Jukebox`) **before** the song picker opens (`AnimLeadDelaySec=1.4 s`).
  - Plays `andro_m09_take_off_walkman_stand.binanimclip` when closing with **`X`**, walking **`>= 5.8 m`** away, dying, or returning to menu.
  - Uses exact disassembled `puppet_rmdwin10_f.dll` ABI (`allocateSource(category=2)`, `ClipSampler::sampleChannels`, `setSourceWeight`, `freeSource` — all on the animation thread; safe fallback to cassette click SFX if unmounted; set `EnableHeadphoneAnim=0` in INI to disable).
  - *Honest note on 3D `ahti_headset.binfbx` prop:* Jesse's skeleton has `0/16` pre-built headset sockets outside *Ashtray Maze* and `coregame_rmdwin10_f.dll` does not export `spawnEntity`/`attachEntity`, so `v0.7.0` delivers the real animation cleanly with zero `.rmdp` packing or crash risk.
- **Single Master Playlist + STRICT Selected-Order Queue (NO Shuffle!):**
  - Removed multi-tab clutter (`All`/`Liked`/folders) and **removed Shuffle completely**!
  - Click any song in the single scrollable list to add it as **`1`**, **`2`**, **`3`**, ... (removing `#2` automatically renumbers `#3 → #2`).
  - Plays **strictly in your exact chosen order** (`Loop: ALL` or `Loop: OFF`). If your queue is empty, *Control* keeps vanilla audio!
- **Upgraded Sleek FBC Glass UI (`388×492` & `336×52` Pill):**
  - Refined obsidian glass panel with crimson accent strip, subtle inner sheen, spinning cassette reels, 5-bar pre-volume EQ, numbered crimson queue badges (`1`, `2`, `3`...), `Clear` button, `Quiet` / `Balanced *` / `Loud` SFX-safe mix presets (**NO slider**), and slim `PLAYING 1/3  (ESC: Queue)` combat pill.
  - Stays visible & **`RECT`-scoped clickable** inside `SHÜM`/`Expeditions` popups AND inside **`ESC` Pause** during matches (click any song to jump straight to it!).
- **Zero Outer-Area Popups, Zero `'H'` Key & Double-Locked *Ashtray Maze*:**
  - Outer free-roam stays 100% hidden & silent; zero keyboard hooks anywhere (`↑↓←→`, `WASD`, `Space`, `Enter`, `R`, `C`, `F`, `ESC`, `F1–F12` 100% native).
  - *Ashtray Maze (`Take Control`)* cancels immediately and stays 100% untouched (`YIELDED: MAZE`).

## Quick Start
1. Install **[Control Universal Fix Pack (`v2.1.0+`)](https://github.com/abhiramraj5/control_mod_fixes_everything/releases/latest)** (`iphlpapi.dll` loader).
2. Extract **`FBC_Walkman_Astral_Tape_Deck_v0.7.0.zip`** into `Control\` (`Control\plugins\ControlWalkman.asi`).
3. Run **`1-Click Apply Control Fixes.bat`** → Option **`[5]`** (or set `LoadWalkmanPlugin=1` in `ControlTexturePoolGuard.ini`).
4. Drop your own `.mp3/.flac/.wav/.ogg/.m4a` songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. Walk within **`5 m`** of **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`**, watch Jesse's Walkman animation, press **`F`** or **`ESC`** to click songs in exact order (`1 → 2 → 3`), and launch!

## Building From Source
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\build.ps1" -Test
```

Author: **`razzprime23`** (MIT License) | Root causes: [what really cause of this and what are fixed.txt](what%20really%20cause%20of%20this%20and%20what%20are%20fixed.txt)
