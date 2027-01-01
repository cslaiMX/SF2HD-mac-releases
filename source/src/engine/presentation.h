#pragma once
#include "engine.h"
#include "sf2hd_core.h"
#include "light.h"
#include <atomic>

namespace game {
bool decodePNG(const std::string& path, Pixels* pixels, int& w, int& h);
bool decodePNGData(const std::string& path, Pixels* pixels, int& w, int& h);

struct Snapshot {
    sf2hd::frame_source source;
    Pixels native;
    double captureMs = 0;
    bool lightEnabled = true;
    void capture(unsigned azules = 0, unsigned viejas = 0, const sf2hd::fx::notas& notas = {});
    Snapshot() = default;
    Snapshot(const Snapshot&) = delete;

private:
    std::array<sf2hd::obj_entry, 256> objects, newer[2];
    std::array<uint16_t, 0xc00> palette;
    std::array<uint32_t, 0xc00> colors;
    std::array<uint8_t, 0x10000> ram;
    std::array<uint16_t, 0x2000> maps[4];
    std::array<uint16_t, 1024> rows;
    unsigned proyAzules = 0, proyViejas = 0;
    sf2hd::fx::notas proyNotas{};
    Pixels tiles[4], high, scratch;
    int highLayer = 0;
    struct Sprite {
        int x, y, width, height;
        size_t offset;
    };
    std::array<Sprite, 256> sprites;
    Pixels spritePixels;
    static bool plane(void*, int, int, int, uint32_t*);
    static bool rectangle(void*, int, int, int, uint32_t*, int, int, int, int);
};

struct Picture {
    Pixels pixels;
    std::shared_ptr<void> texture;
    int width = game::width;
    int height = game::height;
};

class Presenter {
    std::string root;
    sf2hd::compositor compositor;
    bool hd;
    std::unique_ptr<render::Lighting> lighting;
    std::atomic<bool> lightOn{true};
public:
    Presenter(std::string assets, bool hd, bool deterministic, render::Level = render::Level::Off,
              std::shared_ptr<render::Device> = {});
    const render::Lighting* light() const { return lighting.get(); }
    void setLight(bool enabled);
    bool lightEnabled() const { return lighting && lightOn.load(); }
    sf2hd::frame_result render(const Snapshot& frame, Picture& result);
};
}
