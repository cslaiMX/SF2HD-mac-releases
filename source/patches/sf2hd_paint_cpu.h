// SF2HD v25w FASE 2: PINTOR DEL PROCESADOR (TASK-02A3 optimized hot paths, bit-exact with upstream).
// Same semantics and pixel-exact output as upstream sf2hd_paint_cpu.h; upstream/ is left untouched.
#pragma once
#include <cstring>

namespace sf2hd {
namespace {

enum : std::uint32_t { AUX_FLAT = 0x8080b3u };      // normal de frente y profundidad media
// Non-scene character props (e.g. Blanka electric silhouette, dizzy stars, dark hit sparks,
// flying cape/cloth) lack luz.json fx entries and fell through to MAT_UNLIT (1), which shaders
// treat as floor shadows. Tag them with MAT_CHAR_UNLIT (10) so floor/fog passes never overwrite them.
enum : std::uint8_t { MAT_CHAR_UNLIT = 10 };

inline std::uint32_t blend_alpha(std::uint32_t c, std::uint32_t d) {
	std::uint32_t out = blend(c, d); unsigned ca = c >> 24, da = d >> 24, a = ca + (da * (255 - ca) + 127) / 255;
	if (a == 255 && ca < 255 && da < 255) a = 254;
	return (a << 24) | (std::min((out >> 16) & 255u, a) << 16) | (std::min((out >> 8) & 255u, a) << 8) | std::min(out & 255u, a);
}
inline std::uint32_t aux_value(unsigned mat, const normal_map *nm, int tx, int ty, int tw, int th, bool fx) {
	if (!nm || nm->w <= 0 || tw <= 0 || th <= 0) return (std::uint32_t(mat) << 24) | AUX_FLAT;
	int x = int(std::int64_t(tx) * nm->w / tw), y = int(std::int64_t(ty) * nm->h / th); x = std::min(std::max(x, 0), nm->w - 1); y = std::min(std::max(y, 0), nm->h - 1);
	std::uint32_t p = nm->px[std::size_t(y) * nm->w + x]; unsigned nx = (p >> 16) & 255, ny = (p >> 8) & 255, d = p >> 24;
	if (fx) nx = 255 - nx;
	return (std::uint32_t(mat) << 24) | (nx << 16) | (ny << 8) | d;
}
struct aux_row { const std::uint32_t *row = nullptr; std::uint32_t flat = 0, mat = 0; unsigned step = 0; int nw = 0; bool fx = false, s3 = false; };
inline aux_row aux_row_for(unsigned mat, const normal_map *nm, int ty, int tw, int th, bool fx) {
	aux_row r; r.mat = std::uint32_t(mat) << 24; r.flat = r.mat | AUX_FLAT;
	if (!nm || nm->w <= 0 || tw <= 0 || th <= 0) return r;
	int y = int(std::int64_t(ty) * nm->h / th); y = std::min(std::max(y, 0), nm->h - 1);
	r.row = &nm->px[std::size_t(y) * nm->w]; r.nw = nm->w; r.step = unsigned((std::uint64_t(nm->w) << 16) / unsigned(tw)); r.fx = fx;
	if (mat == unsigned(MAT_S1)) { if (nm->s3 < 0) { signed char f = 0; for (std::uint32_t q : nm->px) if ((q & 255u) < 64u) { f = 1; break; } nm->s3 = f; } r.s3 = nm->s3 > 0; }
	return r;
}
inline std::uint32_t aux_pack_nofx(std::uint32_t mat, std::uint32_t p) {
	return mat | (p & 0x00ffff00u) | (p >> 24);
}
inline std::uint32_t aux_pack_fx(std::uint32_t mat, std::uint32_t p) {
	unsigned nx = 255u - ((p >> 16) & 255u);
	return mat | (nx << 16) | (p & 0x0000ff00u) | (p >> 24);
}
inline std::uint32_t aux_at(const aux_row &r, int tx) {
	if (!r.row) return r.flat;
	int x = int((unsigned(tx) * r.step) >> 16); if (x >= r.nw) x = r.nw - 1;
	std::uint32_t p = r.row[x];
	return r.fx ? aux_pack_fx(r.mat, p) : aux_pack_nofx(r.mat, p);
}
inline std::uint32_t aux_at_s3(const aux_row &r, int tx) {
	int x = int((unsigned(tx) * r.step) >> 16); if (x >= r.nw) x = r.nw - 1;
	std::uint32_t p = r.row[x];
	return ((p & 255u) < 64u ? (std::uint32_t(MAT_S3) << 24) : r.mat) | (p & 0x00ffff00u) | (p >> 24);
}
inline void mark(std::uint32_t &x, std::uint32_t value, unsigned alpha) { if (alpha >= 128 || !(x >> 24)) x = value; }
inline void keep_behind(std::uint32_t &b, std::uint32_t out) { if (!b) b = out | 0xff000000u; }

// Write opaque (alpha=255) span of scene normal-map aux values without per-pixel alpha/fx checks.
inline void fill_aux_span_solid(std::uint32_t *ax, const aux_row &ar, int v0, int a0, int a1) {
	if (a0 >= a1) return;
	if (!ar.row) { std::fill(ax + a0, ax + a1, ar.flat); return; }
	const std::uint32_t *nrow = ar.row;
	const std::uint32_t mat = ar.mat;
	const unsigned step = ar.step;
	const unsigned nw = unsigned(ar.nw);
	unsigned u = unsigned(v0 + a0) * step;
	const bool in_bounds = ((unsigned(v0 + a1 - 1) * step) >> 16) < nw;
	if (!ar.s3) {
		if (in_bounds) {
			for (int i = a0; i < a1; ++i, u += step) ax[i] = aux_pack_nofx(mat, nrow[u >> 16]);
		} else {
			const unsigned maxx = nw - 1;
			for (int i = a0; i < a1; ++i, u += step) {
				unsigned x = u >> 16; if (x > maxx) x = maxx;
				ax[i] = aux_pack_nofx(mat, nrow[x]);
			}
		}
	} else {
		const std::uint32_t s3mat = std::uint32_t(MAT_S3) << 24;
		if (in_bounds) {
			for (int i = a0; i < a1; ++i, u += step) {
				std::uint32_t p = nrow[u >> 16];
				ax[i] = ((p & 255u) < 64u ? s3mat : mat) | (p & 0x00ffff00u) | (p >> 24);
			}
		} else {
			const unsigned maxx = nw - 1;
			for (int i = a0; i < a1; ++i, u += step) {
				unsigned x = u >> 16; if (x > maxx) x = maxx;
				std::uint32_t p = nrow[x];
				ax[i] = ((p & 255u) < 64u ? s3mat : mat) | (p & 0x00ffff00u) | (p >> 24);
			}
		}
	}
}

struct canvas { std::uint32_t *hd, *aux, *behind; bool alpha; };

template <bool ALPHA, bool AUX, bool BEHIND> bool paint_image(const draw_cmd &c, const cmd_rect *rects, const canvas &to, const std::uint8_t *lut) {
	const texture &art = *c.tex; const bool div = AUX && c.uv_div && c.normals; bool any = false; const unsigned q = c.desat;
	const bool fast = !c.scaled && !q && !lut && !div;
	const bool fastLut = !c.scaled && !q && lut && !div && !c.flip_x;
	for (std::uint32_t k = 0; k < c.rects; ++k) { const cmd_rect &r = rects[c.first + k];
		const int y0 = std::max(0, -int(r.dy)), y1 = std::min(int(r.dh), HD_H - r.dy), x0 = std::max(0, -int(r.dx)), x1 = std::min(int(r.dw), HD_W - r.dx);
		if (y0 >= y1 || x0 >= x1) continue;
		for (int y = y0; y < y1; ++y) {
			int ty = c.scaled ? y * r.sh / r.dh : y; ty = r.sy + (c.flip_y ? r.sh - 1 - ty : ty);
			const std::uint8_t kind = art.row_kind[std::size_t(ty)];
			if (!kind) continue;
			const std::uint32_t *src = &art.argb[std::size_t(ty) * art.width]; const std::size_t at = std::size_t(r.dy + y) * HD_W + r.dx;
			std::uint32_t *out = to.hd + at;
			std::uint32_t *beh = BEHIND ? (to.behind + at) : nullptr;
			std::uint32_t *ax = AUX ? (to.aux + at) : nullptr;
			aux_row ar; if (AUX) ar = aux_row_for(c.mat, c.normals, ty, art.width, art.height, c.flip_x);
			if (fastLut) {
				const std::uint32_t *srow = src + r.sx;
				const bool opq = c.opaque;
				const std::uint32_t flat = ar.flat;
				auto applyLut = [&](std::uint32_t p) -> std::uint32_t {
					return (p & 0xff000000u) | (std::uint32_t(lut[(p >> 16) & 255]) << 16) | (std::uint32_t(lut[(p >> 8) & 255]) << 8) | lut[p & 255];
				};
				if (kind == 1 && (!AUX || !ar.row)) {
					if (AUX) { any = true; std::fill(ax + x0, ax + x1, flat); }
					if (!BEHIND) {
						for (int x = x0; x < x1; ++x) out[x] = applyLut(srow[x]);
					} else {
						for (int x = x0; x < x1; ++x) { keep_behind(beh[x], out[x]); out[x] = applyLut(srow[x]); }
					}
					continue;
				}
				if (!art.row_runs.empty() && (!AUX || !ar.row)) {
					const int v0 = r.sx + x0, v1 = r.sx + x1;
					for (std::uint32_t n = art.row_runs[std::size_t(ty)]; n < art.row_runs[std::size_t(ty) + 1]; ++n) {
						auto const &run = art.runs[n];
						int a0 = std::max(run.x0, v0), a1 = std::min(run.x1, v1);
						if (a0 >= a1) { if (run.x0 >= v1) break; continue; }
						const int lx0 = a0 - r.sx, lx1 = a1 - r.sx;
						if (run.opaque) {
							if (AUX) { any = true; std::fill(ax + lx0, ax + lx1, flat); }
							if (!BEHIND) {
								for (int x = lx0; x < lx1; ++x) out[x] = applyLut(srow[x]);
							} else {
								for (int x = lx0; x < lx1; ++x) { keep_behind(beh[x], out[x]); out[x] = applyLut(srow[x]); }
							}
						} else {
							for (int x = lx0; x < lx1; ++x) {
								std::uint32_t p = srow[x]; const unsigned a = p >> 24; if (!a) continue;
								p = applyLut(p);
								if (BEHIND) keep_behind(beh[x], out[x]);
								if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
								if (AUX) { any = true; mark(ax[x], flat, opq ? 255u : a); }
							}
						}
					}
					continue;
				}
				if (!AUX || !ar.row) {
					for (int x = x0; x < x1; ++x) {
						std::uint32_t p = srow[x]; const unsigned a = p >> 24; if (!a) continue;
						p = applyLut(p);
						if (BEHIND) keep_behind(beh[x], out[x]);
						if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
						if (AUX) { any = true; mark(ax[x], flat, opq ? 255u : a); }
					}
					continue;
				}
			}
			if (fast) {
				if (!c.flip_x) {
					const std::uint32_t *srow = src + r.sx;
					if (kind == 1 && !BEHIND && !AUX) {
						std::memcpy(out + x0, srow + x0, std::size_t(x1 - x0) * sizeof(std::uint32_t));
						continue;
					}
					if (!AUX || !ar.row) {
						const std::uint32_t flat = ar.flat;
						const bool opq = c.opaque;
						for (int x = x0; x < x1; ++x) {
							std::uint32_t p = srow[x]; const unsigned a = p >> 24; if (!a) continue;
							if (BEHIND) keep_behind(beh[x], out[x]);
							if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
							if (AUX) { any = true; mark(ax[x], flat, opq ? 255u : a); }
						}
					} else {
						const bool opq = c.opaque;
						const std::uint32_t *nrow = ar.row;
						const std::uint32_t mat = ar.mat;
						const unsigned step = ar.step;
						const unsigned maxx = unsigned(ar.nw - 1);
						unsigned u = unsigned(r.sx + x0) * step;
						for (int x = x0; x < x1; ++x, u += step) {
							std::uint32_t p = srow[x]; const unsigned a = p >> 24; if (!a) continue;
							if (BEHIND) keep_behind(beh[x], out[x]);
							if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
							any = true;
							unsigned nx = u >> 16; if (nx > maxx) nx = maxx;
							mark(ax[x], aux_pack_nofx(mat, nrow[nx]), opq ? 255u : a);
						}
					}
				} else {
					const int base = r.sx + r.sw - 1;
					const bool opq = c.opaque;
					if (!AUX || !ar.row) {
						const std::uint32_t flat = ar.flat;
						for (int x = x0; x < x1; ++x) {
							std::uint32_t p = src[base - x]; const unsigned a = p >> 24; if (!a) continue;
							if (BEHIND) keep_behind(beh[x], out[x]);
							if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
							if (AUX) { any = true; mark(ax[x], flat, opq ? 255u : a); }
						}
					} else {
						const std::uint32_t *nrow = ar.row;
						const std::uint32_t mat = ar.mat;
						const unsigned step = ar.step;
						const unsigned maxx = unsigned(ar.nw - 1);
						unsigned u = unsigned(base - x0) * step;
						for (int x = x0; x < x1; ++x, u -= step) {
							std::uint32_t p = src[base - x]; const unsigned a = p >> 24; if (!a) continue;
							if (BEHIND) keep_behind(beh[x], out[x]);
							if (a == 255) out[x] = p; else if (opq) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
							any = true;
							unsigned nx = u >> 16; if (nx > maxx) nx = maxx;
							mark(ax[x], aux_pack_fx(mat, nrow[nx]), opq ? 255u : a);
						}
					}
				}
				continue;
			}
			for (int x = x0; x < x1; ++x) {
				int tx = c.scaled ? x * r.sw / r.dw : x; tx = r.sx + (c.flip_x ? r.sw - 1 - tx : tx);
				std::uint32_t p = src[tx]; const unsigned a = p >> 24; if (!a) continue;
				if (q) { unsigned rr = (p >> 16) & 255, gg = (p >> 8) & 255, bb = p & 255, lum = (77 * rr + 150 * gg + 29 * bb + 128) >> 8;
					p = (p & 0xff000000u) | (((rr * (255 - q) + lum * q + 127) / 255) << 16) | (((gg * (255 - q) + lum * q + 127) / 255) << 8) | ((bb * (255 - q) + lum * q + 127) / 255); }
				if (lut) p = (p & 0xff000000u) | (std::uint32_t(lut[(p >> 16) & 255]) << 16) | (std::uint32_t(lut[(p >> 8) & 255]) << 8) | lut[p & 255];
				if (BEHIND) keep_behind(beh[x], out[x]);
				if (a == 255) out[x] = p; else if (c.opaque) out[x] = p | 0xff000000u; else out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
				if (AUX) { any = true; mark(ax[x], div ? aux_value(c.mat, c.normals, tx, ty, art.width, art.height, c.flip_x) : aux_at(ar, tx), c.opaque ? 255u : a); }
			}
		}
	}
	return any;
}
template <bool ALPHA> bool paint_scene(const draw_cmd &c, const cmd_rect *rects, const canvas &to, const texture &art, bool aux, bool fill) {
	bool any = false; const std::uint32_t flat = (std::uint32_t(c.mat) << 24) | AUX_FLAT;
	for (std::uint32_t k = 0; k < c.rects; ++k) { const cmd_rect &r = rects[c.first + k];
		for (int y = 0; y < r.dh; ++y) { const int ty = r.sy + y, v0 = r.sx, v1 = v0 + r.dw; const std::uint8_t kind = art.row_kind[std::size_t(ty)]; if (!kind) continue;
			const std::uint32_t *src = &art.argb[std::size_t(ty) * art.width + v0]; const std::size_t at = std::size_t(r.dy + y) * HD_W + r.dx; std::uint32_t *out = to.hd + at;
			auto spans = [&](auto fn) { for (std::uint32_t n = art.row_runs[std::size_t(ty)]; n < art.row_runs[std::size_t(ty) + 1]; ++n) { auto const &run = art.runs[n];
				int a0 = std::max(run.x0, v0), a1 = std::min(run.x1, v1); if (a0 >= a1) { if (run.x0 >= v1) break; continue; } fn(a0 - v0, a1 - v0, run.opaque); } };
			if (aux) { std::uint32_t *ax = to.aux + at;
				if (!c.normals && kind == 1 && fill) std::fill(ax, ax + r.dw, flat);
				else if (!c.normals && fill && !art.row_runs.empty()) spans([&](int a0, int a1, bool solid) {
					if (solid) std::fill(ax + a0, ax + a1, flat); else for (int i = a0; i < a1; ++i) if (src[i] >> 24) mark(ax[i], flat, src[i] >> 24); });
				else { aux_row ar = aux_row_for(c.mat, c.normals, ty, art.width, art.height, false);
					if (kind == 1) {
						if (r.dw > 0) { any = true; fill_aux_span_solid(ax, ar, v0, 0, r.dw); }
					} else if (!art.row_runs.empty()) {
						spans([&](int a0, int a1, bool solid) {
							if (solid) { any = true; fill_aux_span_solid(ax, ar, v0, a0, a1); }
							else if (ar.s3) { for (int i = a0; i < a1; ++i) if (unsigned al = src[i] >> 24) { any = true; mark(ax[i], aux_at_s3(ar, v0 + i), al); } }
							else { for (int i = a0; i < a1; ++i) if (unsigned al = src[i] >> 24) { any = true; mark(ax[i], aux_at(ar, v0 + i), al); } }
						});
					} else if (ar.s3) { for (int i = 0; i < r.dw; ++i) if (unsigned al = src[i] >> 24) { any = true; mark(ax[i], aux_at_s3(ar, v0 + i), al); } }
					else for (int i = 0; i < r.dw; ++i) if (unsigned al = src[i] >> 24) { any = true; mark(ax[i], aux_at(ar, v0 + i), al); } } }
			if (kind == 1) { std::memcpy(out, src, std::size_t(r.dw) * sizeof(std::uint32_t)); continue; }
			auto soft = [&](int a0, int a1) { for (int i = a0; i < a1; ++i) { std::uint32_t p = src[i]; unsigned a = p >> 24; if (a == 255) out[i] = p; else if (a) out[i] = ALPHA ? blend_alpha(p, out[i]) : blend(p, out[i]); } };
			if (art.row_runs.empty()) soft(0, r.dw);
			else spans([&](int a0, int a1, bool solid) { if (solid) std::memcpy(out + a0, src + a0, std::size_t(a1 - a0) * sizeof(std::uint32_t)); else soft(a0, a1); });
		}
	}
	return any;
}
template <bool ALPHA> void paint_shade(const draw_cmd &c, const std::uint8_t *alpha, const canvas &to, bool aux) {
	const std::uint32_t flat = (std::uint32_t(MAT_UNLIT) << 24) | AUX_FLAT;
	for (int y = 0; y < c.h; ++y) { const std::size_t at = std::size_t(c.y + y) * HD_W + c.x; std::uint32_t *out = to.hd + at; const std::uint8_t *row = alpha + c.data + std::size_t(y) * c.w;
		for (int x = 0; x < c.w; ++x) { const unsigned a = row[x]; if (!a) continue;
			if (to.behind) keep_behind(to.behind[at + x], out[x]);
			const std::uint32_t p = c.rgb | (std::uint32_t(a) << 24); out[x] = ALPHA ? blend_alpha(p, out[x]) : blend(p, out[x]);
			if (aux) mark(to.aux[at + x], flat, a); } }
}
void paint_native(const draw_cmd &c, const std::uint32_t *pixels, const canvas &to, bool aux) {
	const std::uint32_t flat = (std::uint32_t(c.mat) << 24) | AUX_FLAT; std::uint32_t *behind = c.scenery ? nullptr : to.behind;
	for (int y = 0; y < c.h; ++y) { const std::uint32_t *row = pixels + c.data + std::size_t(y) * c.w;
		for (int x = 0; x < c.w; ++x) { const std::uint32_t p = row[x]; if (!(p >> 24)) continue;
			std::size_t at = std::size_t(c.y + y) * SCALE * HD_W + std::size_t(c.x + x) * SCALE;
			for (int yy = 0; yy < SCALE; ++yy, at += HD_W) { std::uint32_t *out = to.hd + at;
				if (behind) for (int i = 0; i < SCALE; ++i) keep_behind(behind[at + i], out[i]);
				out[0] = p; out[1] = p; out[2] = p; out[3] = p;
				if (aux) { std::uint32_t *q = to.aux + at; q[0] = q[1] = q[2] = q[3] = flat; } } } }
}
}

void compositor::impl::paint(const frame_cmds &list, const paint_target &target) {
	if (lv_lut != list.levels) { lv_cache.clear(); lv_lut = list.levels; }
	bool dirty = false;
	for (int n = 0; n < list.passes; ++n) { const cmd_pass &pass = list.pass[n]; const std::size_t whole = std::size_t(HD_W) * HD_H;
		canvas to{ pass.hud ? target.hud : target.hd, pass.aux ? target.aux : nullptr, list.behind ? target.behind : nullptr, pass.alpha };
		if (pass.hud && target.rows) {
			int y = 0;
			while (y < HD_H) {
				while (y < HD_H && !target.rows[y]) ++y;
				if (y >= HD_H) break;
				int y0 = y;
				while (y < HD_H && target.rows[y]) ++y;
				if (pass.clear == 0u) std::memset(to.hd + std::size_t(y0) * HD_W, 0, std::size_t(y - y0) * HD_W * sizeof(std::uint32_t));
				else std::fill(to.hd + std::size_t(y0) * HD_W, to.hd + std::size_t(y) * HD_W, pass.clear);
			}
			std::memset(target.rows, 0, HD_H);
		} else if (pass.clear == 0u) {
			std::memset(to.hd, 0, whole * sizeof(std::uint32_t));
		} else {
			std::fill(to.hd, to.hd + whole, pass.clear);
		}
		if (to.aux) std::memset(to.aux, 0, whole * sizeof(std::uint32_t));
		if (to.behind && !n) std::memset(to.behind, 0, whole * sizeof(std::uint32_t));
		auto touch = [&](int y0, int y1) { if (pass.touch && target.rows && y1 > 0 && y0 < HD_H) std::memset(target.rows + std::max(0, y0), 1, std::size_t(std::min(int(HD_H), y1) - std::max(0, y0))); };
		for (std::uint32_t k = pass.first; k < pass.first + pass.count; ++k) { const draw_cmd &c = list.cmds[k];
			const texture *meta = c.stored ? c.stored : c.tex;
			const bool char_unlit = c.kind == CMD_IMAGE && c.owner == OWN_PROP && c.mat == MAT_UNLIT &&
				meta && meta->chars != 0 && meta->scene < 0;
			const unsigned mat = c.kind != CMD_SHADE ? (char_unlit ? unsigned(MAT_CHAR_UNLIT) : unsigned(c.mat)) : unsigned(MAT_UNLIT);
			const bool dark = mat == MAT_UNLIT || mat == MAT_NONE;
			const bool aux = to.aux && !(list.skip_unlit && !dirty && dark); bool any = false;
			if (c.kind == CMD_NATIVE) { prof_scope ps(5); touch(c.y * SCALE, (c.y + c.h) * SCALE); paint_native(c, list.pixels.data(), to, aux); any = true; }
			else if (c.kind == CMD_SHADE) { prof_scope ps(4); touch(c.y, c.y + c.h); if (to.alpha) paint_shade<true>(c, list.alpha.data(), to, aux); else paint_shade<false>(c, list.alpha.data(), to, aux); }
			else { prof_scope ps(c.owner == OWN_SCENE ? 2 : c.owner == OWN_FIGHTER ? 3 : 4); const cmd_rect *rects = list.rects.data();
				if (pass.touch) for (std::uint32_t i = 0; i < c.rects; ++i) touch(rects[c.first + i].dy, rects[c.first + i].dy + rects[c.first + i].dh);
				if (c.owner == OWN_SCENE && !c.uv_div) {
					const texture &art = c.levels ? leveled(*c.tex, list.levels) : *c.tex;
					any = to.alpha ? paint_scene<true>(c, rects, to, art, aux, !list.skip_unlit) : paint_scene<false>(c, rects, to, art, aux, !list.skip_unlit);
				} else {
					std::uint8_t table[256]; const bool lut = c.level != 15 || c.levels || c.zone < 256;
					if (lut) for (int v = 0; v < 256; ++v) { unsigned q = c.level != 15 ? unsigned(v * (0x0f + 2 * c.level) / 0x2d) : unsigned(v); if (c.levels) q = list.levels[q]; if (c.zone < 256) q = q * c.zone >> 8; table[v] = std::uint8_t(q); }
					const bool behind = to.behind && !c.scenery; typedef bool (*painter)(const draw_cmd &, const cmd_rect *, const canvas &, const std::uint8_t *);
					static const painter by_state[8] = { paint_image<false, false, false>, paint_image<false, false, true>, paint_image<false, true, false>, paint_image<false, true, true>,
						paint_image<true, false, false>, paint_image<true, false, true>, paint_image<true, true, false>, paint_image<true, true, true> };
					if (char_unlit && aux) {
						draw_cmd cc = c; cc.mat = MAT_CHAR_UNLIT;
						any = by_state[(to.alpha ? 4 : 0) | 2 | (behind ? 1 : 0)](cc, rects, to, lut ? table : nullptr);
					} else {
						any = by_state[(to.alpha ? 4 : 0) | (aux ? 2 : 0) | (behind ? 1 : 0)](c, rects, to, lut ? table : nullptr);
					}
				} }
			if (list.skip_unlit && aux && any && !dark) dirty = true;
		}
	}
}
const texture &compositor::impl::leveled(const texture &t, const std::uint8_t *lut) {
	auto &e = lv_cache[&t];
	if (!e.tex || e.src != t.argb.data() || e.n != t.argb.size()) { auto c = std::make_shared<texture>(t);
		for (auto &q : c->argb) q = (q & 0xff000000u) | (std::uint32_t(lut[(q >> 16) & 255]) << 16) | (std::uint32_t(lut[(q >> 8) & 255]) << 8) | lut[q & 255];
		e.src = t.argb.data(); e.n = t.argb.size(); e.tex = c; }
	return *e.tex;
}

}
