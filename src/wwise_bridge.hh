#pragma once

#include "wwise_classifier.hh"
#include <cstdint>

namespace cw
{
	class WwiseBridge
	{
	public:
		bool Init(bool isDx11);
		void Shutdown(bool processTerminating = false);

		void SetGameMusicMuted(bool mute);
		void SetEerieAmbientSuppressed(bool suppress);
		bool IsReady() const { return mReady; }
		bool IsDialogueActive() const;
		YieldStatus PollYield(bool gamePaused);

	private:
		bool mReady = false;
		bool mMutedState = false;
		bool mEerieSuppressed = false;
	};
}
