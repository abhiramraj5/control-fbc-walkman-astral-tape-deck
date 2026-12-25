#include "log.hh"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace cw::log
{
	namespace
	{
		std::mutex gMutex;
		FILE* gFile = nullptr;

		void WriteLine(const char* level, const char* fmt, va_list ap)
		{
			std::lock_guard<std::mutex> lock(gMutex);
			if (!gFile) return;
			SYSTEMTIME st{};
			GetLocalTime(&st);
			std::fprintf(gFile, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ",
				st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level);
			std::vfprintf(gFile, fmt, ap);
			std::fputc('\n', gFile);
			std::fflush(gFile);
		}
	}

	void Init(const wchar_t* logPath, const wchar_t* prevLogPath)
	{
		std::lock_guard<std::mutex> lock(gMutex);
		if (gFile) { std::fclose(gFile); gFile = nullptr; }
		if (logPath && prevLogPath && GetFileAttributesW(logPath) != INVALID_FILE_ATTRIBUTES)
			MoveFileExW(logPath, prevLogPath, MOVEFILE_REPLACE_EXISTING);
		if (logPath)
		{
			gFile = _wfopen(logPath, L"wb");
			if (gFile)
			{
				std::fprintf(gFile, "=== FBC Walkman: Astral Tape Deck v0.7.0 (razzprime23, MIT License) ===\r\n");
				std::fflush(gFile);
			}
		}
	}

	void Shutdown(bool processTerminating)
	{
		if (processTerminating)
		{
			std::unique_lock<std::mutex> lock(gMutex, std::try_to_lock);
			if (lock.owns_lock() && gFile) { std::fclose(gFile); gFile = nullptr; }
			return;
		}
		std::lock_guard<std::mutex> lock(gMutex);
		if (gFile) { std::fclose(gFile); gFile = nullptr; }
	}

	void Info(const char* fmt, ...) { va_list ap; va_start(ap, fmt); WriteLine("INFO", fmt, ap); va_end(ap); }
	void Warn(const char* fmt, ...) { va_list ap; va_start(ap, fmt); WriteLine("WARN", fmt, ap); va_end(ap); }
	void Error(const char* fmt, ...) { va_list ap; va_start(ap, fmt); WriteLine("ERR ", fmt, ap); va_end(ap); }
}
