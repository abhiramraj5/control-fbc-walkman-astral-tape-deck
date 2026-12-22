#include "wwise_classifier.hh"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace cw
{
	namespace
	{
		std::string ToLower(const char* s)
		{
			if (!s) return {};
			std::string out;
			out.reserve(std::strlen(s));
			for (; *s; ++s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*s))));
			return out;
		}

		bool Contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }
		bool StartsWith(const std::string& hay, const char* prefix) { return hay.rfind(prefix, 0) == 0; }
	}

	WwiseEventClass ClassifyWwiseEvent(const char* eventName)
	{
		if (!eventName || !*eventName) return WwiseEventClass::OtherSfx;
		const std::string s = ToLower(eventName);

		const bool isStop = StartsWith(s, "stop_");
		const bool isPause = StartsWith(s, "pause_");
		const bool isResume = StartsWith(s, "resume_");
		const bool isPlay = StartsWith(s, "play_") || StartsWith(s, "mus_maze_");

		// 1. PROTECTED: Ashtray Maze (Take Control), SHUM 2, DLC music arenas, menu themes, story cinematics.
		const bool isProtected =
			Contains(s, "research_maze") ||
			Contains(s, "mus_maze") ||
			Contains(s, "m09_maze_open") ||
			Contains(s, "ashtray_maze") ||
			Contains(s, "takecontrol") ||
			Contains(s, "take_control") ||
			Contains(s, "jallujuna") ||
			Contains(s, "arcade_shum") ||
			Contains(s, "shum_") ||
			Contains(s, "play_menu_music_") ||
			Contains(s, "stop_menu_music_") ||
			Contains(s, "play_mus_menu") ||
			Contains(s, "stop_mus_menu") ||
			Contains(s, "pause_mus_menu") ||
			Contains(s, "resume_mus_menu") ||
			Contains(s, "hiss_marshall_reveal_music") ||
			Contains(s, "wake_presence_01_music") ||
			Contains(s, "isolation_lift_music") ||
			Contains(s, "track04_music_applause") ||
			Contains(s, "awe_arcade_begin_transition") ||
			Contains(s, "awe_arcade_enter") ||
			Contains(s, "awe_arcade_death");
		if (isProtected)
		{
			if (isStop || isPause || Contains(s, "reset") || Contains(s, "death") || Contains(s, "_end"))
				return WwiseEventClass::ProtectedStop;
			if (isPlay || isResume || Contains(s, "begin_transition") || Contains(s, "enter"))
				return WwiseEventClass::ProtectedStart;
		}

		// 2. DIEGETIC: Vinyl records, motel/world radios, film projectors, Ahti's songs, arcade idle loops.
		const bool isDiegetic =
			Contains(s, "mus_diegetic_") ||
			Contains(s, "motel_radio_") ||
			Contains(s, "m05_radio_move") ||
			Contains(s, "static_radio_interference") ||
			Contains(s, "film_projector_") ||
			Contains(s, "motel_ritual_projector") ||
			Contains(s, "awe_arcade_machine_loop") ||
			Contains(s, "ahti_cart_tango") ||
			Contains(s, "ahti_tango") ||
			Contains(s, "ahti_bossanova");
		if (isDiegetic)
		{
			if (isStop || Contains(s, "death")) return WwiseEventClass::DiegeticStop;
			if (isPause) return WwiseEventClass::DiegeticPause;
			if (isResume) return WwiseEventClass::DiegeticResume;
			if (isPlay) return WwiseEventClass::DiegeticStart;
		}

		// 3. AMBIENT / SECTOR MUSIC (safe to mute via AK::SoundEngine::MuteBackgroundMusic).
		const bool isAmbient =
			Contains(s, "mus_executive_") ||
			Contains(s, "mus_maintenance_") ||
			Contains(s, "mus_reseach_") ||      // Remedy's spelling in ep101-000-generic.bin
			Contains(s, "mus_research_") ||
			Contains(s, "mus_containment_") ||
			Contains(s, "mus_expeditions_") ||
			Contains(s, "mus_boss") ||
			Contains(s, "mus_frame_boss") ||
			Contains(s, "mus_nightmare") ||
			Contains(s, "mus_hero_moment_");
		if (isAmbient)
		{
			return isStop ? WwiseEventClass::AmbientMusicStop : WwiseEventClass::AmbientMusicStart;
		}

		// 4. EERIE / HORROR AMBIENT LOOPS (reversibly paused while custom music plays; gunfire/footsteps/voice untouched!).
		const bool isEerie =
			Contains(s, "hiss_presence_loop") ||
			Contains(s, "hiss_presence_spawner") ||
			Contains(s, "control_point_hiss_") ||
			Contains(s, "abstract_drone_dark") ||
			Contains(s, "abstract_drone_low") ||
			Contains(s, "abstract_bass_drone") ||
			Contains(s, "hedron_dark_drone") ||
			Contains(s, "dylan_pyramid_drone") ||
			Contains(s, "oop_effect_drone") ||
			Contains(s, "oop_area_effect_drone") ||
			Contains(s, "oop_area_effect_low_rumble") ||
			Contains(s, "oop_area_effect_voices") ||
			Contains(s, "compel_drone") ||
			Contains(s, "evade_effect_drone") ||
			Contains(s, "catroom_the_chanting") ||
			Contains(s, "hiss_barrier_proximity_screaming") ||
			Contains(s, "hiss_barrier_base_loop") ||
			Contains(s, "hiss_riser") ||
			Contains(s, "hiss_stinger") ||
			Contains(s, "abstract_hiss_short") ||
			Contains(s, "trench_presence_") ||
			Contains(s, "astral_plane_scream") ||
			Contains(s, "manic_laughter") ||
			Contains(s, "motel_tv_static_loop") ||
			Contains(s, "motel_creaks");
		if (isEerie)
		{
			if (isStop || isPause) return WwiseEventClass::EerieAmbientStop;
			if (isPlay || isResume) return WwiseEventClass::EerieAmbientStart;
		}

		return WwiseEventClass::OtherSfx;
	}

	WwiseEventClass ClassifyWwiseEventWide(const wchar_t* eventName)
	{
		if (!eventName || !*eventName) return WwiseEventClass::OtherSfx;
		std::string ascii;
		for (; *eventName; ++eventName)
		{
			ascii.push_back((*eventName < 128) ? static_cast<char>(*eventName) : '_');
		}
		return ClassifyWwiseEvent(ascii.c_str());
	}

	void WwiseYieldTracker::OnEvent(const char* eventName, uint64_t nowMs)
	{
		const std::string low = ToLower(eventName);
		const bool isMenu = StartsWith(low, "play_menu_music_") || StartsWith(low, "stop_menu_music_") ||
		                    Contains(low, "mus_menu");
		const WwiseEventClass cls = ClassifyWwiseEvent(eventName);
		switch (cls)
		{
		case WwiseEventClass::ProtectedStart:
			if (isMenu) { mMenuActive = std::min(mMenuActive + 1, 8); mLastMenuMs = nowMs; }
			else { mProtectedActive = std::min(mProtectedActive + 1, 8); mLastProtectedMs = nowMs; }
			break;
		case WwiseEventClass::ProtectedStop:
			if (isMenu) mMenuActive = std::max(mMenuActive - 1, 0);
			else mProtectedActive = std::max(mProtectedActive - 1, 0);
			break;
		case WwiseEventClass::DiegeticStart:
		case WwiseEventClass::DiegeticResume:
			mDiegeticActive = std::min(mDiegeticActive + 1, 16);
			mLastDiegeticMs = nowMs;
			break;
		case WwiseEventClass::DiegeticStop:
		case WwiseEventClass::DiegeticPause:
			mDiegeticActive = std::max(mDiegeticActive - 1, 0);
			break;
		default:
			break;
		}
	}

	void WwiseYieldTracker::SetDialogueActive(bool active, uint64_t nowMs)
	{
		mDialogueActive = active;
		if (active) mLastDialogueMs = nowMs;
	}

	void WwiseYieldTracker::ResetAll()
	{
		mProtectedActive = 0;
		mMenuActive = 0;
		mDiegeticActive = 0;
		mDialogueActive = false;
	}

	float ComputePropProximityScale(float distMeters, float occlusion01, float maxRadiusMeters, float duckFloor01)
	{
		const float floorGain = std::clamp(duckFloor01, 0.0f, 1.0f);
		if (distMeters < 0.0f) return 1.0f;
		constexpr float kInnerDist = 3.0f;
		const float outerDist = std::clamp((maxRadiusMeters > 4.0f) ? std::min(maxRadiusMeters * 0.75f, 14.0f) : 12.0f, 8.0f, 14.0f);
		if (distMeters >= outerDist) return 1.0f;
		float rawT = (distMeters <= kInnerDist) ? 0.0f : (distMeters - kInnerDist) / (outerDist - kInnerDist);
		// Smoothstep fade (silky analog feel walking toward/away from speakers!)
		const float smooth = rawT * rawT * (3.0f - 2.0f * rawT);
		const float occ = std::clamp(occlusion01, 0.0f, 1.0f);
		// Thick wall occlusion fades ducking smoothly back to 1.0 (concrete wall occ=1.0 -> full 100% music, zero false "DUCKED" badge!).
		const float audibleWeight = std::clamp(1.0f - occ, 0.0f, 1.0f);
		const float duckAmount = (1.0f - smooth) * audibleWeight;
		return std::clamp(1.0f - duckAmount * (1.0f - floorGain), floorGain, 1.0f);
	}

	YieldStatus WwiseYieldTracker::Evaluate(uint64_t nowMs, bool gamePaused, bool inMenuOrLoading, bool allowGlobalDiegeticFallback) const
	{
		// Safety decay guards so a missed stop_* event across sector loads never freezes custom music permanently.
		const bool menuLive = (mMenuActive > 0) && (nowMs - mLastMenuMs < 600000ull);
		const bool protLive = (mProtectedActive > 0) && (nowMs - mLastProtectedMs < 480000ull);
		const bool diegLive = allowGlobalDiegeticFallback && (mDiegeticActive > 0) && (nowMs - mLastDiegeticMs < 240000ull);
		const bool dlgLive = mDialogueActive && (nowMs - mLastDialogueMs < 180000ull);

		// In-game only: Main Menu, Options, Pause, and Loading screens hide HUD and yield cleanly.
		if (inMenuOrLoading) return { true, true, true, 0.0f, -1.0f, YieldReason::MainMenuOrCinematic };
		if (protLive) return { true, true, false, 0.0f, -1.0f, YieldReason::AshtrayMazeOrProtected };
		if (menuLive) return { true, true, true, 0.0f, -1.0f, YieldReason::MainMenuOrCinematic };
		if (dlgLive)  return { false, true, false, 0.0f, -1.0f, YieldReason::DialogueOrVoice };
		if (diegLive) return { false, true, false, 0.0f, -1.0f, YieldReason::DiegeticRadioOrProjector };
		if (gamePaused) return { false, true, false, 0.0f, -1.0f, YieldReason::PauseMenu };
		return { false, false, false, 1.0f, -1.0f, YieldReason::None };
	}
}
