#include "wwise_bridge.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace cw
{
	namespace
	{
		using MuteBgMusicFn = void(*)(bool);
		using PostEventAnsiFn = uint32_t(*)(const char*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventWideFn = uint32_t(*)(const wchar_t*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using DlgGetInstFn = void*(*)();
		using DlgIsActiveFn = bool(*)(void*, uint32_t);
		using DlgPlayFn = uint32_t(*)(void*, uint32_t, uint64_t, void*, int);

		MuteBgMusicFn gMuteBgMusic = nullptr;
		PostEventAnsiFn gOrigPostEventA = nullptr;
		PostEventWideFn gOrigPostEventW = nullptr;
		DlgGetInstFn gDlgGetInst = nullptr;
		DlgIsActiveFn gDlgIsActive = nullptr;
		DlgPlayFn gOrigDlgPlay = nullptr;

		std::mutex gTrackMutex;
		WwiseYieldTracker gTracker;
		std::atomic<uint32_t> gLastDialogueLineId{ 0 };
		std::atomic<uint64_t> gLastDialogueStartMs{ 0 };
		std::atomic<bool> gHooksInstalled{ false };
		std::atomic<bool> gLoggedFirstEvent{ false };
		std::atomic<bool> gLoggedFirstDlg{ false };

		uint64_t NowMs() { return GetTickCount64(); }

		uint32_t HookPostEventA(const char* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			if (name && *name)
			{
				if (!gLoggedFirstEvent.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first PostEventA='%s' (class=%d)", name, static_cast<int>(ClassifyWwiseEvent(name)));
				const WwiseEventClass cls = ClassifyWwiseEvent(name);
				if (cls != WwiseEventClass::OtherSfx)
				{
					std::lock_guard<std::mutex> lk(gTrackMutex);
					gTracker.OnEvent(name, NowMs());
				}
			}
			return gOrigPostEventA(name, goId, flags, cb, cookie, cExt, ext, playingId);
		}

		uint32_t HookPostEventW(const wchar_t* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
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
					gTracker.OnEvent(ascii, NowMs());
				}
			}
			return gOrigPostEventW(name, goId, flags, cb, cookie, cExt, ext, playingId);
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

		gMuteBgMusic = reinterpret_cast<MuteBgMusicFn>(
			GetProcAddress(hSnd, "?MuteBackgroundMusic@SoundEngine@AK@@YAX_N@Z"));
		void* postA = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEBD_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postW = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEB_W_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		gDlgGetInst = reinterpret_cast<DlgGetInstFn>(
			GetProcAddress(hSnd, "?getInstance@DialogueManager@snd@@SAPEAV12@XZ"));
		gDlgIsActive = reinterpret_cast<DlgIsActiveFn>(
			GetProcAddress(hSnd, "?isDialogueLineActive@DialogueManager@snd@@QEAA_NI@Z"));
		void* dlgPlay = reinterpret_cast<void*>(
			GetProcAddress(hSnd, "?playDialogueLine@DialogueManager@snd@@QEAAII_KPEAVExternalSourceResource@2@H@Z"));

		bool anyHook = false;
		if (postA && MH_CreateHook(postA, reinterpret_cast<void*>(&HookPostEventA), reinterpret_cast<void**>(&gOrigPostEventA)) == MH_OK)
		{
			MH_EnableHook(postA);
			anyHook = true;
		}
		if (postW && MH_CreateHook(postW, reinterpret_cast<void*>(&HookPostEventW), reinterpret_cast<void**>(&gOrigPostEventW)) == MH_OK)
		{
			MH_EnableHook(postW);
			anyHook = true;
		}
		if (dlgPlay && MH_CreateHook(dlgPlay, reinterpret_cast<void*>(&HookDlgPlay), reinterpret_cast<void**>(&gOrigDlgPlay)) == MH_OK)
		{
			MH_EnableHook(dlgPlay);
			anyHook = true;
		}
		gHooksInstalled.store(anyHook, std::memory_order_release);
		mReady = (gMuteBgMusic != nullptr || anyHook);

		log::Info("WwiseBridge attached to %ls (MuteBg=%p PostA=%p PostW=%p DlgInst=%p DlgActive=%p DlgPlay=%p)",
			sndName, reinterpret_cast<void*>(gMuteBgMusic), postA, postW,
			reinterpret_cast<void*>(gDlgGetInst), reinterpret_cast<void*>(gDlgIsActive), dlgPlay);
		return mReady;
	}

	void WwiseBridge::Shutdown(bool processTerminating)
	{
		if (mMutedState && gMuteBgMusic && !processTerminating)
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

	bool WwiseBridge::IsDialogueActive() const
	{
		const uint32_t lineId = gLastDialogueLineId.load(std::memory_order_acquire);
		if (lineId == 0) return false;
		if (gDlgGetInst && gDlgIsActive)
		{
			void* inst = gDlgGetInst();
			if (inst) return gDlgIsActive(inst, lineId);
		}
		// Fallback decay if isDialogueLineActive unavailable
		return (NowMs() - gLastDialogueStartMs.load(std::memory_order_acquire)) < 4500ull;
	}

	YieldStatus WwiseBridge::PollYield(bool gamePaused)
	{
		const uint64_t now = NowMs();
		const bool dlg = IsDialogueActive();
		std::lock_guard<std::mutex> lk(gTrackMutex);
		gTracker.SetDialogueActive(dlg, now);
		return gTracker.Evaluate(now, gamePaused);
	}
}
