# Control Custom Music Player — Feasibility, Engine Research Vault & Asset Map

**Author / Concept:** `razzprime23`  
**Status:** **RESEARCH & ARCHITECTURE ONLY — NO CODE WRITTEN, NO GAME FILES MODIFIED**  
**Target Build:** *Control* & *Control Ultimate Edition* **v1.30+ / Build `0.0.518.2177`** (`x64`, DX12 + DX11)  
**Comparison Reference:** `SDDE_mods\musicplayer` (`PhoneMusicPlayer.asi v1.6.2`, MIT)

---

## 1. Executive Feasibility Verdict

**YES — a custom in-game music player mod for *Control* IS feasible**, **WITHOUT modifying game binaries/packfiles, WITHOUT disabling Steam Achievements, and WITHOUT hurting `ControlTexturePoolGuard` smoothness!**

However, each requested feature has a distinct real-world engineering tier:

| Requested Feature | Feasibility | Difficulty | Ground-Truth Proof / Caveat |
| :--- | :---: | :---: | :--- |
| **Custom music only (not SFX), user playlists (`.mp3`/`.flac`/`.wav`/`.ogg`/`.m4a`), zero copyright bundled** | **YES** | Low | Reuses `SDDE_mods\musicplayer` off-thread `miniaudio` + `dr_libs` + `stb_vorbis` → WASAPI (~0.1 ms/frame). |
| **Mute/lower ONLY Control's ambient music (never SFX)** | **YES** | Low–Med | `snd_rmdwin10_f.dll` exports **`AK::SoundEngine::MuteBackgroundMusic(bool)`** AND **`PostEvent`** (`play_mus_*` vs `play_env_*`). |
| **Never overwrite *Ashtray Maze* (`Take Control`) or *SHÜM 2* music** | **YES** | Low | Distinct Wwise banks verified: `play_mus_research_maze.bnk`, `mus_maze_speed_up.bnk`, `play_env_m09_maze_open_001.bnk`, `play_mus_diegetic_dlc02_takecontrol_001.bnk`, `play_mus_jallujuna.bnk`. Custom audio yields cleanly when active! |
| **Auto-duck / fade / mute around radios, vinyl records, spoken voices, Hotline, and projectors (`F`)** | **YES** | Low–Med | `snd_rmdwin10_f.dll` directly exports **`snd::DialogueManager::isDialogueLineActive()` / `playDialogueLine()`** + **`AK::SoundEngine::PostEvent`** sees every `play_mus_diegetic_*`, `play_env_motel_radio_*`, `play_env_gen_film_projector_*` start/pause/stop pair! |
| **Separate non-`F`, non-Function-key hotkey** | **YES** | Low | Default **`H`** (*Headphones* — configurable in INI; avoids `F` Interact, `F1–F12`, `M` Map, `Tab`, `WASD`, `E/Q/R/C/V`). Optional gamepad combo (e.g., `D-Pad Left` or `L3+R3`). |
| **Right-middle HUD track picker → minimizes while playing → `'X'` stop & close** | **YES** | Medium | Battle-tested Dear ImGui DX12 (`ExecuteCommandLists` + `Present` + `ResizeBuffers`) & DX11 (`Present`) overlay docked right-middle (`x = right edge, y = 50%`), themed matte-obsidian + FBC crimson/bone hairline. *(Alternative: native `Coherent::UIGT::View` HTML/JS — higher hook-stability risk, see Section 5.)* |
| **Zero Steam Achievement impact + smooth + Fix Pack opt-in integration** | **YES** | Low | Pure client-side audio/overlay plugin; Fix Pack Script #1 asks **`[Y/N] (Default=N)`**, Script #2 removes plugin cleanly while **keeping user's music folder**. |
| **Trigger Jesse's *Ashtray Maze / SHÜM 2* headphone-ON & headphone-OFF animations + `ahti_headset.binfbx` prop anywhere** | **POSSIBLE (Research-Gated)** | **High** | Exact assets verified in `ep100-000-generic.bin` (`andro_m09_use_walkman_stand.binanimclip`, `andro_m09_take_off_walkman_stand.binanimclip`, `ahti_headset.binfbx`) + `puppet_rmdwin10_f.dll` exports — **BUT** requires a Phase 2 live spike to verify (a) whether clips/mesh are loaded outside M09/AWE, (b) head-bone socket attachment, and (c) upper-body bone masking so combat/levitation doesn't freeze! |

---

## 2. Verified Control `0.0.518.2177` Engine Internals & Export Map

All symbols below were inspected directly from `C:\Program Files (x86)\Steam\steamapps\common\Control\` (read-only):

### A. Proxy DLL Import Map (Zero Conflict With `ControlTexturePoolGuard`!)
* **`rl_rmdwin10_f.dll`** imports **`iphlpapi.dll`** *(used by `ControlTexturePoolGuard v1.1.2`!)* and **`xinput1_4.dll`** *(used by legacy `Control Plugin Loader`)*.
* **`navigation_rmdwin10_f.dll`** imports **`winmm.dll`** *(used by `Better Playback Controls` ASI loader — Nexus #176)*.
* **Architectural Winner:** Add an optional **`plugins\*.asi` loader hook inside `iphlpapi.dll`** *(gated behind INI `LoadPlugins=1` + user opt-in `[Y/N]`)* OR load via `winmm.dll` when `Better Playback Controls` isn't present. Loading `plugins\ControlWalkman.asi` from **`iphlpapi.dll`** keeps **ONE single proxy DLL** total and stays 100% compatible with `Better Playback Controls` (`winmm.dll`)!

### B. Audio Engine (`snd_rmdwin10_f.dll` — `1,115` Exports, Audiokinetic Wwise)
Key verified mangled exports:
* **`AK::SoundEngine::MuteBackgroundMusic(bool)`** / **`GetBackgroundMusicMute()`**
* **`AK::SoundEngine::PostEvent(...)`** *(ID, ANSI string, and wide string overloads!)*
* **`AK::SoundEngine::SetRTPCValue(...)`** / **`SetRTPCValueByPlayingID(...)`**
* **`AK::SoundEngine::ExecuteActionOnPlayingID(...)`** / **`SetOutputVolume(...)`** / **`StopAll(...)`**
* **`AK::MusicEngine::GetPlayingSegmentInfo(...)`**
* **`AK::SoundEngine::Query::GetState` / `GetSwitch` / `GetPlayingIDsFromGameObject`**
* **`snd::DialogueManager`:** `getInstance()`, `isDialogueLineActive(uint32_t)`, `playDialogueLine(...)`, `pauseDialogueLine(...)`, `resumeDialogueLine(...)`, `seekDialogueLine(...)`, `stopDialogueLine(...)`, `getPlaybackInfo(...)`, `getElapsedTimeFromWwise(...)`
* **`snd::SoundManager::getWwiseCallbackMutex()`**, `snd::AudioIdentifier::getWwiseIDFromString(const char*)`

### C. Character Animation & Prop Exports (`puppet_rmdwin10_f.dll` `1,746` exports, `coregame_rmdwin10_f.dll` `8,699` exports)
* `puppet::Clip`, `ClipSampler`, `ClipResource`, `GraphInstance`, `GraphEvaluator`, `GraphEvaluationState`, `GraphVariables`, `GraphPrototype`.
* `coregame::AnimationSystemComponent`, `AnimationSourceComponent`, `ActionSystemComponent`.
* `coregame::InteractionComponent`, `InteractComponent` (detects `F` interactions with radios, records, audio logs, projectors, Control Points).
* `coregame::AudioControllerComponent`, `DialogueAudioComponent`, `DialogueEventManagerSingletonComponent`, `SoundComponent`, `SoundEmitterComponent`.
* `coregame::ClientPlayerController`, `CharacterInputReader`, `InputFrameBuffer`, `GameWindow::processKeyboardState`.

### D. UI / Rendering (`ui_rmdwin10_f.dll` `167` exports, `d3d_rmdwin10_f.dll`, `coherentgtcore.dll`)
* `ui::Page::getView() -> Coherent::UIGT::View*`, `ui::System::getNativeView(uint32_t)`, `ui::Page::handleAppEvent(app::RawKeyEvent*)`, `ui::Page::setInteractive(bool)`.
* Note: `Coherent::UIGT::View::ExecuteScript` is **NOT** exported by name in `coherentgtcore.dll`, whereas `d3d_rmdwin10_f.dll` wraps standard DX12 (`Present`, `ExecuteCommandLists`, `ResizeBuffers`). Also note **`data\` contains ONLY `data\shaders\build\`** — zero loose HTML/CSS HUD files (all UI lives inside `.rmdp` packfiles).

---

## 3. Verified Game Packfile Assets (Walkman, Headset, Music, Radios, Projectors)

### A. Headphone & Walkman Assets (`ep100-000-generic.bin` / `ep100-000-pc.bin` / `ep101-000-generic.bin` / `ep101-000-pc.bin`)
* **PUT ON Headphones Clip:** `andro_m09_use_walkman_stand.binanimclip` (`ep100-000-generic.bin`)
* **TAKE OFF Headphones Clip:** `andro_m09_take_off_walkman_stand.binanimclip` (`ep100-000-generic.bin`)
* **Physical Headset Mesh:** `ahti_headset.binfbx` (`ep100-000-generic.bin`)
* **Walkman Textures:** `ahti_walkman_d.tex`, `ahti_walkman_n.tex`, `ahti_walkman_s.tex`, `ahti_walkman_sa.tex` (`ep100-000-pc.bin`)
* **Walkman Belt Mesh/Rig (Ahti):** `ahti_walkman_belt_cine.binfbx`, `ahti_walkman_belt_publish.rbf`, `ahti_walkman_belt_publish_physx.binfbx` (`ep101-000-generic.bin`)
* **Related Props:** `jukebox_jukebox_base_mesh.binfbx`, `jukebox_vinyl_cassette_mesh.binfbx`, `old_gods_of_asgard_vinyl_vinyl.binfbx`, `portable_old_radio_portable_old_radio.binfbx`, `portable_audio_recorder_portable_audio_recorder.binfbx`, `film_projector_projector.binfbx`, `awe_arcade_machine_arcademachine.binfbx`, `foundation_radio_station_station.binfbx`.

### B. Complete Catalog of Verified Wwise Audio Banks (`.bnk`)

**1. Ambient / Combat Sector Music (`ep100` + `ep101`) — Safe to Duck/Mute While Custom Music Plays:**
* `play_mus_executive_01.bnk`, `play_mus_executive_02.bnk`
* `play_mus_maintenance_01.bnk`, `play_mus_maintenance_02.bnk`
* `play_mus_reseach_01.bnk`, `play_mus_reseach_02.bnk` *(Remedy typo "reseach"!)*
* `play_mus_containment_01.bnk`, `play_mus_containment_02.bnk`, `play_mus_containment_03.bnk`
* `play_mus_expeditions_01.bnk`, `play_mus_boss.bnk` (`stop_mus_boss.bnk`), `play_mus_frame_boss.bnk` (`stop_mus_frame_boss.bnk`)
* `play_mus_nightmare.bnk` (`stop_mus_nightmare.bnk`)
* `play_mus_hero_moment_m01_02.bnk`, `m01_09_1..3`, `m01_12_1..2`, `m02_15`, `m03_04`, `m03_14`, `m05_16`, `m07_03`

**2. PROTECTED / DO NOT OVERWRITE — Auto-Yield Custom Music Immediately:**
* *Ashtray Maze (`Take Control`):* `play_mus_research_maze.bnk` (`stop_mus_research_maze.bnk`), `mus_maze_speed_up.bnk`, `mus_maze_speed_reset.bnk`, `play_env_m09_maze_open_001.bnk` (`stop_env_m09_maze_open_001.bnk`)
* *SHÜM / Arcade / DLC Music Moments:* `play_mus_diegetic_dlc02_takecontrol_001.bnk` (`pause`/`resume`/`stop`), `play_mus_jallujuna.bnk` (`stop`), `play_mus_diegetic_dlc01_jallujuna_001.bnk` (`pause`/`resume`/`stop`), `play_game_tell_awe_arcade_begin_transition_001.bnk`, `play_game_tell_awe_arcade_enter_001.bnk`, `play_game_tell_awe_arcade_death_001.bnk`, `play_env_awe_arcade_machine_loop_001.bnk`
* *Main Menu & Scripted Cinematics:* `play_menu_music_ahti.bnk`, `play_menu_music_oldgods.bnk`, `play_menu_music_potf.bnk`, `play_cine_1_03_300_hiss_marshall_reveal_music.bnk`, `play_env_wake_presence_01_music.bnk`, `play_env_res_sm15_isolation_lift_music_001.bnk`, `play_mis_awe_sm03_track04_music_applause_001.bnk`

**3. Diegetic Songs, Vinyl Records, Radios & Projectors — Auto-Mute / Fade Custom Music (`pause`/`stop` restores!):**
* *13 Base-Game Diegetic Vinyl / Tape / Room Tracks (`play_/`pause_/`resume_/`stop_mus_diegetic_*`):*
  * `potf_my_dark_disquiet` (*Poets of the Fall — My Dark Disquiet*!)
  * `barry_uhl_devouring_the_devoted_001`, `byproduct_constrain_001`, `dj_rx_relinquished_001`, `dreamferno_cosmic_debris_001`, `exhalus_beneath_001`, `fortified_spawn_001`, `james_tottakai_artificial_light_001`, `million_dollar_money_machine_cold_goodbyes_001`, `national_nightmare_watching_darkness_come_and_go_001`, `north_exit_transient_love_001`, `socks_and_ballerinas_salmon_soup_001`, `st_sleep_lithe_001`
* *Motel / World Radios:* `play_env_motel_radio_bossa_nova_licenced_001/002/003/005/006`, `play_env_awe_motel_radio_bossa_nova_licenced_007`, `play_env_motel_radio_freq_cracks_001`, `play_env_motel_radio_interference_001`, `play_env_motel_radio_tuned_001`, `play_env_motel_rituals_m05_radio_move_001`
* *Film Projectors:* `play_env_gen_film_projector_loop_001` (`stop`), `play_env_gen_film_projector_death_001`, `play_env_AWE_m03_motel_ritual_projector_001`, `play_env_awe_m03_motel_ritual_projector_burn_001`
* *Spoken Voice / Hotline / Audio Logs (`F` Interact):* Detected universally via `snd::DialogueManager::isDialogueLineActive()` + `coregame::InteractionComponent` proximity trigger!

---

## 4. What We Reuse From `SDDE_mods\musicplayer` (`v1.6.2`) vs Rebuild for *Control*

| Module in `SDDE_mods\musicplayer` | Reuse Status | Notes for *Control* (`ControlWalkman.asi`) |
| :--- | :---: | :--- |
| `third_party\miniaudio`, `dr_libs` (`mp3/flac/wav`), `stb_vorbis` | **100% Reuse** | Off-thread decode to WASAPI, zero game Wwise conflict, ~0.1 ms/frame. |
| `src\audio.cc` (exponential ~0.4 s fade + `PrepareProcessTermination()` exit guard) | **95% Reuse** | Prevents Steam "Still Running" deadlock on `DLL_PROCESS_DETACH` (`lpvReserved != nullptr`). |
| `src\library.cc` (recursive playlist folders, ID3/title sanitizer, Liked, custom playlists) | **100% Reuse** | Users drop songs into `plugins\ControlWalkman\Music\<Playlist>\`; zero copyrighted music bundled. |
| `src\player_state.cc` & `src\config.cc` | **90% Reuse** | Swap SDDE phone states for `WalkmanState` (`Off / HeadphoneOnAnimating / PickerOpen / PlayingMinimized / YieldedToGame / HeadphoneOffAnimating`). |
| `third_party\minhook` + `third_party\imgui` | **Reuse + Extend** | Add **DX12 backend (`imgui_impl_dx12.cpp`)** alongside DX11 (`imgui_impl_dx11.cpp`) for universal `-dx12`/`-dx11` support! |
| `src\hooks.cc` (`UIHK_PDAWidget`, Scaleform `GfxVal`) | **Rebuild** | Replace Scaleform hooks with *Control* Wwise `snd_rmdwin10_f.dll` (`MuteBackgroundMusic` / `PostEvent` / `DialogueManager`) + `InteractionComponent` hooks! |
| `src\overlay_ui.cc` (Wei 2012 HK LCD Phone) | **Rebuild** | Replace with **right-middle FBC Brutalist Cassette/Walkman Card** (matte obsidian `#0B0C0E`, FBC crimson `#D62828` accent, spinning cassette reel, auto-minimize pill + **`[X]`** close/stop button!). |
| *(New Module)* `src\headphone_anim.cc` | **New (Phase 2 Spike)** | Drives `andro_m09_use_walkman_stand.binanimclip` + `take_off` + `ahti_headset.binfbx` safely on idle/walk; graceful no-crash fallback during combat/levitation. |
| `src\scan.cc` (AOB scanner) | **Simplified** | *Control* exports full mangled C++ names (`GetProcAddress`) + minimal AOB fallback for `v1.30+` updates! |

---

## 5. Architecture Comparison: DX12/DX11 ImGui vs Native `CoherentGT` Injection

| Criterion | Option A: Dear ImGui (`DX12` + `DX11` Hook) — **RECOMMENDED** | Option B: `Coherent::UIGT::View` HTML/JS Injection |
| :--- | :--- | :--- |
| **Stability vs `CoherentGTCore.dll` `0xc0000005`** | **High** — completely bypasses CoherentGT DOM/JS threading! | **Medium/Low** — calling JS/DOM off UI thread risks `0xc0000005` crashes. |
| **Export Availability (`0.0.518.2177`)** | Standard DXGI `Present` / `ResizeBuffers` / `ExecuteCommandLists`. | `ExecuteScript` not cleanly exported by name in `coherentgtcore.dll`. |
| **ShadowPlay / Borderless / Low-Spec Laptops** | ~0.1–0.2 ms/frame; reuse proven `SDDE` layout; zero shaders. | Shares game UI compositing (zero swapchain hook, if JS hook solved). |
| **Cross-Version Resilience** | Very high (Windows DXGI ABI never changes). | Low (CoherentGT internals break across engine updates). |

> **Important Note on Replacing `.bnk` / `.wem` Directly (Why NOT Recommended):** Swapping Wwise `.wem` files via `neat` + `ww2ogg` + Wwise Authoring 2018/2019 *only* replaces static tracks like *Take Control*, requires multi-GB `.rmdp` repacking, **breaks Steam file integrity**, **overwrites the Ashtray Maze**, and **cannot** give you live playlist browsing, hotkeys, or dynamic pause/skip/ducking. Runtime WASAPI playback (`ControlWalkman.asi`) is infinitely cleaner, lighter, reversible, and non-destructive!

---

## 6. Key Community References Discovered
* **`TomEvin/neat`** (GitHub) — Northlight Engine Archive Tool (`.bin`/`.rmdp` inspection).
* **`reg2k/control-plugin-loader`** (Nexus #11/#16, GitHub) — legacy `xinput1_4.dll` loader (pre-v1.30 caveat).
* **`Better Playback Controls`** (OKFC / Orion, Nexus #176) — `winmm.dll` ASI loader hooking `DialogueManager` seek/replay on *Control*.
* **`Control Dynamic HUD`** & **`Control Dev Menu`** (Nexus Mods) — UI/CoherentGT & F11 dev-menu patterns.
* **`ControlStreamingFix`** (`Gabarsolon/texture-streaming-fixes`, MIT) — ReShade add-on; basis for `ControlTexturePoolGuard`.
* **`Control Pause Stutter Fix`** (`enzocap`, Nexus #166) — menu pause stutter reduction.
* **Disambiguation:** `Pocket Mixtape Player` is for *Control Resonant*, not *Control Ultimate Edition* (`870780`).
