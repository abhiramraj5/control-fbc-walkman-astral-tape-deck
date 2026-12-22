#include "library.hh"
#include "log.hh"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>

#include "dr_mp3.h"
#include "dr_flac.h"
#include "dr_wav.h"

extern "C" {
	typedef struct stb_vorbis stb_vorbis;
	extern stb_vorbis* stb_vorbis_open_filename(const char* filename, int* error, const void* alloc_buffer);
	extern float stb_vorbis_stream_length_in_seconds(stb_vorbis* f);
	extern void stb_vorbis_close(stb_vorbis* f);
}

namespace fs = std::filesystem;

namespace cw
{
	namespace
	{
		std::string WideToUtf8(const std::wstring& w)
		{
			if (w.empty()) return {};
			int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
			if (n <= 0) return {};
			std::string s(n, '\0');
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
			return s;
		}
		std::string ToLower(std::string s)
		{
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}
		std::string Trim(std::string s)
		{
			while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || std::isspace(static_cast<unsigned char>(s.back())))) s.pop_back();
			size_t b = 0; while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
			return s.substr(b);
		}
	}

	std::string CleanDisplayTitle(const std::string& raw)
	{
		// Normalize UTF-8 Fullwidth ASCII (U+FF01..U+FF5E, common in yt-dlp filenames) and ideographic space (U+3000)
		std::string s;
		s.reserve(raw.size());
		for (size_t i = 0; i < raw.size(); )
		{
			const unsigned char c0 = static_cast<unsigned char>(raw[i]);
			if (c0 == 0xEF && i + 2 < raw.size())
			{
				const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
				const unsigned char c2 = static_cast<unsigned char>(raw[i + 2]);
				const uint32_t cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
				if (cp >= 0xFF01u && cp <= 0xFF5Eu)
				{
					s.push_back(static_cast<char>(cp - 0xFEE0u));
					i += 3;
					continue;
				}
			}
			if (c0 == 0xE3 && i + 2 < raw.size() &&
				static_cast<unsigned char>(raw[i + 1]) == 0x80 &&
				static_cast<unsigned char>(raw[i + 2]) == 0x80)
			{
				s.push_back(' ');
				i += 3;
				continue;
			}
			if (c0 == 0xC2 && i + 1 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0xA0)
			{
				s.push_back(' ');
				i += 2;
				continue;
			}
			s.push_back(raw[i++]);
		}
		for (char& c : s) if (c == '_') c = ' ';
		// Remove [...] or (...) site/bitrate junk tags while preserving normal parentheses.
		for (char openC : { '[', '(' })
		{
			char closeC = (openC == '[') ? ']' : ')';
			size_t p = 0;
			while ((p = s.find(openC, p)) != std::string::npos)
			{
				size_t e = s.find(closeC, p + 1);
				if (e == std::string::npos) break;
				std::string low = ToLower(s.substr(p + 1, e - p - 1));
				if (low.find("kbps") != std::string::npos || low.find("isongs") != std::string::npos ||
					low.find("sensongs") != std::string::npos || low.find("y2meta") != std::string::npos ||
					low.find("spotify") != std::string::npos || low.find("official") != std::string::npos ||
					low.find("mp3") != std::string::npos)
				{
					s.erase(p, e - p + 1);
				}
				else p = e + 1;
			}
		}
		s = Trim(s);
		// Strip leading track numbers like "01 - " or "03. "
		size_t i = 0;
		while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
		if (i > 0 && i <= 3 && i < s.size() && (s[i] == '.' || s[i] == '-' || s[i] == ' '))
		{
			size_t j = i;
			while (j < s.size() && (s[j] == '.' || s[j] == '-' || s[j] == ' ')) ++j;
			if (j < s.size()) s = s.substr(j);
		}
		return Trim(s.empty() ? raw : s);
	}

	std::string CleanDisplayArtist(const std::string& raw)
	{
		std::string s = CleanDisplayTitle(raw);
		std::string low = ToLower(s);
		if (low.find("isongs") != std::string::npos || low.find("sensongs") != std::string::npos || low.find("unknown") != std::string::npos)
			return {};
		return s;
	}

	AudioFormat DetectAudioFormat(const std::wstring& path)
	{
		std::string ext = ToLower(WideToUtf8(fs::path(path).extension().wstring()));
		if (ext == ".mp3") return AudioFormat::Mp3;
		if (ext == ".flac") return AudioFormat::Flac;
		if (ext == ".wav") return AudioFormat::Wav;
		if (ext == ".ogg") return AudioFormat::Ogg;
		if (ext == ".m4a" || ext == ".aac") return AudioFormat::M4a;
		return AudioFormat::Unknown;
	}

	void EnsureDefaultMusicFolders(const std::wstring& musicRoot)
	{
		std::error_code ec;
		fs::create_directories(fs::path(musicRoot) / L"playlists", ec);
		bool hasUserSub = false;
		for (auto& e : fs::directory_iterator(musicRoot, ec))
		{
			if (e.is_directory() && ToLower(WideToUtf8(e.path().filename().wstring())) != "playlists")
				hasUserSub = true;
		}
		if (!hasUserSub) fs::create_directories(fs::path(musicRoot) / L"My_Playlist", ec);
		const fs::path info = fs::path(musicRoot) / L"PUT-YOUR-SONGS-HERE.txt";
		if (!fs::exists(info, ec))
		{
			std::ofstream ofs(info);
			ofs << "ControlWalkman Custom Music Folder (razzprime23, MIT License)\n"
			    << "Drop your own .mp3, .flac, .wav, .ogg, or .m4a files into any subfolder (e.g. My_Playlist\\).\n"
			    << "Zero copyrighted music is bundled. Press H (default) in-game to open the Walkman.\n";
		}
	}

	LibraryScanResult ScanMusicLibrary(const std::wstring& musicRoot)
	{
		LibraryScanResult res;
		std::error_code ec;
		if (!fs::exists(musicRoot, ec)) return res;
		const fs::path rootP(musicRoot);
		for (auto& entry : fs::recursive_directory_iterator(rootP, fs::directory_options::skip_permission_denied, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			fs::path rel = fs::relative(entry.path(), rootP, ec);
			std::string relUtf8 = WideToUtf8(rel.generic_wstring());
			if (ToLower(relUtf8).rfind("playlists/", 0) == 0) continue;

			AudioFormat fmt = DetectAudioFormat(entry.path().wstring());
			if (fmt == AudioFormat::Unknown)
			{
				std::string ext = ToLower(WideToUtf8(entry.path().extension().wstring()));
				if (ext != ".txt" && ext != ".ini" && ext != ".md") ++res.skippedIncompatible;
				continue;
			}
			TrackInfo ti;
			ti.path = entry.path().wstring();
			ti.relPathUtf8 = relUtf8;
			ti.filenameUtf8 = WideToUtf8(entry.path().filename().wstring());
			ti.format = fmt;
			ti.formatTag = (fmt == AudioFormat::Mp3) ? "MP3" : (fmt == AudioFormat::Flac) ? "FLAC"
				: (fmt == AudioFormat::Wav) ? "WAV" : (fmt == AudioFormat::Ogg) ? "OGG" : "M4A";
			ti.folder = rel.has_parent_path() ? WideToUtf8(rel.begin()->wstring()) : "General";
			ti.title = CleanDisplayTitle(WideToUtf8(entry.path().stem().wstring()));
			// Best-effort fast duration probe for non-M4A
			if (fmt == AudioFormat::Mp3)
			{
				drmp3 mp3{};
				if (drmp3_init_file_w(&mp3, ti.path.c_str(), nullptr))
				{
					uint64_t frames = drmp3_get_pcm_frame_count(&mp3);
					if (mp3.sampleRate > 0) ti.durationSec = static_cast<double>(frames) / static_cast<double>(mp3.sampleRate);
					drmp3_uninit(&mp3);
				}
			}
			else if (fmt == AudioFormat::Flac)
			{
				drflac* fl = drflac_open_file_w(ti.path.c_str(), nullptr);
				if (fl)
				{
					if (fl->sampleRate > 0) ti.durationSec = static_cast<double>(fl->totalPCMFrameCount) / static_cast<double>(fl->sampleRate);
					drflac_close(fl);
				}
			}
			else if (fmt == AudioFormat::Wav)
			{
				drwav w{};
				if (drwav_init_file_w(&w, ti.path.c_str(), nullptr))
				{
					if (w.sampleRate > 0) ti.durationSec = static_cast<double>(w.totalPCMFrameCount) / static_cast<double>(w.sampleRate);
					drwav_uninit(&w);
				}
			}
			else if (fmt == AudioFormat::Ogg)
			{
				int err = 0;
				stb_vorbis* vb = stb_vorbis_open_filename(WideToUtf8(ti.path).c_str(), &err, nullptr);
				if (vb) { ti.durationSec = static_cast<double>(stb_vorbis_stream_length_in_seconds(vb)); stb_vorbis_close(vb); }
			}
			if (std::find(res.folderNames.begin(), res.folderNames.end(), ti.folder) == res.folderNames.end())
				res.folderNames.push_back(ti.folder);
			res.tracks.push_back(std::move(ti));
		}
		std::sort(res.folderNames.begin(), res.folderNames.end());
		std::sort(res.tracks.begin(), res.tracks.end(), [](const TrackInfo& a, const TrackInfo& b) {
			return a.folder != b.folder ? a.folder < b.folder : a.title < b.title;
		});
		log::Info("Scanned music library: %zu tracks across %zu folders (%zu skipped)",
			res.tracks.size(), res.folderNames.size(), res.skippedIncompatible);
		return res;
	}

	std::vector<size_t> BuildShuffledIndices(size_t count, uint32_t seed)
	{
		std::vector<size_t> out(count);
		for (size_t i = 0; i < count; ++i) out[i] = i;
		std::mt19937 rng(seed);
		std::shuffle(out.begin(), out.end(), rng);
		return out;
	}

	CustomPlaylistMap LoadLikedAndPlaylists(const std::wstring& musicRoot)
	{
		CustomPlaylistMap out;
		std::error_code ec;
		fs::path pdir = fs::path(musicRoot) / L"playlists";
		if (!fs::exists(pdir, ec)) return out;
		for (auto& e : fs::directory_iterator(pdir, ec))
		{
			if (!e.is_regular_file(ec) || ToLower(WideToUtf8(e.path().extension().wstring())) != ".txt") continue;
			std::string name = WideToUtf8(e.path().stem().wstring());
			if (name.empty()) continue;
			std::ifstream ifs(e.path());
			std::string line;
			while (std::getline(ifs, line))
			{
				line = Trim(line);
				if (!line.empty() && line[0] != '#') out[name].push_back(line);
			}
		}
		return out;
	}

	bool SavePlaylist(const std::wstring& musicRoot, const std::string& name, const std::vector<std::string>& relPaths)
	{
		if (name.empty()) return false;
		std::error_code ec;
		fs::path pdir = fs::path(musicRoot) / L"playlists";
		fs::create_directories(pdir, ec);
		fs::path file = pdir / (std::wstring(name.begin(), name.end()) + L".txt");
		std::ofstream ofs(file, std::ios::trunc);
		if (!ofs.is_open()) return false;
		for (const auto& r : relPaths) ofs << r << "\n";
		return true;
	}
}
