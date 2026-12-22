# ControlWalkman (`v0.2.0`) — Optional Custom Music Player for *Control*

**Author:** `razzprime23` | **License:** MIT | **Target:** *Control* & *Control Ultimate Edition* (`v1.30+` / Build `0.0.518.2177`, DX12 + DX11)

A lightweight, zero-binary-tampering, **100% Steam Achievements safe** custom music player plugin (`ControlWalkman.asi`) inspired by *Sleeping Dogs*' `PhoneMusicPlayer.asi`, designed specifically for *Control*:

* **Music Only (Never SFX):** Calls `AK::SoundEngine::MuteBackgroundMusic` only while your custom music is actively playing (gunfire, footsteps, combat, and voices stay 100% untouched).
* **Protects *Ashtray Maze (`Take Control`)* & *SHÜM 2*:** Automatically yields custom audio whenever `play_mus_research_maze`, `mus_maze_speed_*`, `dlc02_takecontrol`, `jallujuna`, menu themes, or story cinematics trigger.
* **Auto-Ducks Around Radios, Records, Projectors & Voices (`F`):** Hooks `snd_rmdwin10_f.dll`'s `PostEvent` + `DialogueManager` to smoothly mute/fade around all 13 `play_mus_diegetic_*` tracks, motel radios, film projectors, Hotline calls, audio logs, and NPC dialogue.
* **Right-Middle FBC Brutalist Cassette HUD:** Press **`H`** (default; configurable, `F` & `F1–F12` blocked) or **`LB + D-Pad Left`** to open the right-middle track picker. Auto-minimizes after `4s` into a slim pill with spinning dual cassette reels + 5-bar live waveform. Press **`X`** (or click **`[X]`** in **`[M]`** pointer mode) to stop music and close.
* **Zero Copyrighted Music Bundled:** Drop your own `.mp3`, `.flac`, `.wav`, `.ogg`, or `.m4a` files into `plugins\ControlWalkman\Music\<YourPlaylist>\`.
* **Phase 2 Headphone Animation Status:** Stage 2A read-only observer (`coregame::AnimationSystemComponent::getMixer`) logs live `Mixer*` & `puppet` export addresses safely when `EnableHeadphoneAnim=1` (zero memory writes, zero crash risk) to unlock Stage 2B's `andro_m09_use/take_off_walkman_stand.binanimclip` + `ahti_headset.binfbx` clip hook. Falls back cleanly to a synthesized mechanical Walkman click SFX.

## Controls (When Picker Is Open)
- **`H` / `LB + D-Pad Left`** — Open / minimize Walkman
- **`↑` / `↓`** — Move track selection (`Enter` plays)
- **`←` / `→`** — Seek `-5s` / `+5s`
- **`Space`** — Play / Pause | **`N` / `P`** — Next / Previous
- **`Tab`** — Cycle playlists (`All`, `Liked`, folders) | **`L`** — Like/Unlike
- **`S`** — Shuffle | **`R`** — Repeat (`ALL`/`1`/`OFF`) | **`+` / `-`** — Volume
- **`M`** — Toggle visible pointer mode (`MouseDrawCursor`, locks raw mouse camera spin while ON)
- **`U`** — Live-rescan `Music\` folder without restarting *Control*
- **`Shift+H`** (anywhere) or **`X`** (when open / click **`[X]`**) — Stop custom music, unmute game music, close Walkman

## Installation (Opt-In Only)
1. Ensure **`ControlTexturePoolGuard v1.2.0`** (`iphlpapi.dll`) is installed in your `Control\` folder.
2. Copy `ControlWalkman.asi` into `Control\plugins\ControlWalkman.asi`.
3. In `Control\ControlTexturePoolGuard.ini`, set **`LoadWalkmanPlugin=1`**.
4. Drop your own songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. To uninstall: set `LoadWalkmanPlugin=0` and delete `Control\plugins\ControlWalkman.asi` (your `Music\` folder stays untouched!).
