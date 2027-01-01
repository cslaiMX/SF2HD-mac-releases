#include "settings.h"

#include <charconv>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

namespace settings {
namespace {
namespace fs = std::filesystem;

constexpr const char* strengthNames[] = {"light", "medium", "heavy"};

constexpr std::uint16_t escapeKey = 53;

const std::array<std::uint16_t, static_cast<std::size_t>(KeyboardAction::Count)>&
defaultKeyboard() {
    static const std::array<std::uint16_t, static_cast<std::size_t>(KeyboardAction::Count)> value = {
        23, 18, 13, 1, 0, 2, 38, 40, 37, 6, 7, 8,
        22, 19, 126, 125, 123, 124, 32, 34, 31, 45, 46, 43,
        49, 35, 5, 15, 17
    };
    return value;
}

const std::array<GamepadButton, static_cast<std::size_t>(GamepadAction::Count)>&
defaultGamepad() {
    static const std::array<GamepadButton, static_cast<std::size_t>(GamepadAction::Count)> value = {
        GamepadButton::Options, GamepadButton::Menu,
        GamepadButton::X, GamepadButton::Y, GamepadButton::RightShoulder,
        GamepadButton::A, GamepadButton::B, GamepadButton::RightTrigger,
        GamepadButton::LeftShoulder, GamepadButton::RightThumbstick,
        GamepadButton::Share
    };
    return value;
}

std::string trim(const std::string& text) {
    std::size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
    std::size_t last = text.size();
    while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) --last;
    return text.substr(first, last - first);
}

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool parseUnsigned(const std::string& text, std::uint32_t& value) {
    if (text.empty()) return false;
    const char* begin = text.data();
    const char* end = begin + text.size();
    auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parseInt(const std::string& text, int& value) {
    if (text.empty()) return false;
    const char* begin = text.data();
    const char* end = begin + text.size();
    auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parseBool(const std::string& text, bool& value) {
    const std::string v = lower(trim(text));
    if (v == "on" || v == "true" || v == "1") {
        value = true;
        return true;
    }
    if (v == "off" || v == "false" || v == "0") {
        value = false;
        return true;
    }
    return false;
}

fs::path expandedPath(const fs::path& path) {
    std::string text = path.string();
    if (text == "~" || text.rfind("~/", 0) == 0) {
        if (const char* home = std::getenv("HOME"); home && *home) {
            return fs::path(std::string(home) + text.substr(1));
        }
    }
    return path;
}

bool quarantine(const fs::path& path) {
    fs::path bad = path;
    bad.replace_extension(".bad.txt");
    std::error_code error;
    fs::rename(path, bad, error);
    return !error;
}

void removeTemporary(const fs::path& path) {
    std::error_code error;
    if (fs::is_regular_file(path, error) && !error) fs::remove(path, error);
}

bool parseGamepadButton(const std::string& text, GamepadButton& button) {
    const std::string value = lower(trim(text));
    for (std::size_t i = 0; i < static_cast<std::size_t>(GamepadButton::Count); ++i) {
        const auto candidate = static_cast<GamepadButton>(i);
        if (value == lower(gamepadButtonName(candidate))) {
            button = candidate;
            return true;
        }
    }
    std::uint32_t number = 0;
    if (parseUnsigned(value, number) && number < static_cast<std::uint32_t>(GamepadButton::Count)) {
        button = static_cast<GamepadButton>(number);
        return true;
    }
    return false;
}

void writeSettings(std::ostream& out, const Settings& value) {
    out << "version=1\n";
    for (size_t id = 0; id < std::size(game::moveTable); ++id) {
        const auto& list = game::moveTable[id];
        for (const auto& move : list.moves)
            if (move.key && move.hasStrength())
                out << list.setting(move) << '=' << strengthNames[int(value.strengths.values[id][move.slot])] << '\n';
    }
    out << "light=" << (value.light ? "on" : "off") << '\n';
    out << "quality=" << (value.quality == Quality::High ? "high" : "medium") << '\n';
    out << "music=" << (value.music == Music::New ? "new" : "arcade") << '\n';
    out << "volume=" << value.volume << '\n';
    for (std::size_t i = 0; i < value.keyboard.size(); ++i) {
        const auto action = static_cast<KeyboardAction>(i);
        out << "keyboard." << keyboardActionName(action) << '=' << value.keyboard[i] << '\n';
    }
    for (std::size_t i = 0; i < value.gamepad.size(); ++i) {
        const auto action = static_cast<GamepadAction>(i);
        out << "gamepad." << gamepadActionName(action) << '='
            << gamepadButtonName(value.gamepad[i]) << '\n';
    }
}

} // namespace

Settings::Settings()
    : keyboard(defaultKeyboard()), gamepad(defaultGamepad()) {}

void Settings::resetGeneral() {
    light = true;
    quality = Quality::High;
    music = Music::New;
    volume = 100;
}

void Settings::resetKeyboard() {
    keyboard = defaultKeyboard();
}

void Settings::resetGamepad() {
    gamepad = defaultGamepad();
}

bool Settings::assignKeyboard(KeyboardAction action, std::uint16_t key) {
    const std::size_t index = static_cast<std::size_t>(action);
    if (index >= keyboard.size() || key == escapeKey || isModifierKey(key)) return false;
    const std::uint16_t old = keyboard[index];
    if (old == key) return true;
    // An unassigned action is a loader state, not a physical key to swap.
    // Clearing it must not make every other unassigned action collide.
    if (key == unassignedKeyboardKey) {
        keyboard[index] = key;
        return true;
    }
    for (std::size_t i = 0; i < keyboard.size(); ++i) {
        if (keyboard[i] == key) {
            keyboard[i] = old;
            break;
        }
    }
    keyboard[index] = key;
    return true;
}

bool Settings::assignGamepad(GamepadAction action, GamepadButton button) {
    const std::size_t index = static_cast<std::size_t>(action);
    if (index >= gamepad.size() || button >= GamepadButton::Count) return false;
    const GamepadButton old = gamepad[index];
    if (old == button) return true;
    for (std::size_t i = 0; i < gamepad.size(); ++i) {
        if (gamepad[i] == button) {
            gamepad[i] = old;
            break;
        }
    }
    gamepad[index] = button;
    return true;
}

std::filesystem::path Settings::defaultPath() {
    if (const char* support = std::getenv("SF2HD_SUPPORT_DIR"); support && *support)
        return std::filesystem::path(support) / "settings.txt";
    return "~/Library/Application Support/SF2HD/settings.txt";
}

bool Settings::load(const std::filesystem::path& path) {
    if (read(path)) return true;
    const auto actual = expandedPath(path);
    std::error_code error;
    if (fs::is_regular_file(actual, error)) quarantine(actual);
    return false;
}

bool Settings::read(const std::filesystem::path& path) {
    *this = Settings();
    const fs::path actual = expandedPath(path);
    std::error_code error;
    const bool exists = fs::exists(actual, error);
    if (error) return false;
    if (!exists) return true;
    if (!fs::is_regular_file(actual, error) || error) return false;

    std::ifstream input(actual, std::ios::binary);
    if (!input) return false;
    const std::string data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) return false;

    std::istringstream lines(data);
    std::string line;
    if (!std::getline(lines, line) || trim(line) != "version=1") return false;

    std::map<std::string, std::string> values;
    bool sawAssignment = false;
    bool sawMalformed = false;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty()) continue;
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) {
            sawMalformed = true;
            continue;
        }
        const std::string name = trim(line.substr(0, equals));
        if (name.empty()) continue;
        sawAssignment = true;
        values[name] = trim(line.substr(equals + 1));
    }
    // A malformed non-version body is unreadable; a version-only file simply
    // represents all defaults.
    if (!sawAssignment && sawMalformed) return false;

    Settings parsed;
    for (size_t id = 0; id < std::size(game::moveTable); ++id) {
        const auto& list = game::moveTable[id];
        for (const auto& move : list.moves) {
            if (!move.key || !move.hasStrength()) continue;
            auto it = values.find(list.setting(move));
            if (it == values.end()) continue;
            for (int index = 0; index < 3; ++index)
                if (it->second == strengthNames[index])
                    parsed.strengths.values[id][move.slot] = game::Strength(index);
        }
    }
    if (auto it = values.find("light"); it != values.end()) {
        bool value = parsed.light;
        if (parseBool(it->second, value)) parsed.light = value;
    }
    if (auto it = values.find("quality"); it != values.end()) {
        const std::string value = lower(it->second);
        if (value == "high") parsed.quality = Quality::High;
        else if (value == "medium") parsed.quality = Quality::Medium;
    }
    if (auto it = values.find("music"); it != values.end()) {
        const std::string value = lower(it->second);
        if (value == "new") parsed.music = Music::New;
        else if (value == "arcade") parsed.music = Music::Arcade;
    }
    if (auto it = values.find("volume"); it != values.end()) {
        int value = parsed.volume;
        if (parseInt(it->second, value) && value >= 0 && value <= 100) parsed.volume = value;
    }

    const std::size_t resetIndex = static_cast<std::size_t>(KeyboardAction::TrainingReset);
    const std::size_t toggleIndex = static_cast<std::size_t>(KeyboardAction::TrainingToggle);
    const bool hasReset = values.find("keyboard.training.reset") != values.end();
    const bool hasToggle = values.find("keyboard.training.toggle") != values.end();
    // A legacy file has no training entries.  Do not let the new defaults
    // steal R/T from actions which the user had explicitly assigned to them.
    // Missing new actions are filled with their default only when that key is
    // free; an explicitly saved new mapping is still applied using the normal
    // swap rule.
    const bool legacyKeyboard = !hasReset || !hasToggle;
    bool resetValid = false, toggleValid = false;
    if (legacyKeyboard) {
        parsed.keyboard[resetIndex] = unassignedKeyboardKey;
        parsed.keyboard[toggleIndex] = unassignedKeyboardKey;
    }
    for (std::size_t i = 0; i < parsed.keyboard.size(); ++i) {
        const auto action = static_cast<KeyboardAction>(i);
        const std::string name = std::string("keyboard.") + keyboardActionName(action);
        auto it = values.find(name);
        if (it == values.end()) continue;
        std::uint32_t code = 0;
        if (!parseUnsigned(it->second, code) || code > unassignedKeyboardKey ||
            code == escapeKey || isModifierKey(code)) continue;
        if (code == unassignedKeyboardKey) parsed.keyboard[i] = unassignedKeyboardKey;
        else parsed.assignKeyboard(action, static_cast<std::uint16_t>(code));
        if (i == resetIndex) resetValid = true;
        if (i == toggleIndex) toggleValid = true;
    }
    if (legacyKeyboard) {
        auto fillMissing = [&](std::size_t index, bool valid) {
            if (valid) return; // A valid explicit new-style mapping wins.
            const std::uint16_t key = defaultKeyboard()[index];
            bool used = false;
            for (std::size_t i = 0; i < parsed.keyboard.size(); ++i) {
                if (i != index && parsed.keyboard[i] == key) {
                    used = true;
                    break;
                }
            }
            parsed.keyboard[index] = used ? unassignedKeyboardKey : key;
        };
        fillMissing(resetIndex, resetValid);
        fillMissing(toggleIndex, toggleValid);
    }
    for (std::size_t i = 0; i < parsed.gamepad.size(); ++i) {
        const auto action = static_cast<GamepadAction>(i);
        const std::string name = std::string("gamepad.") + gamepadActionName(action);
        auto it = values.find(name);
        if (it == values.end()) continue;
        GamepadButton button = parsed.gamepad[i];
        if (parseGamepadButton(it->second, button)) parsed.assignGamepad(action, button);
    }

    *this = std::move(parsed);
    return true;
}

bool Settings::save(const std::filesystem::path& path) const {
    const fs::path actual = expandedPath(path);
    const fs::path parent = actual.parent_path();
    std::error_code error;
    if (!parent.empty()) {
        fs::create_directories(parent, error);
        if (error) return false;
    }

    fs::path temporary = actual;
    temporary += ".tmp";
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    writeSettings(out, *this);
    out.flush();
    bool ok = static_cast<bool>(out);
    out.close();
    ok = ok && !out.fail();
    if (!ok) {
        removeTemporary(temporary);
        return false;
    }

    fs::rename(temporary, actual, error);
    if (error) {
        removeTemporary(temporary);
        return false;
    }
    return true;
}

const char* keyboardActionName(KeyboardAction action) {
    static constexpr const char* names[] = {
        "p1.coin", "p1.start", "p1.up", "p1.down", "p1.left", "p1.right",
        "p1.lp", "p1.mp", "p1.hp", "p1.lk", "p1.mk", "p1.hk",
        "p2.coin", "p2.start", "p2.up", "p2.down", "p2.left", "p2.right",
        "p2.lp", "p2.mp", "p2.hp", "p2.lk", "p2.mk", "p2.hk",
        "pause", "screenshot", "light", "training.reset", "training.toggle"
    };
    const std::size_t index = static_cast<std::size_t>(action);
    return index < std::size(names) ? names[index] : "";
}

const char* gamepadActionName(GamepadAction action) {
    static constexpr const char* names[] = {
        "coin", "start", "lp", "mp", "hp", "lk", "mk", "hk",
        "pause", "light", "screenshot"
    };
    const std::size_t index = static_cast<std::size_t>(action);
    return index < std::size(names) ? names[index] : "";
}

const char* gamepadButtonName(GamepadButton button) {
    static constexpr const char* names[] = {
        "Options", "Menu", "X", "Y", "A", "B", "LeftShoulder", "RightShoulder",
        "LeftTrigger", "RightTrigger", "LeftThumbstick", "RightThumbstick", "Share"
    };
    const std::size_t index = static_cast<std::size_t>(button);
    return index < std::size(names) ? names[index] : "";
}

std::string ansiKeyName(std::uint16_t code) {
    if (code == unassignedKeyboardKey) return "";
    // Physical ANSI key positions, not characters produced by the input method.
    if (code >= 82 && code <= 89) return "數字鍵盤 " + std::to_string(code - 82);
    if (code == 91) return "數字鍵盤 8";
    if (code == 92) return "數字鍵盤 9";
    switch (code) {
        case 0: return "A"; case 1: return "S"; case 2: return "D";
        case 3: return "F"; case 4: return "H"; case 5: return "G";
        case 6: return "Z"; case 7: return "X"; case 8: return "C";
        case 9: return "V"; case 11: return "B"; case 12: return "Q";
        case 13: return "W"; case 14: return "E"; case 15: return "R";
        case 16: return "Y"; case 17: return "T"; case 18: return "1";
        case 19: return "2"; case 20: return "3"; case 21: return "4";
        case 22: return "6"; case 23: return "5"; case 24: return "=";
        case 25: return "9"; case 26: return "7"; case 27: return "-";
        case 28: return "8"; case 29: return "0"; case 30: return "]";
        case 31: return "O"; case 32: return "U"; case 33: return "[";
        case 34: return "I"; case 35: return "P"; case 36: return "Return";
        case 37: return "L"; case 38: return "J"; case 39: return "'";
        case 40: return "K"; case 41: return ";"; case 42: return "\\";
        case 43: return ","; case 44: return "/"; case 45: return "N";
        case 46: return "M"; case 47: return "."; case 48: return "Tab";
        case 49: return "空白鍵"; case 50: return "`"; case 51: return "Delete";
        case 53: return "Esc"; case 54: case 55: return "Command";
        case 56: return "Shift"; case 57: return "Caps Lock";
        case 58: return "Option"; case 59: return "Control";
        case 60: return "Right Shift"; case 61: return "Right Option";
        case 62: return "Right Control"; case 63: return "fn"; case 64: return "F17";
        case 65: return "數字鍵盤 ."; case 67: return "數字鍵盤 *";
        case 69: return "數字鍵盤 +"; case 71: return "數字鍵盤 Clear";
        case 75: return "數字鍵盤 /"; case 76: return "數字鍵盤 Enter";
        case 78: return "數字鍵盤 -"; case 81: return "數字鍵盤 =";
        case 122: return "F1"; case 120: return "F2"; case 99: return "F3";
        case 118: return "F4"; case 96: return "F5"; case 97: return "F6";
        case 98: return "F7"; case 100: return "F8"; case 101: return "F9";
        case 109: return "F10"; case 103: return "F11"; case 111: return "F12";
        case 115: return "Home"; case 116: return "Page Up";
        case 117: return u8"向前刪除"; case 119: return "End"; case 121: return "Page Down";
        case 123: return "←"; case 124: return "→";
        case 125: return "↓"; case 126: return "↑";
        default: return "Key " + std::to_string(code);
    }
}

const char* gamepadButtonDisplayName(GamepadButton button) {
    static constexpr const char* names[] = {
        "View", "Menu", "X", "Y", "A", "B", "LB", "RB",
        "LT", "RT", "左搖桿按下", "右搖桿按下", "Share"
    };
    const std::size_t index = static_cast<std::size_t>(button);
    return index < std::size(names) ? names[index] : "";
}

bool isModifierKey(std::uint16_t code) {
    switch (code) {
        case 54: case 55: // left/right Command
        case 56: case 60: // Shift
        case 57:          // Caps Lock
        case 58: case 61: // Option
        case 59: case 62: // Control
        case 63:          // fn
            return true;
        default:
            return false;
    }
}

} // namespace settings
