#pragma once

#include <string>

namespace cw
{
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
		int toggleKeyVk = 0x48;          // 'H' (Headphones — non-F, non-Function key)
		int stopKeyVk = 0x58;            // 'X' (Stop & remove headphones when picker open)
		int volume = 60;                 // 0..100
		bool shuffle = true;
		RepeatMode repeat = RepeatMode::All;
		float autoMinimizeSec = 4.0f;    // Auto-collapse top-right picker to slim pill while playing
		float duckLevel = 0.0f;          // 0.0 = full mute during voices/radios/records/projectors, 0.15 = soft duck
		PauseBehavior pauseBehavior = PauseBehavior::Duck25;
		bool clickSfx = true;            // Synthesized cassette click on ON/OFF/play
		bool gamepadCombo = true;        // LB + D-Pad Left toggles Walkman
		bool enableHeadphoneAnim = false;// Phase 2 experimental flag (safe click fallback when 0)
		bool muteAmbientGameMusic = true;// Calls AK::SoundEngine::MuteBackgroundMusic(true) only while custom audio active
		bool suppressEerieAmbient = true;// Pauses eerie/horror ambient drones/chants/Hiss loops while custom music plays (resumes on stop/yield)
		float maxOutputGain = 0.90f;     // 0.50..1.00 headroom cap (0.90 = 10% headroom for clean mixing with game SFX)
		float overlayScale = 1.0f;       // 0.75..1.75
		std::string lastPlaylist = "All";
	};

	WalkmanConfig LoadConfig(const std::wstring& iniPath);
	bool SaveConfig(const std::wstring& iniPath, const WalkmanConfig& cfg);
}
