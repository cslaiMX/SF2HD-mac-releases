#include "maps.h"
#include "presentation.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace render {
namespace {
using Clock = std::chrono::steady_clock;
// Registered scene IDs correspond to the stage_id and scene in each scene.json.
const std::map<int, std::string> supported = {
    {0, "ryu-castle-rooftop"},
    {1, "honda-bathhouse"},
    {2, "blanka-riverside"},
    {3, "guile-airbase"},
    {4, "ken-american-harbor"},
    {5, "chunli-market"},
    {6, "zangief-factory"},
    {7, "dhalsim-temple"},
    {8, "bison-thai-temple"},
    {9, "sagat-thailand"},
    {10, "balrog-las-vegas"},
    {11, "vega-spanish-tavern"},
    {12, "h24-bonus-coche"},
    {13, "h24-bonus-barriles"},
    {14, "h24-bonus-tambores"},
};

float number(const Json& obj, const char* key, float fallback = 0) {
    auto value = obj.get(key);
    return value ? float(value->number) : fallback;
}

void color(const Json& obj, const char* key, float* out, float factor = 1) {
    auto& rgb = field(obj, key).items;
    if (rgb.size() != 3) throw std::runtime_error(std::string("Invalid light vector ") + key);
    for (int i = 0; i < 3; ++i) out[i] = float(rgb[i].number) * factor;
}

void emitters(sf2hd::light_config& config, const Json& doc, const std::string& pipeline, float pcScale = 1.f) {
    for (const auto& item : field(doc, "fx").items) {
        auto& solo = field(item, "solo").text;
        if (!solo.empty() && solo != pipeline) continue;
        auto key = sf2hd::light_key(field(item, "texture").text);
        auto& target = config.fx[key];
        float flicker = number(item, "parpadeo");
        if (!target.lights.empty() && !number(item, "forzar")) {
            if (flicker > 0) target.flicker = flicker;
            continue;
        }
        target = {};
        auto& k = field(item, "kind").text;
        target.projectile = k == "proj";
        target.kind = k == "pc" ? 1 : 0;
        target.mat = int(number(item, "mat", sf2hd::MAT_FX));
        target.actor = number(item, "actor") != 0;
        target.flicker = flicker;
        if (item.get("glow_color")) color(item, "glow_color", target.glow);
        float scale = target.kind == 1 ? pcScale : 1.f;
        for (const auto& point : field(item, "lights").items) {
            auto& p = point.items;
            if (p.size() == 3)
                target.lights.push_back({float(p[0].number), float(p[1].number), float(p[2].number) * scale});
        }
    }
}

void variants(sf2hd::light_config& config, const Json& doc, const std::string& directory) {
    std::map<std::string, std::shared_ptr<sf2hd::override_tex>> textures;
    for (const auto& item : field(doc, "variantes").items) {
        sf2hd::light_config::fx_variant variant;
        variant.attacker = int(number(item, "atacante", -1));
        variant.rojo = number(item, "rojo") != 0;
        variant.key = sf2hd::light_key(field(item, "clave").text);
        auto& texture = textures[field(item, "file").text];
        if (!texture) {
            texture = std::make_shared<sf2hd::override_tex>();
            if (!game::decodePNG(directory + field(item, "file").text, &texture->px, texture->w, texture->h))
                throw std::runtime_error("Cannot load " + field(item, "file").text);
        }
        variant.tex = texture;
        config.variants[sf2hd::light_key(field(item, "texture").text)].push_back(variant);
    }
}

void particlesConfig(sf2hd::light_config& cfg, const Json& doc, const Settings& settings, const std::string& root) {
    const auto* v = doc.get("particulas");
    if (!v) return;
    auto& c = cfg.particulas;
    c.on = number(*v, "on", 1.f) != 0;
    c.hadouken = number(*v, "hadouken", 1.f) != 0;
    c.sonic = number(*v, "sonic", 1.f) != 0;
    c.tiger = number(*v, "tiger", 1.f) != 0;
    c.yoga = number(*v, "yoga", 1.f) != 0;
    c.blanka = number(*v, "blanka", 1.f) != 0;
    c.psycho = number(*v, "psycho", 1.f) != 0;
    c.luz = number(*v, "luz", 1.f);
    c.ganancia = number(*v, "ganancia", 1.f);
    c.reflejo = number(*v, "reflejo", 0.8f);
    c.bajada = number(*v, "bajada", 1.f);
    c.relieve = number(*v, "relieve", 0.f) != 0;
    auto setting = [&](const char* key, const char* fallback) -> std::string {
        auto it = settings.find(key);
        return it != settings.end() ? it->second : std::string(fallback);
    };
    std::string alt = setting("light_fx_shader", "");
    if (!alt.empty()) {
        std::string full = root + "/" + alt;
        if (FILE* f = std::fopen(full.c_str(), "rb")) {
            std::fclose(f);
            double e = std::stod(setting("estelas", "100"));
            c.estelas = e < 0 ? 0.f : (e > 300 ? 3.f : float(e / 100.0));
        }
    }
    c.elec = std::stoi(setting("blanka_electricidad", "2"));
    c.rayos_alt = std::stoi(setting("blanka_rayos_alt", "0"));
    if (const char* off = std::getenv("SF2HD_FX_OFF"))
        if (std::atoi(off)) c.on = false;
}

struct Lamp {
    float u, v, z, intensity, radius, rim, diffuse, rgb[3];
    int layer;
};
}

struct Rays {
    bool on = false;
    float sol[2] = {-1810, -7000};
    float vCopa = -90, u0 = -256, escala = 2;
    float s3x0 = 30, s3yRef = -64, filaRef = 87.5f, yPiso = 800;
    float luz[3] = {-0.55f, 0.70f, 0.45f};
    float nivel = 1;
    int width = 0, height = 0;
};

struct Sun {
    bool on = false;
    float u = 0, v = 0, r = 32.88f;
    int width = 0, height = 0;
};

struct GuileData {
    float planeShift = 0.f;
    float flare[3] = {1.f, 8.f, 900.f};
    float sunXY[2] = {2100.f, 208.f};
    float canopyU = 1470.f;
    float refEmission = 11846.748f;
    std::vector<float> rowSpeed;
    std::vector<float> ambCams, ambXs, ambTable;

    void ambientAt(float cam, float xout, float* rgb) const {
        rgb[0] = 0.66f; rgb[1] = 0.49f; rgb[2] = 0.40f;
        if (ambTable.empty()) return;
        int nx = int(ambXs.size());
        auto locate = [](const std::vector<float>& v, float x, int& i, float& t) {
            int n = int(v.size());
            i = 0;
            while (i + 2 < n && x > v[i + 1]) ++i;
            t = v[i + 1] > v[i] ? (x - v[i]) / (v[i + 1] - v[i]) : 0.f;
            t = std::clamp(t, 0.f, 1.f);
        };
        int ic = 0, ix = 0;
        float tc = 0.f, tx = 0.f;
        locate(ambCams, cam, ic, tc);
        locate(ambXs, xout, ix, tx);
        for (int k = 0; k < 3; ++k) {
            auto at = [&](int c, int x) { return ambTable[(size_t(c) * nx + x) * 3 + k]; };
            float a = at(ic, ix) * (1.f - tx) + at(ic, ix + 1) * tx;
            float b = at(ic + 1, ix) * (1.f - tx) + at(ic + 1, ix + 1) * tx;
            rgb[k] = a * (1.f - tc) + b * tc;
        }
    }
};

struct BisonData {
    float amb[3] = {0.50f, 0.48f, 0.64f};
    float reflFuerza = 0.68f;
    float reflNitido = 20.f;
    float reflPaso = 110.f;
    float reflDesvanecer = 330.f;
    std::vector<float> rowSpeed;
    std::vector<std::array<float, 3>> lamps;
};

struct Lighting::Scene {
    PipelineKind kind = PipelineKind::Fighters;
    unsigned characters = 0;
    std::string packPath;
    sf2hd::light_config config;
    Sf2hdGpuLight constants{};
    std::vector<Lamp> lamps;
    Rays rays;
    Sun sun;
    GuileData guile;
    BisonData bison;
    std::shared_ptr<Surface> surface;
    double ms = 0;
};

Lighting::Lighting(sf2hd::compositor& compositor, std::string assets, Settings ini, Level quality,
                   bool deterministic, std::shared_ptr<Device> gpu)
    : core(compositor), settings(std::move(ini)), root(std::move(assets)), device(std::move(gpu)),
      level(quality), sync(deterministic), config(std::make_shared<sf2hd::light_config>()) {
    core.set_light(config);
}

std::shared_ptr<Lighting::Scene> Lighting::load(int stageId, unsigned characters, std::set<std::string> skip) const {
    auto start = Clock::now();
    auto scene = std::make_shared<Scene>();
    scene->characters = characters;
    auto& cfg = scene->config;
    cfg.scene = supported.at(stageId);
    cfg.gpu_layers = 0;
    cfg.on = true;
    cfg.pack = stageId;
    Json doc;
    auto& pack = scene->packPath;
    std::string pipeline;
    for (const auto& path : paths(settings.at("light_pack"))) {
        auto candidate = parseJson(readFile(root + "/" + path), path);
        auto kind = field(candidate, "pipeline").text;
        if (kind.empty()) kind = "guile";
        if (kind == "fighters" && field(candidate, "escenarios").get(cfg.scene.c_str())) {
            doc = std::move(candidate);
            pack = path;
            pipeline = kind;
            break;
        }
        if (kind != "fighters" && field(candidate, "scene").text == cfg.scene) {
            doc = std::move(candidate);
            pack = path;
            pipeline = kind;
            break;
        }
    }
    if (pack.empty()) throw std::runtime_error("No light pack for " + cfg.scene);
    auto& g = scene->constants;
    StageMaps maps;
    auto packDir = root + "/" + pack.substr(0, pack.rfind('/') + 1);

    if (pipeline == "guile") {
        scene->kind = PipelineKind::Guile;
        maps.kind = PipelineKind::Guile;
        if (doc.get("gpu_layers")) {
            cfg.gpu_layers = 0;
            for (const auto& item : field(doc, "gpu_layers").items) cfg.gpu_layers |= 1u << int(item.number);
        }
        for (const auto& item : field(doc, "hide_regions").items) cfg.hide_regions.push_back(item.text);
        for (const auto& item : field(doc, "hide_props").items) cfg.hide_props.push_back(item.text);
        if (doc.get("regions") && field(doc, "regions").get("fence")) {
            auto& fe = field(field(doc, "regions"), "fence").items;
            if (fe.size() == 2) { cfg.fence_x = int(fe[0].number); cfg.fence_y = int(fe[1].number); }
        }
        cfg.hado_i = number(field(doc, "hado"), "i", 7.f);
        scene->guile.refEmission = number(field(doc, "hado"), "ref_emission", 11846.748f);
        scene->guile.planeShift = number(doc, "plane_depth_shift", 0.f);
        if (doc.get("lens_flare")) {
            auto& fl = field(doc, "lens_flare");
            scene->guile.flare[0] = number(fl, "intensity", 1.f);
            scene->guile.flare[1] = number(fl, "elements", 8.f);
            scene->guile.flare[2] = number(fl, "falloff_px", 900.f);
        }
        if (doc.get("sun") && field(doc, "sun").get("xy_s1_hd")) {
            auto& xy = field(field(doc, "sun"), "xy_s1_hd").items;
            if (xy.size() >= 2) { scene->guile.sunXY[0] = float(xy[0].number); scene->guile.sunXY[1] = float(xy[1].number); }
        }
        if (doc.get("glint")) scene->guile.canopyU = number(field(doc, "glint"), "canopy_u_hd", 1470.f);
        for (const auto& item : field(doc, "row_speed").items) scene->guile.rowSpeed.push_back(float(item.number));
        if (doc.get("ambient")) {
            auto& a = field(doc, "ambient");
            for (const auto& item : field(a, "cams").items) scene->guile.ambCams.push_back(float(item.number));
            for (const auto& item : field(a, "xs_out").items) scene->guile.ambXs.push_back(float(item.number));
            for (const auto& row : field(a, "table").items)
                for (const auto& cell : row.items)
                    for (const auto& ch : cell.items) scene->guile.ambTable.push_back(float(ch.number));
            if (scene->guile.ambTable.size() != scene->guile.ambCams.size() * scene->guile.ambXs.size() * 3)
                scene->guile.ambTable.clear();
        }
        const float defaultDir[] = {0, 0.979f, 0.205f, 0.25f};
        std::copy_n(defaultDir, 4, g.top[1]);
        g.top[2][0] = 0.85f;
        g.top[0][0] = g.top[0][1] = g.top[0][2] = 0.60f;
        g.top[0][3] = 0.65f;
        if (doc.get("luz_superior")) {
            auto& t = field(doc, "luz_superior");
            float topI = number(t, "intensidad", 0.60f);
            float topCol[3] = {1, 1, 1};
            if (t.get("color")) color(t, "color", topCol);
            for (int k = 0; k < 3; ++k) g.top[0][k] = topCol[k] * topI;
            g.top[0][3] = number(t, "anular_R", 0.65f);
            if (t.get("dir")) {
                color(t, "dir", g.top[1]);
                float n = std::sqrt(g.top[1][0]*g.top[1][0] + g.top[1][1]*g.top[1][1] + g.top[1][2]*g.top[1][2]);
                if (n > 1e-6f) for (int k = 0; k < 3; ++k) g.top[1][k] /= n;
            }
            if (t.get("anular_w") && field(t, "anular_w").items.size() == 2) {
                g.top[1][3] = float(field(t, "anular_w").items[0].number);
                g.top[2][0] = float(field(t, "anular_w").items[1].number);
            }
        }
        emitters(cfg, doc, "guile");
        auto fxPath = settings.at("light_fx");
        auto fx = parseJson(readFile(root + "/" + fxPath), fxPath);
        emitters(cfg, fx, "guile");
        variants(cfg, fx, root + "/" + fxPath.substr(0, fxPath.rfind('/') + 1));
        particlesConfig(cfg, fx, settings, root);
        static const char* layerKeys[10] = {"sky", "strip", "floor", "floor_n", "plane",
                                            "plane_nd", "plane_g1", "plane_g2", "fence", "fence_n"};
        static const char* layerNames[10] = {"sky.png", "strip.png", "floor.png", "floor-n.png", "plane.png",
                                             "plane-nd.png", "plane-g1.png", "plane-g2.png", "fence.png", "fence-n.png"};
        maps.layers.resize(10);
        auto& files = field(doc, "files");
        for (int i = 0; i < 10; ++i) {
            auto fn = files.get(layerKeys[i]) ? field(files, layerKeys[i]).text : std::string(layerNames[i]);
            auto lp = packDir + fn;
            if (!game::decodePNGData(lp, &maps.layers[i].pixels, maps.layers[i].width, maps.layers[i].height))
                throw std::runtime_error("Cannot load " + lp);
        }
        loadMaps(root, settings, pack, doc, characters, skip, cfg);
        if (device) scene->surface = device->prepare(maps, level);
        scene->ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        return scene;
    }

    if (pipeline == "bison") {
        scene->kind = PipelineKind::Bison;
        maps.kind = PipelineKind::Bison;
        if (doc.get("gpu_layers")) {
            cfg.gpu_layers = 0;
            for (const auto& item : field(doc, "gpu_layers").items) cfg.gpu_layers |= 1u << int(item.number);
        }
        for (const auto& item : field(doc, "hide_regions").items) cfg.hide_regions.push_back(item.text);
        for (const auto& item : field(doc, "hide_props").items) cfg.hide_props.push_back(item.text);
        for (const auto& item : field(doc, "region_mats").members) cfg.region_mats[item.first] = int(item.second.number);
        for (const auto& item : field(doc, "dip").members) cfg.dip[sf2hd::light_key(item.first)] = float(item.second.number);
        cfg.hado_i = number(field(doc, "hado"), "i", 7.f);
        float pcScale = doc.get("pc") ? number(field(doc, "pc"), "I_PC", 13.f) / cfg.hado_i : 1.f;
        for (const auto& item : field(doc, "row_speed").items) scene->bison.rowSpeed.push_back(float(item.number));
        for (const auto& item : field(doc, "lamps").items) {
            if (item.items.size() == 3)
                scene->bison.lamps.push_back({float(item.items[0].number), float(item.items[1].number), float(item.items[2].number)});
        }
        if (doc.get("noche")) {
            auto& nc = field(doc, "noche");
            if (nc.get("ambiente_luchadores")) color(nc, "ambiente_luchadores", scene->bison.amb);
            scene->bison.reflFuerza = number(nc, "refl_fuerza", 0.68f);
            scene->bison.reflNitido = number(nc, "refl_nitido_px", 20.f);
            scene->bison.reflPaso = number(nc, "refl_paso_px", 110.f);
            scene->bison.reflDesvanecer = number(nc, "refl_desvanecer_px", 330.f);
        }
        const float defaultDir[] = {0, 0.979f, 0.205f, 0.25f};
        std::copy_n(defaultDir, 4, g.top[1]);
        g.top[2][0] = 0.85f;
        g.top[0][0] = g.top[0][1] = g.top[0][2] = 0.60f;
        g.top[0][3] = 0.65f;
        if (doc.get("luz_superior")) {
            auto& t = field(doc, "luz_superior");
            float topI = number(t, "intensidad", 0.60f);
            float topCol[3] = {1, 1, 1};
            if (t.get("color")) color(t, "color", topCol);
            for (int k = 0; k < 3; ++k) g.top[0][k] = topCol[k] * topI;
            g.top[0][3] = number(t, "anular_R", 0.65f);
            if (t.get("dir")) {
                color(t, "dir", g.top[1]);
                float n = std::sqrt(g.top[1][0]*g.top[1][0] + g.top[1][1]*g.top[1][1] + g.top[1][2]*g.top[1][2]);
                if (n > 1e-6f) for (int k = 0; k < 3; ++k) g.top[1][k] /= n;
            }
            if (t.get("anular_w") && field(t, "anular_w").items.size() == 2) {
                g.top[1][3] = float(field(t, "anular_w").items[0].number);
                g.top[2][0] = float(field(t, "anular_w").items[1].number);
            }
        }
        g.top[0][3] = std::max(g.top[0][3], std::stof(settings.at("light_top_fill")));
        g.top[2][1] = std::stof(settings.at("light_top_post"));
        emitters(cfg, doc, "bison", pcScale);
        auto fxPath = settings.at("light_fx");
        auto fx = parseJson(readFile(root + "/" + fxPath), fxPath);
        emitters(cfg, fx, "bison", 1.f);
        variants(cfg, fx, root + "/" + fxPath.substr(0, fxPath.rfind('/') + 1));
        particlesConfig(cfg, fx, settings, root);
        maps.layers.resize(2);
        auto& files = field(doc, "files");
        auto s2Name = files.get("s2") ? field(files, "s2").text : std::string("s2.png");
        auto reflName = files.get("refl") ? field(files, "refl").text : std::string("refl.png");
        if (!game::decodePNGData(packDir + s2Name, &maps.layers[0].pixels, maps.layers[0].width, maps.layers[0].height))
            throw std::runtime_error("Cannot load " + packDir + s2Name);
        if (!game::decodePNGData(packDir + reflName, &maps.layers[1].pixels, maps.layers[1].width, maps.layers[1].height))
            throw std::runtime_error("Cannot load " + packDir + reflName);
        loadMaps(root, settings, pack, doc, characters, skip, cfg);
        if (device) scene->surface = device->prepare(maps, level);
        scene->ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        return scene;
    }

    auto& stageSettings = field(field(doc, "escenarios"), cfg.scene.c_str());
    color(stageSettings, "ambiente", g.c[1]);
    color(stageSettings, "dir", g.c[2]);
    auto& dir = g.c[2];
    float length = std::sqrt(dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2]);
    if (length > 1e-6f) for (int i = 0; i < 3; ++i) dir[i] /= length;
    dir[3] = number(stageSettings, "intensidad");
    color(stageSettings, "color", g.c[3]);
    g.c[3][3] = number(stageSettings, "borde");
    color(stageSettings, "color_borde", g.c[4]);

    const float defaultTopColor[3] = {1, 1, 1};
    float topColor[3] = {1, 1, 1}, topI = 0.60f, topR = 0.65f;
    auto readTop = [&](const Json& t) {
        topI = number(t, "intensidad", 0.60f);
        topR = number(t, "anular_R", 0.65f);
        std::copy_n(defaultTopColor, 3, topColor);
        if (t.get("color")) color(t, "color", topColor);
    };
    if (doc.get("luz_superior")) readTop(field(doc, "luz_superior"));
    if (stageSettings.get("luz_superior")) readTop(field(stageSettings, "luz_superior"));
    float topBoost = std::stof(settings.at("light_top_boost"));
    for (int i = 0; i < 3; ++i) g.top[0][i] = topColor[i] * topI * topBoost;
    g.top[0][3] = std::max(topR, std::stof(settings.at("light_top_fill")));
    // LoadGenericPack uses the default direction and thresholds for every fighters pack.
    const float direction[] = {0, 0.979f, 0.205f, 0.25f};
    std::copy_n(direction, 4, g.top[1]);
    g.top[2][0] = 0.85f;
    g.top[2][1] = std::stof(settings.at("light_top_post"));
    if (stageSettings.get("s3_origen") && field(stageSettings, "s3_origen").items.size() == 2) {
        auto& origin = field(stageSettings, "s3_origen").items;
        cfg.fence_x = int(origin[0].number);
        cfg.fence_y = int(origin[1].number);
    }
    for (auto& item : field(stageSettings, "puntos").items) {
        if (scene->lamps.size() == 5) break;
        Lamp lamp{number(item,"u"), number(item,"v"), number(item,"z"), number(item,"I",1),
                  number(item,"radio",600), number(item,"borde"), number(item,"difusa",1), {}, int(number(item,"capa",3))};
        color(item, "color", lamp.rgb);
        scene->lamps.push_back(lamp);
    }
    if (stageSettings.get("piso")) {
        auto& piso = field(stageSettings, "piso");
        g.c[6][2] = number(piso, "y_hd");
        g.c[6][3] = number(piso, "reflejo");
        g.c[8][2] = number(piso, "reflectividad", 0.55f);
    }
    if (stageSettings.get("sombra")) {
        auto& shadow = field(stageSettings, "sombra");
        cfg.shadow_alpha = number(shadow, "elipse_opacidad");
        cfg.shadow_ry_hd = number(shadow, "elipse_ry_hd");
        cfg.contact_alpha = number(shadow, "contacto_opacidad");
        cfg.contact_h_hd = number(shadow, "contacto_alto_hd");
    }
    for (auto& item : field(doc, "region_mats").members) cfg.region_mats[item.first] = int(item.second.number);
    cfg.fighters_only = cfg.region_mats.empty();
    cfg.hado_i = number(field(doc, "hado"), "i", 7);
    emitters(cfg, doc, "fighters");
    auto fxPath = settings.at("light_fx");
    auto fx = parseJson(readFile(root + "/" + fxPath), fxPath);
    emitters(cfg, fx, "fighters");
    variants(cfg, fx, root + "/" + fxPath.substr(0, fxPath.rfind('/') + 1));
    particlesConfig(cfg, fx, settings, root);

    if (stageSettings.get("zona_sombra")) {
        auto& zs = field(stageSettings, "zona_sombra");
        auto& z = cfg.zona;
        game::Pixels maskPx;
        int w = 0, h = 0;
        auto maskPath = packDir + field(zs, "mascara").text;
        if (!game::decodePNGData(maskPath, &maskPx, w, h) || w <= 0 || h <= 0)
            throw std::runtime_error("Cannot load " + maskPath);
        z.mask.resize(maskPx.size());
        for (size_t i = 0; i < maskPx.size(); ++i) z.mask[i] = uint8_t((maskPx[i] >> 16) & 255);
        z.w = w;
        z.h = h;
        z.on = true;
        if (zs.get("region")) z.region = field(zs, "region").text;
        z.row = int(number(zs, "fila", 200));
        z.half = int(number(zs, "media_px", 12));
        z.sol = number(zs, "sol", 0.60f);
        z.borde = number(zs, "borde", 0.85f);
        z.obj = number(zs, "obj", 0.55f);
        if (zs.get("ambiente")) color(zs, "ambiente", z.amb);
        if (zs.get("superior")) color(zs, "superior", z.sup);
        z.sup_k = number(zs, "superior_k", 0);
        if (zs.get("cielo")) {
            auto& cl = field(zs, "cielo");
            if (cl.get("dir")) color(cl, "dir", z.cielo_dir);
            if (cl.get("color")) color(cl, "color", z.cielo_col);
            z.cielo_i = number(cl, "intensidad", 0);
            z.cielo_wrap = number(cl, "wrap", 0.6f);
            float nn = std::sqrt(z.cielo_dir[0]*z.cielo_dir[0] + z.cielo_dir[1]*z.cielo_dir[1] + z.cielo_dir[2]*z.cielo_dir[2]);
            if (nn > 1e-6f) for (int k = 0; k < 3; ++k) z.cielo_dir[k] /= nn;
        }
        if (zs.get("rebote")) {
            auto& rb = field(zs, "rebote");
            z.reb_dy = number(rb, "dir_y", -0.15f);
            z.reb_dz = number(rb, "dir_z", 0.25f);
            if (rb.get("color")) color(rb, "color", z.reb_col);
            z.reb_i = number(rb, "intensidad", 0);
            z.reb_borde = number(rb, "borde", 0);
            z.lado_px = int(number(rb, "lado_px", 48));
            z.lado_umbral = number(rb, "lado_umbral", 0.05f);
        }
        if (zs.get("filo")) {
            auto& fl = field(zs, "filo");
            if (fl.get("color")) color(fl, "color", z.filo_col);
            z.filo_ancho = number(fl, "ancho_hd", 3.2f);
            z.filo_i = number(fl, "intensidad", 0);
        }
        if (zs.get("obj_piso")) {
            for (const auto& q : field(zs, "obj_piso").items) {
                sf2hd::light_config::zona_obj o;
                o.prefix = field(q, "prefijo").text;
                o.row = int(number(q, "fila", -1));
                o.half = int(number(q, "media_px", 4));
                z.objs.push_back(std::move(o));
            }
        }
        g.zone[0][2] = z.sol;
        g.zone[0][3] = z.borde;
        for (int k = 0; k < 3; ++k) {
            g.zone[1][k] = z.amb[k];
            g.zone[2][k] = z.sup[k];
            g.zone[4][k] = z.reb_col[k];
            g.zone[5][k] = z.cielo_dir[k];
            g.zone[6][k] = z.cielo_col[k];
            g.zone[7][k] = z.filo_col[k] * z.filo_i;
        }
        g.zone[1][3] = z.sup_k;
        g.zone[2][3] = z.reb_dz;
        g.zone[3][2] = z.reb_i;
        g.zone[3][3] = z.reb_borde;
        g.zone[4][3] = z.reb_dy;
        g.zone[5][3] = z.cielo_i;
        g.zone[6][3] = z.cielo_wrap;
        g.zone[7][3] = z.filo_ancho;
        maps.features.zone = true;
    }
    if (stageSettings.get("reflejo_planar")) {
        auto& reflection = field(stageSettings, "reflejo_planar");
        auto& background = field(reflection, "escenario");
        auto& fighter = field(reflection, "luchadores");
        float scale = number(reflection, "escala_px", 0.8f);
        cfg.refl.on = true;
        cfg.refl.region = field(reflection, "region").text;
        cfg.refl.floor_v = int(number(reflection, "fila_piso_textura"));
        g.refl[0][3] = level == Level::High ? number(background, "fuerza", 0.7f) : 0;
        g.refl[1][0] = scale * number(background, "paso_px", 40);
        g.refl[1][1] = scale * number(background, "desvanecer_px", 420);
        g.refl[1][2] = number(background, "realce", 0.9f);
        g.refl[1][3] = number(background, "maximo", 0.92f);
        g.refl[2][0] = number(background, "charco_nitido", 0.6f);
        g.refl[2][1] = number(background, "realce_base", 0.35f);
        g.refl[2][2] = level == Level::High ? number(fighter, "fuerza", 1.0f) : 0;
        g.refl[2][3] = scale * number(fighter, "paso_px", 40);
        g.refl[3][0] = scale * number(fighter, "desvanecer_px", 240);
        g.refl[3][1] = number(fighter, "maximo", 0.95f);
        g.refl[3][2] = number(reflection, "charco_poder", 0.35f);
        g.refl[3][3] = number(reflection, "charco_farol");
        auto maskPath = packDir + field(reflection, "mapa").text;
        if (!game::decodePNGData(maskPath, &maps.reflection.pixels, maps.reflection.width, maps.reflection.height))
            throw std::runtime_error("Cannot load " + maskPath);
        g.refl[4][0] = float(maps.reflection.width);
        g.refl[4][1] = float(maps.reflection.height);
        maps.features.refl = true;
        maps.features.dhCorrige = std::fabs(g.refl[2][0] - 0.777f) < 0.001f;
    }
    if (stageSettings.get("rayos")) {
        auto& ry = field(stageSettings, "rayos");
        auto& r = scene->rays;
        r.on = true;
        cfg.hud_mat = true;
        if (ry.get("sol") && field(ry, "sol").items.size() >= 2) {
            r.sol[0] = float(field(ry, "sol").items[0].number);
            r.sol[1] = float(field(ry, "sol").items[1].number);
        }
        r.vCopa = number(ry, "v_copa", -90);
        r.u0 = number(ry, "u0", -256);
        r.escala = number(ry, "escala", 2);
        r.s3x0 = number(ry, "s3x0", 30);
        r.s3yRef = number(ry, "s3y_ref", -64);
        r.filaRef = number(ry, "fila_ref", 87.5f);
        r.yPiso = number(ry, "y_piso", 800);
        if (ry.get("luz")) color(ry, "luz", r.luz);
        float len = std::sqrt(r.luz[0]*r.luz[0] + r.luz[1]*r.luz[1] + r.luz[2]*r.luz[2]);
        if (len > 1e-6f) for (int i = 0; i < 3; ++i) r.luz[i] /= len;
        r.nivel = number(ry, "nivel", 1);
        auto rayPath = packDir + field(ry, "mapa").text;
        if (!game::decodePNGData(rayPath, &maps.rays.pixels, maps.rays.width, maps.rays.height))
            throw std::runtime_error("Cannot load " + rayPath);
        r.width = maps.rays.width;
        r.height = maps.rays.height;
        maps.features.blanka = r.nivel < 1.5f;
        maps.features.honda = r.nivel >= 1.5f && r.nivel < 2.5f;
        maps.features.ken = r.nivel > 2.5f;
    }
    if (stageSettings.get("sol")) {
        auto& so = field(stageSettings, "sol");
        auto& s = scene->sun;
        s.on = true;
        s.u = number(so, "u_hd");
        s.v = number(so, "v_hd");
        s.r = number(so, "radio_hd", 32.88f);
        auto mapPath = packDir + field(so, "mapa").text;
        auto lutPath = packDir + field(so, "patron").text;
        if (!game::decodePNGData(mapPath, &maps.sunMap.pixels, maps.sunMap.width, maps.sunMap.height))
            throw std::runtime_error("Cannot load " + mapPath);
        if (!game::decodePNGData(lutPath, &maps.sunLut.pixels, maps.sunLut.width, maps.sunLut.height))
            throw std::runtime_error("Cannot load " + lutPath);
        s.width = maps.sunMap.width;
        s.height = maps.sunMap.height;
        maps.features.sun = true;
    }
    loadMaps(root, settings, pack, doc, characters, skip, cfg);
    if (device) scene->surface = device->prepare(maps, level);
    scene->ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return scene;
}

std::string Lighting::packPath() const {
    return scene ? scene->packPath : std::string{};
}

void Lighting::release() {
    for (auto& entry : config->overrides) core.drop_override(entry.first);
    for (auto& entry : config->variants)
        for (auto& variant : entry.second) core.drop_override(variant.key);
    *config = {};
    scene.reset();
    frame = {};
}

void Lighting::update(const sf2hd::frame_source& source) {
    auto ram = [&](int addr) { return source.ram8(source.user, addr); };
    int id = ram(0xff89bf);
    bool fight = ram(0xff8001) == 2 && ram(0xff8005) == 4;
    if (!fight || !supported.count(id) || !core.light_want_scene(supported.at(id))) id = -1;
    unsigned characters = id < 0 ? 0 : core.light_want_chars();
    if (id != stage || characters != requested) {
        release();
        failed = false;
        stage = id;
        requested = characters;
    }
    if (failed) return;
    if (!scene && !loading.valid() && stage >= 0 && characters) {
        std::set<std::string> skip;
        core.superseded_keys(characters, skip);
        loading = std::async(std::launch::async, &Lighting::load, this, stage, characters, std::move(skip));
        if (!sync) return;
    }
    if (loading.valid() && (sync || loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        auto ready = loading.get();
        if (ready->config.pack != stage || ready->characters != characters) return;
        scene = std::move(ready);
        *config = std::move(scene->config);
        loadMs = scene->ms;
        fprintf(stderr, "Light %s: %zu maps, %.2f ms\n", config->scene.c_str(), config->normals.size(), loadMs);
    }
}

void Lighting::fillConstants(const sf2hd::frame_source& source) {
    auto& g = frame.gpu;
    auto& p = frame.packet;
    g = scene->constants;
    g.valid = 1;
    g.aux = frame.aux.data();
    g.behind = frame.behind.data();
    g.pack = p.pack;
    auto fillParticles = [&](float reflMode) {
        if (p.fx.nquads <= 0 && p.fx.ndips <= 0) return;
        g.fx_n = p.fx.nquads;
        g.fx_quads = p.fx.nquads ? &p.fx.quads[0].x : nullptr;
        g.fx_ndips = std::min(p.fx.ndips, 4);
        for (int k = 0; k < g.fx_ndips; ++k) {
            g.fx_dips[k][0] = p.fx.dips[k].x;
            g.fx_dips[k][1] = p.fx.dips[k].y;
            g.fx_dips[k][2] = p.fx.dips[k].baja * p.fx_dip;
            g.fx_dips[k][3] = p.fx.dips[k].radio;
        }
        g.fx_par[0] = p.fx_gain;
        g.fx_par[1] = p.fx_refl;
        g.fx_par[2] = p.fx_dip;
        g.fx_par[3] = reflMode;
        g.fx_s2y = float(p.s2y);
    };
    if (scene->kind == PipelineKind::Guile) {
        const auto& gd = scene->guile;
        float u0 = 4.f * p.s2_row[100];
        float cam = (p.s2_row[100] - 235.f) / 0.7526f + 192.f;
        float c0[4] = {float(p.s1x), float(p.s1y), float(p.s2y), float(p.s3x)};
        float c1[4] = {float(p.s3y), float(15 + 2 * p.level) / 45.f, cam, gd.planeShift * (cam - 192.f) / 192.f};
        float sunx = gd.sunXY[0] - 4.f * float(p.s1x);
        float suny = gd.sunXY[1] - 4.f * float(p.s1y);
        float c2[4] = {1.25f * sunx, 1.25f * suny - 20.f, 0.f, float(p.nlights)};
        float c3[4] = {float(p.fx_box[0]), float(p.fx_box[1]), float(p.fx_box[2]), float(p.fx_box[3])};
        std::copy_n(c0, 4, g.c[0]);
        std::copy_n(c1, 4, g.c[1]);
        std::copy_n(c2, 4, g.c[2]);
        std::copy_n(c3, 4, g.c[3]);
        for (int a = 0; a < 2; ++a) {
            float x = p.actor_on[a] ? 1.25f * 0.5f * float(p.actor_box[a][0] + p.actor_box[a][2]) : 960.f;
            gd.ambientAt(cam, x, g.c[4 + a]);
            g.c[4 + a][3] = p.actor_on[a] ? 1.f : 0.f;
        }
        float xc = 1.25f * (gd.canopyU - u0);
        float s0 = std::clamp((1900.f - xc) / 2000.f, 0.f, 1.f);
        float c6[4] = {s0, u0, p.boost, 1.25f * p.pool_x};
        float boost = std::min(p.boost, 1.6f);
        float c7[4] = {p.nlights ? 1.6f * boost : 0.f, 0.9f, 0.f, 0.f};
        float c8[4] = {0.05f, 0.47f, 1.f, gd.refEmission * 1.5625f};
        float c9[4] = {gd.flare[0], gd.flare[1], gd.flare[2], 0.f};
        std::copy_n(c6, 4, g.c[6]);
        std::copy_n(c7, 4, g.c[7]);
        std::copy_n(c8, 4, g.c[8]);
        std::copy_n(c9, 4, g.c[9]);
        g.nlights = p.nlights;
        for (int i = 0; i < p.nlights && i < 16; ++i) {
            const auto& l = p.lights[i];
            g.lights[i][0] = 1.25f * l.x;
            g.lights[i][1] = 1.25f * l.y - 20.f;
            g.lights[i][2] = l.i;
            g.lights[i][3] = l.rel;
            bool own = l.kind == 0 && !(l.b >= l.r && l.b >= l.g && l.r < 0.45f);
            g.lcol[i][0] = l.r; g.lcol[i][1] = l.g; g.lcol[i][2] = l.b; g.lcol[i][3] = own ? 1.f : 0.f;
            if (own) { g.lights[i][2] *= 0.55f; g.lights[i][3] *= 0.55f; }
        }
        for (int r = 0; r < 224; ++r) {
            g.rows[r][0] = p.s2_row[r];
            g.rows[r][1] = r < int(gd.rowSpeed.size()) ? gd.rowSpeed[r] : 1.f;
            g.rows[r][2] = 0.f;
            g.rows[r][3] = 0.f;
        }
        std::memcpy(g.rows[224], g.lights, sizeof(g.lights));
        std::memcpy(g.rows[240], g.lcol, sizeof(g.lcol));
        fillParticles(0.f);
        return;
    }
    if (scene->kind == PipelineKind::Bison) {
        const auto& bd = scene->bison;
        float k = 1.f - p.dip * 0.18f;
        float c0[4] = {float(p.s2y), p.dip, float(p.nlights), float(p.emitter)};
        float c1[4] = {bd.amb[0] * k, bd.amb[1] * k, bd.amb[2] * k, 0.f};
        float c2[4] = {float(p.fx_box[0]), float(p.fx_box[1]), float(p.fx_box[2]), float(p.fx_box[3])};
        float c3[4] = {float(15 + 2 * p.level) / 45.f, level == Level::High ? bd.reflFuerza : 0.f, bd.reflNitido, bd.reflPaso};
        float c4[4] = {bd.reflDesvanecer, 0.f, float(std::min<size_t>(8, bd.lamps.size())), p.ground_y};
        std::copy_n(c0, 4, g.c[0]);
        std::copy_n(c1, 4, g.c[1]);
        std::copy_n(c2, 4, g.c[2]);
        std::copy_n(c3, 4, g.c[3]);
        std::copy_n(c4, 4, g.c[4]);
        for (int a = 0; a < 2; ++a)
            if (p.actor_on[a])
                for (int q = 0; q < 4; ++q) g.c[6 + a][q] = float(p.actor_box[a][q]);
        float G = 0.f;
        int ng = 0;
        for (int a = 0; a < 2; ++a)
            if (p.actor_on[a] && p.sole_y[a] > 0 && p.grounded[a] >= 0.5f) { G += p.sole_y[a]; ++ng; }
        G = ng ? G / ng - 0.5f : p.ground_y;
        for (int a = 0; a < 2; ++a)
            if (p.actor_on[a]) g.c[6 + a][3] = (p.sole_y[a] > 0 && p.grounded[a] >= 0.5f) ? p.sole_y[a] - 0.5f : G;
        g.c[4][3] = G;
        g.nlights = p.nlights;
        for (int i = 0; i < p.nlights && i < 16; ++i) {
            const auto& l = p.lights[i];
            g.lights[i][0] = 1.25f * l.x;
            g.lights[i][1] = 1.25f * l.y - 20.f;
            g.lights[i][2] = l.i;
            g.lights[i][3] = l.kind == 1 ? -l.rel : l.rel;
            bool own = l.kind == 0 && !(l.b >= l.r && l.b >= l.g && l.r < 0.45f);
            g.lcol[i][0] = l.r; g.lcol[i][1] = l.g; g.lcol[i][2] = l.b; g.lcol[i][3] = own ? 1.f : 0.f;
            if (own) g.lights[i][2] *= 0.60f;
        }
        for (int r = 0; r < 224; ++r) {
            g.rows[r][0] = p.s2_row[r];
            g.rows[r][1] = r < int(bd.rowSpeed.size()) ? bd.rowSpeed[r] : 1.f;
            g.rows[r][2] = 0.f;
            g.rows[r][3] = 0.f;
        }
        // v30f: pre-transform lamp S2 coordinates into screen output coordinates.
        int nlamps = std::min(8, int(bd.lamps.size()));
        for (int l = 0; l < nlamps; ++l) {
            float hy = bd.lamps[l][1] - 4.f * float(p.s2y);
            float fila = (hy + 0.5f) / 4.f - 0.5f;
            int r0 = std::clamp(int(std::floor(fila)), 0, 223);
            int r1 = std::min(r0 + 1, 223);
            float t = std::clamp(fila - float(r0), 0.f, 1.f);
            float s2x = g.rows[r0][0] + (g.rows[r1][0] - g.rows[r0][0]) * t;
            g.extra[l][0] = (bd.lamps[l][0] - 4.f * s2x) * 1.25f;
            g.extra[l][1] = hy * 1.25f - 20.f;
            g.extra[l][2] = bd.lamps[l][2];
            g.extra[l][3] = 0.f;
        }
        std::memcpy(g.rows[224], g.lights, sizeof(g.lights));
        std::memcpy(g.rows[240], g.lcol, sizeof(g.lcol));
        fillParticles(level == Level::High ? 2.f : 0.f);
        return;
    }
    int n = 0;
    for (const auto& s : scene->lamps) {
        float x = s.u - 4 * p.s3x, y = s.v - 4 * p.s3y;
        if (s.layer == 2) {
            int row = std::clamp(int(std::floor(s.v / 4)) - p.s2y, 0, 223);
            x = s.u - 4 * p.s2_row[row];
            y = s.v - 4 * p.s2y;
        }
        g.lights[n][0] = 1.25f * x;
        g.lights[n][1] = 1.25f * y - 20;
        g.lights[n][2] = s.intensity;
        g.lights[n][3] = s.rim;
        std::copy_n(s.rgb, 3, g.extra[n]);
        g.extra[n][3] = s.radius;
        g.c[n < 4 ? 5 : 6][n % 4] = s.z;
        g.c[n < 4 ? 7 : 8][n % 4] = s.diffuse;
        ++n;
    }
    g.c[8][1] = float(n);
    for (int i = 0; i < p.nlights && n < 16; ++i, ++n) {
        const auto& light = p.lights[i];
        g.lights[n][0] = light.x * 1.25f;
        g.lights[n][1] = light.y * 1.25f - 20;
        g.lights[n][2] = light.i;
        g.extra[n][0] = light.r;
        g.extra[n][1] = light.g;
        g.extra[n][2] = light.b;
        g.extra[n][3] = light.owner < 0 ? 0 : -1.f - light.owner;
    }
    g.nlights = n;
    g.c[0][0] = float(n);
    g.c[0][1] = float(p.emitter);
    g.refl_on = p.refl_ok;
    g.refl[0][0] = float(p.refl_ok);
    g.refl[0][1] = float(p.refl_ys);
    g.refl[0][2] = p.refl_wrap ? 4.f * p.refl_period : 0;
    float ground = 0;
    int count = 0;
    for (int a = 0; a < 2; ++a) {
        if (p.actor_on[a] && p.sole_y[a] > 0 && p.grounded[a] >= 0.5f) {
            ground += p.sole_y[a];
            ++count;
        }
    }
    ground = count ? ground / count - 0.5f : p.ground_y > 0 ? p.ground_y : 800;
    g.c[6][1] = count ? ground : p.ground_y;
    g.refl[7][0] = ground;
    for (int a = 0; a < 2; ++a) {
        auto& r = g.refl[5 + a];
        r[0] = p.sole_y[a] > 0 && p.grounded[a] >= 0.5f ? p.sole_y[a] - 0.5f : ground;
        r[1] = float(p.actor_box[a][0]);
        r[2] = float(p.actor_box[a][2]);
        r[3] = float(p.actor_on[a]);
    }
    if (config->zona.on) {
        g.zone[0][0] = p.shade_s[0];
        g.zone[0][1] = p.shade_s[1];
        g.zone[3][0] = p.shade_side[0];
        g.zone[3][1] = p.shade_side[1];
    }
    if (scene->rays.on) {
        const auto& r = scene->rays;
        int fr = std::clamp(200 - p.s2y, 0, 223);
        // Only sea profiles above 3.25 fade with the stage palette.
        float scale = r.nivel > 3.25f ? float(15 + 2 * p.level) / 45.f : 1.f;
        g.rays_on = 1;
        g.rays[0][0] = 1;
        g.rays[0][1] = float(p.s3x);
        g.rays[0][2] = float(p.s3y);
        g.rays[0][3] = p.s2_row[fr];
        g.rays[1][0] = float(source.ram8(source.user, 0xff82f9));
        g.rays[1][1] = r.sol[0];
        g.rays[1][2] = r.sol[1];
        g.rays[1][3] = r.vCopa;
        g.rays[2][0] = r.u0 * scale;
        g.rays[2][1] = r.escala * scale;
        g.rays[2][2] = float(r.width);
        g.rays[2][3] = float(r.height);
        g.rays[3][0] = r.s3x0;
        g.rays[3][1] = r.s3yRef;
        g.rays[3][2] = r.filaRef;
        g.rays[3][3] = r.yPiso;
        g.rays[4][0] = r.luz[0];
        g.rays[4][1] = r.luz[1] * scale;
        g.rays[4][2] = r.luz[2];
        g.rays[4][3] = r.nivel;
    }
    if (scene->sun.on) {
        const auto& s = scene->sun;
        g.sun_on = 1;
        g.sun[0][0] = 1.f;
        g.sun[0][1] = s.u - 4.f * float(p.s1x);
        g.sun[0][2] = s.v - 4.f * float(p.s1y);
        g.sun[0][3] = s.r;
        g.sun[1][0] = 4.f * float(p.s1x);
        g.sun[1][1] = 4.f * float(p.s1y);
        g.sun[1][2] = float(s.width);
        g.sun[1][3] = float(s.height);
        for (int a = 0; a < 2; ++a)
            g.sun[2][a] = p.actor_on[a] ? 0.5f * float(p.actor_box[a][0] + p.actor_box[a][2]) : 768.f;
    }
    for (int i = 0; i < 224; ++i) std::copy_n(p.refl_rows[i], 3, g.rows[i]);
    std::memcpy(g.rows[224], g.lights, sizeof(g.lights));
    std::memcpy(g.rows[240], g.extra, sizeof(g.extra));
    fillParticles((level == Level::High && config->refl.on && p.refl_ok) ? 1.f : 0.f);
}

sf2hd::frame_result Lighting::compose(const sf2hd::frame_source& source, game::Pixels& pixels,
                                      std::shared_ptr<void>& texture) {
    frame.valid = false;
    sf2hd::frame_result result;
    try {
        update(source);
        if (scene) {
            auto lit = source;
            frame.aux.resize(pixels.size());
            frame.behind.resize(pixels.size());
            if (frame.hud.size() != pixels.size()) {
                frame.hud.assign(pixels.size(), 0);
                frame.hudRows.fill(0);
            }
            lit.lit_aux = frame.aux.data();
            lit.lit_behind = frame.behind.data();
            lit.lit_packet = &frame.packet;
            lit.view_plane = 1;
            lit.view_hud = frame.hud.data();
            lit.view_hud_rows = frame.hudRows.data();
            if (core.compose(lit, pixels.data(), result) && frame.packet.valid) {
                frame.hudRowsValid = true;
                fillConstants(source);
                if (scene->surface) texture = scene->surface->draw(frame, pixels);
                frame.valid = true;
                return result;
            }
            frame.hudRows.fill(1);
            frame.hudRowsValid = false;
        }
    } catch (const std::exception& error) {
        // Keep strict diagnostics for synchronous fight tests, but allow bonus stages
        // to fall back even when their resources are loaded synchronously.
        if (sync && stage < 12) throw;
        fprintf(stderr, "Light stage %d: %s\n", stage, error.what());
        release();
        failed = true;
    }
    result = {};
    core.compose(source, pixels.data(), result);
    return result;
}
}
