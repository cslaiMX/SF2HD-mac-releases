#pragma once

#include "move_table.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace settings {

// 65535 is not a physical keyboard key.  It is used for an unassigned action
// when reading an older settings file which predates the training shortcuts.
inline constexpr std::uint16_t unassignedKeyboardKey = 65535;

enum class Quality { High, Medium };
enum class Music { New, Arcade };

// The first 24 entries have the same order as game::Button for each player.
enum class KeyboardAction : std::size_t {
    P1Coin = 0, P1Start, P1Up, P1Down, P1Left, P1Right,
    P1LP, P1MP, P1HP, P1LK, P1MK, P1HK,
    P2Coin, P2Start, P2Up, P2Down, P2Left, P2Right,
    P2LP, P2MP, P2HP, P2LK, P2MK, P2HK,
    Pause, Screenshot, Light, TrainingReset, TrainingToggle, Count
};

enum class GamepadAction : std::size_t {
    Coin = 0, Start, LP, MP, HP, LK, MK, HK,
    Pause, Light, Screenshot, Count
};

// Platform-neutral names for buttons understood by the settings UI.  The
// data layer deliberately does not include GameController headers.
enum class GamepadButton : std::uint8_t {
    Options = 0, Menu, X, Y, A, B, LeftShoulder, RightShoulder,
    LeftTrigger, RightTrigger, LeftThumbstick, RightThumbstick,
    Share, Count
};

struct Settings {
    game::MoveStrengths strengths;
    bool light = true;
    Quality quality = Quality::High;
    Music music = Music::New;
    int volume = 100;
    std::array<std::uint16_t, static_cast<std::size_t>(KeyboardAction::Count)> keyboard{};
    std::array<GamepadButton, static_cast<std::size_t>(GamepadAction::Count)> gamepad{};

    Settings();

    void resetGeneral();
    void resetKeyboard();
    void resetGamepad();

    // Assigning a key already used by another action swaps the two keys.
    // Escape and modifier keys are reserved and cannot be assigned.
    bool assignKeyboard(KeyboardAction action, std::uint16_t key);
    bool assignGamepad(GamepadAction action, GamepadButton button);

    // Read without renaming an invalid file, for scripted playback.
    bool read(const std::filesystem::path& path);
    // load returns false when an existing file had to be replaced by defaults.
    // A missing file is a successful load of defaults.  Failures never throw.
    bool load(const std::filesystem::path& path);
    // save writes a temporary file in the destination directory and renames it.
    // On failure the destination is left untouched.
    bool save(const std::filesystem::path& path) const;

    // Keep the tilde in this value so callers can see the documented path.
    // load/save expand it using HOME.
    static std::filesystem::path defaultPath();
};

const char* keyboardActionName(KeyboardAction action);
const char* gamepadActionName(GamepadAction action);
const char* gamepadButtonName(GamepadButton button);
// Display-only UTF-8 names.  gamepadButtonName above remains the stable
// on-disk representation and must not be changed for these labels.
std::string ansiKeyName(std::uint16_t code);
const char* gamepadButtonDisplayName(GamepadButton button);
bool isModifierKey(std::uint16_t code);

} // namespace settings
