#pragma once

#include "audio.hh"
#include "config.hh"
#include "headphone_anim.hh"
#include "library.hh"
#include "wwise_classifier.hh"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cw
{
	enum class WalkmanUiMode : int
	{
		Off = 0,
		PickerOpen = 1,
		PlayingMinimized = 2
	};

	enum class MatchPhase : int
	{
		Idle = 0,              // Outer open area / free-roam — 100% hidden & silent!
		PuttingOnAnim = 1,     // <= 5m: Walkman PUT_ON animation playing before queue picker opens!
		SelectQueue = 2,       // Single-playlist ordered queue picker open (pick #1, #2, #3...)
		ArmedWaitingIntro = 3, // Queue ready; waiting for SHUM intro (3.0s) or Jukebox load to finish
		PlayingInMatch = 4,    // Playing exact selected queue in order (#1 -> #2 -> #3, NO shuffle!)
		BlockedMaze = 5        // Ashtray Maze / Take Control detected — native audio 100% untouched!
	};

	struct WalkmanSnapshot
	{
		WalkmanUiMode uiMode = WalkmanUiMode::Off;
		MatchPhase matchPhase = MatchPhase::Idle;
		MatchSource matchSource = MatchSource::None;
		bool interactiveMenu = false;    // true when SHUM/Jukebox popup or in-match ESC Pause menu cursor is active
		bool hasTrack = false;
		bool isPlaying = false;
		bool pausedByUser = false;
		bool yieldedFull = false;
		bool hiddenByMenu = false;
		float nearDistMeters = -1.0f;
		YieldReason yieldReason = YieldReason::None;
		WalkmanConfig config;
		std::shared_ptr<const std::vector<TrackInfo>> tracks; // Zero-copy immutable snapshot (single master playlist)
		std::vector<size_t> selectedQueue; // Exact ordered queue of global indices (#1, #2, #3...) — NO shuffle!
		size_t queueCursor = 0;          // Current index inside selectedQueue
		size_t currentGlobalIdx = static_cast<size_t>(-1);
		PlaybackSnapshot playback;
	};

	class WalkmanController
	{
	public:
		bool Init(const std::wstring& pluginDataDir, AudioEngine* audio, HeadphoneAnimBridge* anim);
		void Shutdown(bool processTerminating = false);

		void RescanLibrary();
		void OnMatchEvent(const MatchEvent& ev, uint64_t nowMs);
		void Tick(uint64_t nowMs, YieldStatus yield, bool& outShouldMuteAmbientMusic);

		// Pure click-driven controls (strict ordered queue — NO shuffle, NO 'H' key!)
		void ToggleQueueTrack(size_t globalIdx, uint64_t nowMs); // Add at end (#N) or remove & renumber
		void PlayTrackImmediate(size_t globalIdx, uint64_t nowMs); // Jump straight to song during match (adds if absent)
		void ClearQueue(uint64_t nowMs);
		void OnStopAndClose();                    // '[X]' button — fade out + TAKE_OFF animation + close
		void TogglePlayPause(uint64_t nowMs);
		void NextTrack(bool autoAdvance, uint64_t nowMs);
		void PrevTrack(uint64_t nowMs);
		void SetVolumePreset(int presetPct, uint64_t nowMs);
		void ToggleRepeat(uint64_t nowMs);        // ALL (loop queue) / OFF (play queue once)
		void SeekFraction(float frac01, uint64_t nowMs);

		bool IsInteractiveMenu() const { return mInteractiveMenu.load(std::memory_order_acquire); }
		WalkmanUiMode GetUiMode() const { return static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire)); }
		MatchPhase GetMatchPhase() const { return static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire)); }

		WalkmanSnapshot GetSnapshot();
		std::wstring GetMusicRoot() const { return mMusicRoot; }

	private:
		void StartQueuePosLocked(size_t cursor, float fadeInSec, uint64_t nowMs);
		void BeginPutOnSequenceLocked(MatchSource src, uint64_t nowMs);
		void BeginCloseAndTakeOffLocked(const char* reason, bool suppressReopenWhileNear);
		void SaveConfigIfDirtyLocked(uint64_t nowMs);

		std::wstring mDataDir;
		std::wstring mIniPath;
		std::wstring mMusicRoot;
		AudioEngine* mAudio = nullptr;
		HeadphoneAnimBridge* mAnim = nullptr;

		std::mutex mMutex;
		WalkmanConfig mCfg;
		LibraryScanResult mLib;
		std::shared_ptr<const std::vector<TrackInfo>> mTracksPtr; // Rebuilt only on Init/Rescan (0 allocs/frame!)
		std::vector<size_t> mSelectedQueue; // Exact user-selected order (#1 -> #2 -> #3...)
		size_t mQueueCursor = 0;
		size_t mCurrentGlobalIdx = static_cast<size_t>(-1);

		MatchSource mMatchSource = MatchSource::None;
		bool mIntroTriggered = false;
		bool mSawLoadingAfterNear = false;
		bool mClosedWhileNear = false;
		bool mMatchActiveAudio = false;
		bool mInsideMatchMode = false;
		uint64_t mAnimStartMs = 0;
		uint64_t mIntroTriggerMs = 0;
		uint64_t mMazeBlockedUntilMs = 0;
		float mNearDistMeters = -1.0f;

		uint64_t mLastSaveMs = 0;
		bool mConfigDirty = false;
		bool mYieldedFull = false;
		bool mHiddenByMenu = false;
		YieldReason mYieldReason = YieldReason::None;
		std::atomic<int> mUiMode{ 0 };
		std::atomic<int> mMatchPhase{ 0 };
		std::atomic<bool> mInteractiveMenu{ false };
	};
}
