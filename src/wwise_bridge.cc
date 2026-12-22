#include "wwise_bridge.hh"
#include "wwise_events_table.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace cw
{
	namespace
	{
		using MuteBgMusicFn = void(*)(bool);
		using GetWwiseIdFn = uint32_t(*)(const char*);
		using PostEventIdFn = uint32_t(*)(uint32_t, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventAnsiFn = uint32_t(*)(const char*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventWideFn = uint32_t(*)(const wchar_t*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using UpdateMusicTrackFn = void(*)(void*, const char*, uint64_t);

		// input_rmdwin10_f.dll / input_rmdwin7_f.dll in-game state queries
		using InputGetInstFn = void*(*)();
		using InputBoolFn = bool(*)(void*);

		// coregame::InteractionComponentState hooks (verified exports in coregame_rmdwin10_f.dll)
		using InteractionFn = void(*)(void*);
		using GetDisplayTextFn = const void*(*)(const void*);

		MuteBgMusicFn gMuteBgMusic = nullptr;
		GetWwiseIdFn gGetWwiseId = nullptr;
		PostEventIdFn gOrigPostEventId = nullptr;
		PostEventAnsiFn gOrigPostEventA = nullptr;
		PostEventWideFn gOrigPostEventW = nullptr;
		UpdateMusicTrackFn gOrigUpdateMusicTrack = nullptr;

		InputGetInstFn gInputGetInst = nullptr;
		InputBoolFn gInputIsMenuOn = nullptr;
		InputBoolFn gInputIsLoadingOn = nullptr;
		InputBoolFn gInputIsGameOn = nullptr;

		InteractionFn gOrigInteractStart = nullptr;
		InteractionFn gOrigInteractComplete = nullptr;
		GetDisplayTextFn gGetDisplayText = nullptr;

		std::mutex gTrackMutex;
		WwiseYieldTracker gTracker;
		std::unordered_map<uint32_t, const char*> gIdToName;
		std::vector<MatchEvent> gPendingEvents;
		std::set<std::string> gLoggedUniqueEvents;
		std::set<std::string> gLoggedInteractTargets;
		std::atomic<bool> gLoggedFirstEventId{ false };

		uint64_t NowMs() { return GetTickCount64(); }

		bool IsReadableRange(const void* ptr, size_t len)
		{
			if (!ptr || len == 0) return false;
			MEMORY_BASIC_INFORMATION mbi{};
			if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
			if (mbi.State != MEM_COMMIT) return false;
			if ((mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) == 0)
				return false;
			if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
			const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
			const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
			return addr + len <= end;
		}

		// Verified Northlight r::String layout (from rl_rmdwin10_f.dll compare/hash):
		//   offset +0x08 -> const char* data
		//   offset +0x18 -> uint32_t length
		std::string ReadRemedyStringSafe(const void* rStr)
		{
			if (!IsReadableRange(rStr, 0x20)) return {};
			const auto* bytes = static_cast<const uint8_t*>(rStr);
			const char* pData = nullptr;
			uint32_t len = 0;
			std::memcpy(&pData, bytes + 0x08, sizeof(pData));
			std::memcpy(&len, bytes + 0x18, sizeof(len));
			if (!pData || len == 0 || len > 128) return {};
			if (!IsReadableRange(pData, len)) return {};
			std::string out;
			out.reserve(len);
			for (uint32_t i = 0; i < len; ++i)
			{
				const unsigned char ch = static_cast<unsigned char>(pData[i]);
				if (ch == 0) break;
				if (ch < 0x20 && ch != '\t') return {};
				out.push_back(static_cast<char>(ch));
			}
			return out;
		}

		void QueueMatchEventLocked(MatchEventKind kind, uint64_t nowMs)
		{
			if (kind == MatchEventKind::None) return;
			if (gPendingEvents.size() < 64)
				gPendingEvents.push_back({ kind, nowMs });
		}

		void ProcessEvent(const char* src, const char* name)
		{
			if (!name || !*name) return;
			const WwiseEventClass cls = ClassifyWwiseEvent(name);
			const MatchEventKind mk = ClassifyMatchEvent(name);
			if (cls == WwiseEventClass::OtherSfx && mk == MatchEventKind::None) return;
			const uint64_t now = NowMs();
			std::lock_guard<std::mutex> lk(gTrackMutex);
			if (gLoggedUniqueEvents.size() < 40)
			{
				std::string key = std::string(src) + ":" + name;
				if (gLoggedUniqueEvents.insert(key).second)
					log::Info("MatchEvent [%s] '%s' (cls=%d mk=%d)", src, name, static_cast<int>(cls), static_cast<int>(mk));
			}
			gTracker.OnEvent(name, now);
			QueueMatchEventLocked(mk, now);
		}

		void HandleInteraction(const char* phase, void* self)
		{
			if (!self || !gGetDisplayText) return;
			const void* rStr = gGetDisplayText(self);
			const std::string text = ReadRemedyStringSafe(rStr);
			if (text.empty()) return;

			const MatchSource src = ClassifyInteractTarget(text.c_str());
			const uint64_t now = NowMs();
			std::lock_guard<std::mutex> lk(gTrackMutex);
			if (gLoggedInteractTargets.size() < 20)
			{
				std::string key = std::string(phase) + ":" + text;
				if (gLoggedInteractTargets.insert(key).second)
					log::Info("Interact [%s] '%s' -> matchSource=%d", phase, text.c_str(), static_cast<int>(src));
			}
			if (src == MatchSource::Shum)
				QueueMatchEventLocked(MatchEventKind::InteractShum, now);
			else if (src == MatchSource::Jukebox)
				QueueMatchEventLocked(MatchEventKind::InteractJukebox, now);
		}

		void HookInteractionStart(void* self)
		{
			HandleInteraction("start", self);
			gOrigInteractStart(self);
		}

		void HookInteractionComplete(void* self)
		{
			HandleInteraction("complete", self);
			gOrigInteractComplete(self);
		}

		uint32_t HookPostEventId(uint32_t eventId, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventId(eventId, goId, flags, cb, cookie, cExt, ext, playingId);
			if (!gLoggedFirstEventId.exchange(true, std::memory_order_relaxed))
				log::Info("WwiseBridge v0.5.0 live proof: first PostEventID=0x%08X", eventId);
			auto it = gIdToName.find(eventId);
			if (it != gIdToName.end())
				ProcessEvent("PostID", it->second);
			return ret;
		}

		uint32_t HookPostEventA(const char* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventA(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name) ProcessEvent("PostA", name);
			return ret;
		}

		uint32_t HookPostEventW(const wchar_t* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventW(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name)
			{
				char ascii[160]{};
				size_t i = 0;
				for (; name[i] && i + 1 < sizeof(ascii); ++i)
					ascii[i] = (name[i] < 128) ? static_cast<char>(name[i]) : '_';
				ProcessEvent("PostW", ascii);
			}
			return ret;
		}

		void HookUpdateMusicTracking(void* self, const char* name, uint64_t objId)
		{
			if (name && *name) ProcessEvent("MusTrk", name);
			gOrigUpdateMusicTrack(self, name, objId);
		}
	}

	bool WwiseBridge::Init(bool isDx11)
	{
		const wchar_t* sndName = isDx11 ? L"snd_rmdwin7_f.dll" : L"snd_rmdwin10_f.dll";
		const wchar_t* inputName = isDx11 ? L"input_rmdwin7_f.dll" : L"input_rmdwin10_f.dll";
		const wchar_t* coreName = isDx11 ? L"coregame_rmdwin7_f.dll" : L"coregame_rmdwin10_f.dll";
		HMODULE hSnd = nullptr;
		for (int i = 0; i < 80; ++i)
		{
			hSnd = GetModuleHandleW(sndName);
			if (hSnd) break;
			Sleep(250);
		}
		if (!hSnd)
		{
			log::Warn("WwiseBridge: %ls not loaded; running without game-event integration.", sndName);
			return false;
		}

		HMODULE hInput = GetModuleHandleW(inputName);
		if (hInput)
		{
			gInputGetInst = reinterpret_cast<InputGetInstFn>(GetProcAddress(hInput, "?getInstance@InputManager@input@@SAPEAV12@XZ"));
			gInputIsMenuOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isMenuOn@InputManager@input@@QEAA_NXZ"));
			gInputIsLoadingOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isLoadingOn@InputManager@input@@QEAA_NXZ"));
			gInputIsGameOn = reinterpret_cast<InputBoolFn>(GetProcAddress(hInput, "?isGameOn@InputManager@input@@QEAA_NXZ"));
		}

		HMODULE hCore = GetModuleHandleW(coreName);
		void* fnInteractStart = nullptr;
		void* fnInteractComplete = nullptr;
		if (hCore)
		{
			gGetDisplayText = reinterpret_cast<GetDisplayTextFn>(GetProcAddress(hCore, "?getDisplayText@InteractionComponentState@coregame@@QEBAAEBVString@r@@XZ"));
			fnInteractStart = reinterpret_cast<void*>(GetProcAddress(hCore, "?onInteractionStart@InteractionComponentState@coregame@@AEAAXXZ"));
			fnInteractComplete = reinterpret_cast<void*>(GetProcAddress(hCore, "?onInteractionComplete@InteractionComponentState@coregame@@AEAAXXZ"));
		}

		gMuteBgMusic = reinterpret_cast<MuteBgMusicFn>(GetProcAddress(hSnd, "?MuteBackgroundMusic@SoundEngine@AK@@YAX_N@Z"));
		gGetWwiseId = reinterpret_cast<GetWwiseIdFn>(GetProcAddress(hSnd, "?getWwiseIDFromString@snd@@YAIPEBD@Z"));
		void* postId = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKK_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postA = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEBD_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postW = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEB_W_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* updMus = reinterpret_cast<void*>(GetProcAddress(hSnd, "?updateMusicTracking@SoundManager@snd@@AEAAXPEBD_K@Z"));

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
			addAll(wwise_tbl::kProtectedMazeEvents, sizeof(wwise_tbl::kProtectedMazeEvents) / sizeof(wwise_tbl::kProtectedMazeEvents[0]));
			addAll(wwise_tbl::kMenuEvents, sizeof(wwise_tbl::kMenuEvents) / sizeof(wwise_tbl::kMenuEvents[0]));
			addAll(wwise_tbl::kMatchEvents, sizeof(wwise_tbl::kMatchEvents) / sizeof(wwise_tbl::kMatchEvents[0]));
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

		bool interactHooked = false;
		if (fnInteractStart && gGetDisplayText && MH_CreateHook(fnInteractStart, reinterpret_cast<void*>(&HookInteractionStart), reinterpret_cast<void**>(&gOrigInteractStart)) == MH_OK)
		{ MH_EnableHook(fnInteractStart); interactHooked = true; }
		if (fnInteractComplete && gGetDisplayText && MH_CreateHook(fnInteractComplete, reinterpret_cast<void*>(&HookInteractionComplete), reinterpret_cast<void**>(&gOrigInteractComplete)) == MH_OK)
		{ MH_EnableHook(fnInteractComplete); interactHooked = true; }

		mReady = (gMuteBgMusic != nullptr || anyHook);
		log::Info("WwiseBridge v0.5.0 attached (PostID[%zu]=%d InteractF=%d InputState=%d MazeDoubleLock=1 EeriePause=REMOVED Spatial3D=REMOVED)",
			gIdToName.size(), gOrigPostEventId ? 1 : 0, interactHooked ? 1 : 0,
			(gInputGetInst && gInputIsMenuOn && gInputIsLoadingOn && gInputIsGameOn) ? 1 : 0);
		return mReady;
	}

	void WwiseBridge::Shutdown(bool processTerminating)
	{
		if (processTerminating) return;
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

	void WwiseBridge::DrainMatchEvents(std::vector<MatchEvent>& out)
	{
		out.clear();
		std::lock_guard<std::mutex> lk(gTrackMutex);
		if (!gPendingEvents.empty())
		{
			out.swap(gPendingEvents);
		}
	}

	YieldStatus WwiseBridge::PollYield(bool windowMinimized)
	{
		const uint64_t now = NowMs();
		bool inMenu = false;
		bool inLoading = false;
		if (gInputGetInst)
		{
			void* inst = gInputGetInst();
			if (inst)
			{
				const bool menuOn = gInputIsMenuOn && gInputIsMenuOn(inst);
				const bool loadOn = gInputIsLoadingOn && gInputIsLoadingOn(inst);
				const bool gameOn = gInputIsGameOn ? gInputIsGameOn(inst) : true;
				inLoading = loadOn;
				inMenu = (menuOn || !gameOn);
			}
		}
		std::lock_guard<std::mutex> lk(gTrackMutex);
		return gTracker.Evaluate(now, windowMinimized, inMenu, inLoading);
	}
}
