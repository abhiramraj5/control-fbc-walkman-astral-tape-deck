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
	// 1. Wwise classifier + table sanity
	CHECK(cw::ClassifyWwiseEvent("play_env_awe_arcade_machine_loop_001") == cw::WwiseEventClass::ArcadeLoopStart, "SHUM 3D loop emitter");
	CHECK(cw::ClassifyWwiseEvent("play_mus_diegetic_dlc02_takecontrol_001") == cw::WwiseEventClass::ProtectedStart, "Ashtray Maze protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_expeditions_01") == cw::WwiseEventClass::ExpeditionStart, "Jukebox emitter");
	for (const char* ev : cw::wwise_tbl::kProtectedMazeEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStop, std::string("Prot: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMenuEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::MenuStop, std::string("Menu: ") + ev);
	for (const char* ev : cw::wwise_tbl::kMatchEvents)
	{
		const auto c = cw::ClassifyWwiseEvent(ev);
		CHECK(c == cw::WwiseEventClass::ArcadeLoopStart || c == cw::WwiseEventClass::ArcadeLoopStop ||
		      c == cw::WwiseEventClass::ArcadeStart || c == cw::WwiseEventClass::ArcadeEnd ||
		      c == cw::WwiseEventClass::ExpeditionStart, std::string("Match: ") + ev);
	}

	// 2. YieldTracker menu vs Main Menu vs Loading
	cw::WwiseYieldTracker yt;
	CHECK(yt.Evaluate(1000, false, false, true, false).hideHud, "Main Menu hidden");
	CHECK(yt.Evaluate(1100, false, true, false, true).hideHud, "Loading hidden");
	CHECK(!yt.Evaluate(1200, false, true, true, false).hideHud, "SHUM/Pause popup stays visible");

	// 3. Stage 2B-2 envelope + upper-body bone mask
	const auto envMid = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.6f, 1.2f, false);
	CHECK(std::fabs(envMid.weight01 - 1.0f) < 0.001f && envMid.headsetVisible, "PutOn mid-clip weight=1");
	CHECK(cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.5f, 1.2f, true).finished, "Maze cancels anim");
	const auto mask = cw::BuildUpperBodyBoneMask({ "root", "pelvis", "thigh_l", "spine1", "head", "hand_r" });
	CHECK(mask[0] == 0 && mask[1] == 0 && mask[2] == 0 && mask[3] == 255 && mask[4] == 255 && mask[5] == 255, "Lower-body 0, upper-body 255");

	// 4. Fresh config defaults (no shuffle, 5.0m open / >=5.8m close, Balanced 55%, anim ON)
	const fs::path tmpRoot = fs::temp_directory_path() / L"cw_unit_test_v070";
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);
	const fs::path ini = tmpRoot / L"ControlWalkman.ini";
	auto cfg = cw::LoadConfig(ini.wstring());
	CHECK(cfg.volume == cw::kVolPresetBalanced && cfg.enableHeadphoneAnim && std::fabs(cfg.proximityOpenMeters - 5.0f) < 0.01f && std::fabs(cfg.animLeadDelaySec - 1.4f) < 0.01f, "v0.7.0 fresh INI defaults");

	// 5. Write 3 ordered WAVs & test complete v0.7.0 lifecycle!
	const fs::path musicDir = tmpRoot / L"Music" / L"My_Playlist";
	fs::create_directories(musicDir, ec);
	CHECK(WriteTestWav(musicDir / L"01 - Alpha.wav"), "Write Alpha");
	CHECK(WriteTestWav(musicDir / L"02 - Beta.wav"), "Write Beta");
	CHECK(WriteTestWav(musicDir / L"03 - Gamma.wav"), "Write Gamma");

	cw::HeadphoneAnimBridge anim;
	cw::WalkmanController ctrl;
	ctrl.Init(tmpRoot.wstring(), nullptr, &anim);
	bool muteBg = false;

	cw::YieldStatus openArea{};
	cw::YieldStatus nearShum{ false, false, false, false, cw::MatchSource::Shum, 2.5f, cw::YieldReason::None };
	cw::YieldStatus nearShumMenu{ false, false, true, false, cw::MatchSource::Shum, 2.0f, cw::YieldReason::InGameMenuOrPause };
	cw::YieldStatus inMatchPause{ false, false, true, false, cw::MatchSource::None, -1.0f, cw::YieldReason::InGameMenuOrPause };
	cw::YieldStatus nearJuke{ false, false, false, false, cw::MatchSource::Jukebox, 2.9f, cw::YieldReason::None };
	cw::YieldStatus loading{ true, true, false, true, cw::MatchSource::None, -1.0f, cw::YieldReason::MainMenuOrLoading };

	// 5a. Outer open area stays completely hidden (even if ExpeditionStart fires!)
	ctrl.OnMatchEvent({ cw::MatchEventKind::ExpeditionStart, 100 }, 100);
	ctrl.Tick(200, openArea, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off && ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Outer area stays hidden");

	// 5b. <= 5m triggers PUT_ON anim FIRST, THEN opens Ordered Queue picker after 1.4s!
	ctrl.Tick(1000, nearShum, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PuttingOnAnim && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Near <5m triggers PUT_ON anim BEFORE opening player");
	ctrl.Tick(1800, nearShum, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PuttingOnAnim && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Waits until anim finishes (<1.4s)");
	ctrl.Tick(2500, nearShum, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::SelectQueue && ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen, "Picker opens AFTER PUT_ON animation finishes!");

	// 5c. Strict ORDERED queue selection (pick 2 -> 0 -> 1, remove 0 -> [2, 1], NO shuffle!)
	ctrl.ToggleQueueTrack(2, 2600);
	ctrl.ToggleQueueTrack(0, 2700);
	ctrl.ToggleQueueTrack(1, 2800);
	auto snap = ctrl.GetSnapshot();
	auto snap2 = ctrl.GetSnapshot();
	CHECK(snap.tracks && snap.tracks->size() == 3 && snap.tracks.get() == snap2.tracks.get(), "Zero-copy shared_ptr tracks snapshot");
	CHECK(snap.selectedQueue.size() == 3 && snap.selectedQueue[0] == 2 && snap.selectedQueue[1] == 0 && snap.selectedQueue[2] == 1, "Exact click order #1=2, #2=0, #3=1 (NO shuffle!)");
	ctrl.ToggleQueueTrack(0, 2900);
	snap = ctrl.GetSnapshot();
	CHECK(snap.selectedQueue.size() == 2 && snap.selectedQueue[0] == 2 && snap.selectedQueue[1] == 1, "Removing #2 renumbers #3 -> #2 cleanly");

	// 5d. SHUM launch -> 3.0s intro wait -> plays #1 (2) strictly! ESC Pause opens queue!
	ctrl.Tick(3000, nearShumMenu, muteBg);
	CHECK(ctrl.IsInteractiveMenu() && ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen, "SHUM popup stays interactive");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 3500 }, 3500);
	ctrl.Tick(6000, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Waits full 3.0s SHUM intro");
	ctrl.Tick(6600, openArea, muteBg);
	snap = ctrl.GetSnapshot();
	CHECK(snap.matchPhase == cw::MatchPhase::PlayingInMatch && snap.currentGlobalIdx == 2 && snap.queueCursor == 0, "Starts exact song #1 (idx=2) after intro!");
	ctrl.Tick(7000, inMatchPause, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen && ctrl.IsInteractiveMenu(), "ESC Pause opens ordered queue picker");
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeDeath, 7500 }, 7500);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle && ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Death closes + triggers TAKE_OFF");

	// 5e. [X] close suppresses reopen while still <5m, re-arms after walking away!
	ctrl.Tick(8000, nearShum, muteBg);
	ctrl.Tick(9500, nearShum, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen, "Re-opens after previous match ended");
	ctrl.OnStopAndClose();
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "X closes player + TAKE_OFF");
	ctrl.Tick(9600, nearShum, muteBg);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Stays closed while still <5m after X");
	ctrl.Tick(9700, openArea, muteBg);
	ctrl.Tick(9800, nearShum, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PuttingOnAnim, "Walking away & returning re-triggers PUT_ON");

	// 5f. Jukebox ordered queue starts after loading clears
	ctrl.Tick(11000, openArea, muteBg);
	ctrl.Tick(11100, nearJuke, muteBg);
	ctrl.Tick(12600, nearJuke, muteBg);
	ctrl.ClearQueue(12650);
	ctrl.ToggleQueueTrack(1, 12700);
	ctrl.Tick(12900, loading, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::ArmedWaitingIntro, "Jukebox waits during load");
	ctrl.Tick(13600, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::PlayingInMatch && ctrl.GetSnapshot().currentGlobalIdx == 1, "Jukebox starts exact selected #1 after load!");

	// 5g. Empty queue stays silent in SHUM (vanilla audio!)
	ctrl.ClearQueue(14000);
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeDeath, 14100 }, 14100);
	ctrl.Tick(14200, nearShum, muteBg);
	ctrl.Tick(15700, nearShum, muteBg);
	ctrl.OnMatchEvent({ cw::MatchEventKind::ArcadeTransitionStart, 15800 }, 15800);
	ctrl.Tick(19500, openArea, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::Idle, "Empty queue leaves SHUM on vanilla audio");

	// 5h. Ashtray Maze double-lock cancels immediately
	ctrl.Tick(20000, nearShum, muteBg);
	ctrl.Tick(21500, nearShum, muteBg);
	ctrl.ToggleQueueTrack(0, 21600);
	ctrl.OnMatchEvent({ cw::MatchEventKind::AshtrayMazeStart, 21700 }, 21700);
	ctrl.Tick(22000, { true, false, false, false, cw::MatchSource::None, -1.0f, cw::YieldReason::AshtrayMazeOrProtected }, muteBg);
	CHECK(ctrl.GetMatchPhase() == cw::MatchPhase::BlockedMaze && !muteBg, "Ashtray Maze yields full & leaves native audio unmuted");

	fs::remove_all(tmpRoot, ec);
	std::cout << "[ALL " << gPassed << " FBC WALKMAN v0.7.1 UNIT TESTS PASSED]\n";
	return 0;
}
