#pragma once

#include <cstdint>

namespace cw
{
	enum class MatchSource : int
	{
		None = 0,
		Shum = 1,     // SHUM 1 & SHUM 2 arcade machines (all modes EXCEPT Ashtray Maze!)
		Jukebox = 2   // Jukebox (Expeditions)
	};

	enum class MatchEventKind : int
	{
		None = 0,
		InteractShum,
		InteractJukebox,
		ArcadeTransitionStart,
		ArcadeEnter,
		ArcadeDeath,
		ExpeditionStart,
		AshtrayMazeStart,
		AshtrayMazeStop,
		MenuStart,
		MenuStop
	};

	struct MatchEvent
	{
		MatchEventKind kind = MatchEventKind::None;
		uint64_t timestampMs = 0;
	};

	enum class WwiseEventClass : int
	{
		OtherSfx = 0,
		ProtectedStart,   // Ashtray Maze (Take Control) & protected musical sequences -> ALWAYS untouched!
		ProtectedStop,
		MenuStart,
		MenuStop,
		ArcadeStart,      // SHUM 1 / SHUM 2 transition & entry
		ArcadeEnd,        // SHUM death / exit
		ExpeditionStart   // Jukebox expedition music start
	};

	WwiseEventClass ClassifyWwiseEvent(const char* eventName);
	WwiseEventClass ClassifyWwiseEventWide(const wchar_t* eventName);
	MatchEventKind ClassifyMatchEvent(const char* eventName);
	MatchSource ClassifyInteractTarget(const char* displayTextUtf8);

	enum class YieldReason : int
	{
		None = 0,
		AshtrayMazeOrProtected,
		MainMenuOrLoading,
		PauseMenu
	};

	struct YieldStatus
	{
		bool shouldYieldFull = false; // true = stay silent & keep native audio unmuted (Maze / Menu / Loading)
		bool hideHud = false;         // true = hide overlay on Main Menu, Pause, Options, and Loading screens
		bool inLoading = false;       // true = actively on a loading screen (used to launch Jukebox right after load!)
		YieldReason reason = YieldReason::None;
	};

	class WwiseYieldTracker
	{
	public:
		void OnEvent(const char* eventName, uint64_t nowMs);
		void ResetAll();
		YieldStatus Evaluate(uint64_t nowMs, bool gamePaused, bool inMenu = false, bool inLoading = false) const;

	private:
		int mProtectedActive = 0;
		int mMenuActive = 0;
		uint64_t mLastProtectedMs = 0;
		uint64_t mLastMenuMs = 0;
	};
}
