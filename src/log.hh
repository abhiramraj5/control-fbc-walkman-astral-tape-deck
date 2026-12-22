#pragma once

namespace cw::log
{
	void Init(const wchar_t* logPath, const wchar_t* prevLogPath = nullptr);
	void Shutdown(bool processTerminating = false);
	void Info(const char* fmt, ...);
	void Warn(const char* fmt, ...);
	void Error(const char* fmt, ...);
}
