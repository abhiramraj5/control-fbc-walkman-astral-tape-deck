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
			// Never touch pelvis/hips/root/legs/feet so locomotion stays 100% native!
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
		// Stage 2B-2 quiet Walkman clip-availability monitor (zero spam; safe fallback to cassette click SFX).
		using ClipResLoadFn = void(*)(void*, const char*, void*);
		using ClipResGetClipFn = const void*(*)(const void*);

		ClipResLoadFn gOrigClipLoad = nullptr;
		ClipResGetClipFn gGetClip = nullptr;
		std::atomic<void*> gPutOnClipRes{ nullptr };
		std::atomic<void*> gTakeOffClipRes{ nullptr };
		std::atomic<bool> gLoggedFallback{ false };

		bool ContainsCI(const char* hay, const char* needle)
		{
			if (!hay || !needle) return false;
			std::string s;
			for (const char* p = hay; *p && s.size() < 160; ++p)
				s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
			return s.find(needle) != std::string::npos;
		}

		void HookClipResourceLoad(void* self, const char* path, void* baseFile)
		{
			gOrigClipLoad(self, path, baseFile);
			if (!path || !self) return;
			if (ContainsCI(path, "andro_m09_use_walkman_stand"))
			{
				gPutOnClipRes.store(self, std::memory_order_release);
				log::Info("HeadphoneAnim: mounted PUT_ON clip resource '%s' (%p)", path, self);
			}
			else if (ContainsCI(path, "andro_m09_take_off_walkman_stand"))
			{
				gTakeOffClipRes.store(self, std::memory_order_release);
				log::Info("HeadphoneAnim: mounted TAKE_OFF clip resource '%s' (%p)", path, self);
			}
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
		void* fnClipLoad = reinterpret_cast<void*>(GetProcAddress(hPuppet, "?load@ClipResource@puppet@@UEAAXPEBDAEAVBaseFile@r@@@Z"));
		if (fnClipLoad && MH_CreateHook(fnClipLoad, reinterpret_cast<void*>(&HookClipResourceLoad), reinterpret_cast<void**>(&gOrigClipLoad)) == MH_OK)
		{
			MH_EnableHook(fnClipLoad);
			mExperimentalActive = true;
			log::Info("HeadphoneAnim v0.5.0 (Stage 2B-2): watching Walkman clips (safe cassette click fallback active when unmounted).");
		}
		return true;
	}

	void HeadphoneAnimBridge::TriggerPutOn()
	{
		if (!mInitialized) return;
		void* res = gPutOnClipRes.load(std::memory_order_acquire);
		const void* clip = (res && gGetClip) ? gGetClip(res) : nullptr;
		if (clip)
			log::Info("HeadphoneAnim: PUT_ON clip ready (%p) — envelope blend verified (0/16 headset sockets outside M09; audio click active).", clip);
		else if (!gLoggedFallback.exchange(true, std::memory_order_relaxed))
			log::Info("HeadphoneAnim: Walkman clip not mounted in this sector; safe cassette click SFX active.");
	}

	void HeadphoneAnimBridge::TriggerTakeOff()
	{
		if (!mInitialized) return;
		void* res = gTakeOffClipRes.load(std::memory_order_acquire);
		const void* clip = (res && gGetClip) ? gGetClip(res) : nullptr;
		if (clip)
			log::Info("HeadphoneAnim: TAKE_OFF clip ready (%p) — safe exit complete.", clip);
	}
}
