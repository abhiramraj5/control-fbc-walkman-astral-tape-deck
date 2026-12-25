#include "wwise_classifier.hh"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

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

		// 1. SHUM 1 & SHUM 2 3D arcade cabinet loop emitter (exact <5m proximity anchor!)
		if (Contains(s, "awe_arcade_machine_loop"))
			return isStop ? WwiseEventClass::ArcadeLoopStop : WwiseEventClass::ArcadeLoopStart;

		// 2. SHUM 1 & SHUM 2 arcade lifecycle events
		if (Contains(s, "awe_arcade_begin_transition") || Contains(s, "awe_arcade_enter"))
			return WwiseEventClass::ArcadeStart;
		if (Contains(s, "awe_arcade_death"))
			return WwiseEventClass::ArcadeEnd;

		// 3. Jukebox / Expeditions emitter & stream (NOTE: streams at Central Executive load; NEVER opens picker alone!)
		if (Contains(s, "mus_expeditions_") && !isStop && !isPause)
			return WwiseEventClass::ExpeditionStart;

		// 4. Main Menu music
		if (Contains(s, "play_menu_music_") || Contains(s, "stop_menu_music_") || Contains(s, "mus_menu"))
		{
			if (isStop || isPause) return WwiseEventClass::MenuStop;
			if (isPlay || isResume) return WwiseEventClass::MenuStart;
		}

		// 5. PROTECTED: Ashtray Maze (Take Control) & DLC01 Jallujuna — 100% untouched!
		const bool isProtected =
			Contains(s, "research_maze") ||
			Contains(s, "mus_maze") ||
			Contains(s, "m09_maze_open") ||
			Contains(s, "ashtray_maze") ||
			Contains(s, "takecontrol") ||
			Contains(s, "take_control") ||
			Contains(s, "jallujuna") ||
			Contains(s, "hiss_marshall_reveal_music");
		if (isProtected)
		{
			if (isStop || isPause || Contains(s, "reset") || Contains(s, "death") || Contains(s, "_end"))
				return WwiseEventClass::ProtectedStop;
			if (isPlay || isResume)
				return WwiseEventClass::ProtectedStart;
		}

		return WwiseEventClass::OtherSfx;
	}

	WwiseEventClass ClassifyWwiseEventWide(const wchar_t* eventName)
	{
		if (!eventName || !*eventName) return WwiseEventClass::OtherSfx;
		std::string ascii;
		for (; *eventName; ++eventName)
			ascii.push_back((*eventName < 128) ? static_cast<char>(*eventName) : '_');
		return ClassifyWwiseEvent(ascii.c_str());
	}

	MatchEventKind ClassifyMatchEvent(const char* eventName)
	{
		if (!eventName || !*eventName) return MatchEventKind::None;
		const std::string s = ToLower(eventName);
		if (Contains(s, "awe_arcade_begin_transition")) return MatchEventKind::ArcadeTransitionStart;
		if (Contains(s, "awe_arcade_enter")) return MatchEventKind::ArcadeEnter;
		if (Contains(s, "awe_arcade_death")) return MatchEventKind::ArcadeDeath;
		if (Contains(s, "mus_expeditions_") && !StartsWith(s, "stop_") && !StartsWith(s, "pause_"))
			return MatchEventKind::ExpeditionStart;

		const WwiseEventClass cls = ClassifyWwiseEvent(eventName);
		if (cls == WwiseEventClass::ProtectedStart) return MatchEventKind::AshtrayMazeStart;
		if (cls == WwiseEventClass::ProtectedStop) return MatchEventKind::AshtrayMazeStop;
		if (cls == WwiseEventClass::MenuStart) return MatchEventKind::MenuStart;
		if (cls == WwiseEventClass::MenuStop) return MatchEventKind::MenuStop;
		return MatchEventKind::None;
	}

	MatchSource ClassifyInteractTarget(const char* displayTextUtf8)
	{
		if (!displayTextUtf8 || !*displayTextUtf8) return MatchSource::None;
		std::string s = ToLower(displayTextUtf8);
		for (size_t i = 0; i + 1 < s.size(); ++i)
		{
			if (static_cast<unsigned char>(s[i]) == 0xC3 &&
				(static_cast<unsigned char>(s[i + 1]) == 0xBC || static_cast<unsigned char>(s[i + 1]) == 0x9C))
			{
				s.replace(i, 2, "u");
			}
		}
		if (Contains(s, "ashtray") || Contains(s, "take control"))
			return MatchSource::None;
		if (Contains(s, "jukebox") || Contains(s, "expedition"))
			return MatchSource::Jukebox;
		if (Contains(s, "shum") || Contains(s, "arcade") || Contains(s, "crowd") ||
		    Contains(s, "deadline") || Contains(s, "feedback"))
			return MatchSource::Shum;
		return MatchSource::None;
	}

	void WwiseYieldTracker::OnEvent(const char* eventName, uint64_t nowMs)
	{
		const WwiseEventClass cls = ClassifyWwiseEvent(eventName);
		switch (cls)
		{
		case WwiseEventClass::ProtectedStart:
			mProtectedActive = std::min(mProtectedActive + 1, 8);
			mLastProtectedMs = nowMs;
			break;
		case WwiseEventClass::ProtectedStop:
			mProtectedActive = std::max(mProtectedActive - 1, 0);
			break;
		case WwiseEventClass::MenuStart:
			mMenuActive = std::min(mMenuActive + 1, 8);
			mLastMenuMs = nowMs;
			break;
		case WwiseEventClass::MenuStop:
			mMenuActive = std::max(mMenuActive - 1, 0);
			break;
		default:
			break;
		}
	}

	void WwiseYieldTracker::ResetAll()
	{
		mProtectedActive = 0;
		mMenuActive = 0;
	}

	YieldStatus WwiseYieldTracker::Evaluate(uint64_t nowMs, bool windowMinimized, bool isGameOn, bool isMenuOn, bool isLoadingOn) const
	{
		const bool protLive = (mProtectedActive > 0) && (nowMs - mLastProtectedMs < 480000ull);
		const bool menuLive = (mMenuActive > 0) && (nowMs - mLastMenuMs < 600000ull);

		if (protLive) return { true, false, isMenuOn && isGameOn, isLoadingOn, MatchSource::None, -1.0f, YieldReason::AshtrayMazeOrProtected };
		// Main Menu, Loading Screen, or minimized window -> ALWAYS hide & stay silent!
		if (windowMinimized || isLoadingOn || !isGameOn || menuLive)
			return { true, true, false, isLoadingOn, MatchSource::None, -1.0f, YieldReason::MainMenuOrLoading };
		// In-game menu (SHUM popup, Expeditions popup, or ESC Pause!) -> DO NOT hide! Controller decides visibility!
		if (isMenuOn)
			return { false, false, true, false, MatchSource::None, -1.0f, YieldReason::InGameMenuOrPause };
		return { false, false, false, false, MatchSource::None, -1.0f, YieldReason::None };
	}
}
