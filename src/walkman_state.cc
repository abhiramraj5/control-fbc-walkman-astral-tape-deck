#include "walkman_state.hh"
#include "log.hh"

#include <Windows.h>
#include <algorithm>
#include <filesystem>

namespace cw
{
	bool WalkmanController::Init(const std::wstring& pluginDataDir, AudioEngine* audio, HeadphoneAnimBridge* anim)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mDataDir = pluginDataDir;
		mIniPath = pluginDataDir + L"\\ControlWalkman.ini";
		mMusicRoot = pluginDataDir + L"\\Music";
		mAudio = audio;
		mAnim = anim;

		std::error_code ec;
		std::filesystem::create_directories(mDataDir, ec);
		EnsureDefaultMusicFolders(mMusicRoot);
		mCfg = LoadConfig(mIniPath);
		if (mAudio)
		{
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
			mAudio->SetMaxOutputGain(mCfg.maxOutputGain);
		}

		mLib = ScanMusicLibrary(mMusicRoot);
		auto custom = LoadLikedAndPlaylists(mMusicRoot);
		mLiked.clear();
		if (custom.count("Liked"))
			for (const auto& r : custom["Liked"]) mLiked.insert(r);

		mActivePlaylist = mCfg.lastPlaylist.empty() ? "All" : mCfg.lastPlaylist;
		RebuildPlaylistsLocked();
		if (std::find(mPlaylists.begin(), mPlaylists.end(), mActivePlaylist) == mPlaylists.end())
			mActivePlaylist = "All";
		RebuildQueueLocked(static_cast<uint32_t>(GetTickCount64()));
		return true;
	}

	void WalkmanController::Shutdown(bool processTerminating)
	{
		if (processTerminating) return;
		std::lock_guard<std::mutex> lk(mMutex);
		if (mConfigDirty) SaveConfig(mIniPath, mCfg);
		mConfigDirty = false;
	}

	void WalkmanController::RescanLibrary()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mLib = ScanMusicLibrary(mMusicRoot);
		RebuildPlaylistsLocked();
		if (std::find(mPlaylists.begin(), mPlaylists.end(), mActivePlaylist) == mPlaylists.end())
			mActivePlaylist = "All";
		RebuildQueueLocked(static_cast<uint32_t>(GetTickCount64()));
	}

	void WalkmanController::RebuildPlaylistsLocked()
	{
		mPlaylists.clear();
		mPlaylists.push_back("All");
		mPlaylists.push_back("Liked");
		for (const auto& f : mLib.folderNames)
			if (f != "All" && f != "Liked") mPlaylists.push_back(f);
	}

	void WalkmanController::RebuildQueueLocked(uint32_t seedOverride)
	{
		std::vector<size_t> subset;
		for (size_t i = 0; i < mLib.tracks.size(); ++i)
		{
			const auto& t = mLib.tracks[i];
			if (mActivePlaylist == "All") subset.push_back(i);
			else if (mActivePlaylist == "Liked") { if (mLiked.count(t.relPathUtf8)) subset.push_back(i); }
			else if (t.folder == mActivePlaylist) subset.push_back(i);
		}
		if (mCfg.shuffle && subset.size() > 1)
		{
			auto perm = BuildShuffledIndices(subset.size(), seedOverride ? seedOverride : 1337u);
			mQueue.clear(); mQueue.reserve(subset.size());
			for (size_t p : perm) mQueue.push_back(subset[p]);
		}
		else mQueue = std::move(subset);
		mSelectedRow = 0;
		mQueueCursor = 0;
	}

	void WalkmanController::MarkInteractionLocked(uint64_t nowMs) { mLastInteractMs = nowMs; }

	void WalkmanController::SaveConfigIfDirtyLocked(uint64_t nowMs)
	{
		if (mConfigDirty && (nowMs - mLastSaveMs > 1500ull))
		{
			SaveConfig(mIniPath, mCfg);
			mConfigDirty = false;
			mLastSaveMs = nowMs;
		}
	}

	void WalkmanController::PlayQueuePosLocked(size_t pos, uint64_t nowMs)
	{
		if (mQueue.empty() || !mAudio) return;
		pos %= mQueue.size();
		mQueueCursor = pos;
		mSelectedRow = pos;
		mCurrentGlobalIdx = mQueue[pos];
		mAudio->PlayTrack(mLib.tracks[mCurrentGlobalIdx]);
		if (mCfg.clickSfx) mAudio->PlayClickSfx(true);
		MarkInteractionLocked(nowMs);
		log::Info("Playing [%s]: %s", mActivePlaylist.c_str(), mLib.tracks[mCurrentGlobalIdx].title.c_str());
	}

	void WalkmanController::Tick(uint64_t nowMs, YieldStatus yield, bool& outShouldMuteAmbientMusic, bool& outSuppressEerieAmbient)
	{
		outShouldMuteAmbientMusic = false;
		outSuppressEerieAmbient = false;
		bool wantNext = false;
		{
			std::lock_guard<std::mutex> lk(mMutex);
			mYieldedFull = yield.shouldYieldFull;
			mDucked = yield.shouldDuck;
			mHiddenByMenu = yield.hideHud;
			mNearestPropDist = yield.nearestPropDist;
			mYieldReason = yield.reason;
			// Never hijack pointer/clicks while on Main Menu, Options, Pause, or Loading screens!
			if (yield.hideHud)
			{
				mPointerMode.store(false, std::memory_order_release);
				mPlaylistExpanded.store(false, std::memory_order_release);
			}

			if (mAudio)
			{
				if (yield.shouldYieldFull)
				{
					mAudio->SetGamePaused(true);
					mAudio->SetDucking(false, 1.0f);
				}
				else if (yield.reason == YieldReason::PauseMenu)
				{
					if (mCfg.pauseBehavior == PauseBehavior::Mute)
					{
						mAudio->SetGamePaused(true);
						mAudio->SetDucking(false, 1.0f);
					}
					else if (mCfg.pauseBehavior == PauseBehavior::Duck25)
					{
						mAudio->SetGamePaused(false);
						mAudio->SetDucking(true, 0.25f);
					}
					else
					{
						mAudio->SetGamePaused(false);
						mAudio->SetDucking(false, 1.0f);
					}
				}
				else if (yield.shouldDuck)
				{
					mAudio->SetGamePaused(false);
					const float targetScale = (yield.reason == YieldReason::DiegeticRadioOrProjector)
						? std::clamp(std::max(mCfg.duckLevel, yield.proximityGain), 0.0f, 1.0f)
						: mCfg.duckLevel;
					mAudio->SetDucking(true, targetScale);
				}
				else
				{
					mAudio->SetGamePaused(false);
					mAudio->SetDucking(false, 1.0f);
				}

				const auto snap = mAudio->GetSnapshot();
				const bool activelyPlaying = snap.hasTrack && !snap.pausedByUser && !yield.shouldYieldFull;
				outShouldMuteAmbientMusic = mCfg.muteAmbientGameMusic && activelyPlaying;
				outSuppressEerieAmbient = mCfg.suppressEerieAmbient && activelyPlaying && !yield.shouldDuck;

				if (snap.hasTrack && !snap.pausedByUser && !yield.shouldYieldFull &&
					mUiMode.load() == static_cast<int>(WalkmanUiMode::PickerOpen) &&
					!mPlaylistExpanded.load() &&
					(nowMs - mLastInteractMs) >= static_cast<uint64_t>(std::max(mCfg.autoMinimizeSec, 5.0f) * 1000.0f))
				{
					mPointerMode.store(false, std::memory_order_release);
					mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
				}
				if (mAudio->ConsumeNaturalFinish()) wantNext = true;
			}
			SaveConfigIfDirtyLocked(nowMs);
		}
		if (wantNext) NextTrack(true, nowMs);
	}

	void WalkmanController::OnToggleHotkey(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		const auto cur = static_cast<WalkmanUiMode>(mUiMode.load());
		const bool hasTrack = mAudio ? mAudio->GetSnapshot().hasTrack : false;
		if (cur == WalkmanUiMode::Off)
		{
			if (mAnim) mAnim->TriggerPutOn();
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
			mPlaylistExpanded.store(false, std::memory_order_release);
			mPointerMode.store(true, std::memory_order_release); // Cursor ready immediately to click player/playlist!
			mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
			MarkInteractionLocked(nowMs);
		}
		else if (cur == WalkmanUiMode::PickerOpen)
		{
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			if (hasTrack)
			{
				mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
			}
			else
			{
				if (mAnim) mAnim->TriggerTakeOff();
				if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(false);
				mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
			}
		}
		else
		{
			mPointerMode.store(true, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
			MarkInteractionLocked(nowMs);
		}
	}

	void WalkmanController::OnStopAndClose()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mPointerMode.store(false, std::memory_order_release);
		mPlaylistExpanded.store(false, std::memory_order_release);
		if (mAudio)
		{
			mAudio->Stop();
			if (mCfg.clickSfx) mAudio->PlayClickSfx(false);
		}
		if (mAnim) mAnim->TriggerTakeOff();
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
		log::Info("Walkman stopped & closed (headphones removed).");
	}

	void WalkmanController::OnToggleMinimize(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		const auto cur = static_cast<WalkmanUiMode>(mUiMode.load());
		if (cur == WalkmanUiMode::PickerOpen)
		{
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
		}
		else if (cur == WalkmanUiMode::PlayingMinimized)
		{
			mPointerMode.store(true, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
			MarkInteractionLocked(nowMs);
		}
	}

	void WalkmanController::MoveSelection(int delta)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty()) return;
		const int n = static_cast<int>(mQueue.size());
		int idx = static_cast<int>(mSelectedRow) + delta;
		while (idx < 0) idx += n;
		mSelectedRow = static_cast<size_t>(idx % n);
		MarkInteractionLocked(GetTickCount64());
	}

	void WalkmanController::CyclePlaylist(int delta)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mPlaylists.empty()) return;
		auto it = std::find(mPlaylists.begin(), mPlaylists.end(), mActivePlaylist);
		int idx = (it == mPlaylists.end()) ? 0 : static_cast<int>(it - mPlaylists.begin());
		const int n = static_cast<int>(mPlaylists.size());
		idx = (idx + delta + n) % n;
		mActivePlaylist = mPlaylists[idx];
		mCfg.lastPlaylist = mActivePlaylist;
		mConfigDirty = true;
		RebuildQueueLocked(static_cast<uint32_t>(GetTickCount64()));
		MarkInteractionLocked(GetTickCount64());
	}

	void WalkmanController::PlaySelected(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mQueue.empty()) PlayQueuePosLocked(mSelectedRow, nowMs);
	}

	void WalkmanController::PlayGlobalTrack(size_t idx, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (idx >= mLib.tracks.size() || !mAudio) return;
		auto it = std::find(mQueue.begin(), mQueue.end(), idx);
		if (it != mQueue.end()) mQueueCursor = mSelectedRow = static_cast<size_t>(it - mQueue.begin());
		mCurrentGlobalIdx = idx;
		mAudio->PlayTrack(mLib.tracks[idx]);
		if (mCfg.clickSfx) mAudio->PlayClickSfx(true);
		MarkInteractionLocked(nowMs);
		log::Info("Playing [%s]: %s", mActivePlaylist.c_str(), mLib.tracks[idx].title.c_str());
	}

	void WalkmanController::TogglePlayPause(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		if (!mAudio->GetSnapshot().hasTrack && !mQueue.empty()) PlayQueuePosLocked(mSelectedRow, nowMs);
		else mAudio->ToggleUserPaused();
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::NextTrack(bool autoAdvance, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty() || !mAudio) return;
		if (autoAdvance && mCfg.repeat == RepeatMode::One) { PlayQueuePosLocked(mQueueCursor, nowMs); return; }
		if (autoAdvance && mCfg.repeat == RepeatMode::Off && mQueueCursor + 1 >= mQueue.size()) { mAudio->Stop(); return; }
		PlayQueuePosLocked((mQueueCursor + 1) % mQueue.size(), nowMs);
	}

	void WalkmanController::PrevTrack(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty() || !mAudio) return;
		PlayQueuePosLocked((mQueueCursor + mQueue.size() - 1) % mQueue.size(), nowMs);
	}

	void WalkmanController::SeekDelta(double deltaSec, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		auto snap = mAudio->GetSnapshot();
		if (!snap.hasTrack) return;
		double target = std::max(0.0, snap.positionSec + deltaSec);
		if (snap.durationSec > 0.0) target = std::min(target, snap.durationSec);
		mAudio->SeekSeconds(target);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::AdjustVolume(int deltaPct, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.volume = std::clamp(mCfg.volume + deltaPct, 0, 100);
		mConfigDirty = true;
		if (mAudio)
		{
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
			mAudio->SetMaxOutputGain(mCfg.maxOutputGain);
		}
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::ToggleShuffle(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.shuffle = !mCfg.shuffle; mConfigDirty = true;
		RebuildQueueLocked(static_cast<uint32_t>(nowMs));
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::CycleRepeat(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.repeat = static_cast<RepeatMode>((static_cast<int>(mCfg.repeat) + 1) % 3);
		mConfigDirty = true;
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::ToggleLikeSelected(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty() || mSelectedRow >= mQueue.size()) return;
		const std::string& rel = mLib.tracks[mQueue[mSelectedRow]].relPathUtf8;
		if (mLiked.count(rel)) mLiked.erase(rel); else mLiked.insert(rel);
		std::vector<std::string> vec(mLiked.begin(), mLiked.end());
		SavePlaylist(mMusicRoot, "Liked", vec);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::ToggleLikeGlobal(size_t idx, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (idx >= mLib.tracks.size()) return;
		const std::string& rel = mLib.tracks[idx].relPathUtf8;
		if (mLiked.count(rel)) mLiked.erase(rel); else mLiked.insert(rel);
		std::vector<std::string> vec(mLiked.begin(), mLiked.end());
		SavePlaylist(mMusicRoot, "Liked", vec);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::SetPlaylistExpanded(bool expanded, uint64_t nowMs)
	{
		mPlaylistExpanded.store(expanded, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::TogglePlaylistExpanded(uint64_t nowMs)
	{
		const bool next = !mPlaylistExpanded.load(std::memory_order_acquire);
		mPlaylistExpanded.store(next, std::memory_order_release);
		std::lock_guard<std::mutex> lk(mMutex);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::SetPlaylistByName(const std::string& name, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (std::find(mPlaylists.begin(), mPlaylists.end(), name) == mPlaylists.end()) return;
		mActivePlaylist = name;
		mCfg.lastPlaylist = name;
		mConfigDirty = true;
		RebuildQueueLocked(static_cast<uint32_t>(nowMs));
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::SeekFraction(float frac01, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		auto snap = mAudio->GetSnapshot();
		if (!snap.hasTrack || snap.durationSec <= 0.0) return;
		double t = std::clamp(static_cast<double>(frac01), 0.0, 1.0) * snap.durationSec;
		mAudio->SeekSeconds(t);
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::SetVolumePct(int pct0to100, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.volume = std::clamp(pct0to100, 0, 100);
		mConfigDirty = true;
		if (mAudio)
		{
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
			mAudio->SetMaxOutputGain(mCfg.maxOutputGain);
		}
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::SetPointerMode(bool on) { mPointerMode.store(on, std::memory_order_release); }

	WalkmanSnapshot WalkmanController::GetSnapshot()
	{
		WalkmanSnapshot s;
		std::lock_guard<std::mutex> lk(mMutex);
		s.uiMode = static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire));
		s.pointerMode = mPointerMode.load(std::memory_order_acquire);
		s.playlistExpanded = mPlaylistExpanded.load(std::memory_order_acquire);
		s.config = mCfg;
		s.playlists = mPlaylists;
		s.activePlaylist = mActivePlaylist;
		s.activeIndices = mQueue;
		s.tracks = mLib.tracks;
		s.likedRelPaths = mLiked;
		s.currentGlobalIdx = mCurrentGlobalIdx;
		s.selectedRow = mSelectedRow;
		s.yieldedFull = mYieldedFull;
		s.ducked = mDucked;
		s.hiddenByMenu = mHiddenByMenu;
		s.nearestPropDist = mNearestPropDist;
		s.yieldReason = mYieldReason;
		if (mAudio) s.playback = mAudio->GetSnapshot();
		s.hasTrack = s.playback.hasTrack;
		s.isPlaying = s.playback.isPlaying && !mYieldedFull;
		s.pausedByUser = s.playback.pausedByUser;
		return s;
	}
}
