#include "config.hh"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace cw
{
	namespace
	{
		std::wstring Utf8ToWide(const std::string& s)
		{
			if (s.empty()) return {};
			int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
			if (n <= 0) return {};
			std::wstring w(n, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
			return w;
		}

		std::string WideToUtf8(const std::wstring& w)
		{
			if (w.empty()) return {};
			int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
			if (n <= 0) return {};
			std::string s(n, '\0');
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
			return s;
		}

		int ReadVk(const std::wstring& ini, const wchar_t* key, int defVal)
		{
			wchar_t buf[64]{};
			GetPrivateProfileStringW(L"Walkman", key, L"", buf, 64, ini.c_str());
			if (!buf[0]) return defVal;
			wchar_t* endp = nullptr;
			long v = std::wcstol(buf, &endp, 0);
			if (endp == buf || v <= 0 || v >= 255) return defVal;
			// Block 'F' (0x46 = Interact) and F1..F12 (0x70..0x7B) to honor user design rules.
			if (v == 0x46 || (v >= VK_F1 && v <= VK_F12)) return defVal;
			return static_cast<int>(v);
		}
	}

	WalkmanConfig LoadConfig(const std::wstring& iniPath)
	{
		WalkmanConfig c;
		if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			SaveConfig(iniPath, c);
			return c;
		}
		c.toggleKeyVk = ReadVk(iniPath, L"ToggleKeyVk", 0x48);
		c.stopKeyVk = ReadVk(iniPath, L"StopKeyVk", 0x58);
		c.volume = std::clamp<int>(GetPrivateProfileIntW(L"Walkman", L"Volume", 60, iniPath.c_str()), 0, 100);
		c.shuffle = GetPrivateProfileIntW(L"Walkman", L"Shuffle", 1, iniPath.c_str()) != 0;
		int rep = GetPrivateProfileIntW(L"Walkman", L"RepeatMode", 0, iniPath.c_str());
		c.repeat = (rep >= 0 && rep <= 2) ? static_cast<RepeatMode>(rep) : RepeatMode::All;
		int pb = GetPrivateProfileIntW(L"Walkman", L"PauseBehavior", 0, iniPath.c_str());
		c.pauseBehavior = (pb >= 0 && pb <= 2) ? static_cast<PauseBehavior>(pb) : PauseBehavior::Duck25;
		c.clickSfx = GetPrivateProfileIntW(L"Walkman", L"ClickSfx", 1, iniPath.c_str()) != 0;
		c.gamepadCombo = GetPrivateProfileIntW(L"Walkman", L"GamepadCombo", 1, iniPath.c_str()) != 0;
		c.enableHeadphoneAnim = GetPrivateProfileIntW(L"Walkman", L"EnableHeadphoneAnim", 0, iniPath.c_str()) != 0;
		c.muteAmbientGameMusic = GetPrivateProfileIntW(L"Walkman", L"MuteAmbientGameMusic", 1, iniPath.c_str()) != 0;
		c.suppressEerieAmbient = GetPrivateProfileIntW(L"Walkman", L"SuppressEerieAmbient", 1, iniPath.c_str()) != 0;

		wchar_t buf[128]{};
		GetPrivateProfileStringW(L"Walkman", L"AutoMinimizeSec", L"4.0", buf, 128, iniPath.c_str());
		double am = std::wcstod(buf, nullptr);
		c.autoMinimizeSec = static_cast<float>(std::clamp(am, 1.0, 30.0));

		GetPrivateProfileStringW(L"Walkman", L"DuckLevel", L"0.0", buf, 128, iniPath.c_str());
		double dl = std::wcstod(buf, nullptr);
		c.duckLevel = static_cast<float>(std::clamp(dl, 0.0, 0.5));

		GetPrivateProfileStringW(L"Walkman", L"OverlayScale", L"1.0", buf, 128, iniPath.c_str());
		double sc = std::wcstod(buf, nullptr);
		c.overlayScale = static_cast<float>(std::clamp(sc <= 0.0 ? 1.0 : sc, 0.75, 1.75));

		GetPrivateProfileStringW(L"Walkman", L"MaxOutputGain", L"0.90", buf, 128, iniPath.c_str());
		double mg = std::wcstod(buf, nullptr);
		c.maxOutputGain = static_cast<float>(std::clamp(mg <= 0.0 ? 0.90 : mg, 0.50, 1.00));

		GetPrivateProfileStringW(L"Walkman", L"LastPlaylist", L"All", buf, 128, iniPath.c_str());
		std::string lp = WideToUtf8(buf);
		if (!lp.empty()) c.lastPlaylist = lp;
		return c;
	}

	bool SaveConfig(const std::wstring& iniPath, const WalkmanConfig& c)
	{
		char buf[1024]{};
		int n = std::snprintf(buf, sizeof(buf),
			"; ControlWalkman v0.4.0 configuration (razzprime23, MIT License)\r\n"
			"; Drop your own .mp3/.flac/.wav/.ogg/.m4a songs into plugins\\ControlWalkman\\Music\\<Playlist>\\\r\n"
			"[Walkman]\r\n"
			"; Virtual-key hex codes (default 0x48 = H, 0x58 = X; F and F1-F12 are reserved/blocked)\r\n"
			"ToggleKeyVk=0x%02X\r\n"
			"StopKeyVk=0x%02X\r\n"
			"Volume=%d\r\n"
			"Shuffle=%d\r\n"
			"RepeatMode=%d\r\n"
			"AutoMinimizeSec=%.1f\r\n"
			"; DuckLevel: 0.0 = full mute around voices/radios/records/projectors, 0.15 = soft duck\r\n"
			"DuckLevel=%.2f\r\n"
			"; PauseBehavior: 0 = Duck25, 1 = Mute, 2 = KeepFull\r\n"
			"PauseBehavior=%d\r\n"
			"ClickSfx=%d\r\n"
			"; GamepadCombo: 1 = LB + D-Pad Left toggles Walkman\r\n"
			"GamepadCombo=%d\r\n"
			"; Phase 2 experimental headphone clip probe (0 = safe click SFX + telemetry only)\r\n"
			"EnableHeadphoneAnim=%d\r\n"
			"MuteAmbientGameMusic=%d\r\n"
			"SuppressEerieAmbient=%d\r\n"
			"MaxOutputGain=%.2f\r\n"
			"OverlayScale=%.2f\r\n"
			"LastPlaylist=%s\r\n",
			c.toggleKeyVk, c.stopKeyVk,
			std::clamp(c.volume, 0, 100),
			c.shuffle ? 1 : 0,
			static_cast<int>(c.repeat),
			std::clamp(static_cast<double>(c.autoMinimizeSec), 1.0, 30.0),
			std::clamp(static_cast<double>(c.duckLevel), 0.0, 0.5),
			static_cast<int>(c.pauseBehavior),
			c.clickSfx ? 1 : 0,
			c.gamepadCombo ? 1 : 0,
			c.enableHeadphoneAnim ? 1 : 0,
			c.muteAmbientGameMusic ? 1 : 0,
			c.suppressEerieAmbient ? 1 : 0,
			std::clamp(static_cast<double>(c.maxOutputGain), 0.50, 1.00),
			std::clamp(static_cast<double>(c.overlayScale), 0.75, 1.75),
			c.lastPlaylist.empty() ? "All" : c.lastPlaylist.c_str());
		if (n <= 0 || static_cast<size_t>(n) >= sizeof(buf)) return false;

		HANDLE h = CreateFileW(iniPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		bool ok = WriteFile(h, buf, static_cast<DWORD>(n), &written, nullptr) && written == static_cast<DWORD>(n);
		CloseHandle(h);
		(void)Utf8ToWide;
		return ok;
	}
}
