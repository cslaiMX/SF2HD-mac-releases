#include "training_text.h"
#include "engine.h"
#include "settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

// The build uses -DNDEBUG.  These checks must remain active in that mode.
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

std::string join(const std::vector<std::string>& lines) {
    std::string result;
    for (const auto& line : lines) result += line + "\n";
    return result;
}

void textTest() {
    const char* expected[] = {u8"↙", u8"↓", u8"↘", u8"←", u8"·", u8"→", u8"↖", u8"↑", u8"↗"};
    for (int i = 1; i <= 9; ++i) CHECK(training_text::directionLabel(i) == expected[i - 1]);
    CHECK(training_text::directionLabel(0) == "?");
    CHECK(training_text::directionLabel(10) == "?");
    const char* names[] = {u8"輕拳", u8"中拳", u8"重拳", u8"輕腳", u8"中腳", u8"重腳"};
    for (unsigned i = 0; i < 6; ++i) CHECK(training_text::buttonLabel(i) == names[i]);
    CHECK(training_text::buttonLabel(6).empty());

    game::TrainingView::Input input;
    input.direction = 6;
    input.buttons = 1u << 2;
    input.frames = 4;
    CHECK(training_text::inputText(input) == u8" 4 → 重拳");
    input.direction = 3;
    input.buttons = (1u << 0) | (1u << 1);
    input.frames = 12;
    CHECK(training_text::inputText(input) == u8"12 ↘ 輕拳+中拳");
    input.direction = 5;
    input.buttons = 0;
    input.frames = 99;
    CHECK(training_text::inputText(input) == u8"99 ·");
    input.frames = 100;
    CHECK(training_text::inputText(input) == u8"99 ·");

    game::TrainingView view;
    view.inputCount = 16;
    for (int i = 0; i < 16; ++i) {
        view.inputs[i].direction = 1 + i % 9;
        view.inputs[i].buttons = 1u << (i % 6);
        view.inputs[i].frames = i;
    }
    CHECK(view.inputs.size() == 16); // The core still retains sixteen entries.
    auto lines = training_text::inputLines(view);
    CHECK(lines.size() == 12);
    CHECK(lines.front() == training_text::inputText(view.inputs[0]));
    view.inputCount = 100; // The UI must never read beyond the 16 core entries.
    CHECK(training_text::inputLines(view).size() == 12);
}

void displayTest() {
    game::TrainingSettings settings;
    game::TrainingView view;
    view.active = true;
    CHECK(!training_text::shouldShow(settings, view));
    settings.enabled = true;
    view.active = false;
    CHECK(!training_text::shouldShow(settings, view));
    view.active = true;
    CHECK(training_text::shouldShow(settings, view));

    view.inputCount = 1;
    view.inputs[0].frames = 1;
    view.combos[0].hits = 3;
    view.combos[0].damage = 42;
    view.combos[0].last = 7;
    view.combos[0].best = 5;
    view.players[1].life = 88;
    view.players[1].human = true;
    view.resetPending = true;
    const auto status = join(training_text::statusLines(view));
    CHECK(status.find(u8"重設中…") != std::string::npos);
    CHECK(status.find(u8"連段 3") != std::string::npos);
    CHECK(status.find(u8"傷害 42") != std::string::npos);
    CHECK(status.find(u8"最後 7") != std::string::npos);
    CHECK(status.find(u8"最大 5") != std::string::npos);
    CHECK(status.find(u8"2P 體力 88") != std::string::npos);
    CHECK(status.find(u8"對手是電腦") == std::string::npos);
    view.players[1].human = false;
    const auto computerStatus = join(training_text::statusLines(view));
    CHECK(computerStatus.find(u8"對手是電腦\n") != std::string::npos);
    CHECK(computerStatus.find(u8"請讓 2P 加入\n") != std::string::npos);
    CHECK(computerStatus.find(u8"對手是電腦，請讓 2P 加入") == std::string::npos);

    auto a = view, b = view;
    CHECK(training_text::sameDisplay(a, b));
    b.players[0].x++; // Not displayed by this overlay.
    CHECK(training_text::sameDisplay(a, b));
    b.combos[1].hits++; // The other player's combo is not displayed.
    CHECK(training_text::sameDisplay(a, b));
    b.inputs[0].frames++;
    CHECK(!training_text::sameInputDisplay(a, b));
    CHECK(training_text::sameStatusDisplay(a, b));
    CHECK(!training_text::sameDisplay(a, b));
    b = a;
    b.combos[0].hits++;
    CHECK(training_text::sameInputDisplay(a, b));
    CHECK(!training_text::sameStatusDisplay(a, b));
    b = a;
    b.resetPending = !b.resetPending;
    CHECK(!training_text::sameDisplay(a, b));

    game::TrainingView clampedA = view, clampedB = view;
    clampedA.inputs[0].frames = 100;
    clampedB.inputs[0].frames = 101;
    CHECK(training_text::sameInputDisplay(clampedA, clampedB));
    clampedB.inputs[0].frames = 98;
    CHECK(!training_text::sameInputDisplay(clampedA, clampedB));

    game::TrainingView hiddenA = view, hiddenB = view;
    hiddenA.inputCount = hiddenB.inputCount = 16;
    hiddenB.inputs[15].frames = 99; // Row 16 is not displayed.
    CHECK(training_text::sameInputDisplay(hiddenA, hiddenB));
    hiddenB.inputs[11].frames = 2; // Row 12 is displayed.
    CHECK(!training_text::sameInputDisplay(hiddenA, hiddenB));
}

void checkClose(double actual, double expected, double epsilon = 1e-5) {
    CHECK(std::fabs(actual - expected) <= epsilon);
}

void checkPanel(const training_text::Rect& game, const training_text::PanelLayout& panel,
                double scale, const std::vector<double>& widths) {
    const double epsilon = 1e-5;
    CHECK(panel.rowCount >= 0 && panel.rowCount <= 12);
    CHECK(panel.lines.size() == static_cast<std::size_t>(panel.rowCount));
    CHECK(panel.fontSize >= 9 - epsilon);
    if (panel.rowCount == 0) return;

    CHECK(panel.frame.width > 0);
    CHECK(panel.frame.width <= 84 * scale + epsilon);
    CHECK(panel.frame.x >= game.x - epsilon);
    CHECK(panel.frame.x + panel.frame.width <= game.x + game.width + epsilon);
    CHECK(panel.frame.y >= game.y - epsilon);
    CHECK(panel.frame.y + panel.frame.height <= game.y + game.height + epsilon);
    const double gameTop = game.y + game.height;
    const double nativeTop = (gameTop - panel.frame.y - panel.frame.height) / scale;
    const double nativeBottom = (gameTop - panel.frame.y) / scale;
    checkClose(nativeTop, 48);
    CHECK(nativeBottom <= 124 + epsilon);
    CHECK(nativeBottom >= 48 + epsilon);

    checkClose(panel.fontSize, std::max(9.0, 5.4 * scale));
    double widest = 0;
    for (int i = 0; i < panel.rowCount; ++i) {
        widest = std::max(widest, widths[static_cast<std::size_t>(i)] * panel.fontSize / 5.4);
    }
    checkClose(panel.frame.width, std::min(84 * scale, widest + 6 * scale));
    const double expectedLineHeight = panel.fontSize * 6.2 / 5.4;
    for (const auto& line : panel.lines) {
        CHECK(line.width >= 0);
        CHECK(line.x >= panel.frame.x - epsilon);
        CHECK(line.x + line.width <= panel.frame.x + panel.frame.width + epsilon);
        CHECK(line.y >= panel.frame.y - epsilon);
        CHECK(line.y + line.height <= panel.frame.y + panel.frame.height + epsilon);
        checkClose(line.height, expectedLineHeight);
    }
}

void layoutTest() {
    const int sizes[][2] = {
        {1152, 672}, {768, 448}, {1920, 1080}, {1000, 1000}, {480, 280}
    };
    const int counts[] = {1, 5, 12, 16};
    for (const auto& size : sizes) {
        const double windowWidth = size[0], windowHeight = size[1];
        for (int count : counts) {
            std::vector<double> left(count), right(count);
            for (int i = 0; i < count; ++i) {
                left[static_cast<std::size_t>(i)] = 20 + (i % 4) * 7;
                right[static_cast<std::size_t>(i)] = 30 + (i % 3) * 5;
            }
            const auto layout = training_text::layoutOverlay(windowWidth, windowHeight, left, right);
            CHECK(layout.scale > 0);
            CHECK(layout.game.x >= -1e-5 && layout.game.y >= -1e-5);
            CHECK(layout.game.x + layout.game.width <= windowWidth + 1e-5);
            CHECK(layout.game.y + layout.game.height <= windowHeight + 1e-5);
            checkPanel(layout.game, layout.left, layout.scale, left);
            checkPanel(layout.game, layout.right, layout.scale, right);
            CHECK(layout.left.rowCount <= 12 && layout.right.rowCount <= 12);
            if (layout.left.rowCount && layout.right.rowCount) {
                CHECK(layout.left.frame.x + layout.left.frame.width <= layout.right.frame.x + 1e-5);
            }
            if (windowWidth == 1152 && count >= 12) CHECK(layout.left.rowCount == 12);
            if (windowWidth == 480 && count == 16) {
                CHECK(layout.left.rowCount < 12);
                checkClose(layout.left.fontSize, 9);
            }
            if (windowWidth == 1920) CHECK(layout.game.x > 0); // side black bars
            if (windowHeight == 1000) CHECK(layout.game.y > 0); // top/bottom black bars
        }
    }

    const auto narrow = training_text::layoutOverlay(1152, 672, {10, 20}, {});
    const auto wide = training_text::layoutOverlay(1152, 672, {10, 20, 100}, {});
    checkClose(narrow.left.frame.width, 20 * 3 + 18);
    checkClose(wide.left.frame.width, 84 * 3);
    CHECK(narrow.left.frame.width < wide.left.frame.width);

    std::vector<double> hiddenWideRow(16, 10);
    hiddenWideRow[15] = 1000; // Row 16 is not displayed at this window size.
    const auto hidden = training_text::layoutOverlay(1152, 672, hiddenWideRow, {});
    CHECK(hidden.left.rowCount == 12);
    checkClose(hidden.left.frame.width, 10 * 3 + 18);

    const auto empty = training_text::layoutOverlay(1152, 672, {}, {});
    CHECK(empty.left.rowCount == 0 && empty.right.rowCount == 0);
    const auto invalid = training_text::layoutOverlay(0, 672, {10}, {10});
    CHECK(invalid.scale == 0 && invalid.left.rowCount == 0);
}

void joinTest() {
    const std::uint32_t coin = 1u << (game::buttons + game::Coin);
    const std::uint32_t start = 1u << (game::buttons + game::Start);
    const std::uint32_t p1 = (1u << game::Left) | (1u << game::LP);
    for (int frame = 0; frame < training_text::join2PTotalFrames; ++frame) {
        const auto keys = training_text::join2PKeys(frame);
        CHECK((keys & ((1u << game::buttons) - 1)) == 0); // P1 is untouched.
        if (frame < 6) CHECK(keys == coin);
        else if (frame < 26) CHECK(keys == 0);
        else CHECK(keys == start);
        CHECK((p1 | keys) == (p1 | training_text::join2PKeys(frame)));
    }
    CHECK(training_text::join2PKeys(-1) == 0);
    CHECK(training_text::join2PKeys(training_text::join2PTotalFrames) == 0);

    training_text::JoinSequence sequence;
    CHECK(!sequence.active());
    CHECK(sequence.next() == 0);
    sequence.start();
    CHECK(sequence.active());
    int coinFrames = 0, releaseFrames = 0, startFrames = 0;
    for (int frame = 0; frame < training_text::join2PTotalFrames; ++frame) {
        const auto keys = sequence.next();
        if (keys == coin) ++coinFrames;
        else if (keys == 0) ++releaseFrames;
        else if (keys == start) ++startFrames;
        else CHECK(false);
    }
    CHECK(coinFrames == 6);
    CHECK(releaseFrames == 20);
    CHECK(startFrames == 6);
    CHECK(!sequence.active());
    CHECK(sequence.next() == 0);
}

std::string withoutTrainingKeys(const std::string& input) {
    std::istringstream lines(input);
    std::string result, line;
    while (std::getline(lines, line)) {
        if (line.rfind("keyboard.training.", 0) == 0) continue;
        result += line + "\n";
    }
    return result;
}

void settingsTest(const fs::path& root) {
    Settings defaults;
    CHECK(defaults.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingReset)] == 15); // R
    CHECK(defaults.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingToggle)] == 17); // T

    Settings swap;
    const auto old = swap.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)];
    CHECK(swap.assignKeyboard(KeyboardAction::TrainingReset, old));
    CHECK(swap.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingReset)] == old);
    CHECK(swap.keyboard[static_cast<std::size_t>(KeyboardAction::P1Coin)] == 15);

    // With no conflict, an old file still gets the new default shortcuts.
    Settings plain;
    const auto plainSource = root / "plain-new-format-source.txt";
    CHECK(plain.save(plainSource));
    const auto freeLegacy = root / "legacy-free.txt";
    writeText(freeLegacy, withoutTrainingKeys(readText(plainSource)));
    Settings freeLoaded;
    CHECK(freeLoaded.load(freeLegacy));
    CHECK(freeLoaded.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingReset)] == 15);
    CHECK(freeLoaded.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingToggle)] == 17);

    // Make a real old-format file in which R and T belong to existing actions.
    Settings custom;
    CHECK(custom.assignKeyboard(KeyboardAction::Pause, 15));
    CHECK(custom.assignKeyboard(KeyboardAction::Screenshot, 17));
    const auto source = root / "new-format-source.txt";
    CHECK(custom.save(source));
    const auto legacy = root / "legacy.txt";
    writeText(legacy, withoutTrainingKeys(readText(source)));
    Settings loaded;
    CHECK(loaded.load(legacy));
    CHECK(loaded.keyboard[static_cast<std::size_t>(KeyboardAction::Pause)] == 15);
    CHECK(loaded.keyboard[static_cast<std::size_t>(KeyboardAction::Screenshot)] == 17);
    CHECK(loaded.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingReset)] == settings::unassignedKeyboardKey);
    CHECK(loaded.keyboard[static_cast<std::size_t>(KeyboardAction::TrainingToggle)] == settings::unassignedKeyboardKey);
    CHECK(settings::ansiKeyName(settings::unassignedKeyboardKey).empty());

    // Saving and loading the blank entries must not resurrect the defaults.
    const auto roundtrip = root / "legacy-roundtrip.txt";
    CHECK(loaded.save(roundtrip));
    Settings again;
    CHECK(again.load(roundtrip));
    CHECK(again.keyboard == loaded.keyboard);
    const auto saved = readText(roundtrip);
    CHECK(saved.find("keyboard.training.reset=") != std::string::npos);
    CHECK(saved.find("keyboard.training.toggle=") != std::string::npos);
    CHECK(saved.find("training.enabled") == std::string::npos);
    CHECK(saved.find("training.enabled=") == std::string::npos);
}

void runTests(const fs::path& root) {
    textTest();
    displayTest();
    layoutTest();
    joinTest();
    settingsTest(root);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--self-test-fail") == 0) {
            std::printf("Running intentional layout CHECK failure self-test...\n");
            std::fflush(stdout);
            const auto layout = training_text::layoutOverlay(1152, 672,
                std::vector<double>(16, 20), {});
            CHECK(layout.left.rowCount == 13); // Deliberately wrong: the limit is twelve.
            return 0; // unreachable
        }
    }
    const fs::path root = fs::current_path() / "obj" /
        ("sf2hd-training-text-test-" + std::to_string(static_cast<long long>(getpid())));
    std::error_code error;
    fs::remove_all(root, error);
    CHECK(fs::create_directories(root));
    try {
        runTests(root);
        fs::remove_all(root, error);
        CHECK(!error);
        std::printf("training-text tests passed\n");
        return 0;
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "training-text test exception: %s\n", exception.what());
        return 1;
    }
}
