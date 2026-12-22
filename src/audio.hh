#pragma once

#include "library.hh"
#include <array>
#include <cstdint>

namespace cw
{
	struct PlaybackSnapshot
	{
		bool hasTrack = false;
		bool isPlaying = false;
		bool pausedByUser = false;
		bool pausedByGame = false;
		bool finishedNaturally = false;
		double positionSec = 0.0;
		double durationSec = 0.0;
		TrackInfo currentTrack;
		uint64_t trackChangeCounter = 0;
		std::array<float, 5> eqBars{}; // Live subtle 5-band visual waveform levels (0..1)
	};

	class AudioEngine
	{
	public:
		AudioEngine();
		~AudioEngine();

		bool Init();
		void Shutdown();
		void PrepareProcessTermination();

		bool PlayTrack(const TrackInfo& track);
		void Stop();
		void SetUserPaused(bool paused);
		void ToggleUserPaused();
		void SetGamePaused(bool paused);
		void SeekSeconds(double seconds);

		void SetUserVolume(float linear01);
		void SetMaxOutputGain(float cap01);
		void SetDucking(bool duck, float duckScale01);
		void PlayClickSfx(bool opening); // Synthesized Walkman cassette mechanical click (zero copyrighted audio)

		PlaybackSnapshot GetSnapshot();
		bool ConsumeNaturalFinish();
		static bool TestDecodeFileHead(const TrackInfo& track, uint32_t maxFrames = 4096);

	private:
		struct Impl;
		Impl* m = nullptr;
	};
}
