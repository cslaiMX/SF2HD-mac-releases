#include "training_text.h"
#include "engine.h"

#include <algorithm>
#include <array>

namespace training_text {
namespace {
constexpr std::array<const char*, 9> directions = {
    u8"↙", u8"↓", u8"↘", u8"←", u8"·", u8"→", u8"↖", u8"↑", u8"↗"
};
constexpr std::array<const char*, 6> buttons = {
    u8"輕拳", u8"中拳", u8"重拳", u8"輕腳", u8"中腳", u8"重腳"
};

std::string number(int value) { return std::to_string(value); }
} // namespace

std::string directionLabel(std::uint8_t direction) {
    if (direction < 1 || direction > 9) return "?";
    return directions[direction - 1];
}

std::string buttonLabel(unsigned bit) {
    return bit < buttons.size() ? buttons[bit] : "";
}

std::string inputText(const game::TrainingView::Input& input) {
    const auto shownFrames = std::min<std::uint32_t>(input.frames, 99);
    std::string result = shownFrames < 10 ? " " + number(shownFrames) : number(shownFrames);
    result += " " + directionLabel(input.direction);
    bool any = false;
    for (unsigned bit = 0; bit < buttons.size(); ++bit) {
        if (!(input.buttons & (1u << bit))) continue;
        result += any ? "+" : " ";
        result += buttonLabel(bit);
        any = true;
    }
    return result;
}

std::vector<std::string> inputLines(const game::TrainingView& view) {
    std::vector<std::string> result;
    const int count = std::max(0, std::min<int>(view.inputCount, view.inputs.size()));
    const int shown = std::min(count, maxInputRows);
    result.reserve(shown);
    for (int i = 0; i < shown; ++i) result.push_back(inputText(view.inputs[i]));
    return result;
}

std::vector<std::string> statusLines(const game::TrainingView& view) {
    std::vector<std::string> result;
    if (view.resetPending) result.emplace_back(u8"重設中…");
    if (!view.players[1].human) {
        result.emplace_back(u8"對手是電腦");
        result.emplace_back(u8"請讓 2P 加入");
    }
    const auto& combo = view.combos[0];
    result.push_back(u8"連段 " + number(combo.hits));
    result.push_back(u8"傷害 " + number(combo.damage));
    result.push_back(u8"最後 " + number(combo.last));
    result.push_back(u8"最大 " + number(combo.best));
    result.push_back(u8"2P 體力 " + number(view.players[1].life));
    return result;
}

bool shouldShow(const game::TrainingSettings& settings, const game::TrainingView& view) {
    return settings.enabled && view.active;
}

bool sameInputDisplay(const game::TrainingView& a, const game::TrainingView& b) {
    // The overlay displays at most twelve rows and clamps the frame count to 99.
    // Ignore changes which cannot affect any visible row.
    const int ac = std::min(std::max(0, std::min<int>(a.inputCount, a.inputs.size())), maxInputRows);
    const int bc = std::min(std::max(0, std::min<int>(b.inputCount, b.inputs.size())), maxInputRows);
    if (ac != bc) return false;
    for (int i = 0; i < ac; ++i) {
        const auto& ai = a.inputs[i];
        const auto& bi = b.inputs[i];
        if (ai.direction != bi.direction || ai.buttons != bi.buttons ||
            std::min(ai.frames, 99u) != std::min(bi.frames, 99u)) return false;
    }
    return true;
}

bool sameStatusDisplay(const game::TrainingView& a, const game::TrainingView& b) {
    if (a.resetPending != b.resetPending || a.players[1].life != b.players[1].life ||
        a.players[1].human != b.players[1].human) return false;
    const auto& ac = a.combos[0];
    const auto& bc = b.combos[0];
    return ac.hits == bc.hits && ac.damage == bc.damage && ac.last == bc.last &&
        ac.best == bc.best;
}

bool sameDisplay(const game::TrainingView& a, const game::TrainingView& b) {
    return a.active == b.active && sameInputDisplay(a, b) && sameStatusDisplay(a, b);
}

namespace {
constexpr double referenceFontSize = 5.4;
constexpr double referenceLineHeight = 6.2;
constexpr double minimumFontSize = 9.0;
constexpr double panelTop = 48;
constexpr double panelBottom = 124;
constexpr double maximumPanelWidth = 84;
constexpr double horizontalPadding = 3;
constexpr double verticalPadding = 0.5;
constexpr int maximumPanelRows = maxInputRows;

PanelLayout makePanel(const Rect& game, double scale, double fontSize,
                      bool left, const std::vector<double>& lineWidths) {
    PanelLayout panel;
    panel.fontSize = fontSize;
    if (lineWidths.empty() || scale <= 0) return panel;

    const double availableHeight = (panelBottom - panelTop) * scale;
    const double lineHeight = fontSize * referenceLineHeight / referenceFontSize;
    const double initialPadding = std::min(verticalPadding * scale, availableHeight / 2);
    const double usableHeight = availableHeight - 2 * initialPadding;
    const int byHeight = usableHeight >= lineHeight
        ? static_cast<int>(usableHeight / lineHeight + 1e-9) : 0;
    const int rowLimit = std::max(0, std::min(maximumPanelRows, byHeight));
    const std::size_t count = std::min(lineWidths.size(), static_cast<std::size_t>(rowLimit));
    if (count == 0) return panel;

    // Widths were measured at the reference font. At small window sizes the
    // 9-point minimum makes the text wider than a simple scale factor.
    double widest = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double width = std::max(0.0, lineWidths[i]) * fontSize / referenceFontSize;
        widest = std::max(widest, width);
    }
    const double margin = horizontalPadding * scale;
    const double width = std::min(maximumPanelWidth * scale, widest + 2 * margin);
    const double usedHeight = count * lineHeight;
    const double padding = std::min(verticalPadding * scale,
        std::max(0.0, (availableHeight - usedHeight) / 2));
    const double height = usedHeight + 2 * padding;
    const double x = left ? game.x + margin : game.x + game.width - margin - width;
    const double top = game.y + game.height - panelTop * scale;
    panel.frame = {x, top - height, width, height};
    panel.rowCount = static_cast<int>(count);
    panel.lines.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double y = panel.frame.y + padding + (count - i - 1) * lineHeight;
        panel.lines.push_back({panel.frame.x + margin, y,
            std::max(0.0, width - 2 * margin), lineHeight});
    }
    return panel;
}
} // namespace

OverlayLayout layoutOverlay(double windowWidth, double windowHeight,
                            const std::vector<double>& leftLineWidths,
                            const std::vector<double>& rightLineWidths) {
    OverlayLayout result;
    if (!(windowWidth > 0) || !(windowHeight > 0)) return result;
    const double scale = std::min(windowWidth / game::width, windowHeight / game::height);
    if (!(scale > 0)) return result;
    result.scale = scale;
    result.game = {(windowWidth - game::width * scale) / 2,
        (windowHeight - game::height * scale) / 2,
        game::width * scale, game::height * scale};
    const double fontSize = std::max(minimumFontSize, referenceFontSize * scale);
    result.left = makePanel(result.game, scale, fontSize, true, leftLineWidths);
    result.right = makePanel(result.game, scale, fontSize, false, rightLineWidths);
    return result;
}

std::uint32_t join2PKeys(int frame) {
    if (frame < 0 || frame >= join2PTotalFrames) return 0;
    if (frame < join2PCoinFrames) return 1u << (game::buttons + game::Coin);
    if (frame < join2PCoinFrames + join2PReleaseFrames) return 0;
    return 1u << (game::buttons + game::Start);
}

std::uint32_t JoinSequence::next() {
    if (!running) return 0;
    const auto keys = join2PKeys(frame++);
    if (frame >= join2PTotalFrames) {
        running = false;
        frame = 0;
    }
    return keys;
}

} // namespace training_text
