#pragma once
#include "engine.h"
#include "sf2hd_core.h"
#include "sf2hd_light_gpu.h"
#include <future>
#include <map>
#include <set>

namespace render {
enum class Level { Off, Medium, High };
enum class PipelineKind { Fighters, Guile, Bison };
using Settings = std::map<std::string, std::string>;
struct Mask {
    game::Pixels pixels;
    int width = 0, height = 0;
};
struct StageFeatures {
    bool refl = false;
    bool zone = false;
    bool dhCorrige = false;
    bool blanka = false;
    bool honda = false;
    bool ken = false;
    bool sun = false;
    uint32_t key() const {
        return (uint32_t(blanka) << 0) | (uint32_t(ken) << 1) | (uint32_t(honda) << 2) |
               (uint32_t(refl) << 3) | (uint32_t(dhCorrige) << 4) | (uint32_t(zone) << 5) |
               (uint32_t(sun) << 6);
    }
};
struct StageMaps {
    PipelineKind kind = PipelineKind::Fighters;
    Mask reflection;
    Mask rays;
    Mask sunMap;
    Mask sunLut;
    std::vector<Mask> layers;
    StageFeatures features;
};
struct Frame {
    sf2hd::light_packet packet;
    Sf2hdGpuLight gpu{};
    game::Pixels aux, behind, hud;
    std::array<unsigned char, sf2hd::HD_H> hudRows{};
    bool hudRowsValid = false;
    bool valid = false;
};

// Stage resources are prepared on the loading thread and used on the render thread.
struct Surface {
    virtual ~Surface() = default;
    virtual std::shared_ptr<void> draw(const Frame&, const game::Pixels&) = 0;
};
struct Device {
    virtual ~Device() = default;
    virtual std::shared_ptr<Surface> prepare(const StageMaps&, Level) = 0;
};

class Lighting {
    struct Scene;
    sf2hd::compositor& core;
    Settings settings;
    std::string root;
    std::shared_ptr<Device> device;
    Level level;
    bool sync;
    std::shared_ptr<sf2hd::light_config> config;
    std::shared_ptr<Scene> scene;
    std::future<std::shared_ptr<Scene>> loading;
    unsigned requested = 0;
    int stage = -1;
    bool failed = false;
    Frame frame;
    std::shared_ptr<Scene> load(int stageId, unsigned characters, std::set<std::string> skip) const;
    void release();
    void update(const sf2hd::frame_source&);
    void fillConstants(const sf2hd::frame_source&);
public:
    Lighting(sf2hd::compositor&, std::string root, Settings, Level, bool sync, std::shared_ptr<Device>);
    sf2hd::frame_result compose(const sf2hd::frame_source&, game::Pixels&, std::shared_ptr<void>&);
    const Frame& data() const { return frame; }
    std::string packPath() const;
    double loadMs = 0;
};
}
