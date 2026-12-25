#include "config.hh"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace cw
{
	WalkmanConfig LoadConfig(const std::wstring& iniPath)
	{
		WalkmanConfig c;
		if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			SaveConfig(iniPath, c);
			return c;
		}
		c.volume = std::clamp<int>(GetPrivateProfileIntW(L"Walkman", L"Volume", kVolPresetBalanced, iniPath.c_str()), 0, 100);
		int rep = GetPrivateProfileIntW(L"Walkman", L"RepeatMode", 0, iniPath.c_str());
		c.repeat = (rep == 1) ? RepeatMode::Off : RepeatMode::All;
		int pb = GetPrivateProfileIntW(L"Walkman", L"PauseBehavior", 1, iniPath.c_str());
		c.pauseBehavior = (pb >= 0 && pb <= 2) ? static_cast<PauseBehavior>(pb) : PauseBehavior::Mute;
		c.clickSfx = GetPrivateProfileIntW(L"Walkman", L"ClickSfx", 1, iniPath.c_str()) != 0;
		c.enableHeadphoneAnim = GetPrivateProfileIntW(L"Walkman", L"EnableHeadphoneAnim", 1, iniPath.c_str()) != 0;
		c.muteAmbientGameMusic = GetPrivateProfileIntW(L"Walkman", L"MuteAmbientGameMusic", 1, iniPath.c_str()) != 0;

		wchar_t buf[128]{};
		GetPrivateProfileStringW(L"Walkman", L"ProximityOpenMeters", L"5.0", buf, 128, iniPath.c_str());
		c.proximityOpenMeters = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 1.5, 10.0));

		GetPrivateProfileStringW(L"Walkman", L"ProximityCloseMeters", L"5.8", buf, 128, iniPath.c_str());
		const float rawClose = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 2.0, 12.0));
		c.proximityCloseMeters = std::max(rawClose, c.proximityOpenMeters + 0.5f);

		GetPrivateProfileStringW(L"Walkman", L"AnimLeadDelaySec", L"1.4", buf, 128, iniPath.c_str());
		c.animLeadDelaySec = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 0.3, 4.0));

		GetPrivateProfileStringW(L"Walkman", L"ArcadeIntroDelaySec", L"3.0", buf, 128, iniPath.c_str());
		c.arcadeIntroDelaySec = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 0.5, 10.0));

		GetPrivateProfileStringW(L"Walkman", L"FadeInSec", L"1.5", buf, 128, iniPath.c_str());
		c.fadeInSec = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 0.2, 5.0));

		GetPrivateProfileStringW(L"Walkman", L"FadeOutSec", L"1.2", buf, 128, iniPath.c_str());
		c.fadeOutSec = static_cast<float>(std::clamp(std::wcstod(buf, nullptr), 0.2, 5.0));

		GetPrivateProfileStringW(L"Walkman", L"OverlayScale", L"1.0", buf, 128, iniPath.c_str());
		double sc = std::wcstod(buf, nullptr);
		c.overlayScale = static_cast<float>(std::clamp(sc <= 0.0 ? 1.0 : sc, 0.75, 1.75));

		GetPrivateProfileStringW(L"Walkman", L"MaxOutputGain", L"0.75", buf, 128, iniPath.c_str());
		double mg = std::wcstod(buf, nullptr);
		c.maxOutputGain = static_cast<float>(std::clamp(mg <= 0.0 ? 0.75 : mg, 0.40, 0.90));
		return c;
	}

	bool SaveConfig(const std::wstring& iniPath, const WalkmanConfig& c)
	{
		char buf[1280]{};
		int n = std::snprintf(buf, sizeof(buf),
			"; FBC Walkman: Astral Tape Deck v0.7.0 (razzprime23, MIT License)\r\n"
			"; STRICTLY exclusive to SHUM 1, SHUM 2 (all arcade modes EXCEPT Ashtray Maze), and Jukebox (Expeditions)\r\n"
			"; Strict ordered queue (NO shuffle!). Auto-plays Walkman animation + opens picker ONLY within 5m!\r\n"
			"; Drop your own .mp3/.flac/.wav/.ogg/.m4a songs into plugins\\ControlWalkman\\Music\\<AnyFolder>\\\r\n"
			"[Walkman]\r\n"
			"; Recommended SFX-safe volume presets: Quiet=35, Balanced=55 (default), Loud=75\r\n"
			"Volume=%d\r\n"
			"; RepeatMode: 0 = Loop selected queue (All), 1 = Play queue once (Off)\r\n"
			"RepeatMode=%d\r\n"
			"ProximityOpenMeters=%.1f\r\n"
			"ProximityCloseMeters=%.1f\r\n"
			"; Put-on Walkman animation lead time before opening the song queue picker\r\n"
			"AnimLeadDelaySec=%.1f\r\n"
			"ArcadeIntroDelaySec=%.1f\r\n"
			"FadeInSec=%.1f\r\n"
			"FadeOutSec=%.1f\r\n"
			"; PauseBehavior: 0 = Duck25, 1 = Mute, 2 = KeepFull\r\n"
			"PauseBehavior=%d\r\n"
			"ClickSfx=%d\r\n"
			"; Stage 2B-2 live Walkman put-on / take-off animation (1=ON w/ safe fallback, 0=click SFX only)\r\n"
			"EnableHeadphoneAnim=%d\r\n"
			"MuteAmbientGameMusic=%d\r\n"
			"MaxOutputGain=%.2f\r\n"
			"OverlayScale=%.2f\r\n",
			std::clamp(c.volume, 0, 100),
			(c.repeat == RepeatMode::Off) ? 1 : 0,
			std::clamp(static_cast<double>(c.proximityOpenMeters), 1.5, 10.0),
			std::clamp(static_cast<double>(std::max(c.proximityCloseMeters, c.proximityOpenMeters + 0.5f)), 2.0, 12.0),
			std::clamp(static_cast<double>(c.animLeadDelaySec), 0.3, 4.0),
			std::clamp(static_cast<double>(c.arcadeIntroDelaySec), 0.5, 10.0),
			std::clamp(static_cast<double>(c.fadeInSec), 0.2, 5.0),
			std::clamp(static_cast<double>(c.fadeOutSec), 0.2, 5.0),
			static_cast<int>(c.pauseBehavior),
			c.clickSfx ? 1 : 0,
			c.enableHeadphoneAnim ? 1 : 0,
			c.muteAmbientGameMusic ? 1 : 0,
			std::clamp(static_cast<double>(c.maxOutputGain), 0.40, 0.90),
			std::clamp(static_cast<double>(c.overlayScale), 0.75, 1.75));
		if (n <= 0 || static_cast<size_t>(n) >= sizeof(buf)) return false;

		HANDLE h = CreateFileW(iniPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		bool ok = WriteFile(h, buf, static_cast<DWORD>(n), &written, nullptr) && written == static_cast<DWORD>(n);
		CloseHandle(h);
		return ok;
	}
}
