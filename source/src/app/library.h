#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Platform-neutral ROM/asset checks, with no AppKit dependency.
namespace library {
namespace fs = std::filesystem;

struct RomEntry {
    std::string name;
    std::uint32_t size = 0;
    std::uint32_t crc = 0;
};

struct CheckResult {
    bool ok = false;
    std::string message;
};

// The required, non-optional files in the World 920513 (sf2ce) set.
std::vector<RomEntry> world920513Rom();
CheckResult checkRom(const fs::path& path, const std::vector<RomEntry>& expected);
CheckResult checkRom(const fs::path& path);

// A usable SF2HD assets folder contains its configuration, catalog and music
// directory.  The check is intentionally a key-file check, not a content hash.
CheckResult checkAssets(const fs::path& path);

// paths.txt is a small, human-editable two-line file:
//   rom=/path/to/game.zip
//   assets=/path/to/SF2HD
fs::path supportDirectory();
fs::path logDirectory();
fs::path pathsFile();
struct PathSettings {
    std::string rom, assets;
};
bool readPaths(const fs::path& path, PathSettings& value);
bool writePaths(const fs::path& path, const PathSettings& value);

} // namespace library
