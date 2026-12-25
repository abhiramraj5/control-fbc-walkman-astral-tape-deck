#include "wwise_bridge.hh"
#include "wwise_events_table.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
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
		// Exact Wwise SDK AkTypes.h layout (36 bytes): orientationFront (0x00), orientationTop (0x0C), position (0x18)
		struct AkVec3 { float x, y, z; };
		struct AkTransform { AkVec3 orientationFront; AkVec3 orientationTop; AkVec3 position; };
		constexpr int kAkSuccess = 1;

		using MuteBgMusicFn = void(*)(bool);
		using GetWwiseIdFn = uint32_t(*)(const char*);
		using PostEventIdFn = uint32_t(*)(uint32_t, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventAnsiFn = uint32_t(*)(const char*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using PostEventWideFn = uint32_t(*)(const wchar_t*, uint64_t, uint32_t, void*, void*, uint32_t, void*, uint32_t);
		using UpdateMusicTrackFn = void(*)(void*, const char*, uint64_t);

		// Wwise 3D spatial queries (STRICTLY for <5m SHUM 1/2 & Jukebox proximity only!)
		using QueryGetPosFn = int(*)(uint64_t, AkTransform*);
		using QueryGetListenersFn = int(*)(uint64_t, uint64_t*, uint32_t*);
		using QueryGetListenerPosFn = int(*)(uint64_t, AkTransform*);
		using SndGetActiveListenerFn = void*(*)();
		using SndListenerPlayerPosFn = const AkVec3*(*)(void*);

		// input_rmdwin10_f.dll / input_rmdwin7_f.dll in-game state queries
		using InputGetInstFn = void*(*)();
		using InputBoolFn = bool(*)(void*);

		// coregame::InteractionComponentState hooks (backup telemetry + localized key probe)
		using InteractionFn = void(*)(void*);
		using GetDisplayTextFn = const void*(*)(const void*);

		MuteBgMusicFn gMuteBgMusic = nullptr;
		GetWwiseIdFn gGetWwiseId = nullptr;
		PostEventIdFn gOrigPostEventId = nullptr;
		PostEventAnsiFn gOrigPostEventA = nullptr;
		PostEventWideFn gOrigPostEventW = nullptr;
		UpdateMusicTrackFn gOrigUpdateMusicTrack = nullptr;

		QueryGetPosFn gQGetPos = nullptr;
		QueryGetListenersFn gQGetListeners = nullptr;
		QueryGetListenerPosFn gQGetListenerPos = nullptr;
		SndGetActiveListenerFn gGetActiveListener = nullptr;
		SndListenerPlayerPosFn gGetListenerPlayerPos = nullptr;

		InputGetInstFn gInputGetInst = nullptr;
		InputBoolFn gInputIsMenuOn = nullptr;
		InputBoolFn gInputIsLoadingOn = nullptr;
		InputBoolFn gInputIsGameOn = nullptr;

		InteractionFn gOrigInteractStart = nullptr;
		InteractionFn gOrigInteractComplete = nullptr;
		GetDisplayTextFn gGetDisplayText = nullptr;

		struct EmitterAnchor
		{
			uint64_t goId = 0;
			MatchSource source = MatchSource::None;
			uint64_t lastSeenMs = 0;
			uint64_t lastLogMs = 0;
			bool loggedKind = false;
			std::string name;
		};

		std::mutex gTrackMutex;
		WwiseYieldTracker gTracker;
		std::unordered_map<uint32_t, const char*> gIdToName;
		std::vector<MatchEvent> gPendingEvents;
		std::set<std::string> gLoggedUniqueEvents;
		std::set<std::string> gLoggedInteractTargets;
		EmitterAnchor gAnchors[16]{};
		size_t gAnchorCount = 0;
		MatchSource gLatchedNear = MatchSource::None;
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

		void RegisterAnchorLocked(uint64_t goId, MatchSource src, const char* name, uint64_t nowMs)
		{
			if (src == MatchSource::None) return;
			if (goId == 0 || goId == ~0ULL)
			{
				log::Info("ProxAnchor '%s' is global 2D (goId=0x%llX); cannot compute 3D distance directly.", name, static_cast<unsigned long long>(goId));
				return;
			}
			for (size_t i = 0; i < gAnchorCount; ++i)
			{
				if (gAnchors[i].goId == goId && gAnchors[i].source == src)
				{
					gAnchors[i].lastSeenMs = nowMs;
					return;
				}
			}
			EmitterAnchor a{};
			a.goId = goId;
			a.source = src;
			a.lastSeenMs = nowMs;
			a.name = name ? name : "";
			if (gAnchorCount < 16) gAnchors[gAnchorCount++] = std::move(a);
			else gAnchors[nowMs & 15u] = std::move(a);
			log::Info("ProxAnchor registered: '%s' src=%d goId=0x%llX", name ? name : "", static_cast<int>(src), static_cast<unsigned long long>(goId));
		}

		void RemoveAnchorLocked(uint64_t goId, MatchSource src)
		{
			for (size_t i = 0; i < gAnchorCount; )
			{
				if (gAnchors[i].goId == goId && gAnchors[i].source == src)
					gAnchors[i] = gAnchors[--gAnchorCount];
				else ++i;
			}
		}

		// Returns exact closest distance in meters to SHUM 1, SHUM 2, or Jukebox emitters (hysteresis open/close).
		MatchSource EvaluateProximityLocked(uint64_t nowMs, float openMeters, float closeMeters, float& outMinDist)
		{
			outMinDist = -1.0f;
			if (!gQGetPos || gAnchorCount == 0) { gLatchedNear = MatchSource::None; return MatchSource::None; }

			float bestDist = 999999.0f;
			MatchSource bestSrc = MatchSource::None;

			for (size_t i = 0; i < gAnchorCount; ++i)
			{
				auto& a = gAnchors[i];
				AkTransform emTx{};
				if (gQGetPos(a.goId, &emTx) != kAkSuccess)
				{
					if (!a.loggedKind)
					{
						a.loggedKind = true;
						log::Info("ProxAnchor '%s' GetPosition failed (non-spatial or unloaded)", a.name.c_str());
					}
					continue;
				}
				AkVec3 lPos{};
				bool gotListener = false;
				if (gQGetListeners && gQGetListenerPos)
				{
					uint64_t lid = 0;
					uint32_t lcnt = 1;
					if (gQGetListeners(a.goId, &lid, &lcnt) == kAkSuccess && lcnt >= 1)
					{
						AkTransform lTx{};
						if (gQGetListenerPos(lid, &lTx) == kAkSuccess) { lPos = lTx.position; gotListener = true; }
					}
				}
				if (!gotListener && gGetActiveListener && gGetListenerPlayerPos)
				{
					void* al = gGetActiveListener();
					if (al)
					{
						const AkVec3* pp = gGetListenerPlayerPos(al);
						if (pp) { lPos = *pp; gotListener = true; }
					}
				}
				if (!gotListener) continue;

				const float dx = emTx.position.x - lPos.x;
				const float dy = emTx.position.y - lPos.y;
				const float dz = emTx.position.z - lPos.z;
				const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

				if (!a.loggedKind)
				{
					a.loggedKind = true;
					log::Info("ProxAnchor 3D READY '%s': dist=%.1fm em=(%.1f,%.1f,%.1f) player=(%.1f,%.1f,%.1f)",
						a.name.c_str(), dist,
						emTx.position.x, emTx.position.y, emTx.position.z,
						lPos.x, lPos.y, lPos.z);
				}
				else if (dist <= 12.0f && (a.lastLogMs == 0 || (nowMs - a.lastLogMs >= 3500ull)))
				{
					a.lastLogMs = nowMs;
					log::Info("Prox5m '%s': dist=%.2fm (open<=%.1fm close>=%.1fm)", a.name.c_str(), dist, openMeters, closeMeters);
				}

				if (dist < bestDist) { bestDist = dist; bestSrc = a.source; }
			}

			if (bestSrc == MatchSource::None) { gLatchedNear = MatchSource::None; return MatchSource::None; }
			outMinDist = bestDist;
			if (gLatchedNear == MatchSource::None)
			{
				if (bestDist <= openMeters) gLatchedNear = bestSrc;
			}
			else
			{
				if (bestDist >= closeMeters) gLatchedNear = MatchSource::None;
				else gLatchedNear = bestSrc;
			}
			return gLatchedNear;
		}

		void ProcessEvent(const char* src, const char* name, uint64_t goId)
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
					log::Info("MatchEvent [%s] '%s' goId=0x%llX (cls=%d mk=%d)", src, name, static_cast<unsigned long long>(goId), static_cast<int>(cls), static_cast<int>(mk));
			}
			if (cls == WwiseEventClass::ArcadeLoopStart)
				RegisterAnchorLocked(goId, MatchSource::Shum, name, now);
			else if (cls == WwiseEventClass::ArcadeLoopStop)
				RemoveAnchorLocked(goId, MatchSource::Shum);
			else if (cls == WwiseEventClass::ExpeditionStart)
				RegisterAnchorLocked(goId, MatchSource::Jukebox, name, now);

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
				log::Info("WwiseBridge v0.6.0 live proof: first PostEventID=0x%08X", eventId);
			auto it = gIdToName.find(eventId);
			if (it != gIdToName.end())
				ProcessEvent("PostID", it->second, goId);
			return ret;
		}

		uint32_t HookPostEventA(const char* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventA(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name) ProcessEvent("PostA", name, goId);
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
				ProcessEvent("PostW", ascii, goId);
			}
			return ret;
		}

		void HookUpdateMusicTracking(void* self, const char* name, uint64_t objId)
		{
			if (name && *name) ProcessEvent("MusTrk", name, objId);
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
		gQGetPos = reinterpret_cast<QueryGetPosFn>(GetProcAddress(hSnd, "?GetPosition@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEAVAkTransform@@@Z"));
		gQGetListeners = reinterpret_cast<QueryGetListenersFn>(GetProcAddress(hSnd, "?GetListeners@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KPEA_KAEAK@Z"));
		gQGetListenerPos = reinterpret_cast<QueryGetListenerPosFn>(GetProcAddress(hSnd, "?GetListenerPosition@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEAVAkTransform@@@Z"));
		gGetActiveListener = reinterpret_cast<SndGetActiveListenerFn>(GetProcAddress(hSnd, "?getActiveListener@Listener@snd@@SAPEAV12@XZ"));
		gGetListenerPlayerPos = reinterpret_cast<SndListenerPlayerPosFn>(GetProcAddress(hSnd, "?getPlayerPosition@Listener@snd@@QEBAAEBV?$Vector3Template@M@m@@XZ"));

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
		log::Info("WwiseBridge v0.6.0 attached (PostID[%zu]=%d Prox5m=%d InteractF=%d InputState=%d MazeDoubleLock=1)",
			gIdToName.size(), gOrigPostEventId ? 1 : 0, (gQGetPos != nullptr) ? 1 : 0, interactHooked ? 1 : 0,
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
		if (!gPendingEvents.empty()) out.swap(gPendingEvents);
	}

	YieldStatus WwiseBridge::PollYield(bool windowMinimized, float openMeters, float closeMeters)
	{
		const uint64_t now = NowMs();
		bool isGameOn = true;
		bool isMenuOn = false;
		bool isLoadingOn = false;
		if (gInputGetInst)
		{
			void* inst = gInputGetInst();
			if (inst)
			{
				isGameOn = gInputIsGameOn ? gInputIsGameOn(inst) : true;
				isMenuOn = gInputIsMenuOn && gInputIsMenuOn(inst);
				isLoadingOn = gInputIsLoadingOn && gInputIsLoadingOn(inst);
			}
		}
		std::lock_guard<std::mutex> lk(gTrackMutex);
		YieldStatus st = gTracker.Evaluate(now, windowMinimized, isGameOn, isMenuOn, isLoadingOn);
		if (!st.hideHud && st.reason != YieldReason::AshtrayMazeOrProtected)
		{
			float minDist = -1.0f;
			st.nearSource = EvaluateProximityLocked(now, openMeters, closeMeters, minDist);
			st.nearDistMeters = minDist;
		}
		return st;
	}
}
