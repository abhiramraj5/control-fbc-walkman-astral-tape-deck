# FBC Walkman: Astral Tape Deck (`v0.5.0`)

![Latest Release](https://img.shields.io/badge/release-v0.5.0-e23434)
![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20(x64)-0078d4)
![API](https://img.shields.io/badge/Renderers-DX12%20%2B%20DX11-555555)
![Achievements](https://img.shields.io/badge/Steam%20Achievements-100%25%20Safe-2ea44f)
![License](https://img.shields.io/badge/license-MIT-blue)

**Exclusive `SHÜM 1` / `SHÜM 2` & `Jukebox` Custom Music Player for *Control* & *Control Ultimate Edition***

**Author:** `razzprime23` | **Download:** [**Latest Release (`v0.5.0`)**](https://github.com/abhiramraj5/control-fbc-walkman-astral-tape-deck/releases/latest) | **License:** [MIT](LICENSE.txt) | **Internal Plugin:** `ControlWalkman.asi`

> *An Oldest House cassette deck tuned exclusively to the Bureau's combat simulations — leaving **Ashtray Maze (*Take Control*)** sacred and keeping every dodge, shield, evade, levitate, and Service Weapon shot razor clear.*

---

## Why This Mod Exists (And How It Differs From Free-Roam Replacers)

- **Exclusive to `SHÜM 1`, `SHÜM 2` (all arcade modes), and `Jukebox` (Expeditions):** Free-roam exploration and story missions stay completely untouched and silent (`MatchOnlyMode=1`).
- ***Ashtray Maze (`Take Control`)* 100% Untouched:** Double-locked via both `play_mus_diegetic_dlc02_takecontrol_001` and `play_mus_research_maze` / `mus_maze_*`. Cancels any armed track before playback starts and immediately restores `MuteBackgroundMusic(0)` (`YIELDED: MAZE`).
- **`F`-Hold `"Select your own song"` Flow:** Holding **`F`** on **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** opens the sleek top-right glass card saying **`"Select your own song"`** — click a track to arm it for the match (cursor releases immediately so you never shoot while clicking!), or click **`Native`** to keep vanilla game music for that round.
- **Smooth Intro Wait & Equal-Power Fade-In / Fade-Out:**
  - In `SHÜM 1` / `SHÜM 2`, your song waits **`3.0 s`** (`ArcadeIntroDelaySec`) until the arcade intro music ends, then fades in smoothly over **`1.5 s`**.
  - In `Jukebox` (Expeditions), it waits until the loading screen clears, then fades in over **`1.5 s`**.
  - On death, Quit to Menu, or `[X]`, it fades out smoothly over **`1.2 s`** and restores native audio cleanly.
- **Crystal-Clear Combat SFX (3 Recommended Presets — No Slider):** Backed by `MaxOutputGain=0.75` headroom cap + soft-knee limiter so **dodge, shield, evade, levitate, pickup, and gunfire SFX** stay loud and punchy:
  - **`Quiet`** (`35%`, `-19.4 dB`) — Subtle vibe; max SFX & dialogue clarity
  - **`Balanced *`** (`55%`, `-12.1 dB`) — **Recommended default**
  - **`Loud`** (`75%`, `-7.1 dB`) — High-energy arcade mix (soft-limited below `0 dB` clipping)
- **Zero Control Conflicts & Gun-Fire Isolation:** Never intercepts `↑ ↓ ← →`, `WASD`, `Space`, `Enter`, `R`, `C`, `F`, or `F1–F12`. Swallows mouse clicks/raw input while interacting with the player card so clicking songs never fires the Service Weapon.
- **Zero Copyrighted Audio Bundled & 100% Steam Achievements Safe:** Bring your own `.mp3`, `.flac`, `.wav`, `.ogg`, or `.m4a` tracks under `plugins\ControlWalkman\Music\<YourPlaylist>\`. Zero game `.exe` or `.rmdp` packfile modifications!
- **Unicode + CJK Fonts & Slim Match Pill:** Loads `Segoe UI + Nirmala UI + library-only CJK` (`0` `?` boxes), shows a slim `320×50` translucent top-right marquee pill + live bouncing 5-bar EQ during matches, and hides completely on Pause, Options, Main Menu, and Loading screens.

---

## Quick Start (1-Minute Opt-In Install)

1. Install **[Control Universal Fix Pack (`v2.1.0+`)](https://github.com/abhiramraj5/control_mod_fixes_everything/releases/latest)** (provides the hardened open-source `iphlpapi.dll` `ControlTexturePoolGuard v1.2.1` loader — zero ReShade, zero extra proxy DLLs).
2. Download **`FBC_Walkman_Astral_Tape_Deck_v0.5.0.zip`** from [**Releases**](https://github.com/abhiramraj5/control-fbc-walkman-astral-tape-deck/releases/latest) and extract its `plugins\` folder into your `Control\` install directory (`...\Control\plugins\ControlWalkman.asi`).
3. Run **`1-Click Apply Control Fixes.bat`** → choose **`[5]` Configure Optional Custom Music Player** (or set **`LoadWalkmanPlugin=1`** in `Control\ControlTexturePoolGuard.ini`).
4. Drop your own songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. Launch *Control* from your original Steam icon, walk up to **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`**, and **hold `F`**!

### Easy Uninstall (Your Music Stays Safe)
Set **`LoadWalkmanPlugin=0`** in `ControlTexturePoolGuard.ini` (or run Option `[5]` in the Fix Pack) and delete `Control\plugins\ControlWalkman.asi`. Your `Music\` folder is never deleted.

---

## Controls

| Action | Control |
| :--- | :--- |
| **Open `"Select your own song"`** | Hold **`F`** on **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** |
| **Arm song for the match** | Click any song *(collapses to `320×50` pill & releases cursor)* |
| **Keep vanilla music this round** | Click **`Native`** inside the picker |
| **Switch SFX-safe mix** | Click **`Quiet`** / **`Balanced *`** / **`Loud`** *(saved to INI)* |
| **Reopen / minimize pill during match** | **`H`** (or `LB + D-Pad Left` on controller) |
| **Stop & fade out early** | **`[X]`** button or **`Shift+H`** |
| **Next / Prev / Playlist / Like / Rescan** | `N`/`P` (or click `|<` `>|`), `Tab`, `L`, `U` |
| **Untouched *Control* keys** | **`↑ ↓ ← →`, `WASD`, `Space`, `Enter`, `R`, `C`, `F`, `F1–F12`** |

---

## Antivirus & Open-Source Transparency
- Compiled with **`llvm-mingw` (`-O2 -std=c++20 -Wall -Wextra -Werror -fvisibility=hidden -s -Wl,--build-id=none -ffile-prefix-map`)**; verified **`0` private path leaks** and **`85/85` unit tests passing**.
- Because `ControlWalkman.asi` is a native x64 game plugin DLL, antivirus scanners and Nexus Mods may temporarily place fresh uploads into malware-scan quarantine before marking them clean. Full source code, build script (`tools\build.ps1`), and `SHA256SUMS.txt` are included right here so anyone can inspect or rebuild from source.

## Building From Source
Requires **`llvm-mingw`** (`C:\llvm-mingw\bin\x86_64-w64-mingw32-clang++.exe`):
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\build.ps1" -Test
```

## Credits & Third-Party Libraries
- **Author:** `razzprime23` (MIT License)
- **Companion Loader:** [`control_mod_fixes_everything`](https://github.com/abhiramraj5/control_mod_fixes_everything) (`ControlTexturePoolGuard v1.2.1`)
- **Bundled MIT/Public-Domain Libraries (`third_party\`):** Dear ImGui, MinHook, miniaudio, dr_libs (`dr_mp3`/`dr_flac`/`dr_wav`), `stb_vorbis`.
- **Technical Notes:** See [what really cause of this and what are fixed.txt](what%20really%20cause%20of%20this%20and%20what%20are%20fixed.txt) for exact Wwise/Northlight root causes, SFX headroom math, and `Stage 2B-2` headphone clip notes.
