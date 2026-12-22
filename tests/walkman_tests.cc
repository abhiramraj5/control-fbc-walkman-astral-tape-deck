#include "audio.hh"
#include "config.hh"
#include "headphone_anim.hh"
#include "library.hh"
#include "log.hh"
#include "walkman_state.hh"
#include "wwise_classifier.hh"
#include "wwise_events_table.hh"

#include <Windows.h>
#include <cassert>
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
	// 1. Wwise classifier tests (verified real ep100/ep101 bank names!)
	CHECK(cw::ClassifyWwiseEvent("play_mus_research_maze") == cw::WwiseEventClass::ProtectedStart, "Ashtray Maze start protected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_research_maze") == cw::WwiseEventClass::ProtectedStop, "Ashtray Maze stop");
	CHECK(cw::ClassifyWwiseEvent("mus_maze_speed_up") == cw::WwiseEventClass::ProtectedStart, "Maze speed up protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_diegetic_dlc02_takecontrol_001") == cw::WwiseEventClass::ProtectedStart, "Take Control SHUM protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_jallujuna") == cw::WwiseEventClass::ProtectedStart, "Jallujuna protected");
	CHECK(cw::ClassifyWwiseEvent("play_menu_music_oldgods") == cw::WwiseEventClass::ProtectedStart, "Menu music protected");
	CHECK(cw::ClassifyWwiseEvent("play_mus_menu") == cw::WwiseEventClass::ProtectedStart, "Live play_mus_menu protected");
	CHECK(cw::ClassifyWwiseEvent("stop_mus_menu") == cw::WwiseEventClass::ProtectedStop, "Live stop_mus_menu stops menu yield");
	CHECK(cw::ClassifyWwiseEvent("play_mus_diegetic_potf_my_dark_disquiet") == cw::WwiseEventClass::DiegeticStart, "My Dark Disquiet diegetic");
	CHECK(cw::ClassifyWwiseEvent("pause_mus_diegetic_potf_my_dark_disquiet") == cw::WwiseEventClass::DiegeticPause, "My Dark Disquiet pause");
	CHECK(cw::ClassifyWwiseEvent("play_env_motel_radio_bossa_nova_licenced_001") == cw::WwiseEventClass::DiegeticStart, "Motel radio diegetic");
	CHECK(cw::ClassifyWwiseEvent("stop_env_motel_radio_bossa_nova_LICENCED_002") == cw::WwiseEventClass::DiegeticStop, "Motel radio stop");
	CHECK(cw::ClassifyWwiseEvent("play_env_gen_film_projector_loop_001") == cw::WwiseEventClass::DiegeticStart, "Projector loop diegetic");
	CHECK(cw::ClassifyWwiseEvent("stop_env_gen_film_projector_loop_001") == cw::WwiseEventClass::DiegeticStop, "Projector stop");
	CHECK(cw::ClassifyWwiseEvent("play_mus_executive_01") == cw::WwiseEventClass::AmbientMusicStart, "Executive ambient");
	CHECK(cw::ClassifyWwiseEvent("play_mus_reseach_02") == cw::WwiseEventClass::AmbientMusicStart, "Research typo ambient");
	CHECK(cw::ClassifyWwiseEvent("play_game_tell_awe_arcade_begin_transition_001") == cw::WwiseEventClass::ProtectedStart, "Arcade SHUM transition protected");
	CHECK(cw::ClassifyWwiseEvent("play_env_hiss_presence_loop_001") == cw::WwiseEventClass::EerieAmbientStart, "Hiss presence loop eerie");
	CHECK(cw::ClassifyWwiseEvent("stop_env_hiss_presence_loop_001") == cw::WwiseEventClass::EerieAmbientStop, "Hiss presence stop");
	CHECK(cw::ClassifyWwiseEvent("play_env_kit_abstract_drone_dark_001") == cw::WwiseEventClass::EerieAmbientStart, "Dark drone eerie");
	CHECK(cw::ClassifyWwiseEvent("play_env_dlc01_catroom_the_chanting_001") == cw::WwiseEventClass::EerieAmbientStart, "Chanting eerie");
	CHECK(cw::ClassifyWwiseEvent("play_sfx_weapon_grip_fire") == cw::WwiseEventClass::OtherSfx, "Gun SFX untouched");

	// 2. Yield tracker tests
	cw::WwiseYieldTracker yt;
	yt.OnEvent("play_mus_research_maze", 1000);
	CHECK(yt.Evaluate(1500, false).shouldYieldFull && yt.Evaluate(1500, false).reason == cw::YieldReason::AshtrayMazeOrProtected, "Maze yields full");
	yt.OnEvent("stop_mus_research_maze", 2000);
	CHECK(!yt.Evaluate(2500, false).shouldYieldFull && !yt.Evaluate(2500, false).shouldDuck, "Maze exit resumes");
	yt.OnEvent("play_env_motel_radio_tuned_001", 3000);
	CHECK(!yt.Evaluate(3500, false).shouldYieldFull && yt.Evaluate(3500, false).shouldDuck, "Radio ducks");
	yt.SetDialogueActive(true, 3600);
	CHECK(yt.Evaluate(3700, false).reason == cw::YieldReason::DialogueOrVoice, "Dialogue overrides radio reason");
	yt.SetDialogueActive(false, 4000);
	yt.OnEvent("stop_env_motel_radio_tuned_001", 4100);
	CHECK(!yt.Evaluate(4200, false).shouldDuck, "After radio+voice un-ducks");
	yt.OnEvent("play_env_gen_film_projector_loop_001", 5000);
	CHECK(!yt.Evaluate(300000, false).shouldDuck, "Safety decay un-sticks missed stop event");
	const auto menuHidden = yt.Evaluate(300000, false, true);
	CHECK(menuHidden.hideHud && menuHidden.shouldYieldFull && menuHidden.reason == cw::YieldReason::MainMenuOrCinematic, "In-menu hides HUD and yields");

	// 2b. Verify every event in wwise_events_table.hh classifies accurately (0 dead entries!)
	for (const char* ev : cw::wwise_tbl::kProtectedEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::ProtectedStop, std::string("Protected table: ") + ev);
	for (const char* ev : cw::wwise_tbl::kDiegeticEvents)
	{
		const auto c = cw::ClassifyWwiseEvent(ev);
		CHECK(c == cw::WwiseEventClass::DiegeticStart || c == cw::WwiseEventClass::DiegeticStop || c == cw::WwiseEventClass::DiegeticPause || c == cw::WwiseEventClass::DiegeticResume, std::string("Diegetic table: ") + ev);
	}
	for (const char* ev : cw::wwise_tbl::kEerieEvents)
		CHECK(cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::EerieAmbientStart || cw::ClassifyWwiseEvent(ev) == cw::WwiseEventClass::EerieAmbientStop, std::string("Eerie table: ") + ev);

	// 3. Title sanitizer tests (incl. Fullwidth ASCII normalization!)
	CHECK(cw::CleanDisplayTitle("01 - Take_Control [320kbps]") == "Take Control", "Title clean");
	CHECK(cw::CleanDisplayTitle("[iSongs.info] 03. Ambient Theme (Official)") == "Ambient Theme", "Junk bracket strip");
	CHECK(cw::CleanDisplayTitle("\xEF\xBC\x82" "Track\xEF\xBC\x82\xEF\xBC\x81") == "\"Track\"!", "Fullwidth punctuation normalized to ASCII");

	// 3b. 3D distance + wall-occlusion prop auto-volume math
	CHECK(std::fabs(cw::ComputePropProximityScale(15.0f, 0.0f, 15.0f, 0.0f) - 1.0f) < 0.001f, "Far prop (15m) keeps custom music 100%");
	CHECK(std::fabs(cw::ComputePropProximityScale(2.5f, 0.0f, 15.0f, 0.0f) - 0.0f) < 0.001f, "Right beside prop (2.5m) mutes to floor");
	const float midGain = cw::ComputePropProximityScale(7.125f, 0.0f, 15.0f, 0.0f);
	CHECK(midGain > 0.35f && midGain < 0.65f, "Mid-distance prop smoothly fades (~50%)");
	const float wallGain = cw::ComputePropProximityScale(4.0f, 1.0f, 15.0f, 0.0f);
	CHECK(std::fabs(wallGain - 1.0f) < 0.001f, "Thick wall occlusion (occ=1.0) keeps custom music 100% with zero false DUCKED badge");

	// 3c. Stage 2B-2 upper-body bone mask & blend-envelope tests
	const auto envIn = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.09f, 1.2f, false);
	CHECK(envIn.weight01 > 0.4f && envIn.weight01 < 0.6f && !envIn.headsetVisible && !envIn.finished, "PutOn ease-in midpoint keeps headset hidden");
	const auto envMid = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.60f, 1.2f, false);
	CHECK(std::fabs(envMid.weight01 - 1.0f) < 0.001f && envMid.headsetVisible, "PutOn mid-clip shows headset at full blend");
	const auto envCombat = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::PutOnBlend, 0.50f, 1.2f, true);
	CHECK(envCombat.finished && envCombat.weight01 == 0.0f && !envCombat.headsetVisible, "Combat/Maze immediately cancels Walkman clip");
	const auto envOff = cw::EvalWalkmanAnimEnvelope(cw::AnimPhase::TakeOffBlend, 0.80f, 1.0f, false);
	CHECK(!envOff.headsetVisible && envOff.weight01 > 0.5f, "TakeOff hides headset after 55% progress");
	const std::vector<std::string> sampleBones = { "root", "pelvis", "thigh_l", "calf_r", "foot_l", "spine1", "neck", "head", "clavicle_r", "upperarm_r", "hand_r" };
	const auto mask = cw::BuildUpperBodyBoneMask(sampleBones);
	CHECK(mask[0] == 0 && mask[1] == 0 && mask[2] == 0 && mask[3] == 0 && mask[4] == 0, "Lower-body/pelvis/root bones strictly 0");
	CHECK(mask[5] == 255 && mask[6] == 255 && mask[7] == 255 && mask[8] == 255 && mask[9] == 255 && mask[10] == 255, "Upper-body bones masked to 255");

	// 4. Config validation (blocks F=0x46 & F1-F12)
	const fs::path tmpRoot = fs::temp_directory_path() / L"cw_unit_test";
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);
	const fs::path ini = tmpRoot / L"ControlWalkman.ini";
	{
		std::ofstream o(ini);
		o << "[Walkman]\nToggleKeyVk=0x46\nStopKeyVk=0x70\nVolume=199\nDuckLevel=0.9\nAutoMinimizeSec=0.2\nMaxOutputGain=1.8\n";
	}
	auto cfg = cw::LoadConfig(ini.wstring());
	CHECK(cfg.toggleKeyVk == 0x48, "Blocks F key -> defaults to H");
	CHECK(cfg.stopKeyVk == 0x58, "Blocks F1 key -> defaults to X");
	CHECK(cfg.volume == 100 && cfg.duckLevel <= 0.5f && cfg.autoMinimizeSec >= 1.0f && cfg.maxOutputGain <= 1.0f, "Clamps INI extremes");

	// 5. Library scan + WAV decode head + state machine
	const fs::path musicDir = tmpRoot / L"Music" / L"TestList";
	fs::create_directories(musicDir, ec);
	const fs::path wav = musicDir / L"01 - Test_Signal.wav";
	CHECK(WriteTestWav(wav), "Write synthetic test WAV");
	auto scan = cw::ScanMusicLibrary((tmpRoot / L"Music").wstring());
	CHECK(scan.tracks.size() == 1 && scan.tracks[0].title == "Test Signal", "Library scans synthetic WAV");
	CHECK(cw::AudioEngine::TestDecodeFileHead(scan.tracks[0], 512), "miniaudio/dr_wav decode head succeeds");

	cw::HeadphoneAnimBridge anim;
	cw::WalkmanController ctrl;
	ctrl.Init(tmpRoot.wstring(), nullptr, &anim);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off, "Starts Off");
	ctrl.OnToggleHotkey(100);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PickerOpen, "H opens top-right Music Player");
	CHECK(ctrl.IsPointerMode() && !ctrl.IsPlaylistExpanded(), "Player opens with cursor ready and playlist collapsed");
	ctrl.TogglePlaylistExpanded(150);
	CHECK(ctrl.IsPlaylistExpanded(), "Clicking player/Playlist button expands playlist drawer");
	ctrl.SetPlaylistByName("TestList", 200);
	CHECK(ctrl.GetSnapshot().activePlaylist == "TestList", "Playlist tab switch updates active playlist");
	ctrl.OnToggleMinimize(250);
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::PlayingMinimized && !ctrl.IsPointerMode() && !ctrl.IsPlaylistExpanded(), "Minimize releases cursor and collapses playlist");
	ctrl.OnStopAndClose();
	CHECK(ctrl.GetUiMode() == cw::WalkmanUiMode::Off && !ctrl.IsPointerMode(), "X closes back to Off and releases cursor");
	CHECK(WriteTestWav(musicDir / L"02 - Second_Signal.wav"), "Write second WAV for live rescan");
	ctrl.RescanLibrary();
	CHECK(ctrl.GetSnapshot().tracks.size() == 2, "RescanLibrary picks up newly dropped songs live");

	fs::remove_all(tmpRoot, ec);
	std::cout << "[ALL " << gPassed << " CONTROLWALKMAN UNIT TESTS PASSED]\n";
	return 0;
}
