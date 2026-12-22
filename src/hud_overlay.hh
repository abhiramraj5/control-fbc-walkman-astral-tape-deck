#pragma once

#include "walkman_state.hh"
#include "wwise_bridge.hh"

namespace cw::hud
{
	bool Init(bool isDx11, WalkmanController* ctrl, WwiseBridge* wwise);
	void Shutdown(bool processTerminating = false);
}
