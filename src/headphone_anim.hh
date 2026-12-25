#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cw
{
	enum class AnimPhase : int
	{
		Idle = 0,
		PutOnBlend = 1,
		TakeOffBlend = 2
	};

	struct AnimEnvelopeResult
	{
		float weight01 = 0.0f;
		float clipTimeSec = 0.0f;
		bool headsetVisible = false;
		bool finished = false;
	};

	// Safe blend envelope (0.18s ease-in, hold, 0.22s ease-out; auto-cancels in combat/maze).
	AnimEnvelopeResult EvalWalkmanAnimEnvelope(AnimPhase phase, float elapsedSec, float clipDurationSec, bool combatOrMazeActive);

	// Upper-body bone mask builder: strictly 0 on pelvis/hips/root/legs/feet so locomotion never freezes!
	std::vector<uint8_t> BuildUpperBodyBoneMask(const std::vector<std::string>& boneNames);

	// Stage 2B-2 live Walkman animation driver (uses exact disassembled puppet_rmdwin10_f.dll ABI):
	//  - Plays andro_m09_use_walkman_stand.binanimclip on approach (<5m to SHUM 1/2 or Jukebox)
	//  - Plays andro_m09_take_off_walkman_stand.binanimclip on [X] close or match end
	//  - Safely runs on the animation thread inside Mixer::evaluatePostPhysics with zero leaks/freezes.
	class HeadphoneAnimBridge
	{
	public:
		bool Init(bool isDx11, bool experimentalEnabled);
		void TriggerPutOn();
		void TriggerTakeOff();
		void CancelImmediate();
		bool IsPlayingAnim() const;
		bool IsAnimReady() const { return mExperimentalActive; }

	private:
		bool mInitialized = false;
		bool mExperimentalActive = false;
	};
}
