#include "headphone_anim.hh"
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
			// Never touch pelvis/hips/root/legs/feet so walking/running/levitating stays 100% native!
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
		using GetMixerFn = void*(*)(void*);
		using UpdatePostPhysFn = void(*)(void*);
		using EvalPostPhysFn = void(*)(void*, float, bool);
		using GetAvatarFn = void*(*)(void*);
		using GetUIntFn = uint32_t(*)(void*);
		using GetIntFn = int(*)(void*);
		using FindSocketFn = void*(*)(void*, const char*);
		using SockIsActiveFn = bool(*)(void*);
		using ClipResLoadFn = void(*)(void*, const char*, void*);
		using MixerAllocSrcVoidFn = void(*)(void*, void*, int, uint32_t, const uint32_t*, uint32_t, uint32_t, const uint32_t*, const char* const*, uint32_t, bool, bool);

		GetMixerFn gOrigGetMixer = nullptr;
		UpdatePostPhysFn gOrigAnimUpdatePost = nullptr;
		EvalPostPhysFn gOrigMixerEvalPost = nullptr;
		GetAvatarFn gOrigGetAvatar = nullptr;
		FindSocketFn gOrigFindSocket = nullptr;
		SockIsActiveFn gSockIsActive = nullptr;
		ClipResLoadFn gOrigClipLoad = nullptr;
		MixerAllocSrcVoidFn gOrigAllocSrc = nullptr;
		GetUIntFn gMixerGetGraphCount = nullptr;
		GetIntFn gMixerGetSourceCount = nullptr;

		std::mutex gProbeMutex;
		std::atomic<int> gLoggedMixers{ 0 };
		std::atomic<int> gLoggedAvatars{ 0 };
		std::atomic<int> gLoggedAnimSys{ 0 };
		std::atomic<bool> gProbedJesseSockets{ false };
		std::atomic<int> gLoggedAllocCats{ 0 };
		std::atomic<int> gLoggedClips{ 0 };
		std::set<std::string> gSeenSockets;
		std::set<std::string> gSeenClips;
		uintptr_t gSeenMixers[6]{};
		uintptr_t gLastAvatarPtr = 0;
		uintptr_t gLastAnimSysPtr = 0;
		thread_local void* tActiveAnimSys = nullptr;

		bool HasSeenMixer(uintptr_t ptr)
		{
			for (uintptr_t p : gSeenMixers) if (p == ptr) return true;
			return false;
		}

		bool LooksInterestingClip(const char* s)
		{
			if (!s || !*s) return false;
			std::string low;
			low.reserve(std::strlen(s));
			for (const char* p = s; *p && low.size() < 96; ++p)
				low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
			return (low.find("walkman") != std::string::npos ||
			        low.find("headset") != std::string::npos ||
			        low.find("m09") != std::string::npos ||
			        low.find("interact") != std::string::npos ||
			        low.find("andro_") != std::string::npos);
		}

		void RecordMixer(const char* src, void* owner, void* mixer)
		{
			if (!mixer) return;
			const uintptr_t mp = reinterpret_cast<uintptr_t>(mixer);
			std::lock_guard<std::mutex> lk(gProbeMutex);
			const int count = gLoggedMixers.load(std::memory_order_relaxed);
			if (count >= 6 || HasSeenMixer(mp)) return;
			gSeenMixers[count] = mp;
			gLoggedMixers.store(count + 1, std::memory_order_relaxed);
			const uint32_t graphs = gMixerGetGraphCount ? gMixerGetGraphCount(mixer) : 0u;
			const int sources = gMixerGetSourceCount ? gMixerGetSourceCount(mixer) : -1;
			log::Info("Stage2B-1 Mixer [%d] (%s): owner=%p -> puppet::Mixer=%p graphs=%u sources=%d",
				count, src, owner, mixer, graphs, sources);
		}

		void* HookGetMixer(void* self)
		{
			void* mixer = gOrigGetMixer(self);
			RecordMixer("getMixer", self, mixer);
			return mixer;
		}

		void HookAnimUpdatePostPhysics(void* self)
		{
			if (self && reinterpret_cast<uintptr_t>(self) != gLastAnimSysPtr)
			{
				const int slot = gLoggedAnimSys.fetch_add(1, std::memory_order_relaxed);
				if (slot < 4)
				{
					gLastAnimSysPtr = reinterpret_cast<uintptr_t>(self);
					log::Info("Stage2B-1 AnimSys [%d]: AnimationSystemComponent=%p", slot, self);
				}
			}
			void* prev = tActiveAnimSys;
			tActiveAnimSys = self;
			gOrigAnimUpdatePost(self);
			tActiveAnimSys = prev;
		}

		void HookMixerEvalPostPhysics(void* self, float dt, bool flag)
		{
			RecordMixer("evaluatePostPhysics", tActiveAnimSys, self);
			gOrigMixerEvalPost(self, dt, flag);
		}

		void* HookGetAvatarObject(void* self)
		{
			void* ent = gOrigGetAvatar(self);
			if (ent && reinterpret_cast<uintptr_t>(ent) != gLastAvatarPtr)
			{
				const int slot = gLoggedAvatars.fetch_add(1, std::memory_order_relaxed);
				if (slot < 4)
				{
					gLastAvatarPtr = reinterpret_cast<uintptr_t>(ent);
					log::Info("Stage2B-1 PlayerAvatar [%d]: ClientPlayerController=%p -> EntityState=%p", slot, self, ent);
				}
				// Probe candidate headset/head/arm sockets on Jesse's live EntityState* once (strictly read-only!)
				if (gOrigFindSocket && !gProbedJesseSockets.exchange(true, std::memory_order_relaxed))
				{
					static const char* const kCandidates[] = {
						"head", "Head", "head_socket", "headset", "ahti_headset", "headphones",
						"walkman", "glasses", "ear_l", "ear_r", "face", "neck", "spine3", "clavicle_r", "hand_r", "gun"
					};
					int hits = 0;
					for (const char* name : kCandidates)
					{
						void* sock = gOrigFindSocket(ent, name);
						if (sock)
						{
							++hits;
							const bool act = gSockIsActive ? gSockIsActive(sock) : false;
							log::Info("Stage2B-1 JesseSocket HIT '%s' -> %p active=%d", name, sock, act ? 1 : 0);
						}
					}
					log::Info("Stage2B-1 JesseSocket probe complete: %d/%zu matched", hits, sizeof(kCandidates) / sizeof(kCandidates[0]));
				}
			}
			return ent;
		}

		void* HookFindAttachmentSocket(void* ent, const char* socketName)
		{
			void* sock = gOrigFindSocket(ent, socketName);
			if (socketName && *socketName)
			{
				std::lock_guard<std::mutex> lk(gProbeMutex);
				if (gSeenSockets.size() < 32 && gSeenSockets.insert(socketName).second)
					log::Info("Stage2B-1 EngineSocket '%s' (ent=%p -> %p)", socketName, ent, sock);
			}
			return sock;
		}

		void HookClipResourceLoad(void* self, const char* path, void* baseFile)
		{
			if (path && *path)
			{
				std::lock_guard<std::mutex> lk(gProbeMutex);
				const int c = gLoggedClips.load(std::memory_order_relaxed);
				if ((c < 6 || LooksInterestingClip(path)) && gSeenClips.size() < 24 && gSeenClips.insert(path).second)
				{
					gLoggedClips.store(c + 1, std::memory_order_relaxed);
					log::Info("Stage2B-1 ClipLoad '%s'", path);
				}
			}
			gOrigClipLoad(self, path, baseFile);
		}

		void HookMixerAllocateSource(void* self, void* outSrc, int category, uint32_t boneCount, const uint32_t* p1, uint32_t n1, uint32_t n2, const uint32_t* p2, const char* const* boneNames, uint32_t nNames, bool b1, bool b2)
		{
			const int slot = gLoggedAllocCats.fetch_add(1, std::memory_order_relaxed);
			if (slot < 10)
			{
				const char* firstBone = (boneNames && nNames > 0 && boneNames[0]) ? boneNames[0] : "";
				log::Info("Stage2B-1 AllocSource [%d]: mixer=%p category=%d boneCount=%u nNames=%u firstBone='%s' b1=%d b2=%d",
					slot, self, category, boneCount, nNames, firstBone, b1 ? 1 : 0, b2 ? 1 : 0);
			}
			gOrigAllocSrc(self, outSrc, category, boneCount, p1, n1, n2, p2, boneNames, nNames, b1, b2);
		}
	}

	bool HeadphoneAnimBridge::Init(bool isDx11, bool experimentalEnabled)
	{
		mInitialized = true;
		const wchar_t* puppetDll = isDx11 ? L"puppet_rmdwin7_f.dll" : L"puppet_rmdwin10_f.dll";
		const wchar_t* coreDll = isDx11 ? L"coregame_rmdwin7_f.dll" : L"coregame_rmdwin10_f.dll";
		HMODULE hPuppet = GetModuleHandleW(puppetDll);
		HMODULE hCore = GetModuleHandleW(coreDll);

		void* fnClipCtor = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "??0Clip@puppet@@QEAA@XZ")) : nullptr;
		void* fnSetClip = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?setClip@ClipSampler@puppet@@QEAAXPEBVClip@2@@Z")) : nullptr;
		void* fnSampleAcl = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?sampleBone@ACLTransformCompression@puppet@@SAXPEAVSIMDTransform@m@@PEBVClip@2@MI@Z")) : nullptr;
		void* fnSetBool = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?setBool@ControlParameters@puppet@@QEAAXG_N@Z")) : nullptr;
		void* fnFindBone = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?findBoneIndex@BoneStorage@puppet@@QEBAIUConstCharPtrWrapper@r@@@Z")) : nullptr;
		void* fnBoneName = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?getBoneName@BoneStorage@puppet@@QEBAPEBDI@Z")) : nullptr;
		void* fnEvalPost = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?evaluatePostPhysics@Mixer@puppet@@QEAAXM_N@Z")) : nullptr;
		void* fnClipLoad = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?load@ClipResource@puppet@@UEAAXPEBDAEAVBaseFile@r@@@Z")) : nullptr;
		void* fnAllocSrc = hPuppet ? reinterpret_cast<void*>(GetProcAddress(hPuppet, "?allocateSource@Mixer@puppet@@AEAAXAEAUExternalSource@12@W4AnimationMixerCategory@content@@IPEBIII2PEBQEBDI_N4@Z")) : nullptr;
		gMixerGetGraphCount = hPuppet ? reinterpret_cast<GetUIntFn>(GetProcAddress(hPuppet, "?getGraphCount@Mixer@puppet@@QEBAIXZ")) : nullptr;
		gMixerGetSourceCount = hPuppet ? reinterpret_cast<GetIntFn>(GetProcAddress(hPuppet, "?getSourceCount@Mixer@puppet@@QEBAHXZ")) : nullptr;

		void* fnGetMixer = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?getMixer@AnimationSystemComponent@coregame@@QEAAPEAVMixer@puppet@@XZ")) : nullptr;
		void* fnAnimPost = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?updatePostPhysics@AnimationSystemComponent@coregame@@AEAAXXZ")) : nullptr;
		void* fnGetAvatar = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?getAvatarObject@ClientPlayerController@coregame@@QEAAPEAVEntityState@2@XZ")) : nullptr;
		void* fnFindSock = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?findAttachmentSocket@AttachmentSocketComponentState@coregame@@SAPEAV12@PEAVEntityState@2@PEBD@Z")) : nullptr;
		gSockIsActive = hCore ? reinterpret_cast<SockIsActiveFn>(GetProcAddress(hCore, "?isActive@AttachmentSocketComponentState@coregame@@QEBA_NXZ")) : nullptr;

		log::Info("HeadphoneAnimBridge v0.4.3 (Stage 2B-1): puppet=%p core=%p Clip=%p SetClip=%p ACL=%p SetBool=%p FindBone=%p BoneName=%p ClipLoad=%p AllocSrc=%p EvalPost=%p AnimPost=%p Avatar=%p FindSock=%p (EnableHeadphoneAnim=%d)",
			static_cast<void*>(hPuppet), static_cast<void*>(hCore),
			fnClipCtor, fnSetClip, fnSampleAcl, fnSetBool, fnFindBone, fnBoneName,
			fnClipLoad, fnAllocSrc, fnEvalPost, fnAnimPost, fnGetAvatar, fnFindSock,
			experimentalEnabled ? 1 : 0);

		int hooks = 0;
		if (experimentalEnabled)
		{
			if (fnGetMixer && MH_CreateHook(fnGetMixer, reinterpret_cast<void*>(&HookGetMixer), reinterpret_cast<void**>(&gOrigGetMixer)) == MH_OK)
			{ MH_EnableHook(fnGetMixer); ++hooks; }
			if (fnEvalPost && MH_CreateHook(fnEvalPost, reinterpret_cast<void*>(&HookMixerEvalPostPhysics), reinterpret_cast<void**>(&gOrigMixerEvalPost)) == MH_OK)
			{ MH_EnableHook(fnEvalPost); ++hooks; }
			if (fnAnimPost && MH_CreateHook(fnAnimPost, reinterpret_cast<void*>(&HookAnimUpdatePostPhysics), reinterpret_cast<void**>(&gOrigAnimUpdatePost)) == MH_OK)
			{ MH_EnableHook(fnAnimPost); ++hooks; }
			if (fnGetAvatar && MH_CreateHook(fnGetAvatar, reinterpret_cast<void*>(&HookGetAvatarObject), reinterpret_cast<void**>(&gOrigGetAvatar)) == MH_OK)
			{ MH_EnableHook(fnGetAvatar); ++hooks; }
			if (fnFindSock && MH_CreateHook(fnFindSock, reinterpret_cast<void*>(&HookFindAttachmentSocket), reinterpret_cast<void**>(&gOrigFindSocket)) == MH_OK)
			{ MH_EnableHook(fnFindSock); ++hooks; }
			if (fnClipLoad && MH_CreateHook(fnClipLoad, reinterpret_cast<void*>(&HookClipResourceLoad), reinterpret_cast<void**>(&gOrigClipLoad)) == MH_OK)
			{ MH_EnableHook(fnClipLoad); ++hooks; }
			if (fnAllocSrc && MH_CreateHook(fnAllocSrc, reinterpret_cast<void*>(&HookMixerAllocateSource), reinterpret_cast<void**>(&gOrigAllocSrc)) == MH_OK)
			{ MH_EnableHook(fnAllocSrc); ++hooks; }
			if (hooks > 0)
				log::Info("Stage2B-1 read-only discovery ACTIVE (%d hooks; zero animation writes; safe click SFX active).", hooks);
		}
		mExperimentalActive = false; // Stage 2B-2 writes only after live Stage 2B-1 socket/clip/category logs confirm exact targets.
		return true;
	}

	void HeadphoneAnimBridge::TriggerPutOn()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: PUT_ON requested (target: andro_m09_use_walkman_stand.binanimclip + ahti_headset.binfbx; Stage2B1_hooks=%d)",
			(gOrigGetMixer ? 1 : 0) + (gOrigMixerEvalPost ? 1 : 0) + (gOrigAnimUpdatePost ? 1 : 0) +
			(gOrigGetAvatar ? 1 : 0) + (gOrigFindSocket ? 1 : 0) + (gOrigClipLoad ? 1 : 0) + (gOrigAllocSrc ? 1 : 0));
	}

	void HeadphoneAnimBridge::TriggerTakeOff()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: TAKE_OFF requested (target: andro_m09_take_off_walkman_stand.binanimclip; Stage2B1_hooks=%d)",
			(gOrigGetMixer ? 1 : 0) + (gOrigMixerEvalPost ? 1 : 0) + (gOrigAnimUpdatePost ? 1 : 0) +
			(gOrigGetAvatar ? 1 : 0) + (gOrigFindSocket ? 1 : 0) + (gOrigClipLoad ? 1 : 0) + (gOrigAllocSrc ? 1 : 0));
	}
}
