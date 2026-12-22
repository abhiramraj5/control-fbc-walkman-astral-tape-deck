#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cw
{
	enum class AudioFormat
	{
		Unknown = 0,
		Mp3,
		Flac,
		Wav,
		Ogg,
		M4a
	};

	struct TrackInfo
	{
		std::wstring path;
		std::string relPathUtf8;
		std::string filenameUtf8;
		std::string folder;
		std::string title;
		std::string artist;
		AudioFormat format = AudioFormat::Unknown;
		const char* formatTag = "UNK";
		double durationSec = 0.0;
	};

	struct LibraryScanResult
	{
		std::vector<TrackInfo> tracks;
		std::vector<std::string> folderNames;
		size_t skippedIncompatible = 0;
	};

	void EnsureDefaultMusicFolders(const std::wstring& musicRoot);
	LibraryScanResult ScanMusicLibrary(const std::wstring& musicRoot);
	std::string CleanDisplayTitle(const std::string& raw);
	std::string CleanDisplayArtist(const std::string& raw);
	std::vector<size_t> BuildShuffledIndices(size_t count, uint32_t seed);
	using CustomPlaylistMap = std::map<std::string, std::vector<std::string>>;
	CustomPlaylistMap LoadLikedAndPlaylists(const std::wstring& musicRoot);
	bool SavePlaylist(const std::wstring& musicRoot, const std::string& name, const std::vector<std::string>& relPaths);
	AudioFormat DetectAudioFormat(const std::wstring& path);
}
