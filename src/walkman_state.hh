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

	struct WalkmanSnapshot
	{
		WalkmanUiMode uiMode = WalkmanUiMode::Off;
		bool pointerMode = false;
		bool playlistExpanded = false; // Click player / Playlist button to open track drawer
		bool hasTrack = false;
		bool isPlaying = false;
		bool pausedByUser = false;
		bool yieldedFull = false;
		bool ducked = false;
		bool hiddenByMenu = false;
		float nearestPropDist = -1.0f;
		YieldReason yieldReason = YieldReason::None;
		WalkmanConfig config;
		std::vector<std::string> playlists; // "All", "Liked", folders...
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
		void Tick(uint64_t nowMs, YieldStatus yield, bool& outShouldMuteAmbientMusic, bool& outSuppressEerieAmbient);

		// User controls
		void OnToggleHotkey(uint64_t nowMs);   // 'H' (Headphones): Off->PickerOpen, PickerOpen->Minimized (if playing)/Off, Minimized->PickerOpen
		void OnStopAndClose();                 // '[X]' button / 'X' key: stop audio, unmute Wwise, remove headphones
		void OnToggleMinimize(uint64_t nowMs);
		void MoveSelection(int delta);
		void CyclePlaylist(int delta);
		void PlaySelected(uint64_t nowMs);
		void PlayGlobalTrack(size_t idx, uint64_t nowMs);
		void TogglePlayPause(uint64_t nowMs);
		void NextTrack(bool autoAdvance, uint64_t nowMs);
		void PrevTrack(uint64_t nowMs);
		void SeekDelta(double deltaSec, uint64_t nowMs);
		void AdjustVolume(int deltaPct, uint64_t nowMs);
		void ToggleShuffle(uint64_t nowMs);
		void CycleRepeat(uint64_t nowMs);
		void ToggleLikeSelected(uint64_t nowMs);
		void ToggleLikeGlobal(size_t idx, uint64_t nowMs);
		void SetPlaylistExpanded(bool expanded, uint64_t nowMs);
		void TogglePlaylistExpanded(uint64_t nowMs);
		void SetPlaylistByName(const std::string& name, uint64_t nowMs);
		void SeekFraction(float frac01, uint64_t nowMs);
		void SetVolumePct(int pct0to100, uint64_t nowMs);
		void SetPointerMode(bool on);
		bool IsPointerMode() const { return mPointerMode.load(std::memory_order_acquire); }
		bool IsPlaylistExpanded() const { return mPlaylistExpanded.load(std::memory_order_acquire); }
		WalkmanUiMode GetUiMode() const { return static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire)); }

		WalkmanSnapshot GetSnapshot();
		std::wstring GetMusicRoot() const { return mMusicRoot; }

	private:
		void RebuildPlaylistsLocked();
		void RebuildQueueLocked(uint32_t seedOverride = 0);
		void PlayQueuePosLocked(size_t pos, uint64_t nowMs);
		void MarkInteractionLocked(uint64_t nowMs);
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
		uint64_t mLastInteractMs = 0;
		uint64_t mLastSaveMs = 0;
		bool mConfigDirty = false;
		bool mYieldedFull = false;
		bool mDucked = false;
		bool mHiddenByMenu = false;
		float mNearestPropDist = -1.0f;
		YieldReason mYieldReason = YieldReason::None;
		std::atomic<int> mUiMode{ 0 };
		std::atomic<bool> mPointerMode{ false };
		std::atomic<bool> mPlaylistExpanded{ false };
	};
}
