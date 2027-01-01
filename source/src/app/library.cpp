#include "library.h"

#include "unzip.h"
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

namespace library {
namespace {
namespace fs = std::filesystem;

std::string trim(const std::string& text) {
    std::size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
    std::size_t last = text.size();
    while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) --last;
    return text.substr(first, last - first);
}

fs::path homePath(const std::string& suffix) {
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(std::string(home) + suffix);
    return fs::path(suffix);
}

fs::path expandTilde(const std::string& text) {
    if (text == "~" || text.rfind("~/", 0) == 0) {
        if (const char* home = std::getenv("HOME"); home && *home)
            return fs::path(std::string(home) + text.substr(1));
    }
    return fs::path(text);
}

struct Archive {
    unzFile value = nullptr;
    ~Archive() { if (value) unzClose(value); }
};

CheckResult failure(std::string message) {
    return {false, std::move(message)};
}

CheckResult success(std::string message) {
    return {true, std::move(message)};
}

std::string number(std::uint32_t value) {
    return std::to_string(value);
}
} // namespace

std::vector<RomEntry> world920513Rom() {
    // These are the non-optional entries in Sf2ceRomDesc.  PLD entries marked
    // BRF_OPT are not needed by the emulator and are intentionally omitted.
    return {
        {"s92e_23b.8f", 0x080000, 0x0aaa1a3a},
        {"s92_22b.7f",  0x080000, 0x2bbe15ed},
        {"s92_21a.6f",  0x080000, 0x925a7877},
        {"s92-1m.3a",   0x080000, 0x03b0d852},
        {"s92-3m.5a",   0x080000, 0x840289ec},
        {"s92-2m.4a",   0x080000, 0xcdb5f027},
        {"s92-4m.6a",   0x080000, 0xe2799472},
        {"s92-5m.7a",   0x080000, 0xba8a2761},
        {"s92-7m.9a",   0x080000, 0xe584bfb5},
        {"s92-6m.8a",   0x080000, 0x21e3f87d},
        {"s92-8m.10a",  0x080000, 0xbefc47df},
        {"s92-10m.3c",  0x080000, 0x960687d5},
        {"s92-12m.5c",  0x080000, 0x978ecd18},
        {"s92-11m.4c",  0x080000, 0xd6ec9a0a},
        {"s92-13m.6c",  0x080000, 0xed2c67f6},
        {"s92_09.11a",  0x010000, 0x08f6b60e},
        {"s92_18.11c",  0x020000, 0x7f162009},
        {"s92_19.12c",  0x020000, 0xbeade53f},
    };
}

CheckResult checkRom(const fs::path& path, const std::vector<RomEntry>& expected) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || error)
        return failure("ROM 檔案不存在或不是一般檔案：" + path.string());
    if (expected.empty()) return failure("沒有可檢查的 ROM 清單");

    Archive archive{unzOpen(path.string().c_str())};
    if (!archive.value)
        return failure("無法開啟 ZIP：這不是可讀取的 ROM 壓縮檔，請選擇 World 920513 版");

    for (const auto& entry : expected) {
        if (unzLocateFile(archive.value, entry.name.c_str(), 1) != UNZ_OK)
            return failure("缺少 " + entry.name + "；這個檔案不是 World 920513 版");
        unz_file_info info{};
        if (unzGetCurrentFileInfo(archive.value, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK)
            return failure("無法讀取 ZIP 目錄；ROM 內容損壞");
        if (info.uncompressed_size != entry.size)
            return failure(entry.name + " 大小不符（期望 " + number(entry.size) +
                           " bytes，實際 " + number(static_cast<std::uint32_t>(info.uncompressed_size)) +
                           " bytes），不是 World 920513 版");
        if (info.crc != entry.crc)
            return failure(entry.name + " CRC 不符，可能是內容損壞或不是 World 920513 版");
        if (unzOpenCurrentFile(archive.value) != UNZ_OK)
            return failure("無法解開 " + entry.name + "；ROM 內容損壞");

        uLong actualCrc = crc32(0L, Z_NULL, 0);
        std::uint64_t total = 0;
        std::vector<char> buffer(64 * 1024);
        int count = 0;
        bool readError = false;
        while ((count = unzReadCurrentFile(archive.value, buffer.data(),
                                           static_cast<unsigned>(buffer.size()))) > 0) {
            actualCrc = crc32(actualCrc, reinterpret_cast<const Bytef*>(buffer.data()), count);
            total += static_cast<std::uint64_t>(count);
        }
        if (count < 0) readError = true;
        const int closeResult = unzCloseCurrentFile(archive.value);
        if (readError || closeResult != UNZ_OK || total != entry.size ||
            static_cast<std::uint32_t>(actualCrc) != entry.crc)
            return failure(entry.name + " 的解開後內容損壞或 CRC 不符，不是 World 920513 版");
    }
    return success("通過：ROM 內容符合 World 920513 版");
}

CheckResult checkRom(const fs::path& path) {
    return checkRom(path, world920513Rom());
}

CheckResult checkAssets(const fs::path& path) {
    std::error_code error;
    if (!fs::is_directory(path, error) || error)
        return failure("素材資料夾不存在：" + path.string());

    const fs::path ini = path / "sf2hd/sf2hd.ini";
    const fs::path catalog = path / "sf2hd/paks/paks.idx";
    const fs::path music = path / "sf2hd/musica";
    if (!fs::is_regular_file(ini, error) || error)
        return failure("缺少關鍵檔案 sf2hd/sf2hd.ini");
    error.clear();
    if (!fs::is_regular_file(catalog, error) || error)
        return failure("缺少關鍵檔案 sf2hd/paks/paks.idx");
    error.clear();
    if (!fs::is_directory(music, error) || error)
        return failure("缺少關鍵資料夾 sf2hd/musica");
    return success("通過：素材的關鍵檔案完整");
}

fs::path supportDirectory() {
    if (const char* value = std::getenv("SF2HD_SUPPORT_DIR"); value && *value)
        return fs::path(value);
    return homePath("/Library/Application Support/SF2HD");
}

fs::path logDirectory() {
    if (const char* value = std::getenv("SF2HD_LOG_DIR"); value && *value)
        return fs::path(value);
    return homePath("/Library/Logs/SF2HD");
}

fs::path pathsFile() {
    return supportDirectory() / "paths.txt";
}

bool readPaths(const fs::path& path, PathSettings& value) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    PathSettings parsed;
    std::string line;
    while (std::getline(input, line)) {
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        const auto equals = line.find('=');
        if (equals == std::string::npos) return false;
        const std::string key = trim(line.substr(0, equals));
        const std::string val = trim(line.substr(equals + 1));
        if (key == "rom") parsed.rom = val;
        else if (key == "assets") parsed.assets = val;
        else return false;
    }
    if (input.bad() || parsed.rom.empty() || parsed.assets.empty()) return false;
    value.rom = expandTilde(parsed.rom).string();
    value.assets = expandTilde(parsed.assets).string();
    return true;
}

bool writePaths(const fs::path& path, const PathSettings& value) {
    if (value.rom.empty() || value.assets.empty() ||
        value.rom.find_first_of("\r\n") != std::string::npos ||
        value.assets.find_first_of("\r\n") != std::string::npos) return false;
    std::error_code error;
    const fs::path parent = path.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, error);
        if (error) return false;
    }
    fs::path temporary = path;
    temporary += ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output << "rom=" << value.rom << "\nassets=" << value.assets << "\n";
    output.close();
    if (!output) {
        fs::remove(temporary, error);
        return false;
    }
    fs::rename(temporary, path, error);
    if (error) {
        fs::remove(temporary, error);
        return false;
    }
    return true;
}

} // namespace library
