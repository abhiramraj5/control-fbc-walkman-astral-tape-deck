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
		ProtectedStart,     // Ashtray Maze (Take Control) & protected musical sequences -> ALWAYS untouched!
		ProtectedStop,
		MenuStart,
		MenuStop,
		ArcadeLoopStart,    // 3D emitter for SHUM 1 & SHUM 2 (<5m proximity auto-open!)
		ArcadeLoopStop,
		ArcadeStart,        // SHUM 1 / SHUM 2 transition & entry
		ArcadeEnd,          // SHUM death / exit
		ExpeditionStart     // Jukebox 3D emitter / music start (NEVER auto-opens popup alone!)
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
		InGameMenuOrPause     // SHUM / Expeditions mode popup OR ESC Pause menu (isGameOn=1 && isMenuOn=1)
	};

	struct YieldStatus
	{
		bool shouldYieldFull = false;    // true = stay silent & keep native audio unmuted (Maze / Main Menu / Loading)
		bool hideHud = false;            // true = ALWAYS hide (Main Menu, Loading Screen, !isGameOn)
		bool inGameMenuOrPause = false;  // true = SHUM popup, Expeditions popup, or ESC Pause menu (cursor already unlocked!)
		bool inLoading = false;          // true = actively on a loading screen
		MatchSource nearSource = MatchSource::None; // Non-None ONLY when <= 5.0m (hysteresis 5.8m) from SHUM 1/2 or Jukebox!
		float nearDistMeters = -1.0f;
		YieldReason reason = YieldReason::None;
	};

	class WwiseYieldTracker
	{
	public:
		void OnEvent(const char* eventName, uint64_t nowMs);
		void ResetAll();
		YieldStatus Evaluate(uint64_t nowMs, bool windowMinimized, bool isGameOn, bool isMenuOn, bool isLoadingOn) const;

	private:
		int mProtectedActive = 0;
		int mMenuActive = 0;
		uint64_t mLastProtectedMs = 0;
		uint64_t mLastMenuMs = 0;
	};
}
