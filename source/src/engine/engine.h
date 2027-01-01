#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "music.h"
#include "sf2hd_fx.h"
#include "training.h"

namespace game {
constexpr int width = 384, height = 224, scale = 4;
constexpr int buttons = 12;
enum Button { Coin, Start, Up, Down, Left, Right, LP, MP, HP, LK, MK, HK };
using Pixels = std::vector<uint32_t>;
using Audio = std::vector<int16_t>;
struct Snapshot;

class Engine {
    std::array<uint8_t*, buttons * 2> inputs{};
    Pixels native;
    Audio samples;
    int forcedStage = -1;
    unsigned proyAzules = 0, proyViejas = 0;
    sf2hd::fx::notas proyNotas{};
    Training trainer;
public:
    explicit Engine(const std::string& rom);
    ~Engine();
    Engine(const Engine&) = delete;
    double fps() const;
    void step(uint32_t keys, Snapshot* capture);
    void recordProjectiles(const unsigned char* ram);
    unsigned projectileBlues() const { return proyAzules; }
    unsigned projectileOld() const { return proyViejas; }
    const sf2hd::fx::notas& projectileNotes() const { return proyNotas; }
    // Debug: write the stage byte (0xff89bf) on every frame; < 0 disables (default).
    void forceStage(int stage) { forcedStage = stage; }
    // Training mode. Its setters and view() may be used from any thread while the engine exists.
    Training& training() { return trainer; }
    const Pixels& image() const { return native; }
    const Audio& sound() const { return samples; }
    // Replacement music on/off while running (any thread; applied at the next audio block).
    static void setMusic(music::Mode mode) { music::setMode(mode); }
    static music::Mode musicMode() { return music::mode(); }
};
}
