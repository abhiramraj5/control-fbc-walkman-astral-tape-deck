#include "headphone_anim.hh"
#include "log.hh"
#include "MinHook.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>

namespace cw
{
	namespace
	{
		using GetMixerFn = void*(*)(void*);
		GetMixerFn gOrigGetMixer = nullptr;
		std::atomic<int> gLoggedMixers{ 0 };
		uintptr_t gLastMixerPtr = 0;

		// Stage 2A: Strictly READ-ONLY observer of coregame::AnimationSystemComponent::getMixer().
		// Logs live (component, mixer) pointers once per character without mutating a single byte.
		void* HookGetMixer(void* self)
		{
			void* mixer = gOrigGetMixer(self);
			if (mixer && reinterpret_cast<uintptr_t>(mixer) != gLastMixerPtr)
			{
				const int slot = gLoggedMixers.fetch_add(1, std::memory_order_relaxed);
				if (slot < 6)
				{
					gLastMixerPtr = reinterpret_cast<uintptr_t>(mixer);
					log::Info("Stage2A Probe [%d]: AnimationSystemComponent=%p -> puppet::Mixer=%p", slot, self, mixer);
				}
			}
			return mixer;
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
		void* fnGetMixer = hCore ? reinterpret_cast<void*>(GetProcAddress(hCore, "?getMixer@AnimationSystemComponent@coregame@@QEAAPEAVMixer@puppet@@XZ")) : nullptr;

		log::Info("HeadphoneAnimBridge v0.2.0 probe: puppet=%p core=%p Clip=%p SetClip=%p ACL=%p SetBool=%p FindBone=%p BoneName=%p GetMixer=%p (EnableHeadphoneAnim=%d)",
			static_cast<void*>(hPuppet), static_cast<void*>(hCore),
			fnClipCtor, fnSetClip, fnSampleAcl, fnSetBool, fnFindBone, fnBoneName, fnGetMixer,
			experimentalEnabled ? 1 : 0);

		if (experimentalEnabled && fnGetMixer)
		{
			if (MH_CreateHook(fnGetMixer, reinterpret_cast<void*>(&HookGetMixer), reinterpret_cast<void**>(&gOrigGetMixer)) == MH_OK)
			{
				MH_EnableHook(fnGetMixer);
				log::Info("Stage2A read-only getMixer observer ACTIVE (zero animation writes; safe fallback click SFX active).");
			}
		}
		mExperimentalActive = false; // Stage 2B writes only after live Stage 2A bone/mixer telemetry is confirmed.
		return true;
	}

	void HeadphoneAnimBridge::TriggerPutOn()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: PUT_ON requested (target: andro_m09_use_walkman_stand.binanimclip + ahti_headset.binfbx; Stage2A=%d)", gOrigGetMixer ? 1 : 0);
	}

	void HeadphoneAnimBridge::TriggerTakeOff()
	{
		if (!mInitialized) return;
		log::Info("HeadphoneAnim: TAKE_OFF requested (target: andro_m09_take_off_walkman_stand.binanimclip; Stage2A=%d)", gOrigGetMixer ? 1 : 0);
	}
}
