#include "presentation.h"
#include "cps.h"
#include <algorithm>
#include <cstring>

namespace game {
namespace {
void copyObjects(sf2hd::obj_entry* dest, const UINT16* words, int count) {
    for (int i = 0; i < count; ++i, words += 4) {
        dest[i] = {words[0], words[1], words[2], words[3], GfxRomBankMapper(GFXTYPE_SPRITES, words[2])};
    }
}
}

void Snapshot::capture(unsigned azules, unsigned viejas, const sf2hd::fx::notas& notas) {
    source = {};
    proyAzules = azules;
    proyViejas = viejas;
    proyNotas = notas;
    source.proy_azules = proyAzules;
    source.proy_viejas = proyViejas;
    source.proy_notas = &proyNotas;
    const auto* pixels = reinterpret_cast<const uint32_t*>(pBurnDraw);
    native.assign(pixels, pixels + width * height);
    for (auto& pixel : native) pixel |= 0xff000000;
    source.native_argb = native.data();

    const UINT16* list = nullptr;
    int count = 0, mask = 0;
    if (Sf2hdCps1ObjList(&list, &count) || count < 0 || count > 256 ||
        Sf2hdCps1LayerInfo(source.layer_order, &mask)) return;
    copyObjects(objects.data(), list, count);
    source.objs = objects.data();
    source.obj_count = count;
    source.guard_lag_frames = 3;
    for (int k = 0; k < 2; ++k) {
        UINT16 raw[256 * 4];
        int n = 0;
        if (Sf2hdCps1ObjListAhead(k + 1, raw, &n) || n < 0 || n > 256) continue;
        copyObjects(newer[k].data(), raw, n);
        source.newer_objs[k] = newer[k].data();
        source.newer_obj_count[k] = n;
    }

    // Follow the driver's page walk, including gaps after the first enabled page.
    const UINT16* start = Sf2hdCpsPalSrc();
    const UINT16* page = start;
    palette.fill(0);
    for (int i = 0; i < 6; ++i) {
        if (CpsReg[nCpsPalCtrlReg] & (1 << i)) {
            std::copy_n(page, 0x200, palette.begin() + i * 0x200);
            source.palette_valid_pages |= 1 << i;
        }
        if (page != start || source.palette_valid_pages) page += 0x200;
    }
    for (int i = 0; i < colors.size(); ++i) colors[i] = CpsPal[i ^ 15] | 0xff000000;
    if (source.palette_valid_pages & 1) {
        for (int i = 0; i < 0x200; ++i) {
            if (sf2hd::cps1_rgb888(palette[i]) != colors[i]) {
                source.palette_valid_pages &= ~1u;
                break;
            }
        }
    }
    source.palette_raw = palette.data();
    source.backdrop_argb = colors.back();
    std::copy_n(CpsRamFF, ram.size(), ram.begin());
    source.user = this;
    source.ram8 = [](void* p, uint32_t addr) -> uint8_t {
        if ((addr & 0xff0000) != 0xff0000) return 0;
        return static_cast<Snapshot*>(p)->ram[(addr & 0xffff) ^ 1];
    };
    source.plane_color = [](void* p, int index) -> uint32_t {
        if (index < 0 || index >= 0xc00) return 0;
        return static_cast<Snapshot*>(p)->colors[index];
    };
    source.tilemap_cell = [](void* p, int layer, int col, int row, uint16_t& code, uint16_t& attr) {
        auto& frame = *static_cast<Snapshot*>(p);
        if (layer < 1 || layer > 3 || !frame.source.layers[layer].period) return false;
        int shift = 6 - layer;
        int low = (1 << shift) - 1;
        int cell = (row & low) + ((col & 63) << shift) + ((row & (63 ^ low)) << 6);
        code = frame.maps[layer][2 * cell];
        attr = frame.maps[layer][2 * cell + 1];
        return true;
    };
    source.render_plane = plane;
    source.render_plane_rect = rectangle;

    // FBNeo writes 0x00RRGGBB. Use an unused high byte as a transparent sentinel.
    auto draw = [&](int kind, int a, int b, Pixels& buffer) {
        Sf2hdCps1RenderPlane(kind, a, b, mask, reinterpret_cast<UINT8*>(buffer.data()), width * 4);
    };
    highLayer = 0;
    for (int i = 1; i < 4; ++i) {
        if (source.layer_order[i] == 0) highLayer = source.layer_order[i - 1];
    }
    for (int i = 1; i <= 3; ++i) {
        auto& layer = source.layers[i];
        UINT8* map = nullptr;
        UINT16* scroll = nullptr;
        if (!Sf2hdCps1LayerGeometry(i, &layer.scroll_x, &layer.scroll_y, &map, &scroll, &layer.rowscroll_start)) {
            layer.enabled = (mask & (1 << i)) != 0;
            layer.period = 256 << i;
            std::memcpy(maps[i].data(), map, 0x4000);
            if (scroll) {
                std::copy_n(scroll, rows.size(), rows.begin());
                layer.rowscroll = rows.data();
            }
        }
        auto raster = [&](int kind, Pixels& buffer) {
            buffer.assign(width * height, 0x01000000);
            draw(kind, i, 0, buffer);
            for (auto& pixel : buffer) pixel = pixel == 0x01000000 ? 0 : pixel | 0xff000000;
        };
        raster(sf2hd::PLANE_TILE, tiles[i]);
        if (highLayer == i) raster(sf2hd::PLANE_TILE_HIGH, high);
    }

    // Keep only each object's visible rectangle. The worker can replay any range
    // in hardware order without reading FBNeo globals or the next frame's RAM.
    spritePixels.clear();
    scratch.resize(width * height);
    for (int i = 0; i < count; ++i) {
        const auto& obj = objects[i];
        int x = obj.x & 511, y = obj.y & 511;
        x -= x >= 448 ? 576 : 64;
        y -= y >= 256 ? 528 : 16;
        int right = std::min(width, x + 16 * (1 + ((obj.attr >> 8) & 15)));
        int bottom = std::min(height, y + 16 * (1 + (obj.attr >> 12)));
        x = std::max(x, 0);
        y = std::max(y, 0);
        auto& sprite = sprites[i];
        sprite = {x, y, right - x, bottom - y, spritePixels.size()};
        if (right <= x || bottom <= y) continue;
        for (int row = y; row < bottom; ++row)
            std::fill_n(scratch.data() + row * width + x, sprite.width, 0x01000000);
        draw(sf2hd::PLANE_OBJ_RANGE, i, i, scratch);
        for (int row = y; row < bottom; ++row) {
            auto* data = scratch.data() + row * width + x;
            for (int col = 0; col < sprite.width; ++col)
                spritePixels.push_back(data[col] == 0x01000000 ? 0 : data[col] | 0xff000000);
        }
    }
}

bool Snapshot::plane(void* p, int kind, int a, int b, uint32_t* dest) {
    auto& frame = *static_cast<Snapshot*>(p);
    if (kind == sf2hd::PLANE_OBJ_RANGE) return rectangle(p, kind, a, b, dest, 0, 0, width, height);
    if (a < 1 || a > 3) return false;
    if (kind == sf2hd::PLANE_TILE) std::copy(frame.tiles[a].begin(), frame.tiles[a].end(), dest);
    else if (kind == sf2hd::PLANE_TILE_HIGH && a == frame.highLayer)
        std::copy(frame.high.begin(), frame.high.end(), dest);
    else return false;
    return true;
}

bool Snapshot::rectangle(void* p, int kind, int a, int b, uint32_t* dest, int x0, int y0, int x1, int y1) {
    auto& frame = *static_cast<Snapshot*>(p);
    if (kind != sf2hd::PLANE_OBJ_RANGE || a < 0 || b >= frame.source.obj_count ||
        x0 < 0 || y0 < 0 || x1 > width || y1 > height) return false;
    for (int y = y0; y < y1; ++y) std::fill(dest + y * width + x0, dest + y * width + x1, 0);
    for (int i = b; i >= a; --i) {
        const auto& s = frame.sprites[i];
        if (s.width <= 0 || s.height <= 0) continue;
        auto* data = frame.spritePixels.data() + s.offset;
        for (int y = 0; y < s.height; ++y) {
            auto* line = dest + (s.y + y) * width + s.x;
            for (int x = 0; x < s.width; ++x) if (data[x]) line[x] = data[x];
            data += s.width;
        }
    }
    return true;
}
}
