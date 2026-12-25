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
	// 1. Wwise classifier tests (v0.6.0: SHUM 1/2 loop emitter, Jukebox, Ashtray Maze double-lock)
	CHECK(cw::ClassifyWwiseEvent("play_env_awe_arcade_machine_loop_001") == cw::WwiseEventClass::ArcadeLoopStart, "SHUM 3D loop emitter detected");
	CHECK(cw::ClassifyWwiseEvent("stop_env_awe_arcade_machine_loop_001") == cw::WwiseEventClass::ArcadeLoopStop, "SHUM 3D loop stop");
	CHECK(cw::ClassifyWwiseEvent("play_mus_research_maze") == cw::WwiseEventClass::ProtectedStart, "Ashtray Maze start protected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_research_maze") == cw::WwiseEventClass::ProtectedStop, "Ashtray Maze stop");
	CHECK(cw::ClassifyWwiseEvent("play_mus_diegetic_dlc02_takecontrol_001") == cw::WwiseEventClass::ProtectedStart, "Take Control blocked");
	CHECK(cw::ClassifyWwiseEvent("play_mus_menu") == cw::WwiseEventClass::MenuStart, "Menu music detected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_menu") == cw::WwiseEventClass::MenuStop, "Menu music stop");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_begin_transition_001") == cw::WwiseEventClass::ArcadeStart, "SHUM transition starts match");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_death_001") == cw::WwiseEventClass::ArcadeEnd, "SHUM death ends match");
	CHECK(cw::ClassifyWwiseEvent("play_mus_expeditions_01") == cw::WwiseEventClass::ExpeditionStart, "Jukebox Expedition emitter");
	CHECK(cw::ClassifyWwiseEvent("play_sfx_weapon_grip_fire") == cw::WwiseEventClass::OtherSfx, "Gun SFX untouched");

	// 1b. Table sanity (0 dead entries)
	for (const char* ev : cw::wwise_tbl::kProtectedMazeEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStop, std::string("Protected: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMenuEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStop, std::string("Menu: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMatchEvents)
	{
		const auto c = cw::ClassifyWwiseEvent(ev);
		CHECK(c == cw::WwiseEventClass::ArcadeLoopStart || c == cw::WwiseEventClass::ArcadeLoopStop ||
		      c == cw::WwiseEventClass::ArcadeStart || c == cw::WwiseEventClass::ArcadeEnd ||
		      c == cw::WwiseEventClass::ExpeditionStart, std::string("Match: ") + ev);
	}

	// 2. YieldTracker in-game menu vs Main Menu vs Loading
	cw::WwiseYieldTracker yt;
	const auto mainMenuY = yt.Evaluate(1000, false, false, true, false);
	CHECK(mainMenuY.hideHud && mainMenuY.shouldYieldFull, "Main Menu (!isGameOn) hides HUD");
	const auto loadY = yt.Evaluate(1100, false, true, false, true);
	CHECK(loadY.hideHud && loadY.inLoading, "Loading screen hides HUD");
	const auto shumPopupY = yt.Evaluate(1200, false, true, true, false);
	CHECK(!shumPopupY.hideHud && shumPopupY.inGameMenuOrPause && shumPopupY.reason == cw::YieldReason::InGameMenuOrPause, "SHUM / Pause popup stays visible for song picker!");
	yt.OnEvent("play_mus_menu", 1300);
	CHECK(yt.Evaluate(1400, false, true, true, false).hideHud, "Main menu music hides HUD");
	yt.OnEvent("stop_mus_menu", 1500);
	yt.OnEvent("play_mus_diegetic_dlc02_takecontrol_001", 1600);
	CHECK(yt.Evaluate(1700, false, true, false, false).reason == cw::YieldReason::AshtrayMazeOrProtected, "Ashtray Maze yields full");

	// 3. Title sanitizer & SFX headroom presets
	CHECK(cw::CleanDisplayTitle("01 - Take_Control [320kbps]") == "Take Control", "Title clean");
	CHECK(cw::CleanDisplayTitle("\xEF\xBC\x82" "Track\xEF\xBC\x82\xEF\xBC\x81") == "\"Track\"!", "Fullwidth normalized");
	auto pg = [](int pct) { return std::pow(static_cast<float>(pct) / 100.0f, 1.85f) * 0.75f; };
	CHECK(pg(cw::kVolPresetQuiet) < pg(cw::kVolPresetBalanced) && pg(cw::kVolPresetBalanced) < pg(cw::kVolPresetLoud) && pg(cw::kVolPresetLoud) < 0.50f, "Preset dB spacing safe");

	// 4. Config validation & fresh defaults
	const fs::path tmpRoot = fs::temp_directory_path() / L"cw_unit_test_v060";
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);
	const fs::path ini = tmpRoot / L"ControlWalkman.ini";
	auto defCfg = cw::LoadConfig(ini.wstring());
	CHECK(defCfg.volume == cw::kVolPresetBalanced && std::fabs(defCfg.proximityOpenMeters - 5.0f) < 0.01f && defCfg.proximityCloseMeters >= 5.5f, "Fresh v0.6.0 INI sets 5.0m open / >=5.5m close & Balanced 55%");

	// 5. Full v0.6.0 strict <5m proximity + SHUM popup + Pause picker + outer-area immunity!
	const fs::path musicDir = tmpRoot / L"Music" / L"TestList";
	fs::create_directories(musicDir, ec);
	CHECK(WriteTestWav(musicDir / L"01 - Test_One.wav"), "Write WAV 1");
	CHECK(WriteTestWav(musicDir / L"02 - Test_Two.wav"), "Write WAV 2");

	cw::HeadphoneAnimBridge anim;
	cw::WalkmanController ctrl;
	ctrl.Init(tmpRoot.wstring(), nullptr, &anim);
	bool muteBg = false;

	cw::YieldStatus openArea{};                                                       // >5m free-roam
	cw::YieldStatus nearShum{ false, false, false, false, cw::MatchSource::Shum, 3.2f, cw::YieldReason::None };
	cw::YieldStatus nearShumMenu{ false, false, true, false, cw::MatchSource::Shum, 2.0f, cw::YieldReason::InGameMenuOrPause };
	cw::YieldStatus inMatchPause{ false, false, true, false, cw::MatchSource::None, -1.0f, cw::YieldReason::InGameMenuOrPause };
	cw::YieldStatus nearJuke{ false, false, false, false, cw::MatchSource::Jukebox, 2.8f, cw::YieldReason::None };
	cw::YieldStatus loading{ true, true, false, true, cw::MatchSource::None, -1.0f, cw::YieldReason::MainMenuOrLoading };

	// 5a. play_mus_expeditions_01 firing at Central Executive load NEVER opens picker!
	ctrl.OnMatchEvent({ cw::MatchEventKind::ExpeditionStart, 100 }, 100);
	ctrl.Tick(200, openArea, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off && ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Expedition stream at load stays HIDDEN in outer area!");

	// 5b. Walking <= 5.0m to SHUM auto-opens "Select your own song" and STAYS visible in SHUM popup menu!
	ctrl.Tick(500, nearShum, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::SelectTrack && ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen && !ctrl.IsInteractiveMenu(), "Near SHUM (<5m) auto-opens card without locking camera");
	ctrl.Tick(600, nearShumMenu, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen && ctrl.IsInteractiveMenu(), "SHUM popup menu keeps card visible & clickable!");

	// 5c. Walking >= 5.8m away auto-closes card cleanly!
	ctrl.Tick(700, openArea, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off && ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Walking >=5.8m away auto-closes picker!");

	// 5d. Full SHUM match -> 3.0s intro wait -> play -> ESC Pause opens song picker -> resume collapses to pill -> death ends!
	ctrl.Tick(1000, nearShumMenu, muteBg);
	ctrl.PlayGlobalTrack(0, 1100);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Song armed inside SHUM popup");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 1200 }, 1200);
	ctrl.Tick(3800, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Waits full 3.0s SHUM intro before fade-in");
	ctrl.Tick(4300, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PlayingInMatch && ctrl.GetUiMode() == cw::WalkmanUiMode::PlayingMinimized && !ctrl.IsInteractiveMenu(), "Plays after 3.0s intro with slim non-interactive pill");
	ctrl.Tick(5000, inMatchPause, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen && ctrl.IsInteractiveMenu(), "ESC Pause inside active match opens interactive song picker!");
	ctrl.Tick(5500, openArea, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PlayingMinimized && !ctrl.IsInteractiveMenu(), "Resuming collapses back to slim pill");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeDeath, 6000 }, 6000);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Arcade death closes match cleanly");

	// 5e. Ashtray Maze double-lock cancels armed track
	ctrl.Tick(7000, nearShumMenu, muteBg);
	ctrl.PlayGlobalTrack(1, 7100);
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 7200 }, 7200);
	ctrl.OnMatchEvent({ cw::MatchEventKind::AshtrayMazeStart, 7300 }, 7300);
	ctrl.Tick(12000, { true, false, false, false, cw::MatchSource::None, -1.0f, cw::YieldReason::AshtrayMazeOrProtected }, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::BlockedMaze && !muteBg, "Ashtray Maze yields full & leaves native music unmuted");
	ctrl.OnMatchEvent({ cw::MatchEventKind::AshtrayMazeStop, 12500 }, 12500);

	// 5f. Jukebox armed <5m waits for Expedition loading screen clear!
	ctrl.Tick(14000, nearJuke, muteBg);
	ctrl.PlayGlobalTrack(0, 14100);
	ctrl.Tick(14500, loading, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Jukebox stays armed during loading screen");
	ctrl.Tick(15200, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PlayingInMatch, "Jukebox starts fading in once Expedition finishes loading");

	// 5g. Native skip stays hidden until walking away
	ctrl.OnSkipToNative(16000);
	ctrl.Tick(16100, nearShum, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Native skip stays quiet while standing <5m");
	ctrl.Tick(16200, openArea, muteBg);
	ctrl.Tick(16300, nearShum, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen, "Walking away & returning re-arms <5m auto-open");

	fs::remove_all(tmpRoot, ec);
	std::cout << "[ALL " << gPassed << " CONTROLWALKMAN v0.6.0 UNIT TESTS PASSED]\n";
	return 0;
}
