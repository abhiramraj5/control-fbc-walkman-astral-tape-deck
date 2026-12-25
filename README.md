# FBC Walkman: Astral Tape Deck (`v0.6.0`)

![Latest Release](https://img.shields.io/badge/release-v0.6.0-e23434)
![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20(x64)-0078d4)
![API](https://img.shields.io/badge/Renderers-DX12%20%2B%20DX11-555555)
![Achievements](https://img.shields.io/badge/Steam%20Achievements-100%25%20Safe-2ea44f)
![License](https://img.shields.io/badge/license-MIT-blue)

**Exclusive `<5m` Proximity & In-Match Pause Custom Music Player for `SHÜM 1`, `SHÜM 2`, and `Jukebox` (*Control* & *Control Ultimate Edition*)**

**Author:** `razzprime23` | **Download:** [**Latest Release (`v0.6.0`)**](https://github.com/abhiramraj5/control-fbc-walkman-astral-tape-deck/releases/latest) | **License:** [MIT](LICENSE.txt) | **Internal Plugin:** `ControlWalkman.asi`

> *Zero `'H'` key on foot. Zero outer-area popups. Automatically opens only within **`5 m`** of **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** — and lets you pick or swap songs right inside the **Pause (`ESC`) menu** during a match. **Ashtray Maze (*Take Control*)** remains 100% untouched.*

---

## Key Features (`v0.6.0`)

- **Strict `<5.0 m` Proximity Auto-Open (Outer Areas 100% Silent & Hidden):**
  - Uses exact 3D Wwise emitter positions (`AK::SoundEngine::Query::GetPosition` on `AkTransform` `+0x18`) to open **`"Select your own song"`** automatically when standing **`<= 5.0 m`** from **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** — and **auto-closes cleanly** when walking **`>= 5.8 m`** away!
  - Fixes `v0.5.0`'s Central Executive outer-area popup (`play_mus_expeditions_01` streams right at game load and no longer triggers the card!).
- **Stays Visible & Clickable Inside `SHÜM` / `Expeditions` Popups AND In-Match `ESC` Pause Menu:**
  - Fixes `v0.5.0`'s bug where opening the `Crowd Control / Deadline` menu made `InputManager::isMenuOn()` hide our card!
  - **`RECT`-scoped mouse isolation:** Clicking/hovering inside the top-right card interacts smoothly (zero gun shots, zero double cursor); clicking outside hits **`Crowd Control`**, **`Deadline`**, **`Resume Game`**, **`Options`**, or **`Quit to Menu`** natively!
- **ZERO `'H'` Hotkey & ZERO Keyboard Hijacks:** Removed `'H'`, gamepad combos, and all key hooks (`↑ ↓ ← →`, `WASD`, `Space`, `Enter`, `R`, `C`, `F`, `ESC`, `Tab`, `F1–F12` remain 100% native to *Control*).
- ***Ashtray Maze (`Take Control`)* 100% Untouched:** Double-locked via `play_mus_diegetic_dlc02_takecontrol_001` + `play_mus_research_maze` (`YIELDED: MAZE`), plus a one-click **`Native`** button to keep vanilla music for a round.
- **Smooth Intro Wait & Fade-In / Fade-Out:** Waits `3.0 s` after `SHÜM` intro triggers (or until a `Jukebox` Expedition finishes loading), fades in smoothly over `1.5 s`, and fades out over `1.2 s` on death / Quit to Menu / `[X]`.
- **SFX-Safe Recommended Presets (No Slider!):** Backed by `MaxOutputGain=0.75` + soft-knee limiter so *dodge, shield, evade, levitate, pickup,* and gunfire stay crisp: **`Quiet`** (`35%`, `-19.4 dB`) | **`Balanced *`** (`55%`, `-12.1 dB` default) | **`Loud`** (`75%`, `-7.1 dB`).
- **Zero Copyrighted Audio Bundled & 100% Steam Achievements Safe:** Bring your own `.mp3/.flac/.wav/.ogg/.m4a` tracks under `plugins\ControlWalkman\Music\<YourPlaylist>\`. Full Unicode + CJK font support (`Segoe UI + Nirmala UI + library-only CJK`).

---

## Quick Start (1-Minute Opt-In Install)

1. Install **[Control Universal Fix Pack (`v2.1.0+`)](https://github.com/abhiramraj5/control_mod_fixes_everything/releases/latest)** (`iphlpapi.dll` loader).
2. Extract **`FBC_Walkman_Astral_Tape_Deck_v0.6.0.zip`** into your `Control\` folder (`Control\plugins\ControlWalkman.asi`).
3. Run **`1-Click Apply Control Fixes.bat`** → Option **`[5]` Configure Optional Custom Music Player** (or set `LoadWalkmanPlugin=1` in `ControlTexturePoolGuard.ini`).
4. Drop songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. Walk within **`5 m`** of **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`**, press **`F`** (or **`ESC`**) to use the mouse, pick your song & mix, and play! *(During an active match, press **`ESC`** Pause anytime to change songs or presets.)*

## Building From Source
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\build.ps1" -Test
```

## Technical Details & Credits
Author: **`razzprime23`** (MIT License) | Companion Loader: [`control_mod_fixes_everything`](https://github.com/abhiramraj5/control_mod_fixes_everything) | Libraries: Dear ImGui, MinHook, miniaudio, dr_libs, `stb_vorbis`. See [what really cause of this and what are fixed.txt](what%20really%20cause%20of%20this%20and%20what%20are%20fixed.txt) for exact `v0.5.0 → v0.6.0` root causes.
