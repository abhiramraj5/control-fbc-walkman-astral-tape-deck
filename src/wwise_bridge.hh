#pragma once

#include "wwise_classifier.hh"
#include <vector>

namespace cw
{
	class WwiseBridge
	{
	public:
		bool Init(bool isDx11);
		void Shutdown(bool processTerminating = false);

		void SetGameMusicMuted(bool mute);
		bool IsReady() const { return mReady; }
		void DrainMatchEvents(std::vector<MatchEvent>& out);
		YieldStatus PollYield(bool windowMinimized, float openMeters, float closeMeters);

	private:
		bool mReady = false;
		bool mMutedState = false;
	};
}
