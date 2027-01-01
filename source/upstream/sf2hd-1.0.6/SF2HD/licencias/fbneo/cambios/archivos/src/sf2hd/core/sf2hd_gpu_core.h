// SF2HD v25y FASE 4: lado del nucleo del pintor de la tarjeta (sf2hd_gpu_list.h). Traduce la lista del cuadro a numeros del almacen y, en pruebas,
// hace el mapa de capas con el que se juzgan las diferencias. Lo incluye sf2hd_core.cpp despues del pintor del procesador.
#pragma once

namespace sf2hd {

// Paso de la fase 4 al que pertenece una orden: 1 tal cual, 2 color, espejo o silueta, 4 sustituciones y sombras, 5 alternativo, 6 escala o gris.
// (El 3 no es de ordenes: son los lienzos con alfa.)
static std::uint8_t gpu_step(const gpu_cmd &g) {
	if (g.kind == CMD_NATIVE) return 1; if (g.kind == CMD_SHADE) return 4;
	if (g.scaled || g.desat) return 6; if (g.how == IMG_TINT) return 5; if (g.how == IMG_SUBST) return 4;
	return g.flip_x || g.flip_y || g.opaque || g.levels || g.level != 15 || g.zone < 256 ? 2 : 1;
}
// Llena gpu->cmds. false = algun dibujo no tiene numero.
bool compositor::impl::gpu_build() {
	auto &out = gpu->cmds; out.clear(); bool named = true;
	auto ref = [&named](std::uint32_t part, std::uint32_t no, std::uint32_t gen) { if (!no) named = false; store_ref r = { part | no, gen }; return r; };
	for (auto const &c : list.cmds) { gpu_cmd g = {}; g.kind = c.kind; g.first = c.first; g.rects = c.rects; g.x = c.x; g.y = c.y; g.w = c.w; g.h = c.h; g.data = c.data; g.rgb = c.rgb; g.level = 15; g.zone = 256;
		if (c.kind == CMD_IMAGE) { const texture *t = c.tex; g.levels = c.levels;
			if (c.owner != OWN_SCENE || c.uv_div) { g.flip_x = c.flip_x; g.flip_y = c.flip_y; g.opaque = c.opaque; g.scaled = c.scaled; g.desat = c.desat; g.level = c.level; g.zone = c.zone; }      // si no, camino rapido: solo levels
			if (c.how == IMG_SUBST) { g.how = IMG_SUBST; g.tex = ref(STORE_SUBST, t->store_no, t->store_gen); }
			else if (c.how == IMG_TINT && c.stored && c.stored->tint_base && t != c.stored->tint_base.get()) { const texture &s = *c.stored; g.how = IMG_TINT;
				g.tex = ref(STORE_GUIDE, s.store_no, s.store_gen); g.base = ref(STORE_ART, s.tint_base->store_no, s.tint_base->store_gen); g.table = ref(STORE_TABLE, std::uint32_t(s.pak + 1), 1); }
			else g.tex = ref(STORE_ART, t->store_no, t->store_gen); }
		g.step = gpu_step(g); out.push_back(g); }
	return named;
}
// FASE 5: que escribe cada orden en aux y en behind, con las MISMAS reglas que compositor::impl::paint. false = un mapa de relieve sin numero.
static bool gpu_touches(const draw_cmd &c, const cmd_rect *rects) {      // pinta algun pixel? (casi siempre se sabe en la primera fila con dibujo)
	const texture &art = *c.tex;
	for (std::uint32_t k = 0; k < c.rects; ++k) { const cmd_rect &r = rects[c.first + k]; const int x0 = std::max(0, -int(r.dx)), x1 = std::min(int(r.dw), HD_W - r.dx); if (x0 >= x1) continue;
		for (int y = std::max(0, -int(r.dy)); y < std::min(int(r.dh), HD_H - r.dy); ++y) { int ty = c.scaled ? y * r.sh / r.dh : y; ty = r.sy + (c.flip_y ? r.sh - 1 - ty : ty); const std::uint8_t kind = art.row_kind[std::size_t(ty)];
			if (!kind) continue; if (kind == 1) return true; const std::uint32_t *src = art.mask() + std::size_t(ty) * art.width;
			for (int x = x0; x < x1; ++x) { int tx = c.scaled ? x * r.sw / r.dw : x; tx = r.sx + (c.flip_x ? r.sw - 1 - tx : tx); if (src[tx] >> 24) return true; } } }
	return false;
}
static bool gpu_soft(const texture &art) {      // tiene pixeles semitransparentes? Se mira una vez por dibujo
	if (art.soft < 0) { signed char f = 0; const std::uint32_t *p = art.mask(); for (std::size_t i = 0, n = std::size_t(art.width) * art.height; i < n; ++i) { const unsigned a = p[i] >> 24; if (a && a != 255) { f = 1; break; } } art.soft = f; }
	return art.soft > 0;
}
bool compositor::impl::gpu_light() {
	bool named = true, dirty = false;
	for (int n = 0; n < list.passes; ++n) { const cmd_pass &pass = list.pass[n];
		for (std::uint32_t k = pass.first; k < pass.first + pass.count; ++k) { const draw_cmd &c = list.cmds[k]; gpu_cmd &g = gpu->cmds[k]; const bool image = c.kind == CMD_IMAGE, fast = image && c.owner == OWN_SCENE && !c.uv_div;
			g.mat = c.kind != CMD_SHADE ? c.mat : std::uint8_t(MAT_UNLIT); const bool dark = g.mat == MAT_UNLIT || g.mat == MAT_NONE;
			g.aux = pass.aux && !(list.skip_unlit && !dirty && dark); g.keep = list.behind && !fast && (c.kind == CMD_SHADE || !c.scenery);
			const bool clear = pass.alpha && !pass.hud && !list.behind;      // lienzo transparente (la luz pinta el escenario debajo): el sombreador amplifica el alfa 254 / 255
			if (image) { g.tw = c.tex->width; g.th = c.tex->height; g.soft = ((list.behind && !g.keep) || clear) && !g.opaque && gpu_soft(*c.tex); } else g.soft = clear && c.kind == CMD_SHADE;
			if (g.aux && image && c.normals && c.normals->w > 0) { const normal_map &nm = *c.normals; if (!nm.store_no) named = false; g.map.id = STORE_MAP | nm.store_no; g.map.gen = 1; g.div = !fast && c.uv_div;
				if (fast && g.mat == MAT_S1) { if (nm.s3 < 0) { signed char f = 0; for (std::uint32_t q : nm.px) if ((q & 255u) < 64u) { f = 1; break; } nm.s3 = f; } g.s3 = nm.s3 > 0; } }
			if (list.skip_unlit && g.aux && !dark && !dirty) dirty = !image || gpu_touches(c, list.rects.data()); } }
	return named;
}
// Pruebas: quita de la lista (para los DOS pintores) las ordenes de los pasos que aun no tocan.
void compositor::impl::gpu_filter() {
	auto &g = gpu->cmds; std::size_t to = 0; int n = 0; std::uint32_t from[2] = { list.pass[0].first, list.pass[1].first }, count[2] = { list.pass[0].count, list.pass[1].count };
	for (; n < list.passes; ++n) { list.pass[n].first = std::uint32_t(to);
		for (std::uint32_t k = from[n]; k < from[n] + count[n]; ++k) if (g[k].step <= gpu->painter.step) { if (to != k) { g[to] = g[k]; list.cmds[to] = list.cmds[k]; } ++to; }
		list.pass[n].count = std::uint32_t(to) - list.pass[n].first; }
	g.resize(to); list.cmds.resize(to);
}
// Pruebas: cuantas capas semitransparentes hay en cada pixel desde la ultima opaca, si toca un alternativo y que orden pinto la ultima.
void compositor::impl::gpu_layers(const cmd_pass &pass) {
	auto &map = gpu->layers; map.assign(std::size_t(HD_W) * HD_H, 0u);
	auto put = [&map](std::size_t at, bool solid, std::uint32_t k, bool tint) { std::uint32_t old = solid ? 0u : map[at], n = old & LAYER_COUNT; if (!solid && n < LAYER_COUNT) ++n; map[at] = n | (old & LAYER_TINT) | (tint ? std::uint32_t(LAYER_TINT) : 0u) | LAYER_ANY | (k << LAYER_CMD); };
	for (std::uint32_t k = pass.first; k < pass.first + pass.count; ++k) { const draw_cmd &c = list.cmds[k]; const gpu_cmd &g = gpu->cmds[k];
		if (c.kind == CMD_NATIVE) { for (int y = 0; y < c.h * SCALE; ++y) for (int x = 0; x < c.w * SCALE; ++x) if (list.pixels[c.data + std::size_t(y / SCALE) * c.w + x / SCALE] >> 24) put(std::size_t(c.y * SCALE + y) * HD_W + c.x * SCALE + x, true, k, false); }
		else if (c.kind == CMD_SHADE) { for (int y = 0; y < c.h; ++y) for (int x = 0; x < c.w; ++x) if (unsigned a = list.alpha[c.data + std::size_t(y) * c.w + x]) put(std::size_t(c.y + y) * HD_W + c.x + x, a == 255, k, false); }
		else for (std::uint32_t i = 0; i < c.rects; ++i) { const cmd_rect &r = list.rects[c.first + i]; const texture &art = *c.tex;
			for (int y = std::max(0, -int(r.dy)); y < std::min(int(r.dh), HD_H - r.dy); ++y) { int ty = g.scaled ? y * r.sh / r.dh : y; ty = r.sy + (g.flip_y ? r.sh - 1 - ty : ty); const std::uint32_t *src = &art.argb[std::size_t(ty) * art.width];
				for (int x = std::max(0, -int(r.dx)); x < std::min(int(r.dw), HD_W - r.dx); ++x) { int tx = g.scaled ? x * r.sw / r.dw : x; tx = r.sx + (g.flip_x ? r.sw - 1 - tx : tx);
					if (unsigned a = src[tx] >> 24) put(std::size_t(r.dy + y) * HD_W + r.dx + x, a == 255 || g.opaque, k, g.how == IMG_TINT); } } } }
}

}
