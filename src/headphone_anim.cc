#include "headphone_anim.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>

namespace cw
{
	AnimEnvelopeResult EvalWalkmanAnimEnvelope(AnimPhase phase, float elapsedSec, float clipDurationSec, bool combatOrMazeActive)
	{
		AnimEnvelopeResult r{};
		if (phase == AnimPhase::Idle || combatOrMazeActive || clipDurationSec <= 0.05f || elapsedSec < 0.0f)
		{
			r.finished = (phase != AnimPhase::Idle);
			r.headsetVisible = (phase == AnimPhase::PutOnBlend && !combatOrMazeActive);
			return r;
		}
		if (elapsedSec >= clipDurationSec)
		{
			r.weight01 = 0.0f;
			r.clipTimeSec = clipDurationSec;
			r.headsetVisible = (phase == AnimPhase::PutOnBlend);
			r.finished = true;
			return r;
		}
		constexpr float kEaseIn = 0.18f;
		constexpr float kEaseOut = 0.22f;
		float w = 1.0f;
		if (elapsedSec < kEaseIn) w = elapsedSec / kEaseIn;
		else if (elapsedSec > clipDurationSec - kEaseOut) w = (clipDurationSec - elapsedSec) / kEaseOut;
		r.weight01 = std::clamp(w, 0.0f, 1.0f);
		r.clipTimeSec = elapsedSec;
		const float frac = elapsedSec / clipDurationSec;
		r.headsetVisible = (phase == AnimPhase::PutOnBlend) ? (frac >= 0.45f) : (frac < 0.55f);
		r.finished = false;
		return r;
	}

	std::vector<uint8_t> BuildUpperBodyBoneMask(const std::vector<std::string>& boneNames)
	{
		std::vector<uint8_t> mask(boneNames.size(), 0);
		for (size_t i = 0; i < boneNames.size(); ++i)
		{
			std::string low;
			low.reserve(boneNames[i].size());
			for (char c : boneNames[i]) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
			const bool isLower = (low.find("pelvis") != std::string::npos ||
			                      low.find("hips") != std::string::npos ||
			                      low.find("root") != std::string::npos ||
			                      low.find("thigh") != std::string::npos ||
			                      low.find("leg") != std::string::npos ||
			                      low.find("knee") != std::string::npos ||
			                      low.find("calf") != std::string::npos ||
			                      low.find("shin") != std::string::npos ||
			                      low.find("foot") != std::string::npos ||
			                      low.find("ankle") != std::string::npos ||
			                      low.find("toe") != std::string::npos);
			if (isLower) continue;
			const bool isUpper = (low.find("spine") != std::string::npos ||
			                      low.find("chest") != std::string::npos ||
			                      low.find("neck") != std::string::npos ||
			                      low.find("head") != std::string::npos ||
			                      low.find("clav") != std::string::npos ||
			                      low.find("shoulder") != std::string::npos ||
			                      low.find("arm") != std::string::npos ||
			                      low.find("elbow") != std::string::npos ||
			                      low.find("hand") != std::string::npos ||
			                      low.find("wrist") != std::string::npos ||
			                      low.find("finger") != std::string::npos ||
			                      low.find("thumb") != std::string::npos);
			if (isUpper) mask[i] = 255;
		}
		return mask;
	}

	namespace
	{
		// Exact disassembled puppet_rmdwin10_f.dll ABI (verified via PE disassembly):
		//   MixerSourceHandle = { uint16_t index; uint16_t generation; } (4 bytes, returned via hidden rdx!)
		//   ClipSampler       = { const void* clip; uint64_t reserved; } (16 bytes)
		struct MixerSourceHandle
		{
			uint16_t index = 0xFFFF;
			uint16_t gen = 0;
			bool IsValid() const { return index != 0xFFFF; }
		};
		struct ClipSamplerPod
		{
			const void* clip = nullptr;
			uint64_t pad = 0;
		};

		using ClipResLoadFn = void(*)(void*, const char*, void*);
		using ClipResGetClipFn = const void*(*)(const void*);
		using EvalPostPhysFn = void(*)(void*, float, bool);
		using GetUIntFn = uint32_t(*)(const void*);
		using SetClipFn = void(*)(ClipSamplerPod*, const void*);
		using GetDurFn = float(*)(const ClipSamplerPod*);
		using GetHashesFn = const uint32_t*(*)(const ClipSamplerPod*);
		using SampleChannelsFn = void(*)(const ClipSamplerPod*, void*, float);
		using AllocSourcePubFn = MixerSourceHandle*(*)(void*, MixerSourceHandle*, int, uint32_t, const uint32_t*, uint32_t, uint32_t, const uint32_t*, const char* const*, uint32_t, bool, bool);
		using FreeSourcePubFn = void(*)(void*, MixerSourceHandle);
		using SetWeightFn = void(*)(void*, MixerSourceHandle, float, float);
		using GetPoseFn = void*(*)(void*, MixerSourceHandle);
		using GetMaskFn = uint8_t*(*)(void*, MixerSourceHandle);

		ClipResLoadFn gOrigClipLoad = nullptr;
		EvalPostPhysFn gOrigEvalPost = nullptr;
		ClipResGetClipFn gGetClip = nullptr;
		GetUIntFn gMixerGetGraphCount = nullptr;
		SetClipFn gSetClip = nullptr;
		GetDurFn gGetDur = nullptr;
		GetUIntFn gGetChanCount = nullptr;
		GetHashesFn gGetChanHashes = nullptr;
		SampleChannelsFn gSampleChannels = nullptr;
		AllocSourcePubFn gAllocSrc = nullptr;
		FreeSourcePubFn gFreeSrc = nullptr;
		SetWeightFn gSetWeight = nullptr;
		GetPoseFn gGetPose = nullptr;
		GetMaskFn gGetMask = nullptr;

		std::atomic<void*> gPutOnClipRes{ nullptr };
		std::atomic<void*> gTakeOffClipRes{ nullptr };
		std::atomic<void*> gJesseMixer{ nullptr };
		std::atomic<int> gPendingPhase{ 0 }; // 0=none, 1=PutOn, 2=TakeOff
		std::atomic<bool> gCancelReq{ false };
		std::atomic<bool> gAnimPlaying{ false };

		// Animation-thread-only playback state (strictly owned by gJesseMixer evaluatePostPhysics!)
		AnimPhase gCurPhase = AnimPhase::Idle;
		ClipSamplerPod gSampler{};
		MixerSourceHandle gHandle{};
		float gElapsedSec = 0.0f;
		float gClipDurSec = 1.4f;

		bool IsReadable(const void* p, size_t n)
		{
			if (!p || n == 0) return false;
			MEMORY_BASIC_INFORMATION mbi{};
			if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return false;
			if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
			const uintptr_t a = reinterpret_cast<uintptr_t>(p);
			return a + n <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		}

		bool ContainsCI(const char* hay, const char* needle)
		{
			if (!hay || !needle) return false;
			std::string s;
			for (const char* p = hay; *p && s.size() < 160; ++p)
				s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
			return s.find(needle) != std::string::npos;
		}

		void ReleaseActiveSource(void* mixer)
		{
			if (mixer && gHandle.IsValid() && gFreeSrc)
				gFreeSrc(mixer, gHandle);
			gHandle = {};
			gSampler = {};
			gCurPhase = AnimPhase::Idle;
			gElapsedSec = 0.0f;
			gAnimPlaying.store(false, std::memory_order_release);
		}

		void HookClipResourceLoad(void* self, const char* path, void* baseFile)
		{
			gOrigClipLoad(self, path, baseFile);
			if (!path || !self) return;
			if (ContainsCI(path, "andro_m09_use_walkman_stand"))
			{
				gPutOnClipRes.store(self, std::memory_order_release);
				log::Info("HeadphoneAnim: PUT_ON clip mounted (%p)", self);
			}
			else if (ContainsCI(path, "andro_m09_take_off_walkman_stand"))
			{
				gTakeOffClipRes.store(self, std::memory_order_release);
				log::Info("HeadphoneAnim: TAKE_OFF clip mounted (%p)", self);
			}
		}

		void HookMixerEvalPostPhysics(void* self, float dt, bool flag)
		{
			// Identify Jesse's primary player Mixer safely (live v0.4.3 proof: Jesse has graphs >= 20, NPCs have 8..16!).
			if (self && gMixerGetGraphCount)
			{
				const uint32_t graphs = gMixerGetGraphCount(self);
				void* cur = gJesseMixer.load(std::memory_order_relaxed);
				if (graphs >= 20 && cur != self)
				{
					gJesseMixer.store(self, std::memory_order_release);
					log::Info("HeadphoneAnim: bound player puppet::Mixer=%p (graphs=%u)", self, graphs);
				}
			}

			if (self && self == gJesseMixer.load(std::memory_order_acquire))
			{
				if (gCancelReq.exchange(false, std::memory_order_acq_rel) && gCurPhase != AnimPhase::Idle)
				{
					ReleaseActiveSource(self);
				}

				const int req = gPendingPhase.exchange(0, std::memory_order_acq_rel);
				if (req == 1 || req == 2)
				{
					if (gCurPhase != AnimPhase::Idle) ReleaseActiveSource(self);
					void* clipRes = (req == 1) ? gPutOnClipRes.load(std::memory_order_acquire)
					                           : gTakeOffClipRes.load(std::memory_order_acquire);
					if (clipRes && IsReadable(clipRes, 0xB0) && gGetClip && gSetClip && gGetDur &&
					    gGetChanCount && gGetChanHashes && gSampleChannels && gAllocSrc && gFreeSrc &&
					    gSetWeight && gGetPose && gGetMask)
					{
						const void* clip = gGetClip(clipRes);
						if (clip && IsReadable(clip, 0x28))
						{
							gSampler = {};
							gSetClip(&gSampler, clip);
							const uint32_t chans = gGetChanCount(&gSampler);
							const uint32_t* hashes = gGetChanHashes(&gSampler);
							const float dur = std::clamp(gGetDur(&gSampler), 0.6f, 3.0f);
							if (chans > 0 && chans <= 256 && hashes && IsReadable(hashes, chans * sizeof(uint32_t)))
							{
								MixerSourceHandle out{};
								// category=2 (contextual external clip, verified live in v0.4.3!)
								gAllocSrc(self, &out, 2, chans, hashes, 0, 0, nullptr, nullptr, 0, false, false);
								if (out.IsValid())
								{
									gHandle = out;
									gClipDurSec = dur;
									gElapsedSec = 0.0f;
									gCurPhase = (req == 1) ? AnimPhase::PutOnBlend : AnimPhase::TakeOffBlend;
									gAnimPlaying.store(true, std::memory_order_release);
									uint8_t* mask = gGetMask(self, gHandle);
									if (mask && IsReadable(mask, chans))
										std::memset(mask, 255, chans);
									log::Info("HeadphoneAnim: PLAYING %s (dur=%.2fs, channels=%u, handle=%u:%u)",
										(req == 1) ? "PUT_ON" : "TAKE_OFF", dur, chans, out.index, out.gen);
								}
							}
						}
					}
				}

				if (gCurPhase != AnimPhase::Idle && gHandle.IsValid())
				{
					const float step = std::clamp(dt, 0.0f, 0.1f);
					gElapsedSec += step;
					const auto env = EvalWalkmanAnimEnvelope(gCurPhase, gElapsedSec, gClipDurSec, false);
					void* poseBuf = gGetPose(self, gHandle);
					if (poseBuf && gSampler.clip && gSampleChannels && gSetWeight)
					{
						gSampleChannels(&gSampler, poseBuf, env.clipTimeSec);
						gSetWeight(self, gHandle, env.weight01, env.weight01);
					}
					if (env.finished)
					{
						log::Info("HeadphoneAnim: FINISHED %s", (gCurPhase == AnimPhase::PutOnBlend) ? "PUT_ON" : "TAKE_OFF");
						ReleaseActiveSource(self);
					}
				}
			}

			gOrigEvalPost(self, dt, flag);
		}
	}

	bool HeadphoneAnimBridge::Init(bool isDx11, bool experimentalEnabled)
	{
		mInitialized = true;
		mExperimentalActive = false;
		if (!experimentalEnabled) return true;

		const wchar_t* puppetDll = isDx11 ? L"puppet_rmdwin7_f.dll" : L"puppet_rmdwin10_f.dll";
		HMODULE hPuppet = GetModuleHandleW(puppetDll);
		if (!hPuppet) return true;

		gGetClip = reinterpret_cast<ClipResGetClipFn>(GetProcAddress(hPuppet, "?getClip@ClipResource@puppet@@QEBAPEBVClip@2@XZ"));
		gMixerGetGraphCount = reinterpret_cast<GetUIntFn>(GetProcAddress(hPuppet, "?getGraphCount@Mixer@puppet@@QEBAIXZ"));
		gSetClip = reinterpret_cast<SetClipFn>(GetProcAddress(hPuppet, "?setClip@ClipSampler@puppet@@QEAAXPEBVClip@2@@Z"));
		gGetDur = reinterpret_cast<GetDurFn>(GetProcAddress(hPuppet, "?getClipDuration@ClipSampler@puppet@@QEBA?BMXZ"));
		gGetChanCount = reinterpret_cast<GetUIntFn>(GetProcAddress(hPuppet, "?getChannelCount@ClipSampler@puppet@@QEBA?BIXZ"));
		gGetChanHashes = reinterpret_cast<GetHashesFn>(GetProcAddress(hPuppet, "?getChannelNameHashes@ClipSampler@puppet@@QEBAPEBIXZ"));
		gSampleChannels = reinterpret_cast<SampleChannelsFn>(GetProcAddress(hPuppet, "?sampleChannels@ClipSampler@puppet@@QEBAXPEAVSIMDTransform@m@@M@Z"));
		gAllocSrc = reinterpret_cast<AllocSourcePubFn>(GetProcAddress(hPuppet, "?allocateSource@Mixer@puppet@@QEAA?AVMixerSourceHandle@2@W4AnimationMixerCategory@content@@IPEBIII1PEBQEBDI_N3@Z"));
		gFreeSrc = reinterpret_cast<FreeSourcePubFn>(GetProcAddress(hPuppet, "?freeSource@Mixer@puppet@@QEAAXVMixerSourceHandle@2@@Z"));
		gSetWeight = reinterpret_cast<SetWeightFn>(GetProcAddress(hPuppet, "?setSourceWeight@Mixer@puppet@@QEAAXVMixerSourceHandle@2@MM@Z"));
		gGetPose = reinterpret_cast<GetPoseFn>(GetProcAddress(hPuppet, "?getSourcePose@Mixer@puppet@@QEAAPEAVSIMDTransform@m@@VMixerSourceHandle@2@@Z"));
		gGetMask = reinterpret_cast<GetMaskFn>(GetProcAddress(hPuppet, "?getSourceMask@Mixer@puppet@@QEAAPEAEVMixerSourceHandle@2@@Z"));

		void* fnClipLoad = reinterpret_cast<void*>(GetProcAddress(hPuppet, "?load@ClipResource@puppet@@UEAAXPEBDAEAVBaseFile@r@@@Z"));
		void* fnEvalPost = reinterpret_cast<void*>(GetProcAddress(hPuppet, "?evaluatePostPhysics@Mixer@puppet@@QEAAXM_N@Z"));

		int hooks = 0;
		if (fnClipLoad && MH_CreateHook(fnClipLoad, reinterpret_cast<void*>(&HookClipResourceLoad), reinterpret_cast<void**>(&gOrigClipLoad)) == MH_OK)
		{ MH_EnableHook(fnClipLoad); ++hooks; }
		if (fnEvalPost && gAllocSrc && gFreeSrc && gSetWeight && gGetPose && gGetMask && gSampleChannels &&
		    MH_CreateHook(fnEvalPost, reinterpret_cast<void*>(&HookMixerEvalPostPhysics), reinterpret_cast<void**>(&gOrigEvalPost)) == MH_OK)
		{ MH_EnableHook(fnEvalPost); ++hooks; }

		mExperimentalActive = (hooks == 2);
		log::Info("HeadphoneAnim v0.7.0 (Stage 2B-2): hooks=%d/2 (live Walkman clip playback %s; safe fallback active).",
			hooks, mExperimentalActive ? "ACTIVE" : "STANDBY");
		return true;
	}

	void HeadphoneAnimBridge::TriggerPutOn()
	{
		if (!mInitialized || !mExperimentalActive) return;
		gPendingPhase.store(1, std::memory_order_release);
	}

	void HeadphoneAnimBridge::TriggerTakeOff()
	{
		if (!mInitialized || !mExperimentalActive) return;
		gPendingPhase.store(2, std::memory_order_release);
	}

	void HeadphoneAnimBridge::CancelImmediate()
	{
		gPendingPhase.store(0, std::memory_order_release);
		gCancelReq.store(true, std::memory_order_release);
	}

	bool HeadphoneAnimBridge::IsPlayingAnim() const
	{
		return gAnimPlaying.load(std::memory_order_acquire);
	}
}
