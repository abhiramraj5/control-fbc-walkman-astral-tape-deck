#pragma once

#include <string>

namespace cw
{
	// Recommended SFX-safe volume presets (linear 0..100 slider scale; actual gain = pow(v/100, 1.85) * maxOutputGain)
	// With default MaxOutputGain = 0.75:
	//   Quiet    (35%) -> 0.107 gain (-19.4 dB) — subtle background, max dialogue/SFX clarity
	//   Balanced (55%) -> 0.248 gain (-12.1 dB) — RECOMMENDED: dodge/shield/evade/levitate/pickup SFX pop cleanly
	//   Loud     (75%) -> 0.440 gain ( -7.1 dB) — high-energy arcade mix, still soft-limited below 0 dB clipping
	inline constexpr int kVolPresetQuiet = 35;
	inline constexpr int kVolPresetBalanced = 55;
	inline constexpr int kVolPresetLoud = 75;

	enum class RepeatMode : int
	{
		All = 0,
		One = 1,
		Off = 2
	};

	enum class PauseBehavior : int
	{
		Duck25 = 0,
		Mute = 1,
		KeepFull = 2
	};

	struct WalkmanConfig
	{
		int toggleKeyVk = 0x48;            // 'H' (Headphones: reopens/minimizes picker during SHUM/Jukebox match)
		int stopKeyVk = 0x58;              // 'X' (Stop & close player)
		int volume = kVolPresetBalanced;   // Recommended preset default: 55% (Quiet=35, Balanced=55, Loud=75)
		bool shuffle = true;
		RepeatMode repeat = RepeatMode::All;
		float autoMinimizeSec = 5.0f;      // Collapse card to slim 320x50 pill after selecting a song
		float arcadeIntroDelaySec = 3.0f;  // Wait for SHUM arcade intro music to finish before fading in
		float fadeInSec = 1.5f;            // Smooth match fade-in duration
		float fadeOutSec = 1.2f;           // Smooth match fade-out duration
		bool matchOnlyMode = true;         // 1 = Exclusive to SHUM 1 + SHUM 2 (except Ashtray Maze) + Jukebox
		PauseBehavior pauseBehavior = PauseBehavior::Mute;
		bool clickSfx = true;              // Synthesized cassette latch click on ON/OFF/play
		bool gamepadCombo = true;          // LB + D-Pad Left toggles picker during active match
		bool enableHeadphoneAnim = false;  // Stage 2B-2 Walkman clip probe (safe click SFX fallback when unmounted)
		bool muteAmbientGameMusic = true;  // Mute background music ONLY while custom music plays in match
		float maxOutputGain = 0.75f;       // Headroom cap protecting Control's SFX mix (0.40..0.90)
		float overlayScale = 1.0f;         // 0.75..1.75
		std::string lastPlaylist = "All";
	};

	WalkmanConfig LoadConfig(const std::wstring& iniPath);
	bool SaveConfig(const std::wstring& iniPath, const WalkmanConfig& cfg);
}
