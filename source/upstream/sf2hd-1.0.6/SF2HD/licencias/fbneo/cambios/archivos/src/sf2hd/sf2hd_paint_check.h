// SF2HD v25y FASE 4: COMPROBADOR (solo pruebas, SF2HD_GPU_VERIFY=archivo). Lee de vuelta el lienzo de la tarjeta y lo compara con el del procesador
// del mismo cuadro, antes de la luz. Lo incluye sf2hd_paint_gpu.h.
//  - Cada pixel cae en un grupo segun el mapa de capas del nucleo: opaco / una semitransparente / dos o mas / alternativo. El alfa se cuenta aparte.
//  - SF2HD_GPU_DUMP=carpeta: guarda los dos lienzos del primer cuadro que se pase de lo aceptado (hasta 6) y los pedidos con SF2HD_GPU_DUMP_AT=cuadro,cuadro...
#pragma once
static void SfPaintDump(const char* dir, const char* what, int pass, const unsigned* px) { char n[600]; _snprintf(n, sizeof(n), "%s/%06u-%d-%s.raw", dir, (unsigned)nCurrentFrame, pass, what); n[sizeof(n) - 1] = 0; FILE* f = fopen(n, "wb"); if (!f) return; unsigned h[2] = { SFPT_VW, SFPT_VH }; fwrite(h, 4, 2, f); fwrite(px, 4, size_t(SFPT_VW) * SFPT_VH, f); fclose(f); }
// Lee de vuelta un lienzo de la tarjeta (espera a la tarjeta: solo pruebas).
static bool SfPaintRead(IDirect3DTexture9* from, std::vector<unsigned>& card)
{
	SfPaintGpu& p = sfPaint; IDirect3DSurface9* s = NULL; D3DLOCKED_RECT lr; card.resize(size_t(SFPT_VW) * SFPT_VH);
	if (!p.cpu) pD3DDevice->CreateOffscreenPlainSurface(SFPT_W, SFPT_H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &p.cpu, NULL);
	bool ok = p.cpu && from && SUCCEEDED(from->GetSurfaceLevel(0, &s)) && SUCCEEDED(pD3DDevice->GetRenderTargetData(s, p.cpu)) && SUCCEEDED(p.cpu->LockRect(&lr, NULL, D3DLOCK_READONLY)); RELEASE(s) if (!ok) return false;
	for (int y = 0; y < SFPT_VH; ++y) memcpy(&card[size_t(y) * SFPT_VW], (unsigned char*)lr.pBits + size_t(y) * lr.Pitch, SFPT_VW * 4); p.cpu->UnlockRect(); return true;
}
// SF2HD_GPU_HASH=archivo: huella de los lienzos tal como quedaron en la tarjeta, una fila por cuadro (para comparar corridas con gpu_compose=1).
static void SfPaintHash(const sf2hd::gpu_list& L)
{
	static FILE* f = NULL; static bool tried = false; if (!tried) { tried = true; const char* n = getenv("SF2HD_GPU_HASH"); if (n && *n) f = fopen(n, "w"); if (f) setvbuf(f, NULL, _IOFBF, 65536); } if (!f) return;
	static std::vector<unsigned> card; fprintf(f, "%u", (unsigned)nCurrentFrame);
	for (int i = 0; i < L.passes; ++i) { unsigned a = 0, b = 0; if (SfPaintRead(sfPaint.rt[L.pass[i].hud ? 1 : 0], card)) for (size_t k = 0; k < card.size(); ++k) { unsigned v = card[k], q = unsigned(k); a += v * (2 * q + 1); b += (v ^ (v >> 15)) * ((q * 2654435761u) | 1u); } fprintf(f, " %08x%08x", a, b); }
	for (int i = 0; i < 2; ++i) if (i ? L.behind : L.pass[0].aux) { unsigned a = 0, b = 0; if (SfPaintRead(i ? sfPaint.behind : sfPaint.aux, card)) for (size_t k = 0; k < card.size(); ++k) { unsigned v = card[k], q = unsigned(k); a += v * (2 * q + 1); b += (v ^ (v >> 15)) * ((q * 2654435761u) | 1u); } fprintf(f, " %s %08x%08x", i ? "detras" : "aux", a, b); }
	fputc('\n', f);
}
static void SfPaintCheck(void*, const sf2hd::gpu_check& c)
{
	using namespace sf2hd; static FILE* f = NULL; static bool tried = false; static int dumps = 0;
	if (!tried) { tried = true; const char* n = getenv("SF2HD_GPU_VERIFY"); if (n && *n) f = fopen(n, "w"); if (f) { setvbuf(f, NULL, _IOFBF, 65536);
		fputs("cuadro;lienzo;alfa;motivo;ordenes;cpu_us;tarjeta_us", f); static const char* const g[4] = { "opaco", "una", "varias", "alt" }; for (int i = 0; i < 4; ++i) fprintf(f, ";%s_px;%s_dist;%s_max;%s_2;%s_3;%s_5", g[i], g[i], g[i], g[i], g[i], g[i]); fputs(";a_dist;a_max;a_254;clases;peor;falta;aux_px;aux_dist;aux_max;aux_peor;detras_px;detras_dist;detras_max;detras_peor;tramos\n", f); } }
	const gpu_list& L = *c.list; const cmd_pass& pass = L.pass[c.pass]; if (!f) return;
	fprintf(f, "%u;%d;%d;%d;%u;%u;%u", (unsigned)nCurrentFrame, pass.hud ? 1 : 0, pass.alpha ? 1 : 0, int(c.why), pass.count, unsigned(c.cpu_ms * 1000), unsigned(c.gpu_ms * 1000));
	if (c.why != GPU_DONE) { fprintf(f, "%s;%08x\n", ";;;;;;;;;;;;;;;;;;;;;;;;;;;;;", sfPaint.missing); return; }
	static std::vector<unsigned> card; if (!SfPaintRead(sfPaint.rt[pass.hud ? 1 : 0], card)) { fputs(";no se pudo leer\n", f); return; }
	struct Group { unsigned px, bad, top, n2, n3, n5; } g[4] = {}; unsigned aBad = 0, aTop = 0, a254 = 0, worst = 0; size_t at = 0; static const unsigned allow[4] = { 0, 1, 2, 1 };
	for (size_t i = 0, n = card.size(); i < n; ++i) { const unsigned l = c.layers[i], layers = l & LAYER_COUNT, a = c.cpu[i], b = card[i]; const int k = l & LAYER_TINT ? 3 : layers > 1 ? 2 : int(layers); ++g[k].px; const bool soft = pass.alpha && (a >> 24) == 254; a254 += soft; if (a == b) continue;
		unsigned d = 0; for (int q = 0; q < 24; q += 8) { int e = int((a >> q) & 255) - int((b >> q) & 255); d = max(d, unsigned(e < 0 ? -e : e)); } int e = int(a >> 24) - int(b >> 24); unsigned da = unsigned(e < 0 ? -e : e);
		if (d) { ++g[k].bad; g[k].top = max(g[k].top, d); g[k].n2 += d > 1; g[k].n3 += d > 2; g[k].n5 += d > 4; } if (da) { ++aBad; aTop = max(aTop, da); }
		const unsigned lim = k == 3 && layers > 1 ? 2 : allow[k], over = d > lim ? d - lim : 0, overA = da > (layers ? 1u : 0u) ? da : 0; if (max(over, overA) > worst) { worst = max(over, overA); at = i; } }
	for (int k = 0; k < 4; ++k) fprintf(f, ";%u;%u;%u;%u;%u;%u", g[k].px, g[k].bad, g[k].top, g[k].n2, g[k].n3, g[k].n5);
	fprintf(f, ";%u;%u;%u;", aBad, aTop, a254);
	int have[15] = {}; for (unsigned k = pass.first; k < pass.first + pass.count; ++k) { const gpu_cmd& o = L.cmds[k]; if (o.kind == CMD_IMAGE) { ++have[o.how == IMG_STORED ? 2 : o.how == IMG_SUBST ? 3 : 4]; have[5] += o.flip_x; have[6] += o.flip_y; have[7] += o.opaque; have[8] += o.level != 15; have[9] += o.levels; have[10] += o.zone < 256; have[11] += o.scaled; have[12] += o.desat != 0; } else ++have[o.kind == CMD_NATIVE ? 0 : 1]; }
	static const char* const names[13] = { "parche", "sombra", "dibujo", "sustituto", "alternativo", "espejo_x", "espejo_y", "silueta", "brillo", "niveles", "zona", "escala", "gris" }; for (int k = 0; k < 13; ++k) if (have[k]) fprintf(f, "%s=%d ", names[k], have[k]); fputc(';', f);
	if (worst) { const unsigned l = c.layers[at]; const size_t k = l >> LAYER_CMD; fprintf(f, "x %u y %u cpu %08x tarjeta %08x capas %u orden %u", unsigned(at % SFPT_VW), unsigned(at / SFPT_VW), c.cpu[at], card[at], l & LAYER_COUNT, unsigned(k));
		if (l & LAYER_ANY) { const gpu_cmd& o = L.cmds[k]; fprintf(f, " clase %d de %d paso %d dib %08x espejo %d%d silueta %d escala %d gris %d brillo %d niveles %d zona %d", int(o.kind), int(o.how), int(o.step), o.tex.id, int(o.flip_x), int(o.flip_y), int(o.opaque), int(o.scaled), int(o.desat), int(o.level), int(o.levels), int(o.zone)); } }
	fputs(";", f);
	// FASE 5: aux y behind enteros, los cuatro bytes. px = pixeles con dato en el procesador; peor = el primero de mayor diferencia
	static std::vector<unsigned> side[2]; const unsigned* cpuSide[2] = { c.aux, c.behind }; bool sideBad = false; static const char* const sideName[2] = { "aux", "detras" };
	for (int i = 0; i < 2; ++i) { if (!cpuSide[i]) { fputs(";;;;", f); continue; } if (!SfPaintRead(i ? sfPaint.behind : sfPaint.aux, side[i])) { fputs(";;no se pudo leer;;", f); sideBad = true; continue; }
		unsigned px = 0, bad = 0, top = 0; size_t w = 0; for (size_t k = 0; k < side[i].size(); ++k) { const unsigned a = cpuSide[i][k], b = side[i][k]; px += a != 0; if (a == b) continue; ++bad; unsigned d = 0; for (int q = 0; q < 32; q += 8) { int e = int((a >> q) & 255) - int((b >> q) & 255); d = max(d, unsigned(e < 0 ? -e : e)); } if (d > top) { top = d; w = k; } }
		fprintf(f, ";%u;%u;%u;", px, bad, top); if (bad) { sideBad = true; const unsigned l = c.layers[w]; fprintf(f, "x %u y %u cpu %08x tarjeta %08x capas %u orden %u", unsigned(w % SFPT_VW), unsigned(w / SFPT_VW), cpuSide[i][w], side[i][w], l & LAYER_COUNT, unsigned(l >> LAYER_CMD)); } }
	fprintf(f, ";%d\n", sfPaint.runs);
	static const char* dir = getenv("SF2HD_GPU_DUMP"); static const char* next = getenv("SF2HD_GPU_DUMP_AT"); static unsigned chosen = ~0u;      // el primer cuadro comparado a partir de cada numero pedido
	if (dir && chosen != (unsigned)nCurrentFrame && next && *next && (unsigned)nCurrentFrame >= unsigned(atoi(next))) { chosen = (unsigned)nCurrentFrame; next = strchr(next, ','); if (next) ++next; }
	const bool ask = chosen == (unsigned)nCurrentFrame;
	if (dir && (ask || ((worst || sideBad) && dumps < 6))) { if (!ask) ++dumps; for (int i = 0; i < 2; ++i) if (cpuSide[i]) { char n[32]; sprintf(n, "%s-cpu", sideName[i]); SfPaintDump(dir, n, c.pass, cpuSide[i]); sprintf(n, "%s-tarjeta", sideName[i]); SfPaintDump(dir, n, c.pass, side[i].data()); }
		 SfPaintDump(dir, "cpu", c.pass, c.cpu); SfPaintDump(dir, "tarjeta", c.pass, card.data()); SfPaintDump(dir, "capas", c.pass, c.layers); fflush(f); }
}
