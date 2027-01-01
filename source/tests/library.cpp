#include "../src/app/library.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <unistd.h>

// This check remains active with -DNDEBUG, unlike assert.
#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__,     \
                         __LINE__, #condition);                                  \
            std::fflush(stderr);                                                \
            std::exit(1);                                                       \
        }                                                                       \
    } while (0)

namespace {
namespace fs = std::filesystem;
using library::CheckResult;
using library::RomEntry;

struct TestEntry {
    std::string name;
    std::vector<unsigned char> data;
};

void u16(std::ostream& out, std::uint16_t value) {
    char bytes[2] = {static_cast<char>(value), static_cast<char>(value >> 8)};
    out.write(bytes, 2);
}
void u32(std::ostream& out, std::uint32_t value) {
    char bytes[4] = {static_cast<char>(value), static_cast<char>(value >> 8),
                     static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
    out.write(bytes, 4);
}

void writeText(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(out));
    out << text;
    out.close();
    CHECK(!out.fail());
}

std::uint32_t crc(const std::vector<unsigned char>& data) {
    return static_cast<std::uint32_t>(crc32(0L, data.data(), data.size()));
}

// A tiny stored-ZIP writer keeps the test independent of the zip(1) tool.
void writeZip(const fs::path& path, const std::vector<TestEntry>& entries) {
    struct Central { std::string name; std::uint32_t crc, size, offset; };
    std::vector<Central> central;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(out));
    for (const auto& entry : entries) {
        const std::uint32_t offset = static_cast<std::uint32_t>(out.tellp());
        const std::uint32_t checksum = crc(entry.data);
        const std::uint32_t size = static_cast<std::uint32_t>(entry.data.size());
        u32(out, 0x04034b50); u16(out, 20); u16(out, 0); u16(out, 0);
        u16(out, 0); u16(out, 0); u32(out, checksum); u32(out, size); u32(out, size);
        u16(out, static_cast<std::uint16_t>(entry.name.size())); u16(out, 0);
        out.write(entry.name.data(), entry.name.size());
        out.write(reinterpret_cast<const char*>(entry.data.data()), entry.data.size());
        central.push_back({entry.name, checksum, size, offset});
    }
    const std::uint32_t centralOffset = static_cast<std::uint32_t>(out.tellp());
    for (const auto& item : central) {
        u32(out, 0x02014b50); u16(out, 20); u16(out, 20); u16(out, 0); u16(out, 0);
        u16(out, 0); u16(out, 0); u32(out, item.crc); u32(out, item.size); u32(out, item.size);
        u16(out, static_cast<std::uint16_t>(item.name.size())); u16(out, 0); u16(out, 0);
        u16(out, 0); u16(out, 0); u32(out, 0); u32(out, item.offset);
        out.write(item.name.data(), item.name.size());
    }
    const std::uint32_t centralSize = static_cast<std::uint32_t>(out.tellp()) - centralOffset;
    u32(out, 0x06054b50); u16(out, 0); u16(out, 0);
    u16(out, static_cast<std::uint16_t>(central.size())); u16(out, static_cast<std::uint16_t>(central.size()));
    u32(out, centralSize); u32(out, centralOffset); u16(out, 0);
    out.close();
    CHECK(!out.fail());
}

std::vector<unsigned char> bytes(const std::string& text) {
    return std::vector<unsigned char>(text.begin(), text.end());
}

void romTests(const fs::path& root) {
    const std::vector<RomEntry> expected = {{"game.bin", 4, crc(bytes("data"))}};
    const fs::path good = root / "good.zip";
    writeZip(good, {{"game.bin", bytes("data")}});
    CheckResult result = library::checkRom(good, expected);
    CHECK(result.ok);
    CHECK(result.message.find("通過") != std::string::npos);

    result = library::checkRom(root / "does-not-exist.zip", expected);
    CHECK(!result.ok);
    CHECK(result.message.find("不存在") != std::string::npos);

    const fs::path notZip = root / "not-a-zip.zip";
    writeText(notZip, "this is not a zip file");
    result = library::checkRom(notZip, expected);
    CHECK(!result.ok);
    CHECK(result.message.find("ZIP") != std::string::npos);

    const fs::path missing = root / "missing.zip";
    writeZip(missing, {{"other.bin", bytes("data")}});
    result = library::checkRom(missing, expected);
    CHECK(!result.ok);
    CHECK(result.message.find("game.bin") != std::string::npos);
    CHECK(result.message.find("920513") != std::string::npos);

    auto wrongCrc = expected;
    wrongCrc[0].crc ^= 1;
    result = library::checkRom(good, wrongCrc);
    CHECK(!result.ok);
    CHECK(result.message.find("CRC") != std::string::npos);

    // Change only the local payload.  The central directory still contains the
    // original CRC, so this exercises decompression and CRC verification.
    std::ifstream input(good, std::ios::binary);
    std::vector<unsigned char> damaged((std::istreambuf_iterator<char>(input)),
                                      std::istreambuf_iterator<char>());
    input.close();
    const char payloadText[] = "data";
    auto payload = std::search(damaged.begin(), damaged.end(), payloadText, payloadText + 4);
    CHECK(payload != damaged.end());
    *payload = 'X';
    std::ofstream output(good, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(damaged.data()), damaged.size());
    output.close();
    CHECK(!output.fail());
    result = library::checkRom(good, expected);
    CHECK(!result.ok);
    CHECK(result.message.find("損壞") != std::string::npos || result.message.find("CRC") != std::string::npos);
}

void assetTests(const fs::path& root) {
    const fs::path assets = root / "assets";
    fs::create_directories(assets / "sf2hd/paks");
    fs::create_directories(assets / "sf2hd/musica");
    writeText(assets / "sf2hd/sf2hd.ini", "light_on=0\n");
    writeText(assets / "sf2hd/paks/paks.idx", "test catalog\n");
    CheckResult result = library::checkAssets(assets);
    CHECK(result.ok);

    fs::remove(assets / "sf2hd/paks/paks.idx");
    result = library::checkAssets(assets);
    CHECK(!result.ok);
    CHECK(result.message.find("paks.idx") != std::string::npos);
    writeText(assets / "sf2hd/paks/paks.idx", "test catalog\n");
    fs::remove(assets / "sf2hd/musica");
    result = library::checkAssets(assets);
    CHECK(!result.ok);
    CHECK(result.message.find("musica") != std::string::npos);
}

void pathTests(const fs::path& root) {
    const fs::path support = root / "support dir";
    const fs::path logs = root / "log dir";
    CHECK(setenv("SF2HD_SUPPORT_DIR", support.c_str(), 1) == 0);
    CHECK(setenv("SF2HD_LOG_DIR", logs.c_str(), 1) == 0);
    CHECK(library::supportDirectory() == support);
    CHECK(library::logDirectory() == logs);
    CHECK(library::pathsFile() == support / "paths.txt");

    const library::PathSettings saved{"/tmp/ROM with spaces.zip", "/tmp/Assets with spaces"};
    CHECK(library::writePaths(library::pathsFile(), saved));
    library::PathSettings loaded;
    CHECK(library::readPaths(library::pathsFile(), loaded));
    CHECK(loaded.rom == saved.rom);
    CHECK(loaded.assets == saved.assets);
    CHECK(!fs::exists(library::pathsFile().string() + ".tmp"));
    const library::PathSettings replacement{"/tmp/replacement rom.zip", "/tmp/replacement assets"};
    CHECK(library::writePaths(library::pathsFile(), replacement));
    CHECK(library::readPaths(library::pathsFile(), loaded));
    CHECK(loaded.rom == replacement.rom);
    CHECK(loaded.assets == replacement.assets);

    writeText(root / "bad-paths.txt", "rom=only-one-value\n");
    CHECK(!library::readPaths(root / "bad-paths.txt", loaded));
}

void runTests(const fs::path& root) {
    romTests(root);
    assetTests(root);
    pathTests(root);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--self-test-fail") == 0) {
            std::printf("Running intentional CHECK failure self-test...\n");
            std::fflush(stdout);
            CHECK(1 == 0);
            return 0; // unreachable
        }
    }
    const fs::path root = fs::current_path() / "obj" /
        ("library-test-" + std::to_string(static_cast<long long>(getpid())));
    std::error_code error;
    fs::remove_all(root, error);
    CHECK(fs::create_directories(root));
    try {
        runTests(root);
        fs::remove_all(root, error);
        CHECK(!error);
        std::printf("library tests passed (NDEBUG=%d)\n", NDEBUG);
        return 0;
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "library test exception: %s\n", exception.what());
        return 1;
    }
}
