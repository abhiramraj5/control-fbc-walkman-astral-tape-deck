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
		if (mConfigDirty && (nowMs - mLastSaveMs > 1200ull))
		{
			SaveConfig(mIniPath, mCfg);
			mConfigDirty = false;
			mLastSaveMs = nowMs;
		}
	}

	void WalkmanController::StartTrackNowLocked(size_t globalIdx, float fadeInSec, uint64_t nowMs)
	{
		if (globalIdx >= mLib.tracks.size()) return;
		mCurrentGlobalIdx = globalIdx;
		mMatchActiveAudio = true;
		if (mAudio)
		{
			mAudio->PlayTrack(mLib.tracks[globalIdx], fadeInSec);
			if (mCfg.clickSfx) mAudio->PlayClickSfx(true);
		}
		if (mAnim) mAnim->TriggerPutOn();
		mMatchPhase.store(static_cast<int>(MatchPhase::PlayingInMatch), std::memory_order_release);
		MarkInteractionLocked(nowMs);
		log::Info("MatchMusic PLAY [%s] (fadeIn=%.1fs, vol=%d%%)",
			mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : (mMatchSource == MatchSource::Shum ? "SHUM" : "FREE"),
			fadeInSec, mCfg.volume);
	}

	void WalkmanController::PlayQueuePosLocked(size_t pos, float fadeInSec, uint64_t nowMs)
	{
		if (mQueue.empty()) return;
		pos %= mQueue.size();
		mQueueCursor = pos;
		mSelectedRow = pos;
		StartTrackNowLocked(mQueue[pos], fadeInSec, nowMs);
	}

	void WalkmanController::OpenMatchPickerLocked(MatchSource src, uint64_t nowMs)
	{
		mMatchSource = src;
		mSkippedNativeThisRound = false;
		mPlaylistExpanded.store(true, std::memory_order_release);
		mPointerMode.store(true, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::SelectTrack), std::memory_order_release);
		if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
		MarkInteractionLocked(nowMs);
		log::Info("MatchMusic PICKER OPEN ('Select your own song', source=%s)", src == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
	}

	void WalkmanController::BeginMatchFadeOutLocked(const char* reason)
	{
		if (mMatchActiveAudio && mAudio)
			mAudio->FadeOutAndStop(mCfg.fadeOutSec);
		else if (mAudio)
			mAudio->Stop();
		if (mMatchActiveAudio && mAnim)
			mAnim->TriggerTakeOff();
		mMatchActiveAudio = false;
		mArmedGlobalIdx = static_cast<size_t>(-1);
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mIntroTriggered = false;
		mSawLoadingAfterArm = false;
		mMatchSource = MatchSource::None;
		mSkippedNativeThisRound = false;
		mPointerMode.store(false, std::memory_order_release);
		mPlaylistExpanded.store(false, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
		log::Info("MatchMusic END (%s, fadeOut=%.1fs)", reason, mCfg.fadeOutSec);
	}

	void WalkmanController::OnMatchEvent(const MatchEvent& ev, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));

		switch (ev.kind)
		{
		case MatchEventKind::AshtrayMazeStart:
			// DOUBLE LOCK: Never touch Ashtray Maze (Take Control)!
			if (mAudio) mAudio->Stop();
			mMatchActiveAudio = false;
			mArmedGlobalIdx = static_cast<size_t>(-1);
			mCurrentGlobalIdx = static_cast<size_t>(-1);
			mIntroTriggered = false;
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			mMatchPhase.store(static_cast<int>(MatchPhase::BlockedMaze), std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
			mMazeBlockedUntilMs = nowMs + 6000ull;
			log::Info("MatchMusic BLOCKED: Ashtray Maze / Take Control detected -> leaving native audio 100%% untouched!");
			break;

		case MatchEventKind::AshtrayMazeStop:
			if (phase == MatchPhase::BlockedMaze)
			{
				mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
				mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
			}
			break;

		case MatchEventKind::InteractShum:
		case MatchEventKind::InteractJukebox:
			if (phase == MatchPhase::BlockedMaze) return;
			OpenMatchPickerLocked(ev.kind == MatchEventKind::InteractJukebox ? MatchSource::Jukebox : MatchSource::Shum, nowMs);
			break;

		case MatchEventKind::ArcadeTransitionStart:
		case MatchEventKind::ArcadeEnter:
			if (phase == MatchPhase::BlockedMaze || mSkippedNativeThisRound) return;
			mMatchSource = MatchSource::Shum;
			if (!mIntroTriggered)
			{
				mIntroTriggered = true;
				mIntroTriggerMs = nowMs;
				log::Info("SHUM intro started -> waiting %.1fs before %.1fs fade-in", mCfg.arcadeIntroDelaySec, mCfg.fadeInSec);
			}
			// Localization-safe fallback: if player didn't hit F-hold picker earlier, open "Select your own song" now.
			if (phase == MatchPhase::Idle)
				OpenMatchPickerLocked(MatchSource::Shum, nowMs);
			break;

		case MatchEventKind::ExpeditionStart:
			if (phase == MatchPhase::BlockedMaze || mSkippedNativeThisRound) return;
			mMatchSource = MatchSource::Jukebox;
			if (!mIntroTriggered)
			{
				mIntroTriggered = true;
				mIntroTriggerMs = nowMs;
				mSawLoadingAfterArm = false;
				log::Info("JUKEBOX Expedition detected -> waiting for load clear before %.1fs fade-in", mCfg.fadeInSec);
			}
			if (phase == MatchPhase::Idle)
				OpenMatchPickerLocked(MatchSource::Jukebox, nowMs);
			break;

		case MatchEventKind::ArcadeDeath:
			if (phase != MatchPhase::Idle && phase != MatchPhase::BlockedMaze)
				BeginMatchFadeOutLocked("arcade_death");
			break;

		case MatchEventKind::MenuStart:
			if (phase != MatchPhase::Idle && phase != MatchPhase::BlockedMaze)
				BeginMatchFadeOutLocked("return_to_menu");
			break;

		default:
			break;
		}
	}

	void WalkmanController::Tick(uint64_t nowMs, YieldStatus yield, bool& outShouldMuteAmbientMusic)
	{
		outShouldMuteAmbientMusic = false;
		bool wantNext = false;
		{
			std::lock_guard<std::mutex> lk(mMutex);
			mYieldedFull = yield.shouldYieldFull;
			mHiddenByMenu = yield.hideHud;
			mYieldReason = yield.reason;

			auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));

			if (yield.hideHud)
			{
				mPointerMode.store(false, std::memory_order_release);
				mPlaylistExpanded.store(false, std::memory_order_release);
			}

			// Track loading screen clearance for Jukebox Expeditions
			if (phase == MatchPhase::ArmedWaitingIntro && mIntroTriggered && yield.inLoading)
				mSawLoadingAfterArm = true;

			// Ashtray Maze auto-hide badge once banner timer expires
			if (phase == MatchPhase::BlockedMaze && nowMs >= mMazeBlockedUntilMs && yield.reason != YieldReason::AshtrayMazeOrProtected)
			{
				mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
				mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
				phase = MatchPhase::Idle;
			}

			// Launch armed track once SHUM intro stinger ends (or Jukebox expedition load completes)!
			if (phase == MatchPhase::ArmedWaitingIntro &&
				mArmedGlobalIdx < mLib.tracks.size() &&
				mIntroTriggered &&
				!yield.shouldYieldFull &&
				!yield.inLoading &&
				yield.reason == YieldReason::None)
			{
				const uint64_t waitMs = (mMatchSource == MatchSource::Jukebox)
					? static_cast<uint64_t>(mSawLoadingAfterArm ? 600ull : 1500ull)
					: static_cast<uint64_t>(std::max(0.5f, mCfg.arcadeIntroDelaySec) * 1000.0f);
				if (nowMs - mIntroTriggerMs >= waitMs)
				{
					const size_t idx = mArmedGlobalIdx;
					mArmedGlobalIdx = static_cast<size_t>(-1);
					StartTrackNowLocked(idx, mCfg.fadeInSec, nowMs);
					mPointerMode.store(false, std::memory_order_release);
					mPlaylistExpanded.store(false, std::memory_order_release);
					mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
					phase = MatchPhase::PlayingInMatch;
				}
			}

			if (mAudio)
			{
				const bool pauseAudio = (phase == MatchPhase::BlockedMaze) ||
					(yield.reason == YieldReason::AshtrayMazeOrProtected) ||
					(yield.reason == YieldReason::PauseMenu && mCfg.pauseBehavior == PauseBehavior::Mute) ||
					(yield.hideHud && mCfg.pauseBehavior == PauseBehavior::Mute);
				const bool duckPause = (yield.reason == YieldReason::PauseMenu || yield.hideHud) && mCfg.pauseBehavior == PauseBehavior::Duck25;
				mAudio->SetGamePaused(pauseAudio);
				mAudio->SetDucking(duckPause, duckPause ? 0.25f : 1.0f);

				const auto snap = mAudio->GetSnapshot();
				const bool activelyPlaying = (phase == MatchPhase::PlayingInMatch) && snap.hasTrack && !snap.pausedByUser &&
					!snap.fadingOut && !yield.shouldYieldFull;
				outShouldMuteAmbientMusic = mCfg.muteAmbientGameMusic && activelyPlaying;

				if (phase == MatchPhase::PlayingInMatch &&
					snap.hasTrack && !snap.pausedByUser && !yield.shouldYieldFull &&
					mUiMode.load() == static_cast<int>(WalkmanUiMode::PickerOpen) &&
					!mPlaylistExpanded.load() &&
					(nowMs - mLastInteractMs) >= static_cast<uint64_t>(std::max(mCfg.autoMinimizeSec, 5.0f) * 1000.0f))
				{
					mPointerMode.store(false, std::memory_order_release);
					mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
				}
				if (phase == MatchPhase::PlayingInMatch && mAudio->ConsumeNaturalFinish())
					wantNext = true;
			}
			SaveConfigIfDirtyLocked(nowMs);
		}
		if (wantNext) NextTrack(true, nowMs);
	}

	void WalkmanController::OnToggleHotkey(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		const auto cur = static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire));

		// Exclusive mode: 'H' does NOTHING in free-roam (only active inside SHUM 1/2 & Jukebox!).
		if (cur == WalkmanUiMode::Off && mCfg.matchOnlyMode && phase == MatchPhase::Idle)
			return;
		if (phase == MatchPhase::BlockedMaze)
			return;

		if (cur == WalkmanUiMode::Off)
		{
			OpenMatchPickerLocked(MatchSource::None, nowMs);
		}
		else if (cur == WalkmanUiMode::PickerOpen)
		{
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			const bool keepPill = (phase == MatchPhase::PlayingInMatch || phase == MatchPhase::ArmedWaitingIntro);
			mUiMode.store(static_cast<int>(keepPill ? WalkmanUiMode::PlayingMinimized : WalkmanUiMode::Off), std::memory_order_release);
		}
		else
		{
			mPointerMode.store(true, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
			MarkInteractionLocked(nowMs);
		}
	}

	void WalkmanController::OnSkipToNative(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mMatchActiveAudio && mAudio) mAudio->FadeOutAndStop(0.6f);
		else if (mAudio) mAudio->Stop();
		mMatchActiveAudio = false;
		mArmedGlobalIdx = static_cast<size_t>(-1);
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mSkippedNativeThisRound = true;
		mPointerMode.store(false, std::memory_order_release);
		mPlaylistExpanded.store(false, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
		MarkInteractionLocked(nowMs);
		log::Info("MatchMusic: player selected NATIVE audio for this round.");
	}

	void WalkmanController::OnStopAndClose()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		BeginMatchFadeOutLocked("user_stop");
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
		if (mQueue.empty()) return;
		const size_t gi = mQueue[mSelectedRow % mQueue.size()];
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		if (mCfg.matchOnlyMode && (phase == MatchPhase::SelectTrack || phase == MatchPhase::ArmedWaitingIntro) && !mMatchActiveAudio)
		{
			mArmedGlobalIdx = gi;
			mCurrentGlobalIdx = gi;
			mMatchPhase.store(static_cast<int>(MatchPhase::ArmedWaitingIntro), std::memory_order_release);
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
			log::Info("MatchMusic ARMED track index=%zu (waiting for %s intro/load)", gi,
				mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
			return;
		}
		PlayQueuePosLocked(mSelectedRow, 0.4f, nowMs);
	}

	void WalkmanController::PlayGlobalTrack(size_t idx, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (idx >= mLib.tracks.size()) return;
		auto it = std::find(mQueue.begin(), mQueue.end(), idx);
		if (it != mQueue.end()) mQueueCursor = mSelectedRow = static_cast<size_t>(it - mQueue.begin());
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		// In exclusive match mode, picking from the "Select your own song" screen ARMS the song until intro finishes!
		if (mCfg.matchOnlyMode && (phase == MatchPhase::SelectTrack || phase == MatchPhase::ArmedWaitingIntro) && !mMatchActiveAudio)
		{
			mArmedGlobalIdx = idx;
			mCurrentGlobalIdx = idx;
			mMatchPhase.store(static_cast<int>(MatchPhase::ArmedWaitingIntro), std::memory_order_release);
			mPointerMode.store(false, std::memory_order_release);
			mPlaylistExpanded.store(false, std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
			MarkInteractionLocked(nowMs);
			log::Info("MatchMusic ARMED track index=%zu (waiting for %s intro/load)", idx,
				mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
			return;
		}
		StartTrackNowLocked(idx, 0.4f, nowMs);
	}

	void WalkmanController::TogglePlayPause(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		if (!mAudio->GetSnapshot().hasTrack && !mQueue.empty()) PlayQueuePosLocked(mSelectedRow, mCfg.fadeInSec, nowMs);
		else mAudio->ToggleUserPaused();
		MarkInteractionLocked(nowMs);
	}

	void WalkmanController::NextTrack(bool autoAdvance, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty() || !mAudio) return;
		if (autoAdvance && mCfg.repeat == RepeatMode::One) { PlayQueuePosLocked(mQueueCursor, 0.25f, nowMs); return; }
		if (autoAdvance && mCfg.repeat == RepeatMode::Off && mQueueCursor + 1 >= mQueue.size()) { mAudio->Stop(); return; }
		PlayQueuePosLocked((mQueueCursor + 1) % mQueue.size(), 0.25f, nowMs);
	}

	void WalkmanController::PrevTrack(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mQueue.empty() || !mAudio) return;
		PlayQueuePosLocked((mQueueCursor + mQueue.size() - 1) % mQueue.size(), 0.25f, nowMs);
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

	void WalkmanController::SetVolumePreset(int presetPct, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.volume = std::clamp(presetPct, 0, 100);
		mConfigDirty = true;
		if (mAudio)
		{
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
			mAudio->SetMaxOutputGain(mCfg.maxOutputGain);
		}
		MarkInteractionLocked(nowMs);
		log::Info("MatchMusic volume preset -> %d%% (cap=%.2f)", mCfg.volume, mCfg.maxOutputGain);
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

	void WalkmanController::SetPointerMode(bool on) { mPointerMode.store(on, std::memory_order_release); }

	WalkmanSnapshot WalkmanController::GetSnapshot()
	{
		WalkmanSnapshot s;
		std::lock_guard<std::mutex> lk(mMutex);
		s.uiMode = static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire));
		s.matchPhase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		s.matchSource = mMatchSource;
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
		s.hiddenByMenu = mHiddenByMenu;
		s.yieldReason = mYieldReason;
		s.hasArmedTrack = (mArmedGlobalIdx < mLib.tracks.size());
		if (s.hasArmedTrack) s.armedTrackTitle = mLib.tracks[mArmedGlobalIdx].title;
		if (mAudio) s.playback = mAudio->GetSnapshot();
		s.hasTrack = s.playback.hasTrack;
		s.isPlaying = (s.matchPhase == MatchPhase::PlayingInMatch) && s.playback.isPlaying && !mYieldedFull;
		s.pausedByUser = s.playback.pausedByUser;
		return s;
	}
}
