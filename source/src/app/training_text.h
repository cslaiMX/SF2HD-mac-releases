#pragma once

#include "training.h"
#include <cstdint>
#include <string>
#include <vector>

// Platform-neutral text and input-timing helpers for the training UI.  This
// header deliberately has no AppKit dependency so it can be tested with -DNDEBUG.
namespace training_text {

std::string directionLabel(std::uint8_t direction);
std::string buttonLabel(unsigned bit);
std::string inputText(const game::TrainingView::Input& input);
// The core keeps sixteen input entries; the overlay displays at most twelve.
constexpr int maxInputRows = 12;
std::vector<std::string> inputLines(const game::TrainingView& view);
std::vector<std::string> statusLines(const game::TrainingView& view);
bool shouldShow(const game::TrainingSettings& settings, const game::TrainingView& view);

// Compare only the values which can affect each overlay panel. Frame counts
// are compared after the displayed 99-frame clamp; hidden input rows are ignored.
bool sameInputDisplay(const game::TrainingView& a, const game::TrainingView& b);
bool sameStatusDisplay(const game::TrainingView& a, const game::TrainingView& b);
bool sameDisplay(const game::TrainingView& a, const game::TrainingView& b);

// Rectangles use AppKit window coordinates (the origin is at the bottom left).
// lineWidths are measured with the 5.4-point reference font; layoutOverlay
// scales them when the minimum 9-point font is required.
struct Rect {
    double x = 0, y = 0, width = 0, height = 0;
};
struct PanelLayout {
    Rect frame;
    std::vector<Rect> lines;
    double fontSize = 0; // points
    int rowCount = 0;
};
struct OverlayLayout {
    Rect game;
    PanelLayout left, right;
    double scale = 0;
};

// Calculate both panels without AppKit. The left panel shows at most twelve
// rows; both panels stay between native y=48 and y=124.
OverlayLayout layoutOverlay(double windowWidth, double windowHeight,
                            const std::vector<double>& leftLineWidths,
                            const std::vector<double>& rightLineWidths);

// A join request is a frame-driven sequence, not a timer on the UI thread.
// Frames 0..5 hold P2 Coin, frames 6..25 are released, and frames 26..31
// hold P2 Start.  The returned mask contains P2 bits only.
constexpr int join2PCoinFrames = 6;
constexpr int join2PReleaseFrames = 20;
constexpr int join2PStartFrames = 6;
constexpr int join2PTotalFrames = join2PCoinFrames + join2PReleaseFrames + join2PStartFrames;
std::uint32_t join2PKeys(int frame);

class JoinSequence {
    int frame = 0;
    bool running = false;
public:
    void start() { frame = 0; running = true; }
    bool active() const { return running; }
    std::uint32_t next();
};

} // namespace training_text
