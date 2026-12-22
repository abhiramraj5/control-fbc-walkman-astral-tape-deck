#include "audio.hh"
#include "config.hh"
#include "headphone_anim.hh"
#include "library.hh"
#include "log.hh"
#include "walkman_state.hh"
#include "wwise_classifier.hh"
#include "wwise_events_table.hh"

#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;

static int gPassed = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::cerr << "FAIL: " << (msg) << "\n"; return 1; } ++gPassed; } while (0)

static bool WriteTestWav(const fs::path& p)
{
	const uint32_t sr = 48000, ch = 2, bits = 16, frames = 4800;
	const uint32_t dataSz = frames * ch * (bits / 8);
	std::ofstream o(p, std::ios::binary);
	if (!o) return false;
	auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
	auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
	o.write("RIFF", 4); u32(36 + dataSz); o.write("WAVEfmt ", 8); u32(16);
	u16(1); u16(static_cast<uint16_t>(ch)); u32(sr); u32(sr * ch * 2); u16(static_cast<uint16_t>(ch * 2)); u16(16);
	o.write("data", 4); u32(dataSz);
	for (uint32_t i = 0; i < frames; ++i)
	{
		int16_t s = static_cast<int16_t>(std::sin(6.283185 * 440.0 * i / sr) * 8000.0);
		o.write(reinterpret_cast<const char*>(&s), 2);
		o.write(reinterpret_cast<const char*>(&s), 2);
	}
	return true;
}

int main()
{
	// 1. Trimmed Wwise classifier tests (v0.5.0 exclusive SHUM 1/2 + Jukebox; Ashtray Maze untouched!)
	CHECK(cw::ClassifyWwiseEvent("play_mus_research_maze") == cw::WwiseEventClass::ProtectedStart, "Ashtray Maze start protected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_research_maze") == cw::WwiseEventClass::ProtectedStop, "Ashtray Maze stop");
	CHECK(cw::ClassifyWwiseEvent("mus_maze_speed_up") == cw::WwiseEventClass::ProtectedStart, "Maze speed up protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_diegetic_dlc02_takecontrol_001") == cw::WwiseEventClass::ProtectedStart, "Take Control blocked");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_diegetic_dlc02_takecontrol_001") == cw::WwiseEventClass::ProtectedStop, "Take Control stop");
	CHECK(cw::ClassifyWwiseEvent("play_mus_jallujuna") == cw::WwiseEventClass::ProtectedStart, "Jallujuna protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_menu") == cw::WwiseEventClass::MenuStart, "Menu music detected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_menu") == cw::WwiseEventClass::MenuStop, "Menu music stop");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_begin_transition_001") == cw::WwiseEventClass::ArcadeStart, "SHUM transition starts match");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_enter_001") == cw::WwiseEventClass::ArcadeStart, "SHUM enter starts match");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_death_001") == cw::WwiseEventClass::ArcadeEnd, "SHUM death ends match");
	CHECK(cw::ClassifyWwiseEvent("play_mus_expeditions_01") == cw::WwiseEventClass::ExpeditionStart, "Jukebox Expedition start");
	CHECK(cw::ClassifyWwiseEvent("play_sfx_weapon_grip_fire") == cw::WwiseEventClass::OtherSfx, "Gun SFX untouched");
	CHECK(cw::ClassifyWwiseEvent("play_env_hiss_presence_loop_001") == cw::WwiseEventClass::OtherSfx, "Eerie loops no longer suppressed");

	// 1b. Interact target classification (both ASCII SHUM & UTF-8 SHÜM + Jukebox; blocks Ashtray Maze!)
	CHECK(cw::ClassifyInteractTarget("SHUM") == cw::MatchSource::Shum, "SHUM ASCII matches Shum");
	CHECK(cw::ClassifyInteractTarget("SH\xC3\x9CM 2") == cw::MatchSource::Shum, "SHÜM 2 UTF-8 matches Shum");
	CHECK(cw::ClassifyInteractTarget("Crowd Control Arcade") == cw::MatchSource::Shum, "Crowd Control matches Shum");
	CHECK(cw::ClassifyInteractTarget("Deadline Challenge") == cw::MatchSource::Shum, "Deadline matches Shum");
	CHECK(cw::ClassifyInteractTarget("Feedback Loop") == cw::MatchSource::Shum, "Feedback Loop matches Shum");
	CHECK(cw::ClassifyInteractTarget("Jukebox") == cw::MatchSource::Jukebox, "Jukebox matches Jukebox");
	CHECK(cw::ClassifyInteractTarget("Expeditions Terminal") == cw::MatchSource::Jukebox, "Expeditions matches Jukebox");
	CHECK(cw::ClassifyInteractTarget("Ashtray Maze") == cw::MatchSource::None, "Ashtray Maze prompt ignored");
	CHECK(cw::ClassifyInteractTarget("Control Point") == cw::MatchSource::None, "Control Point ignored");

	// 1c. Verify every trimmed event table entry classifies cleanly (0 dead entries!)
	for (const char* ev : cw::wwise_tbl::kProtectedMazeEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStop, std::string("Protected table: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMenuEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStop, std::string("Menu table: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMatchEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ArcadeStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ArcadeEnd || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ExpeditionStart, std::string("Match table: ") + ev);

	// 2. Yield tracker tests
	cw::WwiseYieldTracker yt;
	yt.OnEvent("play_mus_diegetic_dlc02_takecontrol_001", 1000);
	const auto mazeY = yt.Evaluate(1500, false);
	CHECK(mazeY.shouldYieldFull && mazeY.reason == cw::YieldReason::AshtrayMazeOrProtected, "Maze yields full");
	yt.OnEvent("stop_mus_diegetic_dlc02_takecontrol_001", 2000);
	CHECK(!yt.Evaluate(2500, false).shouldYieldFull, "Maze exit clears yield");
	const auto menuHidden = yt.Evaluate(3000, false, true, false);
	CHECK(menuHidden.hideHud && menuHidden.shouldYieldFull && menuHidden.reason == cw::YieldReason::MainMenuOrLoading, "Menu hides HUD and yields");
	const auto loadHidden = yt.Evaluate(3100, false, false, true);
	CHECK(loadHidden.hideHud && loadHidden.inLoading, "Loading screen reported cleanly for Jukebox");

	// 3. Title sanitizer & Fullwidth ASCII normalization
	CHECK(cw::CleanDisplayTitle("01 - Take_Control [320kbps]") == "Take Control", "Title clean");
	CHECK(cw::CleanDisplayTitle("[iSongs.info] 03. Ambient Theme (Official)") == "Ambient Theme", "Junk bracket strip");
	CHECK(cw::CleanDisplayTitle("\xEF\xBC\x82" "Track\xEF\xBC\x82\xEF\xBC\x81") == "\"Track\"!", "Fullwidth punctuation normalized");

	// 3b. SFX-safe volume preset headroom verification (never clips at 0 dB!)
	auto presetGain = [](int pct, float cap) { return std::pow(static_cast<float>(pct) / 100.0f, 1.85f) * cap; };
	const float gQ = presetGain(cw::kVolPresetQuiet, 0.75f);
	const float gB = presetGain(cw::kVolPresetBalanced, 0.75f);
	const float gL = presetGain(cw::kVolPresetLoud, 0.75f);
	CHECK(gQ < gB && gB < gL && gL < 0.50f, "Volume presets monotonically spaced well below 0 dB clipping");
	CHECK(gB < 0.28f, "Balanced preset preserves ~12 dB SFX headroom");

	// 3c. Stage 2B-2 upper-body bone mask & blend-envelope tests
	const auto envIn = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.09f, 1.2f, false);
	CHECK(envIn.weight01 > 0.4f && envIn.weight01 < 0.6f && !envIn.headsetVisible && !envIn.finished, "PutOn ease-in midpoint keeps headset hidden");
	const auto envMid = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.60f, 1.2f, false);
	CHECK(std::fabs(envMid.weight01 - 1.0f) < 0.001f && envMid.headsetVisible, "PutOn mid-clip shows headset at full blend");
	const auto envCombat = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.50f, 1.2f, true);
	CHECK(envCombat.finished && envCombat.weight01 == 0.0f && !envCombat.headsetVisible, "Combat/Maze immediately cancels Walkman clip");
	const std::vector<std::string> sampleBones = { "root", "pelvis", "thigh_l", "calf_r", "foot_l", "spine1", "neck", "head", "clavicle_r", "upperarm_r", "hand_r" };
	const auto mask = cw::BuildUpperBodyBoneMask(sampleBones);
	CHECK(mask[0] == 0 && mask[1] == 0 && mask[2] == 0 && mask[3] == 0 && mask[4] == 0, "Lower-body bones strictly 0");
	CHECK(mask[5] == 255 && mask[6] == 255 && mask[7] == 255 && mask[8] == 255 && mask[9] == 255 && mask[10] == 255, "Upper-body bones masked to 255");

	// 4. Config validation (blocks F=0x46 & F1-F12; clamps MaxOutputGain <= 0.90)
	const fs::path tmpRoot = fs::temp_directory_path() / L"cw_unit_test_v050";
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);
	const fs::path ini = tmpRoot / L"ControlWalkman.ini";
	{
		std::ofstream o(ini);
		o << "[Walkman]\nToggleKeyVk=0x46\nStopKeyVk=0x70\nVolume=199\nMaxOutputGain=1.8\nArcadeIntroDelaySec=99\n";
	}
	auto cfg = cw::LoadConfig(ini.wstring());
	CHECK(cfg.toggleKeyVk == 0x48, "Blocks F key -> defaults to H");
	CHECK(cfg.stopKeyVk == 0x58, "Blocks F1 key -> defaults to X");
	CHECK(cfg.volume == 100 && cfg.maxOutputGain <= 0.90f && cfg.arcadeIntroDelaySec <= 10.0f && cfg.matchOnlyMode, "Clamps INI extremes & keeps MatchOnlyMode=1");
	// Reset INI so step 5 tests fresh-install v0.5.0 defaults (Balanced 55%, MaxOutputGain=0.75, ArcadeIntroDelaySec=3.0).
	fs::remove(ini, ec);
	auto defCfg = cw::LoadConfig(ini.wstring());
	CHECK(defCfg.volume == cw::kVolPresetBalanced && std::fabs(defCfg.maxOutputGain - 0.75f) < 0.001f && std::fabs(defCfg.arcadeIntroDelaySec - 3.0f) < 0.001f && defCfg.matchOnlyMode, "Fresh INI writes v0.5.0 SFX-safe defaults");

	// 5. Library scan + WAV decode head + full SHUM 1/2 / Ashtray Maze / Jukebox state machine!
	const fs::path musicDir = tmpRoot / L"Music" / L"TestList";
	fs::create_directories(musicDir, ec);
	CHECK(WriteTestWav(musicDir / L"01 - Test_Signal.wav"), "Write synthetic WAV 1");
	CHECK(WriteTestWav(musicDir / L"02 - Second_Signal.wav"), "Write synthetic WAV 2");
	auto scan = cw::ScanMusicLibrary((tmpRoot / L"Music").wstring());
	CHECK(scan.tracks.size() == 2, "Library scans both WAVs");
	CHECK(cw::AudioEngine::TestDecodeFileHead(scan.tracks[0], 512), "dr_wav decode head succeeds");

	cw::HeadphoneAnimBridge anim;
	cw::WalkmanController ctrl;
	ctrl.Init(tmpRoot.wstring(), nullptr, &anim);
	bool muteBg = false;
	cw::YieldStatus clear{};

	// 5a. Free-roam H is ignored in MatchOnlyMode=1
	ctrl.OnToggleHotkey(100);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off && ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Free-roam H ignored in exclusive mode");

	// 5b. SHUM F-hold -> "Select your own song" -> arm -> wait 3.0s intro -> play -> death closes!
	ctrl.OnMatchEvent({ cw::MatchEventKind::InteractShum, 200 }, 200);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::SelectTrack && ctrl.IsPointerMode() && ctrl.IsPlaylistExpanded(), "F-hold on SHUM opens picker with playlist");
	ctrl.PlayGlobalTrack(0, 300);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro && !ctrl.IsPointerMode(), "Picking song arms track & releases cursor");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 1000 }, 1000);
	ctrl.Tick(3500, clear, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro && !muteBg, "Stays silent/armed before 3.0s SHUM intro ends");
	ctrl.Tick(4100, clear, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PlayingInMatch, "Starts playing smoothly after 3.0s SHUM intro");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeDeath, 8000 }, 8000);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Arcade death ends match music cleanly");

	// 5c. SHUM 2 Ashtray Maze double-lock cancels armed track BEFORE a single note plays!
	ctrl.OnMatchEvent({ cw::MatchEventKind::InteractShum, 9000 }, 9000);
	ctrl.PlayGlobalTrack(1, 9100);
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 9200 }, 9200);
	ctrl.OnMatchEvent({ cw::MatchEventKind::AshtrayMazeStart, 9500 }, 9500);
	ctrl.Tick(15000, { true, false, false, cw::YieldReason::AshtrayMazeOrProtected }, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::BlockedMaze && !muteBg, "Ashtray Maze blocks custom music & keeps native audio unmuted");
	ctrl.OnMatchEvent({ cw::MatchEventKind::AshtrayMazeStop, 16000 }, 16000);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Maze end resets cleanly to Idle");

	// 5d. Jukebox Expeditions waits for loading screen clear!
	ctrl.OnMatchEvent({ cw::MatchEventKind::InteractJukebox, 20000 }, 20000);
	ctrl.PlayGlobalTrack(0, 20100);
	ctrl.OnMatchEvent({ cw::MatchEventKind::ExpeditionStart, 20200 }, 20200);
	ctrl.Tick(20400, { true, true, true, cw::YieldReason::MainMenuOrLoading }, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Jukebox waits while Expedition loads");
	ctrl.Tick(21100, clear, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PlayingInMatch, "Jukebox plays cleanly once loading finishes");

	// 5e. Native button skips custom music for the round
	ctrl.OnSkipToNative(22000);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Native button closes cleanly");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeEnter, 22100 }, 22100);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Skipped round ignores ArcadeEnter fallback");

	fs::remove_all(tmpRoot, ec);
	std::cout << "[ALL " << gPassed << " CONTROLWALKMAN v0.5.0 UNIT TESTS PASSED]\n";
	return 0;
}
