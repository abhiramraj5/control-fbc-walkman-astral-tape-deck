#pragma once

#include "audio.hh"
#include "config.hh"
#include "headphone_anim.hh"
#include "library.hh"
#include "wwise_classifier.hh"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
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
		Idle = 0,               // Outer open area / free-roam — 100% hidden & silent!
		SelectTrack = 1,        // <= 5.0m from SHUM 1/2 or Jukebox -> auto-open "Select your own song"
		ArmedWaitingIntro = 2,  // Song chosen; waiting for SHUM intro stinger / Jukebox Expedition load
		PlayingInMatch = 3,     // Active match music playing (Pause menu opens song selector!)
		BlockedMaze = 4         // Ashtray Maze / Take Control detected — native audio 100% untouched!
	};

	struct WalkmanSnapshot
	{
		WalkmanUiMode uiMode = WalkmanUiMode::Off;
		MatchPhase matchPhase = MatchPhase::Idle;
		MatchSource matchSource = MatchSource::None;
		bool interactiveMenu = false;  // true ONLY when SHUM popup / Expeditions popup / Pause menu cursor is active!
		bool playlistExpanded = false;
		bool hasTrack = false;
		bool hasArmedTrack = false;
		bool isPlaying = false;
		bool pausedByUser = false;
		bool yieldedFull = false;
		bool hiddenByMenu = false;
		float nearDistMeters = -1.0f;
		YieldReason yieldReason = YieldReason::None;
		std::string armedTrackTitle;
		WalkmanConfig config;
		std::vector<std::string> playlists;
		std::string activePlaylist;
		std::vector<size_t> activeIndices;
		std::vector<TrackInfo> tracks;
		std::set<std::string> likedRelPaths;
		size_t currentGlobalIdx = static_cast<size_t>(-1);
		size_t selectedRow = 0;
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

		// Pure click-driven controls (NO 'H' hotkey on foot, NO movement-key conflicts!)
		void OnSkipToNative(uint64_t nowMs);      // "Native" button inside picker — keeps vanilla music for this round
		void OnStopAndClose();                    // '[X]' button — smooth fade-out & close
		void PlayGlobalTrack(size_t idx, uint64_t nowMs);
		void TogglePlayPause(uint64_t nowMs);
		void NextTrack(bool autoAdvance, uint64_t nowMs);
		void PrevTrack(uint64_t nowMs);
		void SetVolumePreset(int presetPct, uint64_t nowMs);
		void ToggleShuffle(uint64_t nowMs);
		void CycleRepeat(uint64_t nowMs);
		void ToggleLikeGlobal(size_t idx, uint64_t nowMs);
		void TogglePlaylistExpanded(uint64_t nowMs);
		void SetPlaylistByName(const std::string& name, uint64_t nowMs);
		void SeekFraction(float frac01, uint64_t nowMs);

		bool IsInteractiveMenu() const { return mInteractiveMenu.load(std::memory_order_acquire); }
		WalkmanUiMode GetUiMode() const { return static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire)); }
		MatchPhase GetMatchPhase() const { return static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire)); }

		WalkmanSnapshot GetSnapshot();
		std::wstring GetMusicRoot() const { return mMusicRoot; }

	private:
		void RebuildPlaylistsLocked();
		void RebuildQueueLocked(uint32_t seedOverride = 0);
		void StartTrackNowLocked(size_t globalIdx, float fadeInSec, uint64_t nowMs);
		void PlayQueuePosLocked(size_t pos, float fadeInSec, uint64_t nowMs);
		void OpenMatchPickerLocked(MatchSource src, uint64_t nowMs);
		void BeginMatchFadeOutLocked(const char* reason);
		void SaveConfigIfDirtyLocked(uint64_t nowMs);

		std::wstring mDataDir;
		std::wstring mIniPath;
		std::wstring mMusicRoot;
		AudioEngine* mAudio = nullptr;
		HeadphoneAnimBridge* mAnim = nullptr;

		std::mutex mMutex;
		WalkmanConfig mCfg;
		LibraryScanResult mLib;
		std::set<std::string> mLiked;
		std::vector<std::string> mPlaylists;
		std::string mActivePlaylist = "All";
		std::vector<size_t> mQueue;
		size_t mQueueCursor = 0;
		size_t mSelectedRow = 0;
		size_t mCurrentGlobalIdx = static_cast<size_t>(-1);

		// Strict proximity & match lifecycle state
		MatchSource mMatchSource = MatchSource::None;
		size_t mArmedGlobalIdx = static_cast<size_t>(-1);
		bool mIntroTriggered = false;
		bool mSawLoadingAfterArm = false;
		bool mSkippedNativeWhileNear = false;
		bool mMatchActiveAudio = false;
		bool mInsideMatchMode = false;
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
		std::atomic<bool> mPlaylistExpanded{ false };
	};
}
