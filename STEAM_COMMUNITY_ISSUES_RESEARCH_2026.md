# Control Ultimate Edition — Steam Community & Public Issues Research (Dec 2026)

**Maintainer:** `razzprime23`  
**Steam AppID:** `870780` (`https://steamcommunity.com/app/870780/discussions/`)  
**Target Build:** *Control Ultimate Edition* **Update v1.30+ / Build `0.0.518.2177`** (March 2025 PC update)  
**Source Inputs:** Live Steam Community forum captures (Dec 22, 2026) + targeted web searches across Steam Discussions, Reddit, Nexus Mods, and Remedy/TechPowerUp release notes.

---

## 1. Live Threads Observed in Steam Discussions (`Screenshot 2026-12-22 090542.png`)

Active threads on page 1 of `General Discussions` (`4,183` total threads, `265` active topics):

| Thread Title | Author | Activity / Replies | Technical Theme |
| :--- | :--- | :--- | :--- |
| **`FIX DX12`** | `MF_A-MISFIT` | 6 min ago (`35` replies, `3` awards) | DX12 stutters, crashes, CFG / `-dx11` fallback |
| **`STUTTER`** | `Slap Slang` | 7 min ago (`4` replies) | Traversal/frame-pacing stutter on modern Windows 10/11 |
| **`crash RAY TRACING rtx 5070ti`** | `HandsomeFrank` | Dec 20 (`21` replies) | RTX 50-series Blackwell hard freezes/CTDs with RT enabled |
| **`Odd FPS behavior`** | `PapaKutz` | Dec 19 (`12` replies) | Uncapped/high-refresh FPS swings, VSync/DLSS/cap oddities |
| **`Does this version have the raytracing fixes?`** | `Last Jackdaw` | Dec 20 (`2` replies) | Confusion over March 2025 v1.30 vs old Filoppi HDR/RT mod |
| **`PSA: Just 'cause you think you own the Ultimate Edition...`** | `EvilPolygons` | Dec 21 (`7` replies) | Ownership / edition confusion (base vs Ultimate Edition) |
| **`The Oldest House and electronics`** / **`Playing Control in First Person`** | Community | Dec 17–19 | Lore & mod curiosity |

---

## 2. Consolidated Root Causes & Player-Reported Workarounds (2025–2026)

| Category | Exact Symptoms Reported by Players | Community Root Cause / Verified Context | Status in `control_mod_fixes_everything` `v1.8.2` | Gap to Add in Future `v1.9.0` |
| :--- | :--- | :--- | :--- | :--- |
| **1. DX12 Hard Freezes & RT Crashes (RTX 5070 Ti / 5080 / 5090 / 4090)** | Single-digit FPS drops, `nvlddmkm` resets, hard system freezes requiring reboot, especially in large rooms or combat with RT on. | Northlight DX12 RT **Reflections** & **Transparent Reflections** conflict with newer Blackwell / driver branches + high-end X3D / Windows scheduler combos. Remedy (`JuliusRMD`) acknowledged tracking crash sources with NVIDIA. | Sets RT Off on `SmoothPerf` / `<=6 GB` presets; offers `HighRT8GB_DX12` (*Opaque Reflections only*). | **Add explicit RTX 50-series Blackwell warning + auto-detect (`RTX 50xx`)** warning against RT Transparent Reflections, advising driver check (post-581.xx / latest Game Ready + DDU if upgraded), High Performance power plan, and ReBAR toggle test for hard freezes. |
| **2. DX12 Micro-Stutters & Audio Cutouts** | Rhythmic combat/traversal hitches, sometimes paired with brief audio dropouts. | Windows **Control Flow Guard (CFG)** validates rapid Northlight indirect calls on `Control_DX12.exe`; shader rebuild after driver updates; Fullscreen/Borderless flip triggers swapchain stall. | **FIXED:** Per-EXE CFG Off (`Set-ProcessMitigation`), Borderless (`1`), Defender `.rmdp` exclusion, `TdrDelay=10s`, 48 kHz audio note. | Add explicit **`Alt+Enter` / Display Mode toggle** & post-driver shader warm-up (wait 1–2 min at menu) note in `DIAGNOSTIC_REPORT.txt` & README. |
| **3. Hard Crashes From HAGS, ReBAR & Steam Overlay** | Random combat crashes & hard freezes even on high-end GPUs (`RTX 40/50`, `X3D`). | **HAGS (`HwSchMode=2`)** conflicts on some AMD/NVIDIA combos; **ReBAR** causes hard freezes on select RTX 50-series rigs (while Intel Arc *needs* ReBAR ON!); **Steam Overlay** triggers crashes alongside secondary overlays (`CoherentGTCore.dll` `0xc0000005`). | Warns on HAGS for AMD only; warns on Intel Arc ReBAR; disables Steam Overlay only when NVIDIA Alt+Z detected. | **Broaden HAGS warning to RTX 40/50 hard-freeze cases**, add **GPU-vendor-aware ReBAR guidance** (Intel Arc = ON; RTX 50xx hard freezes = test OFF in BIOS/NV Inspector), and recommend testing **Steam Overlay OFF** even without Alt+Z if combat crashes occur. |
| **4. Odd FPS Behavior / High-Refresh Pulldown & Physics Jitter** | Unstable FPS swings, DLSS feeling flat/no uplift, physics jitter >120 FPS, `3:2` judder on `144 Hz` screens. | `m_eVSync: 1` causes integer step-down (`144→72→48→36`); `m_bUncapFPS: true` pushes 300+ FPS physics/input anomalies (esp. >1000 Hz mice); `144 ÷ 60 = 2.4` uneven pulldown; RTX 50xx DLSS quirk when RT/drivers stall. | **FIXED:** `m_eVSync: 0`, `m_bUncapFPS: false`, `EnumDisplaySettingsW` refresh-sync math (`60/120/240 Hz` vs `72 FPS` on `144 Hz`), `<=1000 Hz` mouse polling note. | Add explicit **`60–90 FPS` RTSS/Driver cap tip for high-end RTX 40/50 + high-polling mice** addressing the `Odd FPS behavior` thread directly. |
| **5. Blurry / Muddy Textures After Fast Travel** | Ultra/High textures turn clay-like after fast travel or heavy VRAM load (unreadable puzzle clues & signs). | DX12 `TextureResourceStreamManager::update()` performs a one-way pool collapse down to `~100 MB` when free DXGI VRAM dips `<64 MB`, ramping mip bias up to `10.0` mips. HDD installs worsen streaming. | **FIXED:** Zero-ReShade `ControlTexturePoolGuard v1.1.2` (`iphlpapi.dll`) locks VRAM-scaled floor (`1024/1536/2048/3072 MB`). | Add **HDD vs NVMe/SSD install check** (warn clearly if `Control` sits on a mechanical HDD via `Get-PhysicalDisk` / `MediaType`, since slow reads break streaming!). |
| **6. Black Screens on Startup & Mid-Run** | Type A (no HUD, audio plays, `1b8`); Type B (3D black, HUD/wireframes visible); startup black screen after logos; Linux/Steam Deck offline launch issues. | `m_eAllowHDR: 1` on SDR + Fullscreen + MPO (`LiveKernelEvent 1b8`); Northlight volumetric `NaN`/`Inf` fog bug (`volumetriclight.obj`); Linux/Steam Deck Proton version & offline startup bugs. | **FIXED:** Type A (Borderless + SDR HDR match + `OverlayTestMode=5`) and Type B (`ESC → toggle Volumetric Lighting`). | Add short **Steam Deck / Linux Proton note** (use *Proton Experimental* / recent Proton stable + online first launch if black screen after logos). |
| **7. v1.30 Confusion vs Old Mods & Depot Rollback Trend** | Players ask whether Steam includes RT/HDR fixes, accidentally install pre-2025 mods (`Plugin Loader` / Filoppi patch), or roll back via Steam Console depot downloads. | March 2025 **v1.30** natively added **HDR**, **Ultra RT preset**, **10-bit SDR**, **48:9 Ultrawide + FOV slider**, **DLSS/DLAA updates**, and unlocked the Kojima side mission — deprecating old pre-v1.30 mods (and breaking legacy `xinput1_4.dll` plugins). | Already notes v1.30+ (`0.0.518.2177`) compatibility and why legacy `xinput1_4.dll` / `4096 MB tweakables.xml` break. | Explicitly answer *"Does Ultimate Edition have the RT/HDR fixes?"* in README + Steam post (yes — v1.30 added Ultra RT, HDR, 10-bit SDR, FOV, Ultrawide), so players don't mistakenly install outdated 2020–2024 patches or risky depot rollbacks. |
| **8. Edition Confusion (`Base` vs `Ultimate Edition`)** | Players buy/install wrong package or expect DLC/v1.30 parity without verifying build. | Steam `870780` (*Ultimate Edition*) includes *The Foundation* + *AWE* DLCs and v1.30 (`0.0.518.2177`); legacy base *Control* differs in store ID/depots. | Toolkit detects `AWEData`/`TheFoundationData` & `FileVersion`. | Mention Build `0.0.518.2177` + `Ultimate Edition` DLC verification clearly in diagnostics. |

---

## 3. Verified Community & Ecosystem Tools (2025–2026)

* **`ControlStreamingFix` (Gabarsolon, GitHub / Nexus #80):** MIT-licensed ReShade 6.x add-on; basis for our zero-ReShade `ControlTexturePoolGuard` (`iphlpapi.dll`).
* **`Control Pause Stutter Fix` (enzocap, Nexus #166):** Reduces menu/map pause stutter by keeping pause state resident.
* **`Better Playback Controls` (OKFC / Orion, Nexus #176):** Uses `winmm.dll` ASI loader (`navigation_rmdwin10_f.dll` import) to add seek / ±10s / replay to collectible audio/video logs.
* **`Control Dynamic HUD` (Nexus Mods):** Native x64 Coherent GT-aware plugin (notes compatibility requirement with current UI/Plugin Loader).
* **`Control Dev Menu` (`reg2k`, Nexus Mods) & `Control Plugin Loader` (`xinput1_4.dll`, Nexus #11/#16) & `Loose Files Loader` (Nexus #24):** Historic core frameworks; **must verify v1.30+ (`0.0.518.2177`) compatibility** before installing pre-2025 DLLs!
* **`neat` (`TomEvin/neat`, GitHub):** Northlight Engine Archive Tool for inspecting/unpacking `.bin` / `.rmdp` archives.
* **`Control-FG` (`Frooglemcdoo/Control-FG`, GitHub) & RenoDX HDR/Ray Reconstruction:** Community add-ons for RTX 40/50 Frame Generation / Ray Reconstruction on v1.30+.
* **Important Disambiguation:** *`Pocket Mixtape Player`* on Nexus Mods belongs to **`Control Resonant`**, NOT *Control Ultimate Edition* (`AppID 870780`).
