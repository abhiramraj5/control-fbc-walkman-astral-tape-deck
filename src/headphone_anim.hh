#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cw
{
	// Pure testable math for Stage 2B-2 Walkman upper-body animation blend envelope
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

	// Pure testable upper-body bone mask builder: strictly 0.0 on pelvis/legs/feet so locomotion never freezes!
	std::vector<uint8_t> BuildUpperBodyBoneMask(const std::vector<std::string>& boneNames);

	// Phase 2 modular animation bridge:
	// Stage 2B-1 read-only discovery of Jesse's exact EntityState*, Mixer*, AttachmentSocket names,
	// ClipResource::load paths, and Mixer::allocateSource category integers.
	class HeadphoneAnimBridge
	{
	public:
		bool Init(bool isDx11, bool experimentalEnabled);
		void TriggerPutOn();
		void TriggerTakeOff();
		bool IsAnimReady() const { return mExperimentalActive; }

	private:
		bool mInitialized = false;
		bool mExperimentalActive = false;
	};
}
