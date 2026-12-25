#pragma once

#include <string>

namespace cw
{
	// Recommended SFX-safe volume presets (actual gain = pow(v/100, 1.85) * maxOutputGain)
	// With default MaxOutputGain = 0.75:
	//   Quiet    (35%) -> 0.107 gain (-19.4 dB)
	//   Balanced (55%) -> 0.248 gain (-12.1 dB) — RECOMMENDED: dodge/shield/evade/levitate/pickup SFX pop cleanly
	//   Loud     (75%) -> 0.440 gain ( -7.1 dB)
	inline constexpr int kVolPresetQuiet = 35;
	inline constexpr int kVolPresetBalanced = 55;
	inline constexpr int kVolPresetLoud = 75;

	enum class RepeatMode : int
	{
		All = 0, // Loop selected ordered queue (#1 -> #2 -> #3 -> #1)
		Off = 1  // Play selected ordered queue once (#1 -> #2 -> #3 -> Stop)
	};

	enum class PauseBehavior : int
	{
		Duck25 = 0,
		Mute = 1,
		KeepFull = 2
	};

	struct WalkmanConfig
	{
		int volume = kVolPresetBalanced;      // Recommended preset default: 55% (Quiet=35, Balanced=55, Loud=75)
		RepeatMode repeat = RepeatMode::All;  // Strict selected order — NO shuffle!
		float proximityOpenMeters = 5.0f;     // Trigger Put-On animation & queue player <= 5.0m from SHUM 1/2 or Jukebox
		float proximityCloseMeters = 5.8f;    // Auto-close hysteresis >= 5.8m away
		float animLeadDelaySec = 1.4f;        // Wait for Put-On Walkman animation to finish before opening song picker
		float arcadeIntroDelaySec = 3.0f;     // Wait for SHUM intro music to finish before fading in song #1
		float fadeInSec = 1.5f;               // Smooth match fade-in duration
		float fadeOutSec = 1.2f;              // Smooth match fade-out duration
		PauseBehavior pauseBehavior = PauseBehavior::Mute;
		bool clickSfx = true;                 // Synthesized cassette latch click cue
		bool enableHeadphoneAnim = true;      // Live Stage 2B-2 Walkman put-on/take-off clip playback (safe fallback!)
		bool muteAmbientGameMusic = true;     // Mute background music ONLY while custom music plays in match
		float maxOutputGain = 0.75f;          // Headroom cap protecting Control's SFX mix (0.40..0.90)
		float overlayScale = 1.0f;            // 0.75..1.75
	};

	WalkmanConfig LoadConfig(const std::wstring& iniPath);
	bool SaveConfig(const std::wstring& iniPath, const WalkmanConfig& cfg);
}
