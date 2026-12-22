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

namespace cw
{
	namespace
	{
		// Exact Wwise SDK AkTypes.h layout (36 bytes): orientationFront (0x00), orientationTop (0x0C), position (0x18)!
		struct AkVec3 { float x, y, z; };
		struct AkTransform { AkVec3 orientationFront; AkVec3 orientationTop; AkVec3 position; };
		constexpr int kAkSuccess = 1;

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
		using DlgGetFloatFn = float(*)(void*, uint32_t);
		using DlgPlayFn = uint32_t(*)(void*, uint32_t, uint64_t, void*, int);

		// Wwise 3D spatial query exports (true Jesse-distance + wall-occlusion auto-volume!)
		using QueryGetPosFn = int(*)(uint64_t, AkTransform*);
		using QueryGetListenersFn = int(*)(uint64_t, uint64_t*, uint32_t*);
		using QueryGetListenerPosFn = int(*)(uint64_t, AkTransform*);
		using QueryGetMaxRadFn = float(*)(uint64_t);
		using QueryGetObsOccFn = int(*)(uint64_t, uint64_t, float*, float*);
		using SndGetActiveListenerFn = void*(*)();
		using SndListenerPlayerPosFn = const AkVec3*(*)(void*);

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
		DlgGetFloatFn gDlgGetDuration = nullptr;
		DlgGetFloatFn gDlgGetElapsed = nullptr;
		DlgPlayFn gOrigDlgPlay = nullptr;

		QueryGetPosFn gQGetPos = nullptr;
		QueryGetListenersFn gQGetListeners = nullptr;
		QueryGetListenerPosFn gQGetListenerPos = nullptr;
		QueryGetMaxRadFn gQGetMaxRad = nullptr;
		QueryGetObsOccFn gQGetObsOcc = nullptr;
		SndGetActiveListenerFn gGetActiveListener = nullptr;
		SndListenerPlayerPosFn gGetListenerPlayerPos = nullptr;

		InputGetInstFn gInputGetInst = nullptr;
		InputBoolFn gInputIsMenuOn = nullptr;
		InputBoolFn gInputIsLoadingOn = nullptr;
		InputBoolFn gInputIsConvOn = nullptr;
		InputBoolFn gInputIsGameOn = nullptr;

		struct ActivePropEntry
		{
			uint64_t goId = 0;
			uint32_t playingId = 0;
			uint64_t startMs = 0;
			uint64_t lastLogMs = 0;
			float smoothedOcc = 1.0f;
			bool hasOccSample = false;
			bool paused = false;
			bool is2DTrack = false;
			const char* tag = "";
			std::string name;
		};

		std::mutex gTrackMutex;
		WwiseYieldTracker gTracker;
		std::unordered_map<uint32_t, const char*> gIdToName;
		std::set<std::string> gLoggedUniqueEvents;
		uint32_t gEeriePids[128]{};
		size_t gEeriePidCount = 0;
		bool gEeriePausedNow = false;
		ActivePropEntry gProps[64]{};
		size_t gPropCount = 0;

		std::atomic<uint32_t> gLastDialogueLineId{ 0 };
		std::atomic<uint64_t> gLastDialogueStartMs{ 0 };
		std::atomic<float> gLastDialogueDurSec{ 0.0f };
		std::atomic<bool> gLastDlgDuckActive{ false };
		std::atomic<int> gLoggedDlgLines{ 0 };
		std::atomic<bool> gHooksInstalled{ false };
		std::atomic<bool> gLoggedFirstEvent{ false };
		std::atomic<bool> gLoggedFirstEventId{ false };
		std::atomic<bool> gLoggedFirstDlg{ false };
		std::atomic<bool> gLoggedFirstMusicTrack{ false };
		std::atomic<bool> gHasSpatialQuery{ false };

		uint64_t NowMs() { return GetTickCount64(); }

		// Wwise AkActionOnEventType: Stop=0, Pause=1, Resume=2; AkCurveInterpolation_Linear=4.
		constexpr int kAkActionPause = 1;
		constexpr int kAkActionResume = 2;
		constexpr int kAkCurveLinear = 4;
		constexpr int kEerieFadeMs = 400; // Smooth gentle fade-down/back-up for eerie ambient loops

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
					gExecActionOnPid(kAkActionPause, pid, kEerieFadeMs, kAkCurveLinear);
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

		void TrackDiegeticPropLocked(const char* name, uint64_t goId, uint32_t pid, WwiseEventClass cls, uint64_t nowMs)
		{
			if (!name || !*name) return;
			if (cls == WwiseEventClass::DiegeticStart || cls == WwiseEventClass::DiegeticResume)
			{
				// Match existing entry on same game object + event name
				for (size_t i = 0; i < gPropCount; ++i)
				{
					if (gProps[i].goId == goId && gProps[i].name == name)
					{
						gProps[i].playingId = pid ? pid : gProps[i].playingId;
						gProps[i].startMs = nowMs;
						gProps[i].paused = false;
						return;
					}
				}
				const bool isGlobal2D = (goId == 0 || goId == ~0ULL);
				ActivePropEntry entry{};
				entry.goId = goId;
				entry.playingId = pid;
				entry.startMs = nowMs;
				entry.is2DTrack = isGlobal2D;
				entry.name = name;
				if (gPropCount < 64) gProps[gPropCount++] = std::move(entry);
				else gProps[nowMs & 63u] = std::move(entry);
			}
			else if (cls == WwiseEventClass::DiegeticStop)
			{
				for (size_t i = 0; i < gPropCount; )
				{
					if (gProps[i].goId == goId || (goId == 0 && gProps[i].name == name))
						gProps[i] = gProps[--gPropCount];
					else ++i;
				}
			}
			else if (cls == WwiseEventClass::DiegeticPause)
			{
				for (size_t i = 0; i < gPropCount; ++i)
					if (gProps[i].goId == goId) gProps[i].paused = true;
			}
		}

		bool EvaluatePropsSpatialLocked(uint64_t nowMs, float& outMinScale, float& outClosestDist)
		{
			outMinScale = 1.0f;
			outClosestDist = -1.0f;
			if (gPropCount == 0) return false;

			bool hasAudible = false;
			for (size_t i = 0; i < gPropCount; )
			{
				// Expire stale props after 15 minutes without re-trigger
				if (nowMs - gProps[i].startMs > 900000ull)
				{
					gProps[i] = gProps[--gPropCount];
					continue;
				}
				auto& pr = gProps[i++];
				if (pr.paused) continue;

				if (pr.is2DTrack)
				{
					// Global non-positional vinyl/radio event -> duck directly
					outMinScale = 0.0f;
					outClosestDist = 0.0f;
					hasAudible = true;
					continue;
				}

				if (!gQGetPos) continue;
				AkTransform emTx{};
				if (gQGetPos(pr.goId, &emTx) != kAkSuccess) continue;

				uint64_t listenerId = 0;
				AkVec3 lPos{};
				bool gotListener = false;
				float occ = 0.0f;
				float obsOut = 0.0f, rawOcc = 0.0f;
				if (gQGetListeners && gQGetListenerPos)
				{
					uint32_t lCount = 1;
					if (gQGetListeners(pr.goId, &listenerId, &lCount) == kAkSuccess && lCount >= 1)
					{
						AkTransform lTx{};
						if (gQGetListenerPos(listenerId, &lTx) == kAkSuccess)
						{
							lPos = lTx.position;
							gotListener = true;
						}
						if (gQGetObsOcc)
						{
							float obs = 0.0f, o = 0.0f;
							if (gQGetObsOcc(pr.goId, listenerId, &obs, &o) == kAkSuccess)
							{
								obsOut = obs;
								rawOcc = o;
								occ = std::clamp(std::max(o, obs * 0.6f), 0.0f, 1.0f);
							}
						}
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

				// Smooth occlusion slightly so doorway boundaries feel analog instead of snapping
				if (!pr.hasOccSample) { pr.smoothedOcc = occ; pr.hasOccSample = true; }
				else pr.smoothedOcc = pr.smoothedOcc * 0.85f + occ * 0.15f;

				const float dx = emTx.position.x - lPos.x;
				const float dy = emTx.position.y - lPos.y;
				const float dz = emTx.position.z - lPos.z;
				const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
				const float maxRad = gQGetMaxRad ? gQGetMaxRad(pr.goId) : 0.0f;
				const float scale = ComputePropProximityScale(dist, pr.smoothedOcc, maxRad, 0.0f);

				if (scale < 0.96f)
				{
					if (scale < outMinScale)
					{
						outMinScale = scale;
						outClosestDist = dist;
					}
					hasAudible = true;
				}
				// Throttled live telemetry (every 4s while within 25m) to verify real 3D meters & occlusion!
				if (dist <= 25.0f && (pr.lastLogMs == 0 || (nowMs - pr.lastLogMs >= 4000ull)))
				{
					pr.lastLogMs = nowMs;
					log::Info("PropDist '%s': dist=%.1fm em=(%.1f,%.1f,%.1f) l=(%.1f,%.1f,%.1f) obs=%.2f occ=%.2f sOcc=%.2f rad=%.1fm -> gain=%.2f",
						pr.name.c_str(), dist,
						emTx.position.x, emTx.position.y, emTx.position.z,
						lPos.x, lPos.y, lPos.z,
						obsOut, rawOcc, pr.smoothedOcc, maxRad, scale);
				}
			}
			return hasAudible;
		}

		void ProcessEvent(const char* src, const char* name, uint64_t goId, uint32_t retPid)
		{
			if (!name || !*name) return;
			const WwiseEventClass cls = ClassifyWwiseEvent(name);
			if (cls == WwiseEventClass::OtherSfx && !ShouldLogDiagnosticEvent(name)) return;
			const uint64_t now = NowMs();
			std::lock_guard<std::mutex> lk(gTrackMutex);
			LogUniqueEventLocked(src, name, cls);
			if (cls != WwiseEventClass::OtherSfx)
				gTracker.OnEvent(name, now);
			if (cls == WwiseEventClass::DiegeticStart || cls == WwiseEventClass::DiegeticStop ||
			    cls == WwiseEventClass::DiegeticPause || cls == WwiseEventClass::DiegeticResume)
				TrackDiegeticPropLocked(name, goId, retPid, cls, now);
			if (cls == WwiseEventClass::EerieAmbientStart || cls == WwiseEventClass::EerieAmbientStop)
				TrackEeriePlayingIdLocked(retPid, cls);
		}

		uint32_t HookPostEventId(uint32_t eventId, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventId(eventId, goId, flags, cb, cookie, cExt, ext, playingId);
			if (!gLoggedFirstEventId.exchange(true, std::memory_order_relaxed))
				log::Info("WwiseBridge live proof: first PostEventID=0x%08X", eventId);
			auto it = gIdToName.find(eventId);
			if (it != gIdToName.end())
				ProcessEvent("PostID", it->second, goId, ret);
			return ret;
		}

		uint32_t HookPostEventA(const char* name, uint64_t goId, uint32_t flags, void* cb, void* cookie, uint32_t cExt, void* ext, uint32_t playingId)
		{
			const uint32_t ret = gOrigPostEventA(name, goId, flags, cb, cookie, cExt, ext, playingId);
			if (name && *name)
			{
				if (!gLoggedFirstEvent.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first PostEventA='%s' (class=%d)", name, static_cast<int>(ClassifyWwiseEvent(name)));
				ProcessEvent("PostA", name, goId, ret);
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
				char ascii[160]{};
				size_t i = 0;
				for (; name[i] && i + 1 < sizeof(ascii); ++i)
					ascii[i] = (name[i] < 128) ? static_cast<char>(name[i]) : '_';
				ProcessEvent("PostW", ascii, goId, ret);
			}
			return ret;
		}

		void HookUpdateMusicTracking(void* self, const char* name, uint64_t objId)
		{
			if (name && *name)
			{
				if (!gLoggedFirstMusicTrack.exchange(true, std::memory_order_relaxed))
					log::Info("WwiseBridge live proof: first updateMusicTracking='%s' (class=%d)", name, static_cast<int>(ClassifyWwiseEvent(name)));
				ProcessEvent("MusTrk", name, objId, 0);
			}
			gOrigUpdateMusicTrack(self, name, objId);
		}

		uint32_t HookSoundMgrPostA(void* self, const char* name, int priority)
		{
			const uint32_t ret = gOrigSoundMgrPostA(self, name, priority);
			if (name && *name) ProcessEvent("SndMgr", name, 0, ret);
			return ret;
		}

		uint32_t HookDlgPlay(void* self, uint32_t lineId, uint64_t goId, void* extSrc, int unk)
		{
			const uint32_t ret = gOrigDlgPlay(self, lineId, goId, extSrc, unk);
			const uint32_t trackedId = ret != 0 ? ret : lineId;
			if (!gLoggedFirstDlg.exchange(true, std::memory_order_relaxed))
				log::Info("WwiseBridge live proof: first DialogueManager::playDialogueLine id=%u", trackedId);

			// Filter out Jesse's short levitate/jump/dash/combat exertion grunts (<2.6s) when NOT in an NPC conversation!
			float dur = (gDlgGetDuration && self && trackedId != 0) ? gDlgGetDuration(self, trackedId) : 0.0f;
			bool inConv = false;
			if (gInputGetInst && gInputIsConvOn)
			{
				void* ii = gInputGetInst();
				if (ii) inConv = gInputIsConvOn(ii);
			}
			const bool isRealSpeech = inConv || (dur >= 2.6f) || (dur <= 0.0f && gDlgGetDuration == nullptr);
			if (gLoggedDlgLines.fetch_add(1, std::memory_order_relaxed) < 25)
			{
				log::Info("DlgLine id=%u dur=%.2fs inConv=%d -> %s",
					trackedId, dur, inConv ? 1 : 0, isRealSpeech ? "DUCK" : "IGNORE_SHORT_EFFORT");
			}
			if (isRealSpeech)
			{
				gLastDialogueLineId.store(trackedId, std::memory_order_release);
				gLastDialogueDurSec.store(dur, std::memory_order_release);
				gLastDialogueStartMs.store(NowMs(), std::memory_order_release);
			}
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

		gMuteBgMusic = reinterpret_cast<MuteBgMusicFn>(GetProcAddress(hSnd, "?MuteBackgroundMusic@SoundEngine@AK@@YAX_N@Z"));
		gExecActionOnPid = reinterpret_cast<ExecActionOnPlayingIdFn>(GetProcAddress(hSnd, "?ExecuteActionOnPlayingID@SoundEngine@AK@@YAXW4AkActionOnEventType@12@KJW4AkCurveInterpolation@@@Z"));
		gGetWwiseId = reinterpret_cast<GetWwiseIdFn>(GetProcAddress(hSnd, "?getWwiseIDFromString@snd@@YAIPEBD@Z"));
		void* postId = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKK_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postA = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEBD_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* postW = reinterpret_cast<void*>(GetProcAddress(hSnd, "?PostEvent@SoundEngine@AK@@YAKPEB_W_KKP6AXW4AkCallbackType@@PEAUAkCallbackInfo@@@ZPEAXKPEAUAkExternalSourceInfo@@K@Z"));
		void* updMus = reinterpret_cast<void*>(GetProcAddress(hSnd, "?updateMusicTracking@SoundManager@snd@@AEAAXPEBD_K@Z"));
		void* smPost = reinterpret_cast<void*>(GetProcAddress(hSnd, "?postSoundEvent@SoundManager@snd@@QEAAIPEBDH@Z"));
		gDlgGetInst = reinterpret_cast<DlgGetInstFn>(GetProcAddress(hSnd, "?getInstance@DialogueManager@snd@@SAPEAV12@XZ"));
		gDlgIsActive = reinterpret_cast<DlgIsActiveFn>(GetProcAddress(hSnd, "?isDialogueLineActive@DialogueManager@snd@@QEAA_NI@Z"));
		gDlgGetDuration = reinterpret_cast<DlgGetFloatFn>(GetProcAddress(hSnd, "?getDuration@DialogueManager@snd@@QEAAMI@Z"));
		gDlgGetElapsed = reinterpret_cast<DlgGetFloatFn>(GetProcAddress(hSnd, "?getElapsedTime@DialogueManager@snd@@QEAAMI@Z"));
		void* dlgPlay = reinterpret_cast<void*>(GetProcAddress(hSnd, "?playDialogueLine@DialogueManager@snd@@QEAAII_KPEAVExternalSourceResource@2@H@Z"));

		// Resolve 3D Wwise Spatial Query APIs (distance + wall occlusion)
		gQGetPos = reinterpret_cast<QueryGetPosFn>(GetProcAddress(hSnd, "?GetPosition@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEAVAkTransform@@@Z"));
		gQGetListeners = reinterpret_cast<QueryGetListenersFn>(GetProcAddress(hSnd, "?GetListeners@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KPEA_KAEAK@Z"));
		gQGetListenerPos = reinterpret_cast<QueryGetListenerPosFn>(GetProcAddress(hSnd, "?GetListenerPosition@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_KAEAVAkTransform@@@Z"));
		gQGetMaxRad = reinterpret_cast<QueryGetMaxRadFn>(GetProcAddress(hSnd, "?GetMaxRadius@Query@SoundEngine@AK@@YAM_K@Z"));
		gQGetObsOcc = reinterpret_cast<QueryGetObsOccFn>(GetProcAddress(hSnd, "?GetObjectObstructionAndOcclusion@Query@SoundEngine@AK@@YA?AW4AKRESULT@@_K0AEAM1@Z"));
		gGetActiveListener = reinterpret_cast<SndGetActiveListenerFn>(GetProcAddress(hSnd, "?getActiveListener@Listener@snd@@SAPEAV12@XZ"));
		gGetListenerPlayerPos = reinterpret_cast<SndListenerPlayerPosFn>(GetProcAddress(hSnd, "?getPlayerPosition@Listener@snd@@QEBAAEBV?$Vector3Template@M@m@@XZ"));
		gHasSpatialQuery.store(gQGetPos != nullptr && ((gQGetListeners && gQGetListenerPos) || (gGetActiveListener && gGetListenerPlayerPos)), std::memory_order_release);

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

		log::Info("WwiseBridge v0.4.2 attached to %ls (PostID[%zu ids]=%d Spatial3D=%d ObsOcc=%d MaxRad=%d DlgDur=%d InputState=%d EerieFade=%dms)",
			sndName, gIdToName.size(), (gOrigPostEventId ? 1 : 0),
			gHasSpatialQuery.load() ? 1 : 0, gQGetObsOcc ? 1 : 0, gQGetMaxRad ? 1 : 0,
			(gDlgGetDuration && gDlgGetElapsed) ? 1 : 0,
			(gInputGetInst && gInputIsMenuOn && gInputIsLoadingOn && gInputIsGameOn) ? 1 : 0,
			kEerieFadeMs);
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
				gExecActionOnPid(action, gEeriePids[i], kEerieFadeMs, kAkCurveLinear);
		}
		if (gEeriePidCount > 0)
			log::Info("Eerie ambient %s (%zu active loops, %dms fade)", suppress ? "PAUSED" : "RESUMED", gEeriePidCount, kEerieFadeMs);
	}

	bool WwiseBridge::IsDialogueActive() const
	{
		const uint32_t lineId = gLastDialogueLineId.load(std::memory_order_acquire);
		if (lineId == 0) return false;
		const uint64_t elapsedWallMs = NowMs() - gLastDialogueStartMs.load(std::memory_order_acquire);
		const float dur = gLastDialogueDurSec.load(std::memory_order_acquire);
		// Hard wall-clock cap prevents a stale/looping ID from sticking DUCKED: VOICE on forever!
		const uint64_t maxMs = (dur >= 2.6f) ? static_cast<uint64_t>((dur + 0.35f) * 1000.0f) : 4500ull;
		if (elapsedWallMs > maxMs) return false;
		if (gDlgGetInst && gDlgIsActive)
		{
			void* inst = gDlgGetInst();
			if (inst)
			{
				if (!gDlgIsActive(inst, lineId)) return false;
				if (gDlgGetElapsed && dur >= 2.6f)
				{
					const float el = gDlgGetElapsed(inst, lineId);
					if (el > dur + 0.25f) return false;
				}
				return true;
			}
		}
		return elapsedWallMs < maxMs;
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
		const bool dlgActive = IsDialogueActive();
		const bool dlg = dlgActive || inConversation;
		const bool prevDlg = gLastDlgDuckActive.exchange(dlg, std::memory_order_relaxed);
		if (dlg != prevDlg)
		{
			log::Info("DlgState %s (id=%u active=%d inConv=%d)",
				dlg ? "ON" : "OFF",
				gLastDialogueLineId.load(std::memory_order_acquire),
				dlgActive ? 1 : 0, inConversation ? 1 : 0);
		}
		const bool spatialReady = gHasSpatialQuery.load(std::memory_order_acquire);
		std::lock_guard<std::mutex> lk(gTrackMutex);
		gTracker.SetDialogueActive(dlg, now);
		YieldStatus st = gTracker.Evaluate(now, gamePaused, inMenuOrLoading, !spatialReady);
		if (!st.shouldYieldFull && !st.shouldDuck && spatialReady)
		{
			float proxScale = 1.0f, closestDist = -1.0f;
			if (EvaluatePropsSpatialLocked(now, proxScale, closestDist))
			{
				st.shouldDuck = true;
				st.proximityGain = proxScale;
				st.nearestPropDist = closestDist;
				st.reason = YieldReason::DiegeticRadioOrProjector;
			}
		}
		return st;
	}
}
