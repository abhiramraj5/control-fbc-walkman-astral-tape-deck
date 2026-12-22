#include "wwise_bridge.hh"
#include "wwise_events_table.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>

namespace cw
{
	namespace
	{
		using MuteBgMusicFn = void(*)(bool);
		using ExecActionOnPlayingIdFn = void(*)(int, uint32_t, int32_t, int);
		using GetWwiseIdFn = uint32_t(*)(const char*);
		using PostEventIdFn = uint32_t(*)(uint32_t, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventAnsiFn = uint32_t(*)(const char*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventWideFn = uint32_t(*)(const wchar_t*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using UpdateMusicTrackFn = void(*)(void*, const char*, uint64_t);
		using SoundMgrPostAnsiFn = uint32_t(*)(void*, const char*, int);
		using DlgGetInstFn = void*(*)();
		using DlgIsActiveFn = bool(*)(void*, uint32_t);
		using DlgPlayFn = uint32_t(*)(void*, uint32_t, uint64_t, void*, int);

		// input_rmdwin10_f.dll / input_rmdwin7_f.dll exact in-game state queries
		using InputGetInstFn = void*(*)();
		using InputBoolFn = bool(*)(void*);

		MuteBgMusicFn gMuteBgMusic = nullptr;
		ExecActionOnPlayingIdFn gExecActionOnPid = nullptr;
		GetWwiseIdFn gGetWwiseId = nullptr;
		PostEventIdFn gOrigPostEventId = nullptr;
		PostEventAnsiFn gOrigPostEventA = nullptr;
		PostEventWideFn gOrigPostEventW = nullptr;
		UpdateMusicTrackFn gOrigUpdateMusicTrack = nullptr;
		SoundMgrPostAnsiFn gOrigSoundMgrPostA = nullptr;
		DlgGetInstFn gDlgGetInst = nullptr;
		DlgIsActiveFn gDlgIsActive = nullptr;
		DlgPlayFn gOrigDlgPlay = nullptr;

		InputGetInstFn gInputGetInst = nullptr;
		InputBoolFn gInputIsMenuOn = nullptr;
		InputBoolFn gInputIsLoadingOn = nullptr;
		InputBoolFn gInputIsConvOn = nullptr;
		InputBoolFn gInputIsGameOn = nullptr;

		std::mutex gTrackMutex;
		WwiseYieldTracker gTracker;
		std::unordered_map<uint32_t, const char*> gIdToName;
		std::set<std::string> gLoggedUniqueEvents;
		uint32_t gEeriePids[128]{};
		size_t gEeriePidCount = 0;
		bool gEeriePausedNow = false;

		std::atomic<uint32_t> gLastDialogueLineId{ 0 };
		std::atomic<uint64_t> gLastDialogueStartMs{ 0 };
		std::atomic<bool> gHooksInstalled{ false };
		std::atomic<bool> gLoggedFirstEvent{ false };
		std::atomic<bool> gLoggedFirstEventId{ false };
		std::atomic<bool> gLoggedFirstDlg{ false };
		std::atomic<bool> gLoggedFirstMusicTrack{ false };

		uint64_t NowMs() { return GetTickCount64(); }

		// Wwise AkActionOnEventType: Stop=0, Pause=1, Resume=2, Break=3, ReleaseEnvelope=4.
		constexpr int kAkActionPause = 1;
		constexpr int kAkActionResume = 2;
		constexpr int kAkCurveLinear = 4; // AkCurveInterpolation_Linear=4 in Wwise 2017+; 250 ms smooth fade.

		bool ShouldLogDiagnosticEvent(const char* name)
		{
			if (!name || !*name) return false;
			std::string low;
			low.reserve(std::strlen(name));
			for (const char* p = name; *p && low.size() < 96; ++p)
				low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
			return (low.find("mus_") != std::string::npos ||
			        low.find("maze") != std::string::npos ||
			        low.find("arcade") != std::string::npos ||
			        low.find("shum") != std::string::npos ||
			        low.find("takecontrol") != std::string::npos ||
			        low.find("jallu") != std::string::npos ||
			        low.find("diegetic") != std::string::npos ||
			        low.find("radio") != std::string::npos ||
			        low.find("projector") != std::string::npos ||
			        low.find("hiss_presence") != std::string::npos ||
			        low.find("drone") != std::string::npos ||
			        low.find("chanting") != std::string::npos ||
			        low.find("scream") != std::string::npos ||
			        low.find("trench_presence") != std::string::npos);
		}

		void LogUniqueEventLocked(const char* src, const char* name, WwiseEventClass cls)
		{
			if (gLoggedUniqueEvents.size() >= 80 || !ShouldLogDiagnosticEvent(name)) return;
			std::string key = std::string(src) + ":" + name;
			if (gLoggedUniqueEvents.insert(key).second)
				log::Info("WwiseEvent [%s] '%s' (class=%d)", src, name, static_cast<int>(cls));
		}

		void TrackEeriePlayingIdLocked(uint32_t pid, WwiseEventClass cls)
		{
			if (pid == 0) return;
			if (cls == WwiseEventClass::EerieAmbientStart)
			{
				for (size_t i = 0; i < gEeriePidCount; ++i)
					if (gEeriePids[i] == pid) return;
				if (gEeriePidCount < 128) gEeriePids[gEeriePidCount++] = pid;
				else gEeriePids[pid & 127u] = pid;
				if (gEeriePausedNow && gExecActionOnPid)
					gExecActionOnPid(kAkActionPause, pid, 250, kAkCurveLinear);
			}
			else if (cls == WwiseEventClass::EerieAmbientStop)
			{
				for (size_t i = 0; i < gEeriePidCount; )
				{
					if (gEeriePids[i] == pid) gEeriePids[i] = gEeriePids[--gEeriePidCount];
					else ++i;
				}
			}
		}

		uint32_t HookPostEventId(uint32_t eventId, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventId(eventId, goId, flags, cb, cookie, cExt, ext, playingId);
			if (!gLoggedFirstEventId.exchange(true, std::memory_order_relaxed))
				log::Info("WwiseBridge live proof: first PostEventID=0x%08X", eventId);
			auto it = gIdToName.find(eventId);
			if (it != gIdToName.end())
			{
				const char* name = it->second;
				const WwiseEventClass cls = ClassifyWwiseEvent(name);
				if (cls != WwiseEventClass::OtherSfx)
				{
					std::lock_guard<std::mutex> lk(gTrackMutex);
					LogUniqueEventLocked("PostID", name, cls);
					gTracker.OnEvent(name, NowMs());
					if (cls == WwiseEventClass::EerieAmbientStart || cls == WwiseEventClass::EerieAmbientStop)
						TrackEeriePlayingIdLocked(ret, cls);
				}
			}
			return ret;
		}

		uint32_t HookPostEventA(const char* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventA(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name)
			{
				const WwiseEventClass cls = ClassifyWwiseEvent(name);
				if (!gLoggedFirstEvent.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first PostEventA='%s' (class=%d)", name, static_cast<int>(cls));
				if (cls != WwiseEventClass::OtherSfx || ShouldLogDiagnosticEvent(name))
				{
					std::lock_guard<std::mutex> lk(gTrackMutex);
					LogUniqueEventLocked("PostA", name, cls);
					if (cls != WwiseEventClass::OtherSfx)
						gTracker.OnEvent(name, NowMs());
					if (cls == WwiseEventClass::EerieAmbientStart || cls == WwiseEventClass::EerieAmbientStop)
						TrackEeriePlayingIdLocked(ret, cls);
				}
			}
			return ret;
		}

		uint32_t HookPostEventW(const wchar_t* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventW(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name)
			{
				if (!gLoggedFirstEvent.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first PostEventW captured");
				const WwiseEventClass cls = ClassifyWwiseEventWide(name);
				if (cls != WwiseEventClass::OtherSfx)
				{
					char ascii[160]{};
					size_t i = 0;
					for (; name[i] && i + 1 < sizeof(ascii); ++i)
						ascii[i] = (name[i] < 128) ? static_cast<char>(name[i]) : '_';
					std::lock_guard<std::mutex> lk(gTrackMutex);
					LogUniqueEventLocked("PostW", ascii, cls);
					gTracker.OnEvent(ascii, NowMs());
					if (cls == WwiseEventClass::EerieAmbientStart || cls == WwiseEventClass::EerieAmbientStop)
						TrackEeriePlayingIdLocked(ret, cls);
				}
			}
			return ret;
		}

		void HookUpdateMusicTracking(void* self, const char* name, uint64_t objId)
		{
			if (name && *name)
			{
				const WwiseEventClass cls = ClassifyWwiseEvent(name);
				if (!gLoggedFirstMusicTrack.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first updateMusicTracking='%s' (class=%d)", name, static_cast<int>(cls));
				std::lock_guard<std::mutex> lk(gTrackMutex);
				LogUniqueEventLocked("MusTrk", name, cls);
				if (cls != WwiseEventClass::OtherSfx)
					gTracker.OnEvent(name, NowMs());
			}
			gOrigUpdateMusicTrack(self, name, objId);
		}

		uint32_t HookSoundMgrPostA(void* self, const char* name, int priority)
		{
			const uint32_t ret = gOrigSoundMgrPostA(self, name, priority);
			if (name && *name)
			{
				const WwiseEventClass cls = ClassifyWwiseEvent(name);
				if (cls != WwiseEventClass::OtherSfx || ShouldLogDiagnosticEvent(name))
				{
					std::lock_guard<std::mutex> lk(gTrackMutex);
					LogUniqueEventLocked("SndMgr", name, cls);
					if (cls != WwiseEventClass::OtherSfx)
						gTracker.OnEvent(name, NowMs());
					if (cls == WwiseEventClass::EerieAmbientStart || cls == WwiseEventClass::EerieAmbientStop)
						TrackEeriePlayingIdLocked(ret, cls);
				}
			}
			return ret;
		}

		uint32_t HookDlgPlay(void* self, uint32_t lineId, uint64_t goId, void* extSrc, int unk)
		{
			const uint32_t ret = gOrigDlgPlay(self, lineId, goId, extSrc, unk);
			if (!gLoggedFirstDlg.exchange(true, std::memory_order_relaxed))
				log::Info("WwiseBridge live proof: first DialogueManager::playDialogueLine id=%u", ret != 0 ? ret : lineId);
			const uint32_t trackedId = ret != 0 ? ret : lineId;
			gLastDialogueLineId.store(trackedId, std::memory_order_release);
			gLastDialogueStartMs.store(NowMs(), std::memory_order_release);
			return ret;
		}
	}

	bool WwiseBridge::Init(bool isDx11)
	{
		const wchar_t* sndName = isDx11 ? L"snd_rmdwin7_f.dll" : L"snd_rmdwin10_f.dll";
		const wchar_t* inputName = isDx11 ? L"input_rmdwin7_f.dll" : L"input_rmdwin10_f.dll";
		HMODULE hSnd = nullptr;
		for (int i = 0; i < 80; ++i)
		{
			hSnd = GetModuleHandleW(sndName);
			if (hSnd) break;
			Sleep(250);
		}
		if (!hSnd)
		{
			log::Warn("WwiseBridge: %ls not loaded; running standalone WASAPI player without game-music ducking.", sndName);
			return false;
		}

		HMODULE hInput = GetModuleHandleW(inputName);
		if (hInput)
		{
			gInputGetInst = reinterpret_cast<InputGetInstFn>(GetProcAddress(hInput, "?getInstance@InputManager@input@@SAPEAV12@XZ"));
			gInputIsMenuOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isMenuOn@InputManager@input@@QEAA_NXZ"));
			gInputIsLoadingOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isLoadingOn@InputManager@input@@QEAA_NXZ"));
			gInputIsConvOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isConversationOn@InputManager@input@@QEAA_NXZ"));
			gInputIsGameOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isGameOn@InputManager@input@@QEAA_NXZ"));
		}

		gMuteBgMusic = reinterpret_cast<MuteBgMusicFn>(
			GetProcAddress(hSnd, "?MuteBackgroundMusic@SoundEngine@AK@@YAX_N@Z"));
		gExecActionOnPid = reinterpret_cast<ExecActionOnPlayingIdFn>(
			GetProcAddress(hSnd, "?ExecuteActionOnPlayingID@SoundEngine@AK@@YAXW4AkActionOnEventType@12@KJW4AkCurveInterpolation@@@Z"));
		gGetWwiseId = reinterpret_cast<GetWwiseIdFn>(
			GetProcAddress(hSnd, "?getWwiseIDFromString@snd@@YAIPEBD@Z"));
		void* postId = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKK_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postA = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEBD_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postW = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEB_W_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* updMus = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?updateMusicTracking@SoundManager@snd@@AEAAXPEBD_K@Z"));
		void* smPost = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?postSoundEvent@SoundManager@snd@@QEAAIPEBDH@Z"));
		gDlgGetInst = reinterpret_cast<DlgGetInstFn>(
			GetProcAddress(hSnd, "?getInstance@DialogueManager@snd@@SAPEAV12@XZ"));
		gDlgIsActive = reinterpret_cast<DlgIsActiveFn>(
			GetProcAddress(hSnd, "?isDialogueLineActive@DialogueManager@snd@@QEAA_NI@Z"));
		void* dlgPlay = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?playDialogueLine@DialogueManager@snd@@QEAAII_KPEAVExternalSourceResource@2@H@Z"));

		// Build O(1) numeric Wwise ID lookup map using Remedy's exact snd::getWwiseIDFromString().
		gIdToName.clear();
		if (gGetWwiseId)
		{
			auto addAll = [](const char* const* arr, size_t n) {
				for (size_t i = 0; i < n; ++i)
				{
					const uint32_t id = gGetWwiseId(arr[i]);
					if (id != 0) gIdToName[id] = arr[i];
				}
			};
			addAll(wwise_tbl::kProtectedEvents, sizeof(wwise_tbl::kProtectedEvents) / sizeof(wwise_tbl::kProtectedEvents[0]));
			addAll(wwise_tbl::kDiegeticEvents, sizeof(wwise_tbl::kDiegeticEvents) / sizeof(wwise_tbl::kDiegeticEvents[0]));
			addAll(wwise_tbl::kEerieEvents, sizeof(wwise_tbl::kEerieEvents) / sizeof(wwise_tbl::kEerieEvents[0]));
		}

		bool anyHook = false;
		if (postId && !gIdToName.empty() && MH_CreateHook(postId, reinterpret_cast<void*>(&HookPostEventId), reinterpret_cast<void**>(&gOrigPostEventId)) == MH_OK)
		{ MH_EnableHook(postId); anyHook = true; }
		if (postA && MH_CreateHook(postA, reinterpret_cast<void*>(&HookPostEventA), reinterpret_cast<void**>(&gOrigPostEventA)) == MH_OK)
		{ MH_EnableHook(postA); anyHook = true; }
		if (postW && MH_CreateHook(postW, reinterpret_cast<void*>(&HookPostEventW), reinterpret_cast<void**>(&gOrigPostEventW)) == MH_OK)
		{ MH_EnableHook(postW); anyHook = true; }
		if (updMus && MH_CreateHook(updMus, reinterpret_cast<void*>(&HookUpdateMusicTracking), reinterpret_cast<void**>(&gOrigUpdateMusicTrack)) == MH_OK)
		{ MH_EnableHook(updMus); anyHook = true; }
		if (smPost && MH_CreateHook(smPost, reinterpret_cast<void*>(&HookSoundMgrPostA), reinterpret_cast<void**>(&gOrigSoundMgrPostA)) == MH_OK)
		{ MH_EnableHook(smPost); anyHook = true; }
		if (dlgPlay && MH_CreateHook(dlgPlay, reinterpret_cast<void*>(&HookDlgPlay), reinterpret_cast<void**>(&gOrigDlgPlay)) == MH_OK)
		{ MH_EnableHook(dlgPlay); anyHook = true; }

		gHooksInstalled.store(anyHook, std::memory_order_release);
		mReady = (gMuteBgMusic != nullptr || anyHook);

		log::Info("WwiseBridge v0.3.2 attached to %ls (MuteBg=%p ExecPid=%p PostID=%p[%zu ids] PostA=%p PostW=%p MusTrk=%p SndPost=%p DlgPlay=%p InputState=%d)",
			sndName, reinterpret_cast<void*>(gMuteBgMusic), reinterpret_cast<void*>(gExecActionOnPid),
			postId, gIdToName.size(), postA, postW, updMus, smPost, dlgPlay,
			(gInputGetInst && gInputIsMenuOn && gInputIsLoadingOn && gInputIsGameOn) ? 1 : 0);
		return mReady;
	}

	void WwiseBridge::Shutdown(bool processTerminating)
	{
		if (processTerminating) return;
		if (mEerieSuppressed) SetEerieAmbientSuppressed(false);
		if (mMutedState && gMuteBgMusic)
			gMuteBgMusic(false);
		mMutedState = false;
	}

	void WwiseBridge::SetGameMusicMuted(bool mute)
	{
		if (!gMuteBgMusic || mMutedState == mute) return;
		gMuteBgMusic(mute);
		mMutedState = mute;
		log::Info("Wwise MuteBackgroundMusic(%d)", mute ? 1 : 0);
	}

	void WwiseBridge::SetEerieAmbientSuppressed(bool suppress)
	{
		if (!gExecActionOnPid || mEerieSuppressed == suppress) return;
		std::lock_guard<std::mutex> lk(gTrackMutex);
		gEeriePausedNow = suppress;
		mEerieSuppressed = suppress;
		const int action = suppress ? kAkActionPause : kAkActionResume;
		for (size_t i = 0; i < gEeriePidCount; ++i)
		{
			if (gEeriePids[i] != 0)
				gExecActionOnPid(action, gEeriePids[i], 250, kAkCurveLinear);
		}
		if (gEeriePidCount > 0)
			log::Info("Eerie ambient %s (%zu active loops)", suppress ? "PAUSED" : "RESUMED", gEeriePidCount);
	}

	bool WwiseBridge::IsDialogueActive() const
	{
		const uint32_t lineId = gLastDialogueLineId.load(std::memory_order_acquire);
		if (lineId == 0) return false;
		if (gDlgGetInst && gDlgIsActive)
		{
			void* inst = gDlgGetInst();
			if (inst) return gDlgIsActive(inst, lineId);
		}
		return (NowMs() - gLastDialogueStartMs.load(std::memory_order_acquire)) < 4500ull;
	}

	YieldStatus WwiseBridge::PollYield(bool gamePaused)
	{
		const uint64_t now = NowMs();
		bool inMenuOrLoading = false;
		bool inConversation = false;
		if (gInputGetInst)
		{
			void* inst = gInputGetInst();
			if (inst)
			{
				const bool menuOn = gInputIsMenuOn && gInputIsMenuOn(inst);
				const bool loadOn = gInputIsLoadingOn && gInputIsLoadingOn(inst);
				const bool gameOn = gInputIsGameOn ? gInputIsGameOn(inst) : true;
				inMenuOrLoading = (menuOn || loadOn || !gameOn);
				inConversation = gInputIsConvOn && gInputIsConvOn(inst);
			}
		}
		const bool dlg = IsDialogueActive() || inConversation;
		std::lock_guard<std::mutex> lk(gTrackMutex);
		gTracker.SetDialogueActive(dlg, now);
		return gTracker.Evaluate(now, gamePaused, inMenuOrLoading);
	}
}
