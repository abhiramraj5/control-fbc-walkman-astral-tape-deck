#pragma once

namespace cw
{
	// Phase 2 modular animation bridge:
	// Audits puppet_rmdwin10_f.dll / coregame_rmdwin10_f.dll exports safely and logs telemetry
	// for future live triggering of:
	//   - andro_m09_use_walkman_stand.binanimclip (Headphones ON)
	//   - andro_m09_take_off_walkman_stand.binanimclip (Headphones OFF)
	//   - ahti_headset.binfbx (3D headset prop)
	// Falls back gracefully to click SFX + immediate HUD open/close with zero crash risk.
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
