# ControlWalkman (`v0.5.0`) — Exclusive `SHÜM 1` + `SHÜM 2` + `Jukebox` Match Music Mod

**Author:** `razzprime23` | **License:** MIT | **Target:** *Control* & *Control Ultimate Edition* (`v1.30+` / Build `0.0.518.2177`, DX12 + DX11)

A lightweight, **100% Steam Achievements safe** custom music player plugin (`ControlWalkman.asi`) built exclusively for **`SHÜM 1`**, **`SHÜM 2`** (all arcade modes **except *Ashtray Maze***), and **`Jukebox` (Expeditions)**:

* **Exclusive `F`-Hold Trigger:** Hold **`F`** on **`SHÜM 1`**, **`SHÜM 2`**, or **`Jukebox`** → the top-right glass card opens asking **`"Select your own song"`** (plus a one-click **`Native`** button to keep vanilla music for that round!). Free-roam stays completely silent and untouched.
* ***Ashtray Maze (`Take Control`)* 100% Untouched:** Double-locked via `play_mus_diegetic_dlc02_takecontrol_001` + `play_mus_research_maze` / `mus_maze_*`. Cancels armed tracks immediately and never mutes native *Take Control* (`YIELDED: MAZE`).
* **Smooth Intro-to-Song Fade-In:** In `SHÜM 1`/`SHÜM 2`, your song waits **`3.0 s`** (`ArcadeIntroDelaySec`) until the arcade intro music finishes, then fades in smoothly over **`1.5 s`**. In `Jukebox` (Expeditions), it waits until the loading screen clears, then fades in over **`1.5 s`**. Match end / death / quit fades out over **`1.2 s`**.
* **Crystal-Clear Combat SFX (No Slider!):** Three recommended SFX-safe presets backed by `MaxOutputGain=0.75` headroom cap so *dodge, shield, evade, levitate, pickup,* and gunfire pop clearly:
  * **`Quiet`** (`35%`, `-19.4 dB`) — Subtle vibe; max SFX & dialogue focus
  * **`Balanced *`** (`55%`, `-12.1 dB`) — **Recommended default**
  * **`Loud`** (`75%`, `-7.1 dB`) — Energetic arcade mix (soft-limited below `0 dB` clipping)
* **Zero Control Conflicts & Click Isolation:** Never intercepts `↑ ↓ ← →`, `WASD`, `Space`, `Enter`, `R`, `C`, `F`, or `F1–F12`, and swallows mouse button/raw-input events while interacting so the Service Weapon never fires.
* **Unicode + CJK Fonts, Marquee Pill & Zero Bundled Audio:** Supports `Segoe UI + Nirmala UI + library-only CJK`, sleek `320×50` top-right pill during matches (`H` toggles drawer inside matches; hidden on Pause/Menu/Loading). Drop your own `.mp3/.flac/.wav/.ogg/.m4a` files into `plugins\ControlWalkman\Music\<YourPlaylist>\`.
* **Stage 2B-2 Walkman Clip Bridge:** Quietly monitors `andro_m09_use_walkman_stand.binanimclip` / `take_off` and falls back safely to a synthesized mechanical cassette latch click when unmounted outside `M09`.

## Controls
* **Hold `F` on `SHÜM 1` / `SHÜM 2` / `Jukebox`** — Opens `"Select your own song"`
* **Click a song** — Arms it for the match & collapses to the slim `320×50` pill (cursor unlocked immediately!)
* **Click `Native`** — Keeps vanilla music for that round
* **Click `Quiet` / `Balanced *` / `Loud`** — Instant SFX-safe volume preset (saved to INI)
* **During a match:** `H` toggles pill ↔ picker | `X` / `Shift+H` fades out & stops | `N`/`P` Next/Prev | `Tab` Playlist | `L` Like | `U` Rescan

## Installation (Opt-In Only)
1. Ensure **`ControlTexturePoolGuard v1.2.1`** (`iphlpapi.dll`) is installed in `Control\`.
2. Copy `ControlWalkman.asi` into `Control\plugins\ControlWalkman.asi`.
3. In `Control\ControlTexturePoolGuard.ini`, set `LoadWalkmanPlugin=1`.
4. Drop songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. Uninstall: set `LoadWalkmanPlugin=0` and remove `ControlWalkman.asi` (your `Music\` stays untouched).
