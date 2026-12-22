#pragma once

#include <cstdint>
#include <string>

namespace cw
{
	enum class WwiseEventClass : int
	{
		OtherSfx = 0,
		AmbientMusicStart,
		AmbientMusicStop,
		ProtectedStart,    // Ashtray Maze (Take Control), SHUM 2, menu music, key cinematics -> ALWAYS yield!
		ProtectedStop,
		DiegeticStart,     // Vinyl records, motel/world radios, film projectors, arcade loops -> Auto-duck/mute!
		DiegeticStop,
		DiegeticPause,
		DiegeticResume,
		EerieAmbientStart, // Hiss presence drones, chanting, OOP rumbles, screams -> Pause while custom music plays!
		EerieAmbientStop
	};

	WwiseEventClass ClassifyWwiseEvent(const char* eventName);
	WwiseEventClass ClassifyWwiseEventWide(const wchar_t* eventName);

	enum class YieldReason : int
	{
		None = 0,
		AshtrayMazeOrProtected,
		DiegeticRadioOrProjector,
		DialogueOrVoice,
		MainMenuOrCinematic,
		PauseMenu
	};

	struct YieldStatus
	{
		bool shouldYieldFull = false; // true = yield completely & unmute Wwise (Maze/Menu/Cinematics)
		bool shouldDuck = false;      // true = duck/mute custom music while radio/record/projector/voice plays
		bool hideHud = false;         // true = hide UI on Main Menu, Options, Pause, Loading (in-game only!)
		YieldReason reason = YieldReason::None;
	};

	class WwiseYieldTracker
	{
	public:
		void OnEvent(const char* eventName, uint64_t nowMs);
		void SetDialogueActive(bool active, uint64_t nowMs);
		void ResetAll();
		YieldStatus Evaluate(uint64_t nowMs, bool gamePaused, bool inMenuOrLoading = false) const;

	private:
		int mProtectedActive = 0;
		int mMenuActive = 0;
		int mDiegeticActive = 0;
		bool mDialogueActive = false;
		uint64_t mLastProtectedMs = 0;
		uint64_t mLastMenuMs = 0;
		uint64_t mLastDiegeticMs = 0;
		uint64_t mLastDialogueMs = 0;
	};
}
