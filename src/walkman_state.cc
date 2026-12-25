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
		if (mActivePlaylist == "Liked" && mLiked.empty())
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
		(void)nowMs;
		if (globalIdx >= mLib.tracks.size()) return;
		mCurrentGlobalIdx = globalIdx;
		mMatchActiveAudio = true;
		mInsideMatchMode = true;
		if (mAudio)
		{
			mAudio->PlayTrack(mLib.tracks[globalIdx], fadeInSec);
			if (mCfg.clickSfx) mAudio->PlayClickSfx(true);
		}
		if (mAnim) mAnim->TriggerPutOn();
		mMatchPhase.store(static_cast<int>(MatchPhase::PlayingInMatch), std::memory_order_release);
		log::Info("MatchMusic PLAY [%s] (fadeIn=%.1fs, vol=%d%%)",
			mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : "SHUM", fadeInSec, mCfg.volume);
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
		(void)nowMs;
		mMatchSource = src;
		mPlaylistExpanded.store(true, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::SelectTrack), std::memory_order_release);
		if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
		log::Info("MatchMusic AUTO-OPEN (<%.1fm, source=%s)", mCfg.proximityOpenMeters,
			src == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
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
		mInsideMatchMode = false;
		mArmedGlobalIdx = static_cast<size_t>(-1);
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mIntroTriggered = false;
		mSawLoadingAfterArm = false;
		mMatchSource = MatchSource::None;
		mInteractiveMenu.store(false, std::memory_order_release);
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
			mInsideMatchMode = false;
			mArmedGlobalIdx = static_cast<size_t>(-1);
			mCurrentGlobalIdx = static_cast<size_t>(-1);
			mIntroTriggered = false;
			mSawLoadingAfterArm = false;
			mInteractiveMenu.store(false, std::memory_order_release);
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
			if (!mInsideMatchMode)
			{
				mSkippedNativeWhileNear = false;
				OpenMatchPickerLocked(ev.kind == MatchEventKind::InteractJukebox ? MatchSource::Jukebox : MatchSource::Shum, nowMs);
			}
			break;

		case MatchEventKind::ArcadeTransitionStart:
		case MatchEventKind::ArcadeEnter:
			if (phase == MatchPhase::BlockedMaze || mSkippedNativeWhileNear) return;
			mMatchSource = MatchSource::Shum;
			mInsideMatchMode = true;
			if (!mIntroTriggered)
			{
				mIntroTriggered = true;
				mIntroTriggerMs = nowMs;
				log::Info("SHUM intro started -> waiting %.1fs before %.1fs fade-in", mCfg.arcadeIntroDelaySec, mCfg.fadeInSec);
			}
			break;

		case MatchEventKind::ExpeditionStart:
			// NOTE: play_mus_expeditions_01 fires right after Central Executive loads — NEVER open picker from this event!
			// Only used as a 3D anchor inside WwiseBridge + secondary confirmation after loading screen clears.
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
			mNearDistMeters = yield.nearDistMeters;

			auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));

			// Ashtray Maze auto-hide badge once banner timer expires
			if (phase == MatchPhase::BlockedMaze && nowMs >= mMazeBlockedUntilMs && yield.reason != YieldReason::AshtrayMazeOrProtected)
			{
				mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
				mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
				phase = MatchPhase::Idle;
			}

			// STRICT <5m PROXIMITY STATE (outer open area / free-roam stays 100% hidden & silent!)
			if (phase != MatchPhase::BlockedMaze && !yield.hideHud)
			{
				const bool nearValid = (yield.nearSource != MatchSource::None);
				if (!nearValid && !mInsideMatchMode && !mIntroTriggered)
				{
					mSkippedNativeWhileNear = false;
					if (phase == MatchPhase::SelectTrack || phase == MatchPhase::ArmedWaitingIntro)
					{
						// Player walked >= 5.8m away from SHUM 1/2 / Jukebox without entering a match -> auto-close cleanly!
						mArmedGlobalIdx = static_cast<size_t>(-1);
						mCurrentGlobalIdx = static_cast<size_t>(-1);
						mMatchSource = MatchSource::None;
						mPlaylistExpanded.store(false, std::memory_order_release);
						mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
						mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
						phase = MatchPhase::Idle;
						log::Info("MatchMusic AUTO-CLOSE (walked >= %.1fm away)", mCfg.proximityCloseMeters);
					}
				}
				else if (nearValid && phase == MatchPhase::Idle && !mSkippedNativeWhileNear)
				{
					OpenMatchPickerLocked(yield.nearSource, nowMs);
					phase = MatchPhase::SelectTrack;
				}
			}

			// Track loading screen clearance for Jukebox Expeditions (armed while near Jukebox)
			if (phase == MatchPhase::ArmedWaitingIntro && mArmedGlobalIdx < mLib.tracks.size() && yield.inLoading)
			{
				mSawLoadingAfterArm = true;
				if (mMatchSource == MatchSource::Jukebox)
				{
					mInsideMatchMode = true;
					mIntroTriggered = true;
					mIntroTriggerMs = nowMs;
				}
			}

			// Launch armed track once SHUM intro stinger ends (or Jukebox Expedition finishes loading!)
			if (phase == MatchPhase::ArmedWaitingIntro &&
				mArmedGlobalIdx < mLib.tracks.size() &&
				mIntroTriggered &&
				!yield.hideHud &&
				!yield.inLoading &&
				yield.reason != YieldReason::AshtrayMazeOrProtected)
			{
				const bool isJuke = (mMatchSource == MatchSource::Jukebox);
				const uint64_t waitMs = isJuke ? 600ull : static_cast<uint64_t>(std::max(0.5f, mCfg.arcadeIntroDelaySec) * 1000.0f);
				if ((!isJuke || mSawLoadingAfterArm) && (nowMs - mIntroTriggerMs >= waitMs))
				{
					const size_t idx = mArmedGlobalIdx;
					mArmedGlobalIdx = static_cast<size_t>(-1);
					StartTrackNowLocked(idx, mCfg.fadeInSec, nowMs);
					phase = MatchPhase::PlayingInMatch;
				}
			}

			// Visibility & interactivity rules:
			//  - Main Menu / Loading Screen -> ALWAYS hidden!
			//  - Near SHUM 1/2 / Jukebox (<= 5m) -> Show "Select your own song" card (stays VISIBLE during SHUM/Jukebox popup menu!)
			//  - Active match + Pause menu (ESC) -> Expand interactive song picker right in Pause settings!
			//  - Active match + Gameplay -> Slim non-interactive 320x48 pill (no 'H' key, zero weapon hijack!)
			const bool interactiveNow = !yield.hideHud && yield.inGameMenuOrPause &&
				(phase == MatchPhase::SelectTrack || phase == MatchPhase::ArmedWaitingIntro || phase == MatchPhase::PlayingInMatch);
			mInteractiveMenu.store(interactiveNow, std::memory_order_release);

			if (!yield.hideHud)
			{
				if (phase == MatchPhase::SelectTrack)
				{
					mPlaylistExpanded.store(true, std::memory_order_release);
					mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
				}
				else if (phase == MatchPhase::ArmedWaitingIntro)
				{
					if (yield.inGameMenuOrPause)
					{
						mPlaylistExpanded.store(true, std::memory_order_release);
						mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
					}
					else
					{
						mPlaylistExpanded.store(false, std::memory_order_release);
						mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
					}
				}
				else if (phase == MatchPhase::PlayingInMatch)
				{
					if (yield.inGameMenuOrPause)
					{
						mPlaylistExpanded.store(true, std::memory_order_release);
						mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
					}
					else
					{
						mPlaylistExpanded.store(false, std::memory_order_release);
						mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
					}
				}
			}

			if (mAudio)
			{
				const bool pauseAudio = (phase == MatchPhase::BlockedMaze) ||
					(yield.reason == YieldReason::AshtrayMazeOrProtected) ||
					(yield.hideHud && mCfg.pauseBehavior == PauseBehavior::Mute) ||
					(phase == MatchPhase::PlayingInMatch && yield.inGameMenuOrPause && mCfg.pauseBehavior == PauseBehavior::Mute);
				const bool duckPause = (phase == MatchPhase::PlayingInMatch && yield.inGameMenuOrPause && mCfg.pauseBehavior == PauseBehavior::Duck25);
				mAudio->SetGamePaused(pauseAudio);
				mAudio->SetDucking(duckPause, duckPause ? 0.25f : 1.0f);

				const auto snap = mAudio->GetSnapshot();
				const bool activelyPlaying = (phase == MatchPhase::PlayingInMatch) && snap.hasTrack && !snap.pausedByUser &&
					!snap.fadingOut && !yield.shouldYieldFull;
				outShouldMuteAmbientMusic = mCfg.muteAmbientGameMusic && activelyPlaying;

				if (phase == MatchPhase::PlayingInMatch && mAudio->ConsumeNaturalFinish())
					wantNext = true;
			}
			SaveConfigIfDirtyLocked(nowMs);
		}
		if (wantNext) NextTrack(true, nowMs);
	}

	void WalkmanController::OnSkipToNative(uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		if (mMatchActiveAudio && mAudio) mAudio->FadeOutAndStop(0.6f);
		else if (mAudio) mAudio->Stop();
		mMatchActiveAudio = false;
		mInsideMatchMode = false;
		mArmedGlobalIdx = static_cast<size_t>(-1);
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mIntroTriggered = false;
		mSawLoadingAfterArm = false;
		mSkippedNativeWhileNear = true;
		mInteractiveMenu.store(false, std::memory_order_release);
		mPlaylistExpanded.store(false, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
		log::Info("MatchMusic: player selected NATIVE audio for this round.");
	}

	void WalkmanController::OnStopAndClose()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mSkippedNativeWhileNear = true;
		BeginMatchFadeOutLocked("user_stop");
	}

	void WalkmanController::PlayGlobalTrack(size_t idx, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (idx >= mLib.tracks.size()) return;
		auto it = std::find(mQueue.begin(), mQueue.end(), idx);
		if (it != mQueue.end()) mQueueCursor = mSelectedRow = static_cast<size_t>(it - mQueue.begin());
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		// Before entering the match (standing near SHUM/Jukebox), picking a song arms it until intro/load finishes!
		if ((phase == MatchPhase::SelectTrack || phase == MatchPhase::ArmedWaitingIntro) && !mMatchActiveAudio)
		{
			mArmedGlobalIdx = idx;
			mCurrentGlobalIdx = idx;
			mMatchPhase.store(static_cast<int>(MatchPhase::ArmedWaitingIntro), std::memory_order_release);
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
			log::Info("MatchMusic ARMED track index=%zu (source=%s)", idx,
				mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
			return;
		}
		StartTrackNowLocked(idx, 0.35f, nowMs);
	}

	void WalkmanController::TogglePlayPause(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		if (!mAudio->GetSnapshot().hasTrack && !mQueue.empty()) PlayQueuePosLocked(mSelectedRow, mCfg.fadeInSec, nowMs);
		else mAudio->ToggleUserPaused();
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

	void WalkmanController::SetVolumePreset(int presetPct, uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.volume = std::clamp(presetPct, 0, 100);
		mConfigDirty = true;
		if (mAudio)
		{
			mAudio->SetUserVolume(static_cast<float>(mCfg.volume) / 100.0f);
			mAudio->SetMaxOutputGain(mCfg.maxOutputGain);
		}
		log::Info("MatchMusic volume preset -> %d%% (cap=%.2f)", mCfg.volume, mCfg.maxOutputGain);
	}

	void WalkmanController::ToggleShuffle(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.shuffle = !mCfg.shuffle; mConfigDirty = true;
		RebuildQueueLocked(static_cast<uint32_t>(nowMs));
	}

	void WalkmanController::CycleRepeat(uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.repeat = static_cast<RepeatMode>((static_cast<int>(mCfg.repeat) + 1) % 3);
		mConfigDirty = true;
	}

	void WalkmanController::ToggleLikeGlobal(size_t idx, uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		if (idx >= mLib.tracks.size()) return;
		const std::string& rel = mLib.tracks[idx].relPathUtf8;
		if (mLiked.count(rel)) mLiked.erase(rel); else mLiked.insert(rel);
		std::vector<std::string> vec(mLiked.begin(), mLiked.end());
		SavePlaylist(mMusicRoot, "Liked", vec);
	}

	void WalkmanController::TogglePlaylistExpanded(uint64_t nowMs)
	{
		(void)nowMs;
		mPlaylistExpanded.store(!mPlaylistExpanded.load(std::memory_order_acquire), std::memory_order_release);
	}

	void WalkmanController::SetPlaylistByName(const std::string& name, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (std::find(mPlaylists.begin(), mPlaylists.end(), name) == mPlaylists.end()) return;
		mActivePlaylist = name;
		mCfg.lastPlaylist = name;
		mConfigDirty = true;
		RebuildQueueLocked(static_cast<uint32_t>(nowMs));
	}

	void WalkmanController::SeekFraction(float frac01, uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		auto snap = mAudio->GetSnapshot();
		if (!snap.hasTrack || snap.durationSec <= 0.0) return;
		double t = std::clamp(static_cast<double>(frac01), 0.0, 1.0) * snap.durationSec;
		mAudio->SeekSeconds(t);
	}

	WalkmanSnapshot WalkmanController::GetSnapshot()
	{
		WalkmanSnapshot s;
		std::lock_guard<std::mutex> lk(mMutex);
		s.uiMode = static_cast<WalkmanUiMode>(mUiMode.load(std::memory_order_acquire));
		s.matchPhase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));
		s.matchSource = mMatchSource;
		s.interactiveMenu = mInteractiveMenu.load(std::memory_order_acquire);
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
		s.nearDistMeters = mNearDistMeters;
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
