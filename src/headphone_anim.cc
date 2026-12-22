#include "headphone_anim.hh"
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
		using GetMixerFn = void*(*)(void*);
		using UpdatePostPhysFn = void(*)(void*);
		using EvalPostPhysFn = void(*)(void*, float, bool);
		using GetAvatarFn = void*(*)(void*);
		using GetUIntFn = uint32_t(*)(void*);
		using GetIntFn = int(*)(void*);

		GetMixerFn gOrigGetMixer = nullptr;
		UpdatePostPhysFn gOrigAnimUpdatePost = nullptr;
		EvalPostPhysFn gOrigMixerEvalPost = nullptr;
		GetAvatarFn gOrigGetAvatar = nullptr;
		GetUIntFn gMixerGetGraphCount = nullptr;
		GetIntFn gMixerGetSourceCount = nullptr;

		std::mutex gProbeMutex;
		std::atomic<int> gLoggedMixers{ 0 };
		std::atomic<int> gLoggedAvatars{ 0 };
		std::atomic<int> gLoggedAnimSys{ 0 };
		uintptr_t gSeenMixers[6]{};
		uintptr_t gLastAvatarPtr = 0;
		uintptr_t gLastAnimSysPtr = 0;
		thread_local void* tActiveAnimSys = nullptr;

		bool HasSeenMixer(uintptr_t ptr)
		{
			for (uintptr_t p : gSeenMixers) if (p == ptr) return true;
			return false;
		}

		// Stage 2A v2: Strictly READ-ONLY observers of Control's per-frame animation & player avatar hooks.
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
			log::Info("Stage2A v2 [%d] (%s): owner=%p -> puppet::Mixer=%p graphs=%u sources=%d",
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
					log::Info("Stage2A v2 AnimSys [%d]: AnimationSystemComponent=%p", slot, self);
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
					log::Info("Stage2A v2 PlayerAvatar [%d]: ClientPlayerController=%p -> EntityState=%p", slot, self, ent);
				}
			}
			return ent;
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
		gMixerGetGraphCount = hPuppet ? reinterpret_cast<GetUIntFn>(GetProcAddress(hPuppet, "?getGraphCount@Mixer@puppet@@QEBAIXZ")) : nullptr;
		gMixerGetSourceCount = hPuppet ? reinterpret_cast<GetIntFn>(GetProcAddress(hPuppet, "?getSourceCount@Mixer@puppet@@QEBAHXZ")) : nullptr;

		void* fnGetMixer = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?getMixer@AnimationSystemComponent@coregame@@QEAAPEAVMixer@puppet@@XZ")) : nullptr;
		void* fnAnimPost = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?updatePostPhysics@AnimationSystemComponent@coregame@@AEAAXXZ")) : nullptr;
		void* fnGetAvatar = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?getAvatarObject@ClientPlayerController@coregame@@QEAAPEAVEntityState@2@XZ")) : nullptr;
		void* fnFindSock = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?findAttachmentSocket@AttachmentSocketComponentState@coregame@@SAPEAV12@PEAVEntityState@2@PEBD@Z")) : nullptr;

		log::Info("HeadphoneAnimBridge v0.3.1 probe: puppet=%p core=%p Clip=%p SetClip=%p ACL=%p SetBool=%p FindBone=%p BoneName=%p GetMixer=%p EvalPost=%p AnimPost=%p Avatar=%p FindSock=%p (EnableHeadphoneAnim=%d)",
			static_cast<void*>(hPuppet), static_cast<void*>(hCore),
			fnClipCtor, fnSetClip, fnSampleAcl, fnSetBool, fnFindBone, fnBoneName,
			fnGetMixer, fnEvalPost, fnAnimPost, fnGetAvatar, fnFindSock,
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
			if (hooks > 0)
				log::Info("Stage2A v2 read-only observers ACTIVE (%d hooks; zero animation writes; safe click SFX active).", hooks);
		}
		mExperimentalActive = false; // Stage 2B writes only after live Stage 2A v2 Mixer/Avatar pointers are confirmed.
		return true;
	}

	void HeadphoneAnimBridge::TriggerPutOn()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: PUT_ON requested (target: andro_m09_use_walkman_stand.binanimclip + ahti_headset.binfbx; Stage2A_hooks=%d)",
			(gOrigGetMixer ? 1 : 0) + (gOrigMixerEvalPost ? 1 : 0) + (gOrigAnimUpdatePost ? 1 : 0) + (gOrigGetAvatar ? 1 : 0));
	}

	void HeadphoneAnimBridge::TriggerTakeOff()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: TAKE_OFF requested (target: andro_m09_take_off_walkman_stand.binanimclip; Stage2A_hooks=%d)",
			(gOrigGetMixer ? 1 : 0) + (gOrigMixerEvalPost ? 1 : 0) + (gOrigAnimUpdatePost ? 1 : 0) + (gOrigGetAvatar ? 1 : 0));
	}
}
