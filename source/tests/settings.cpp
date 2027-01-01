#include "../src/app/settings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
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
using settings::GamepadAction;
using settings::GamepadButton;
using settings::KeyboardAction;
using settings::Settings;

void writeText(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(out));
    out << text;
    out.close();
    CHECK(!out.fail());
}

std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(static_cast<bool>(in));
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void checkUniqueKeyboard(const Settings& value) {
    for (std::size_t i = 0; i < value.keyboard.size(); ++i) {
        CHECK(value.keyboard[i] != 53);
        CHECK(!settings::isModifierKey(value.keyboard[i]));
        for (std::size_t j = i + 1; j < value.keyboard.size(); ++j)
            CHECK(value.keyboard[i] != value.keyboard[j]);
    }
}

void checkUniqueGamepad(const Settings& value) {
    for (std::size_t i = 0; i < value.gamepad.size(); ++i) {
        for (std::size_t j = i + 1; j < value.gamepad.size(); ++j)
            CHECK(value.gamepad[i] != value.gamepad[j]);
    }
}

void defaultsTest() {
    Settings value;
    CHECK(value.light);
    CHECK(value.quality == settings::Quality::High);
    CHECK(value.music == settings::Music::New);
    CHECK(value.volume == 100);
    const std::uint16_t expected[] = {
        23, 18, 13, 1, 0, 2, 38, 40, 37, 6, 7, 8,
        22, 19, 126, 125, 123, 124, 32, 34, 31, 45, 46, 43,
        49, 35, 5
    };
    CHECK(std::equal(std::begin(expected), std::end(expected), value.keyboard.begin()));
    checkUniqueKeyboard(value);
    checkUniqueGamepad(value);
    CHECK(value.gamepad[static_cast<std::size_t>(GamepadAction::Coin)] == GamepadButton::Options);
    CHECK(value.gamepad[static_cast<std::size_t>(GamepadAction::Start)] == GamepadButton::Menu);
    CHECK(value.gamepad[static_cast<std::size_t>(GamepadAction::Pause)] == GamepadButton::LeftShoulder);
    CHECK(value.gamepad[static_cast<std::size_t>(GamepadAction::Light)] == GamepadButton::RightThumbstick);
    CHECK(value.gamepad[static_cast<std::size_t>(GamepadAction::Screenshot)] == GamepadButton::Share);
    CHECK(Settings::defaultPath() == fs::path("~/Library/Application Support/SF2HD/settings.txt"));
}

void keyNameTest() {
    CHECK(settings::ansiKeyName(123) == u8"←");
    CHECK(settings::ansiKeyName(124) == u8"→");
    CHECK(settings::ansiKeyName(125) == u8"↓");
    CHECK(settings::ansiKeyName(126) == u8"↑");
    CHECK(settings::ansiKeyName(49) == u8"空白鍵");
    const std::uint16_t functionKeys[] = {122, 120, 99, 118, 96, 97, 98, 100, 101, 109, 103, 111};
    const char* functionNames[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};
    for (std::size_t i = 0; i < std::size(functionKeys); ++i)
        CHECK(settings::ansiKeyName(functionKeys[i]) == functionNames[i]);
    CHECK(settings::ansiKeyName(65) == u8"數字鍵盤 .");
    CHECK(settings::ansiKeyName(67) == u8"數字鍵盤 *");
    CHECK(settings::ansiKeyName(69) == u8"數字鍵盤 +");
    CHECK(settings::ansiKeyName(71) == u8"數字鍵盤 Clear");
    CHECK(settings::ansiKeyName(75) == u8"數字鍵盤 /");
    CHECK(settings::ansiKeyName(76) == u8"數字鍵盤 Enter");
    CHECK(settings::ansiKeyName(78) == u8"數字鍵盤 -");
    CHECK(settings::ansiKeyName(81) == u8"數字鍵盤 =");
    for (std::uint16_t code = 82; code <= 89; ++code)
        CHECK(settings::ansiKeyName(code) == "數字鍵盤 " + std::to_string(code - 82));
    CHECK(settings::ansiKeyName(91) == u8"數字鍵盤 8");
    CHECK(settings::ansiKeyName(92) == u8"數字鍵盤 9");
    CHECK(settings::ansiKeyName(115) == "Home");
    CHECK(settings::ansiKeyName(116) == "Page Up");
    CHECK(settings::ansiKeyName(117) == u8"向前刪除");
    CHECK(settings::ansiKeyName(119) == "End");
    CHECK(settings::ansiKeyName(121) == "Page Down");
}

void gamepadDisplayTest(const fs::path& root) {
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::Options)) == "View");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::Menu)) == "Menu");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::LeftShoulder)) == "LB");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::RightShoulder)) == "RB");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::LeftTrigger)) == "LT");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::RightTrigger)) == "RT");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::LeftThumbstick)) == u8"左搖桿按下");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::RightThumbstick)) == u8"右搖桿按下");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::Share)) == "Share");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::A)) == "A");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::B)) == "B");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::X)) == "X");
    CHECK(std::string(settings::gamepadButtonDisplayName(GamepadButton::Y)) == "Y");

    const fs::path path = root / "display-names.txt";
    Settings value;
    CHECK(value.save(path));
    const std::string saved = readText(path);
    CHECK(saved.find("gamepad.coin=Options\n") != std::string::npos);
    CHECK(saved.find("gamepad.pause=LeftShoulder\n") != std::string::npos);
    CHECK(saved.find("gamepad.light=RightThumbstick\n") != std::string::npos);
    CHECK(saved.find("gamepad.screenshot=Share\n") != std::string::npos);
    CHECK(saved.find("gamepad.pause=LB") == std::string::npos);
    CHECK(saved.find(u8"左搖桿") == std::string::npos);
}

void modifierTest() {
    const std::uint16_t modifiers[] = {54, 55, 56, 57, 58, 59, 60, 61, 62, 63};
    Settings value;
    const auto before = value.keyboard;
    for (std::uint16_t code : modifiers) {
        CHECK(settings::isModifierKey(code));
        CHECK(!value.assignKeyboard(KeyboardAction::P1Coin, code));
    }
    CHECK(value.keyboard == before);
}

void roundTripTest(const fs::path& root) {
    Settings original;
    original.light = false;
    original.quality = settings::Quality::Medium;
    original.music = settings::Music::Arcade;
    original.volume = 37;
    CHECK(original.assignKeyboard(KeyboardAction::P1Start, 23));
    CHECK(original.assignKeyboard(KeyboardAction::P2HK, 49));
    CHECK(original.assignGamepad(GamepadAction::LP, GamepadButton::Share));
    const fs::path path = root / "roundtrip.txt";
    CHECK(original.save(path));
    CHECK(!fs::exists(path.string() + ".tmp"));

    Settings loaded;
    CHECK(loaded.load(path));
    CHECK(loaded.light == original.light);
    CHECK(loaded.quality == original.quality);
    CHECK(loaded.music == original.music);
    CHECK(loaded.volume == original.volume);
    CHECK(loaded.keyboard == original.keyboard);
    CHECK(loaded.gamepad == original.gamepad);
    checkUniqueKeyboard(loaded);
    checkUniqueGamepad(loaded);
}

void damagedItemTest(const fs::path& root) {
    const fs::path path = root / "damaged-item.txt";
    writeText(path,
        "version=1\n"
        "light=off\n"
        "volume=not-a-number\n"
        "music=arcade\n"
        "quality=high\n");
    Settings value;
    CHECK(value.load(path));
    CHECK(!value.light);
    CHECK(value.volume == 100); // only the damaged item returns to its default
    CHECK(value.music == settings::Music::Arcade);
    CHECK(value.quality == settings::Quality::High);
}

void damagedFileTest(const fs::path& root) {
    const fs::path path = root / "settings.txt";
    writeText(path, "this is not a settings file\n");
    Settings value;
    value.volume = 12;
    CHECK(!value.read(path));
    CHECK(readText(path) == "this is not a settings file\n");
    CHECK(!value.load(path));
    CHECK(value.volume == 100);
    fs::path bad = path;
    bad.replace_extension(".bad.txt");
    CHECK(fs::exists(bad));
    CHECK(readText(bad) == "this is not a settings file\n");
}

void unknownItemTest(const fs::path& root) {
    const fs::path path = root / "unknown.txt";
    writeText(path,
        "version=1\n"
        "future.setting=anything\n"
        "volume=42\n");
    Settings value;
    CHECK(value.load(path));
    CHECK(value.volume == 42);
    CHECK(value.light);
}

void missingFileTest(const fs::path& root) {
    Settings value;
    value.volume = 1;
    CHECK(value.load(root / "does-not-exist.txt"));
    CHECK(value.volume == 100);
}

void versionOnlyTest(const fs::path& root) {
    const fs::path path = root / "version-only.txt";
    writeText(path, "version=1\n");
    Settings value;
    value.volume = 1;
    CHECK(value.load(path));
    CHECK(value.volume == 100);
    fs::path bad = path;
    bad.replace_extension(".bad.txt");
    CHECK(!fs::exists(bad));
}

void swapTest() {
    Settings samePlayer;
    const std::uint16_t coin = samePlayer.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)];
    CHECK(samePlayer.assignKeyboard(KeyboardAction::P1Start, coin));
    CHECK(samePlayer.keyboard[static_cast<std::size_t>(KeyboardAction::P1Start)] == coin);
    CHECK(samePlayer.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)] == 18);
    checkUniqueKeyboard(samePlayer);

    Settings acrossPlayers;
    const std::uint16_t p1 = acrossPlayers.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)];
    CHECK(acrossPlayers.assignKeyboard(KeyboardAction::P2Coin, p1));
    CHECK(acrossPlayers.keyboard[static_cast<std::size_t>(KeyboardAction::P2Coin)] == p1);
    CHECK(acrossPlayers.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)] == 22);
    checkUniqueKeyboard(acrossPlayers);

    Settings functionKey;
    const std::uint16_t lp = functionKey.keyboard[static_cast<std::size_t>(KeyboardAction::P1LP)];
    CHECK(functionKey.assignKeyboard(KeyboardAction::Pause, lp));
    CHECK(functionKey.keyboard[static_cast<std::size_t>(KeyboardAction::Pause)] == lp);
    CHECK(functionKey.keyboard[static_cast<std::size_t>(KeyboardAction::P1LP)] == 49);
    checkUniqueKeyboard(functionKey);

    Settings gamepad;
    CHECK(gamepad.assignGamepad(GamepadAction::LP, GamepadButton::Share));
    CHECK(gamepad.gamepad[static_cast<std::size_t>(GamepadAction::LP)] == GamepadButton::Share);
    CHECK(gamepad.gamepad[static_cast<std::size_t>(GamepadAction::Screenshot)] == GamepadButton::X);
    checkUniqueGamepad(gamepad);
}

void escapeTest() {
    Settings value;
    const auto before = value.keyboard;
    CHECK(!value.assignKeyboard(KeyboardAction::P1Coin, 53));
    CHECK(value.keyboard == before);
}

void writeFailureTest(const fs::path& root) {
    const fs::path path = root / "keep.txt";
    writeText(path, "original settings\n");
    // A directory at the temporary pathname makes the temporary write fail,
    // while the old destination remains a regular file.
    fs::create_directory(path.string() + ".tmp");
    Settings value;
    value.volume = 12;
    CHECK(!value.save(path));
    CHECK(readText(path) == "original settings\n");
}

void runTests(const fs::path& root) {
    defaultsTest();
    keyNameTest();
    gamepadDisplayTest(root);
    modifierTest();
    const auto path = root / "moves.txt";
    writeText(path, "version=1\nvolume=27\nmove.ryu.shoryuken=light\nmove.honda.hands=bad\n"
                    "move.ken.hadoken=medium\nmove.guile.flash_kick=\n");
    Settings prefs;
    CHECK(prefs.load(path));
    CHECK(prefs.volume == 27);
    CHECK(prefs.strengths.values[0][0] == game::Strength::Light);
    CHECK(prefs.strengths.values[1][1] == game::Strength::Medium);
    CHECK(prefs.strengths.values[4][1] == game::Strength::Medium);
    CHECK(prefs.strengths.values[3][2] == game::Strength::Heavy);
    CHECK(prefs.strengths.values[2][1] == game::Strength::Medium);
    CHECK(prefs.strengths.values[0][1] == game::Strength::Heavy);
    prefs.strengths.values[1][1] = game::Strength::Heavy;
    CHECK(prefs.save(path));
    CHECK(readText(path).find("move.honda.hands=heavy") != std::string::npos);
    CHECK(readText(path).find("move.balrog.turn_punch") == std::string::npos);
    Settings reloaded;
    CHECK(reloaded.load(path));
    CHECK(reloaded.strengths.values == prefs.strengths.values);
    writeText(path, "version=1\nmove.ryu.shoryuken=medium\nvolume=3\n");
    auto playing = reloaded;
    CHECK(playing.strengths.values[0][0] == game::Strength::Light);
    CHECK(playing.volume == 27);
    reloaded.volume = 56;
    CHECK(reloaded.save(path));
    CHECK(playing.load(path));
    CHECK(playing.volume == 56);
    CHECK(playing.strengths.values[0][0] == game::Strength::Light);
    roundTripTest(root);
    damagedItemTest(root);
    damagedFileTest(root);
    unknownItemTest(root);
    missingFileTest(root);
    versionOnlyTest(root);
    swapTest();
    escapeTest();
    writeFailureTest(root);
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
        ("sf2hd-settings-test-" + std::to_string(static_cast<long long>(getpid())));
    std::error_code error;
    fs::remove_all(root, error);
    CHECK(fs::create_directories(root));
    try {
        runTests(root);
        fs::remove_all(root, error);
        CHECK(!error);
        std::printf("settings tests passed\n");
        return 0;
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "settings test exception: %s\n", exception.what());
        return 1;
    }
}
