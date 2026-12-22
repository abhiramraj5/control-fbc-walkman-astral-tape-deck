# ControlWalkman (`v0.3.0`) — Optional Custom Music Player for *Control*

**Author:** `razzprime23` | **License:** MIT | **Target:** *Control* & *Control Ultimate Edition* (`v1.30+` / Build `0.0.518.2177`, DX12 + DX11)

A lightweight, zero-binary-tampering, **100% Steam Achievements safe** custom music player plugin (`ControlWalkman.asi`) inspired by *Sleeping Dogs*' `PhoneMusicPlayer.asi`, designed specifically for *Control*:

* **Music Only (Never SFX):** Calls `AK::SoundEngine::MuteBackgroundMusic` only while your custom music is actively playing (gunfire, footsteps, combat, and voices stay 100% untouched).
* **Protects *Ashtray Maze (`Take Control`)* & *SHÜM 2*:** Automatically yields custom audio whenever `play_mus_research_maze`, `mus_maze_speed_*`, `dlc02_takecontrol`, `jallujuna`, menu themes, or story cinematics trigger.
* **Auto-Ducks Around Radios, Records, Projectors & Voices (`F`):** Hooks `snd_rmdwin10_f.dll`'s `PostEvent` + `DialogueManager` to smoothly mute/fade around all 13 `play_mus_diegetic_*` tracks, motel radios, film projectors, Hotline calls, audio logs, and NPC dialogue.
* **Top-Right Clickable Music Player + Expandable Playlist:** Press **`H`** (default; configurable, `F` & `F1–F12` blocked) or **`LB + D-Pad Left`** to open the compact **top-right** FBC Music Player card (visible cursor ready immediately; **Arrow keys, `WASD`, `Space`, `R`, `C`, `F` stay 100% untouched for *Control***!). **Click the player header or `List` button** to expand the playlist drawer underneath. Press **`—`** / **`H`** to minimize (releases cursor to gameplay), or **`[X]`** / **`Shift+H`** to stop & close.
* **Zero Copyrighted Music Bundled:** Drop your own `.mp3`, `.flac`, `.wav`, `.ogg`, or `.m4a` files into `plugins\ControlWalkman\Music\<YourPlaylist>\`.
* **Phase 2 Headphone Animation Status:** Stage 2A read-only observer (`coregame::AnimationSystemComponent::getMixer`) logs live `Mixer*` & `puppet` export addresses safely when `EnableHeadphoneAnim=1` (zero memory writes, zero crash risk) to unlock Stage 2B's `andro_m09_use/take_off_walkman_stand.binanimclip` + `ahti_headset.binfbx` clip hook. Falls back cleanly to a synthesized mechanical Walkman click SFX.

## Controls (Zero Movement-Key Conflicts!)
- **`H` / `LB + D-Pad Left`** — Open compact **top-right** Music Player (cursor unlocked) / minimize (cursor released)
- **Click Player Header or `List`** — Expand / collapse the scrollable Playlist drawer underneath
- **Click Transport / Sliders** — `|<`, `Play`/`||`, `>|`, `SHF`, `ALL`/`1x`/`OFF`, seek bar, `VOL`, `Rescan`, `*` Like, `-` Minimize, `X` Stop & Close
- **Optional Non-Movement Keys (while open):** `N`/`P` (or `PgDn`/`PgUp`) Next/Prev | `Tab` Cycle Playlist | `L` Like | `U` Rescan | `-`/`=` Vol | `M` Cursor Toggle | `Shift+H` / `X` Stop & Close
- **Untouched Game Keys:** **`↑ ↓ ← →`, `WASD`, `Space`, `R`, `C`, `F`, `F1–F12`** pass straight through to *Control*!

## Installation (Opt-In Only)
1. Ensure **`ControlTexturePoolGuard v1.2.0`** (`iphlpapi.dll`) is installed in your `Control\` folder.
2. Copy `ControlWalkman.asi` into `Control\plugins\ControlWalkman.asi`.
3. In `Control\ControlTexturePoolGuard.ini`, set **`LoadWalkmanPlugin=1`**.
4. Drop your own songs into `Control\plugins\ControlWalkman\Music\My_Playlist\`.
5. To uninstall: set `LoadWalkmanPlugin=0` and delete `Control\plugins\ControlWalkman.asi` (your `Music\` folder stays untouched!).
