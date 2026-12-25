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
		mTracksPtr = std::make_shared<const std::vector<TrackInfo>>(mLib.tracks);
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
		mTracksPtr = std::make_shared<const std::vector<TrackInfo>>(mLib.tracks);
		mSelectedQueue.clear();
		mQueueCursor = 0;
		mCurrentGlobalIdx = static_cast<size_t>(-1);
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

	void WalkmanController::StartQueuePosLocked(size_t cursor, float fadeInSec, uint64_t nowMs)
	{
		(void)nowMs;
		if (cursor >= mSelectedQueue.size()) return;
		const size_t globalIdx = mSelectedQueue[cursor];
		if (globalIdx >= mLib.tracks.size()) return;
		mQueueCursor = cursor;
		mCurrentGlobalIdx = globalIdx;
		mMatchActiveAudio = true;
		mInsideMatchMode = true;
		if (mAudio)
		{
			mAudio->PlayTrack(mLib.tracks[globalIdx], fadeInSec);
			if (mCfg.clickSfx) mAudio->PlayClickSfx(true);
		}
		mMatchPhase.store(static_cast<int>(MatchPhase::PlayingInMatch), std::memory_order_release);
		log::Info("QueueMusic PLAY [%s] #%zu/%zu (ordered, fadeIn=%.1fs, vol=%d%%)",
			mMatchSource == MatchSource::Jukebox ? "JUKEBOX" : "SHUM",
			cursor + 1, mSelectedQueue.size(), fadeInSec, mCfg.volume);
	}

	void WalkmanController::BeginPutOnSequenceLocked(MatchSource src, uint64_t nowMs)
	{
		mMatchSource = src;
		mAnimStartMs = nowMs;
		mMatchPhase.store(static_cast<int>(MatchPhase::PuttingOnAnim), std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release); // Open picker AFTER animation ends!
		if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
		if (mAnim) mAnim->TriggerPutOn();
		log::Info("Walkman PUT_ON started (<%.1fm, source=%s) -> picker opens after anim",
			mCfg.proximityOpenMeters, src == MatchSource::Jukebox ? "JUKEBOX" : "SHUM");
	}

	void WalkmanController::BeginCloseAndTakeOffLocked(const char* reason, bool suppressReopenWhileNear)
	{
		const bool hadSession = mMatchActiveAudio ||
			(static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire)) != MatchPhase::Idle);
		if (mMatchActiveAudio && mAudio)
			mAudio->FadeOutAndStop(mCfg.fadeOutSec);
		else if (mAudio)
			mAudio->Stop();
		if (hadSession && mAnim)
			mAnim->TriggerTakeOff();
		if (hadSession && mAudio && mCfg.clickSfx)
			mAudio->PlayClickSfx(false);

		mMatchActiveAudio = false;
		mInsideMatchMode = false;
		mIntroTriggered = false;
		mSawLoadingAfterNear = false;
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		mQueueCursor = 0;
		mMatchSource = MatchSource::None;
		if (suppressReopenWhileNear) mClosedWhileNear = true;
		mInteractiveMenu.store(false, std::memory_order_release);
		mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
		mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
		log::Info("Walkman CLOSE + TAKE_OFF (%s)", reason);
	}

	void WalkmanController::OnMatchEvent(const MatchEvent& ev, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		const auto phase = static_cast<MatchPhase>(mMatchPhase.load(std::memory_order_acquire));

		switch (ev.kind)
		{
		case MatchEventKind::AshtrayMazeStart:
			if (mAnim) mAnim->CancelImmediate();
			if (mAudio) mAudio->Stop();
			mMatchActiveAudio = false;
			mInsideMatchMode = false;
			mIntroTriggered = false;
			mSawLoadingAfterNear = false;
			mCurrentGlobalIdx = static_cast<size_t>(-1);
			mInteractiveMenu.store(false, std::memory_order_release);
			mMatchPhase.store(static_cast<int>(MatchPhase::BlockedMaze), std::memory_order_release);
			mUiMode.store(static_cast<int>(WalkmanUiMode::PlayingMinimized), std::memory_order_release);
			mMazeBlockedUntilMs = nowMs + 6000ull;
			log::Info("Walkman BLOCKED: Ashtray Maze / Take Control detected -> native audio 100%% untouched!");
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
			if (!mInsideMatchMode && phase == MatchPhase::Idle)
			{
				mClosedWhileNear = false;
				BeginPutOnSequenceLocked(ev.kind == MatchEventKind::InteractJukebox ? MatchSource::Jukebox : MatchSource::Shum, nowMs);
			}
			break;

		case MatchEventKind::ArcadeTransitionStart:
		case MatchEventKind::ArcadeEnter:
			if (phase == MatchPhase::BlockedMaze || mClosedWhileNear || mSelectedQueue.empty()) return;
			mMatchSource = MatchSource::Shum;
			mInsideMatchMode = true;
			mMatchPhase.store(static_cast<int>(MatchPhase::ArmedWaitingIntro), std::memory_order_release);
			if (!mIntroTriggered)
			{
				mIntroTriggered = true;
				mIntroTriggerMs = nowMs;
				log::Info("SHUM intro started -> waiting %.1fs before playing ordered queue (%zu songs)",
					mCfg.arcadeIntroDelaySec, mSelectedQueue.size());
			}
			break;

		case MatchEventKind::ExpeditionStart:
			// Fires at Central Executive load — NEVER opens picker!
			break;

		case MatchEventKind::ArcadeDeath:
			if (phase != MatchPhase::Idle && phase != MatchPhase::BlockedMaze)
				BeginCloseAndTakeOffLocked("arcade_death", false);
			break;

		case MatchEventKind::MenuStart:
			if (phase != MatchPhase::Idle && phase != MatchPhase::BlockedMaze)
				BeginCloseAndTakeOffLocked("return_to_menu", false);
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

			if (phase == MatchPhase::BlockedMaze && nowMs >= mMazeBlockedUntilMs && yield.reason != YieldReason::AshtrayMazeOrProtected)
			{
				mUiMode.store(static_cast<int>(WalkmanUiMode::Off), std::memory_order_release);
				mMatchPhase.store(static_cast<int>(MatchPhase::Idle), std::memory_order_release);
				phase = MatchPhase::Idle;
			}

			// 1. Strict <5.0m proximity trigger + auto-close hysteresis (>=5.8m)
			if (phase != MatchPhase::BlockedMaze && !yield.hideHud)
			{
				const bool nearValid = (yield.nearSource != MatchSource::None);
				if (!nearValid && !mInsideMatchMode && !mIntroTriggered)
				{
					mClosedWhileNear = false;
					if (phase == MatchPhase::PuttingOnAnim || phase == MatchPhase::SelectQueue || phase == MatchPhase::ArmedWaitingIntro)
					{
						BeginCloseAndTakeOffLocked("walked_away", false);
						phase = MatchPhase::Idle;
					}
				}
				else if (nearValid && phase == MatchPhase::Idle && !mClosedWhileNear)
				{
					BeginPutOnSequenceLocked(yield.nearSource, nowMs);
					phase = MatchPhase::PuttingOnAnim;
				}
			}

			// 2. Finish PUT_ON animation -> open single-playlist Ordered Queue picker!
			if (phase == MatchPhase::PuttingOnAnim && !yield.hideHud)
			{
				const uint64_t elapsedMs = nowMs - mAnimStartMs;
				const uint64_t minLeadMs = static_cast<uint64_t>(std::max(0.25f, mCfg.animLeadDelaySec) * 1000.0f);
				const bool animStillRunning = mAnim ? mAnim->IsPlayingAnim() : false;
				// Wait for real clip end (capped at minLeadMs + 1.2s safety) OR animLeadDelaySec when click-only fallback!
				if ((!animStillRunning && elapsedMs >= minLeadMs) || (elapsedMs >= minLeadMs + 1200ull))
				{
					mMatchPhase.store(static_cast<int>(MatchPhase::SelectQueue), std::memory_order_release);
					mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
					phase = MatchPhase::SelectQueue;
					log::Info("Walkman PUT_ON finished -> Ordered Queue picker OPEN (%zu songs available)", mLib.tracks.size());
				}
			}

			// 3. Detect Jukebox Expedition loading screen when player has selected >= 1 song!
			if (!mSelectedQueue.empty() && !mClosedWhileNear && yield.inLoading &&
				(phase == MatchPhase::SelectQueue || phase == MatchPhase::ArmedWaitingIntro) &&
				mMatchSource == MatchSource::Jukebox)
			{
				mSawLoadingAfterNear = true;
				mInsideMatchMode = true;
				mIntroTriggered = true;
				mIntroTriggerMs = nowMs;
				mMatchPhase.store(static_cast<int>(MatchPhase::ArmedWaitingIntro), std::memory_order_release);
				phase = MatchPhase::ArmedWaitingIntro;
			}

			// 4. Launch selected queue song #1 once SHUM intro ends (or Jukebox Expedition finishes loading)!
			if (phase == MatchPhase::ArmedWaitingIntro &&
				!mSelectedQueue.empty() &&
				mIntroTriggered &&
				!yield.hideHud &&
				!yield.inLoading &&
				yield.reason != YieldReason::AshtrayMazeOrProtected)
			{
				const bool isJuke = (mMatchSource == MatchSource::Jukebox);
				const uint64_t waitMs = isJuke ? 600ull : static_cast<uint64_t>(std::max(0.5f, mCfg.arcadeIntroDelaySec) * 1000.0f);
				if ((!isJuke || mSawLoadingAfterNear) && (nowMs - mIntroTriggerMs >= waitMs))
				{
					StartQueuePosLocked(0, mCfg.fadeInSec, nowMs);
					phase = MatchPhase::PlayingInMatch;
				}
			}

			// 5. Visibility & RECT-scoped interactivity
			const bool interactiveNow = !yield.hideHud && yield.inGameMenuOrPause &&
				(phase == MatchPhase::SelectQueue || phase == MatchPhase::ArmedWaitingIntro || phase == MatchPhase::PlayingInMatch);
			mInteractiveMenu.store(interactiveNow, std::memory_order_release);

			if (!yield.hideHud)
			{
				if (phase == MatchPhase::SelectQueue)
					mUiMode.store(static_cast<int>(WalkmanUiMode::PickerOpen), std::memory_order_release);
				else if (phase == MatchPhase::ArmedWaitingIntro || phase == MatchPhase::PlayingInMatch)
					mUiMode.store(static_cast<int>(yield.inGameMenuOrPause ? WalkmanUiMode::PickerOpen : WalkmanUiMode::PlayingMinimized), std::memory_order_release);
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

	void WalkmanController::ToggleQueueTrack(size_t globalIdx, uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return;
		auto it = std::find(mSelectedQueue.begin(), mSelectedQueue.end(), globalIdx);
		if (it == mSelectedQueue.end())
		{
			mSelectedQueue.push_back(globalIdx);
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(true);
			log::Info("Queue ADD #%zu (idx=%zu, ordered)", mSelectedQueue.size(), globalIdx);
		}
		else
		{
			const size_t removedPos = static_cast<size_t>(it - mSelectedQueue.begin());
			mSelectedQueue.erase(it);
			if (removedPos < mQueueCursor && mQueueCursor > 0) --mQueueCursor;
			if (mQueueCursor >= mSelectedQueue.size()) mQueueCursor = 0;
			if (mAudio && mCfg.clickSfx) mAudio->PlayClickSfx(false);
			log::Info("Queue REMOVE pos=%zu (remaining=%zu)", removedPos + 1, mSelectedQueue.size());
		}
	}

	void WalkmanController::PlayTrackImmediate(size_t globalIdx, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (globalIdx >= mLib.tracks.size()) return;
		auto it = std::find(mSelectedQueue.begin(), mSelectedQueue.end(), globalIdx);
		size_t cursor = 0;
		if (it == mSelectedQueue.end())
		{
			mSelectedQueue.push_back(globalIdx);
			cursor = mSelectedQueue.size() - 1;
		}
		else cursor = static_cast<size_t>(it - mSelectedQueue.begin());
		StartQueuePosLocked(cursor, 0.35f, nowMs);
	}

	void WalkmanController::ClearQueue(uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		mSelectedQueue.clear();
		mQueueCursor = 0;
		if (mMatchActiveAudio && mAudio) mAudio->FadeOutAndStop(0.5f);
		mMatchActiveAudio = false;
		mCurrentGlobalIdx = static_cast<size_t>(-1);
		log::Info("Queue CLEARED");
	}

	void WalkmanController::OnStopAndClose()
	{
		std::lock_guard<std::mutex> lk(mMutex);
		BeginCloseAndTakeOffLocked("user_X_close", true);
	}

	void WalkmanController::TogglePlayPause(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (!mAudio) return;
		if (!mAudio->GetSnapshot().hasTrack && !mSelectedQueue.empty())
			StartQueuePosLocked(mQueueCursor % mSelectedQueue.size(), 0.4f, nowMs);
		else
			mAudio->ToggleUserPaused();
	}

	void WalkmanController::NextTrack(bool autoAdvance, uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mSelectedQueue.empty() || !mAudio) return;
		if (autoAdvance && mCfg.repeat == RepeatMode::Off && mQueueCursor + 1 >= mSelectedQueue.size())
		{
			mAudio->FadeOutAndStop(mCfg.fadeOutSec);
			mMatchActiveAudio = false;
			log::Info("Ordered queue finished (RepeatMode=Off) -> stopped cleanly.");
			return;
		}
		const size_t next = (mQueueCursor + 1) % mSelectedQueue.size();
		StartQueuePosLocked(next, 0.25f, nowMs);
	}

	void WalkmanController::PrevTrack(uint64_t nowMs)
	{
		std::lock_guard<std::mutex> lk(mMutex);
		if (mSelectedQueue.empty() || !mAudio) return;
		const size_t prev = (mQueueCursor + mSelectedQueue.size() - 1) % mSelectedQueue.size();
		StartQueuePosLocked(prev, 0.25f, nowMs);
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
		log::Info("Mix preset -> %d%% (cap=%.2f)", mCfg.volume, mCfg.maxOutputGain);
	}

	void WalkmanController::ToggleRepeat(uint64_t nowMs)
	{
		(void)nowMs;
		std::lock_guard<std::mutex> lk(mMutex);
		mCfg.repeat = (mCfg.repeat == RepeatMode::All) ? RepeatMode::Off : RepeatMode::All;
		mConfigDirty = true;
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
		s.config = mCfg;
		s.tracks = mTracksPtr;
		s.selectedQueue = mSelectedQueue;
		s.queueCursor = mQueueCursor;
		s.currentGlobalIdx = mCurrentGlobalIdx;
		s.yieldedFull = mYieldedFull;
		s.hiddenByMenu = mHiddenByMenu;
		s.nearDistMeters = mNearDistMeters;
		s.yieldReason = mYieldReason;
		if (mAudio) s.playback = mAudio->GetSnapshot();
		s.hasTrack = s.playback.hasTrack;
		s.isPlaying = (s.matchPhase == MatchPhase::PlayingInMatch) && s.playback.isPlaying && !mYieldedFull;
		s.pausedByUser = s.playback.pausedByUser;
		return s;
	}
}
