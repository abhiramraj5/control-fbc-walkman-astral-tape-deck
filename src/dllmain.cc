#include "audio.hh"
#include "headphone_anim.hh"
#include "hud_overlay.hh"
#include "log.hh"
#include "MinHook.h"
#include "walkman_state.hh"
#include "wwise_bridge.hh"

#include <Windows.h>
#include <atomic>
#include <string>

namespace
{
	cw::AudioEngine* gAudio = nullptr;
	cw::HeadphoneAnimBridge* gAnim = nullptr;
	cw::WwiseBridge* gWwise = nullptr;
	cw::WalkmanController* gCtrl = nullptr;
	HANDLE gInitThread = nullptr;
	std::atomic<bool> gStopping{ false };

	std::wstring GetPluginDataDir()
	{
		wchar_t exe[MAX_PATH]{};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		std::wstring dir(exe);
		size_t pos = dir.find_last_of(L'\\');
		if (pos != std::wstring::npos) dir.resize(pos);
		return dir + L"\\plugins\\ControlWalkman";
	}

	DWORD WINAPI InitWorker(LPVOID)
	{
		wchar_t exe[MAX_PATH]{};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		const wchar_t* name = wcsrchr(exe, L'\\');
		name = name ? name + 1 : exe;
		const bool isDx12 = _wcsicmp(name, L"Control_DX12.exe") == 0;
		const bool isDx11 = _wcsicmp(name, L"Control_DX11.exe") == 0;
		if (!isDx12 && !isDx11) return 0;

		std::wstring dataDir = GetPluginDataDir();
		CreateDirectoryW((dataDir.substr(0, dataDir.find_last_of(L'\\'))).c_str(), nullptr);
		CreateDirectoryW(dataDir.c_str(), nullptr);

		std::wstring logPath = dataDir + L"\\ControlWalkman.log";
		std::wstring prevLogPath = dataDir + L"\\ControlWalkman.prev.log";
		cw::log::Init(logPath.c_str(), prevLogPath.c_str());
		cw::log::Info("Attached to %ls (API=%s)", name, isDx11 ? "DX11" : "DX12");

		if (MH_Initialize() != MH_OK && MH_Initialize() != MH_ERROR_ALREADY_INITIALIZED)
		{
			cw::log::Error("MinHook initialization failed.");
			return 0;
		}

		gAudio = new cw::AudioEngine();
		if (!gAudio->Init())
		{
			cw::log::Error("AudioEngine init failed; continuing without audio.");
		}
		gAnim = new cw::HeadphoneAnimBridge();
		gCtrl = new cw::WalkmanController();
		gCtrl->Init(dataDir, gAudio, gAnim);
		const auto snap = gCtrl->GetSnapshot();
		gAnim->Init(isDx11, snap.config.enableHeadphoneAnim);

		gWwise = new cw::WwiseBridge();
		gWwise->Init(isDx11);

		cw::hud::Init(isDx11, gCtrl, gWwise);
		cw::log::Info("ControlWalkman v0.4.1 ready! In-game only: press H (or LB+D-Pad Left) for top-right Music Player; 3D prop auto-volume + occlusion EMA + CJK/Unicode + marquee active; Shift+H / [X] to stop.");
		return 0;
	}
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID lpvReserved)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(hinst);
		gInitThread = CreateThread(nullptr, 0, InitWorker, nullptr, 0, nullptr);
	}
	else if (reason == DLL_PROCESS_DETACH)
	{
		gStopping.store(true, std::memory_order_release);
		const bool terminating = (lpvReserved != nullptr);
		if (terminating)
		{
			if (gAudio) gAudio->PrepareProcessTermination();
			cw::hud::Shutdown(true);
			if (gWwise) gWwise->Shutdown(true);
			cw::log::Shutdown(true);
		}
		else
		{
			if (gInitThread) { WaitForSingleObject(gInitThread, 2000); CloseHandle(gInitThread); gInitThread = nullptr; }
			cw::hud::Shutdown(false);
			if (gWwise) { gWwise->Shutdown(false); delete gWwise; gWwise = nullptr; }
			if (gCtrl) { gCtrl->Shutdown(false); delete gCtrl; gCtrl = nullptr; }
			if (gAudio) { gAudio->Shutdown(); delete gAudio; gAudio = nullptr; }
			delete gAnim; gAnim = nullptr;
			MH_Uninitialize();
			cw::log::Shutdown(false);
		}
	}
	return TRUE;
}
