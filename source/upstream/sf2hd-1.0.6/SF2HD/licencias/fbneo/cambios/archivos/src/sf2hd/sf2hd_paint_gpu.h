// SF2HD v25y FASE 4: PINTOR DE LA TARJETA (lo incluye vid_directx9.cpp despues del almacen). Ejecuta la lista de ordenes de un cuadro
// (core/sf2hd_gpu_list.h) sobre superficies de la tarjeta de 1536x896, con las texturas del almacen. Tiene que dar lo mismo que el del procesador.
//  - Apagado de fabrica (gpu_compose=0): SfPaintTick sale en la primera linea y el nucleo no sabe que existe. Exige gpu_store=1.
//  - Corre dentro de compose(), en el hilo de video y con el arte quieto. Todo o nada: si falta algo devuelve el motivo y pinta el procesador.
//  - FASE 5: con la luz encendida pinta ademas aux (material, normal y profundidad) y behind (escenario tapado) en otras dos superficies, con la misma
//    lista; los sombreadores de luz las leen alli mismo. Las reglas de "quien manda" en cada pixel van con el estarcido: bit 0 = ya hay material,
//    bit 1 = ya se guardo lo de detras.
//  - Nada del cuadro anterior sirve de entrada: cada lienzo empieza limpio. Lo unico que dura son los alternativos ya tenidos, que son funcion
//    pura de (guia, dibujo normal, tablas), nombrados por numero y generacion.
//  - Todo por punto. Las cuentas de color van en enteros dentro del sombreador (texel * 255 redondeado) o por tabla de 256.
#pragma once
#include "core/sf2hd_gpu_list.h"
extern int Sf2hdGpuWanted(); extern void Sf2hdGpuPainter(const sf2hd::gpu_painter* p); extern bool Sf2hdFrameOnGpu();

enum { SFPT_W = 2048, SFPT_H = 1024, SFPT_VW = 1536, SFPT_VH = 896, SFPT_PH = 512, SFPT_ROWS = 64, SFPT_TINTS = 24, SFPT_QUADS = 4096 };
struct SfPaintVertex { float x, y, u, v; };
struct SfPaintTint { sf2hd::store_ref guide, base, table; IDirect3DTexture9* t; int tw, th; unsigned used; };
struct SfPaintSrc { IDirect3DTexture9* t; int w, h, ox, oy, row, tint, mw, mh; };      // de donde sale una orden: textura, su tamano real, su esquina en el atlas, fila de color, hueco de alternativo
struct SfPaintClock { IDirect3DQuery9 *a, *b, *hz, *dj; bool pending; unsigned frame; };
struct SfPaintGpu {
	bool ok, bad, on, plainRow; IDirect3DTexture9 *rt[2], *atlas, *rows, *aux, *behind, *snap; IDirect3DSurface9* depth; IDirect3DPixelShader9 *mark[2], *keep[2], *over[2]; int margin;      // FASE 5: snap = copia del lienzo; mark, keep y over: sin escala / con escala
	 IDirect3DVertexShader9* vs; IDirect3DPixelShader9 *plain, *color, *scale, *tint; IDirect3DVertexDeclaration9* decl; IDirect3DStateBlock9* saved; IDirect3DSurface9* cpu;
	SfPaintTint tints[SFPT_TINTS]; unsigned clock;
	// diagnostico de la ultima llamada
	int quads, natives, atlasRows, tinted, runs; unsigned missing; SfPaintClock q[4]; int qn;
};
static SfPaintGpu sfPaint = {};
static std::vector<SfPaintVertex> sfPaintVerts; static std::vector<WORD> sfPaintIdx; static std::vector<SfPaintSrc> sfPaintSrc; static std::vector<IDirect3DTexture9*> sfPaintMaps; static std::vector<RECT> sfPaintBoxes;

static const char* const sfPaintHlsl =
"float4 scr : register(c0); float4 inv : register(c1);\n"
"struct V { float4 p : POSITION; float2 t : TEXCOORD0; };\n"
"V vs_main(float4 v : POSITION) { V o; o.p = float4(v.xy * scr.xy + scr.zw, 0.5, 1); o.t = v.zw * inv.xy; return o; }\n"
"sampler tex : register(s0); sampler tab : register(s1); sampler cube : register(s2);\n"
"float4 opt : register(c0);\n"      // x = silueta, y = fila de la tabla de color, z = gris 0..255
"float4 whole(float4 p) { return floor(p * 255 + 0.5); }\n"
"float4 finish(float4 p) {\n"
"  float3 c = whole(p).rgb; float l = floor((dot(c, float3(77, 150, 29)) + 128.5) / 256);\n"
"  c = floor((c * (255 - opt.z) + l * opt.z + 127.5) / 255); c = (c + 0.5) / 256;\n"
"  float a = opt.x > 0 ? (p.a > 0 ? 1 : 0) : p.a;\n"
"  return float4(tex2Dlod(tab, float4(c.r, opt.y, 0, 0)).r, tex2Dlod(tab, float4(c.g, opt.y, 0, 0)).r, tex2Dlod(tab, float4(c.b, opt.y, 0, 0)).r, a); }\n"
"float4 plain_ps(float2 t : TEXCOORD0) : COLOR { return tex2Dlod(tex, float4(t, 0, 0)); }\n"
"float4 color_ps(float2 t : TEXCOORD0) : COLOR { return finish(tex2Dlod(tex, float4(t, 0, 0))); }\n"
// escala: texel = floor(i * sw / dw) con i entero, corregido con el resto (exacto: los productos caben en 24 bits)
"float4 sd : register(c4); float4 so : register(c5); float4 sz : register(c6);\n"      // sd = sw, dw, sh, dh; so = sx, sy, espejo x, espejo y; sz = 1/ancho, 1/alto
"float pick(float i, float s, float d) { float q = floor((i * s + 0.5) / d); float r = i * s - q * d; return q + (r >= d ? 1 : 0) - (r < 0 ? 1 : 0); }\n"
"float4 scale_ps(float2 t : TEXCOORD0) : COLOR { float2 i = floor(t); float2 q = float2(pick(i.x, sd.x, sd.y), pick(i.y, sd.z, sd.w));\n"
"  if (so.z > 0) q.x = sd.x - 1 - q.x; if (so.w > 0) q.y = sd.z - 1 - q.y; return finish(tex2Dlod(tex, float4((so.xy + q + 0.5) * sz.xy, 0, 0))); }\n"
// alternativo: las mismas cuentas enteras que tint_texture (core/sf2hd_core.cpp). tex = dibujo normal, tab = guia, cube = tablas (1024x128)
"float4 ns : register(c4); float4 gs : register(c5);\n"      // 1/ancho, 1/alto del normal y de la guia
"float4 guide(float2 g) { return whole(tex2Dlod(tab, float4((g + 0.5) * gs.xy, 0, 0))).bgra; }\n"
"float3 cell(float x, float y) { return whole(tex2Dlod(cube, float4((x + 0.5) / 1024, (y + 0.5) / 128, 0, 0))).rgb; }\n"
"float3 blue(float x, float y, float f) { return floor((cell(x, y) * (128 - f) + cell(x + 1, y) * f + 0.5) / 8); }\n"
"float3 mixf(float3 a, float3 b, float f) { return a + floor(((b - a) * f + 0.5) / 128); }\n"
"float4 tint_ps(float2 t : TEXCOORD0) : COLOR {\n"
"  float2 p = floor(t); float4 c = tex2Dlod(tex, float4((p + 0.5) * ns.xy, 0, 0)); float3 q = floor((whole(c).rgb * 3968 + 127.5) / 255);\n"
"  float3 i = min(floor((q + 0.5) / 128), 30), f = q - i * 128; float2 g = floor(p / 4), m = 2 * (p - 4 * g) + 1;\n"
"  float4 w = (guide(g) * (8 - m.x) + guide(g + float2(1, 0)) * m.x) * (8 - m.y) + (guide(g + float2(0, 1)) * (8 - m.x) + guide(g + float2(1, 1)) * m.x) * m.y;\n"
"  float x = 32 * i.g + i.b; float3 sum = 0;\n"
"  [unroll] for (int z = 0; z < 4; ++z) { float y = 32 * z + i.r;\n"
"    float3 v = mixf(mixf(blue(x, y, f.b), blue(x + 32, y, f.b), f.g), mixf(blue(x, y + 1, f.b), blue(x + 32, y + 1, f.b), f.g), f.r);\n"
"    float a = floor((w[z] + 0.5) / 64), b = w[z] - 64 * a; sum += floor((v * a + floor((v * b + 0.5) / 64) + 0.5) / 64); }\n"
"  float3 o = min(255, floor(((sum + 32) * 1028 + 0.5) / 65536)); return c.a > 0 ? float4(o / 255, c.a) : 0; }\n"
// FASE 5, aux: las cuentas de aux_row_for / aux_at / aux_at_s3 / aux_value (core/sf2hd_paint_cpu.h) en enteros. tex = el dibujo (solo su alfa), map = relieve
"sampler map : register(s3); float4 am : register(c7); float4 ad : register(c8); float4 st : register(c9); float4 at : register(c10);\n"
// am = material/255, espejo, columna por division, marca S3; ad = ancho y alto del mapa (0 = plano) y del dibujo; st = paso 16.16 en dos mitades, 1/ancho, 1/alto del mapa; at = 1/ancho, 1/alto de tex, alfa minimo y maximo
"float2 scaled(float2 t) { float2 i = floor(t); float2 q = float2(pick(i.x, sd.x, sd.y), pick(i.y, sd.z, sd.w)); if (so.z > 0) q.x = sd.x - 1 - q.x; if (so.w > 0) q.y = sd.z - 1 - q.y; return so.xy + q; }\n"
"void cover(float2 p) { float a = tex2Dlod(tex, float4((p + 0.5) * at.xy, 0, 0)).a; clip(min(a - at.z, at.w - a)); }\n"
"float4 value(float2 p) { cover(p); float2 m = float2(am.z > 0 ? pick(p.x, ad.x, ad.z) : floor((p.x * st.x + floor(p.x * st.y / 256)) / 256), pick(p.y, ad.y, ad.w));\n"
"  float4 q = tex2Dlod(map, float4((min(m, ad.xy - 1) + 0.5) * st.zw, 0, 0)); float mat = am.w > 0 && q.b * 255 < 63.5 ? 7.0 / 255 : am.x;\n"
"  return ad.x > 0 ? float4(am.y > 0 ? 1 - q.r : q.r, q.g, q.a, mat) : float4(128.0 / 255, 128.0 / 255, 179.0 / 255, am.x); }\n"
"float4 mark_ps(float2 t : TEXCOORD0) : COLOR { return value(floor(t)); }\n"
"float4 marks_ps(float2 t : TEXCOORD0) : COLOR { return value(scaled(t)); }\n"
// FASE 5, behind: el lienzo tal como estaba antes de taparlo (map = copia de 2048x1024)
"float4 under(float2 v) { return float4(tex2Dlod(map, float4((v + 0.5) / float2(2048, 1024), 0, 0)).rgb, 1); }\n"
"float4 keep_ps(float2 t : TEXCOORD0, float2 v : VPOS) : COLOR { cover(floor(t)); return under(v); }\n"
"float4 keeps_ps(float2 t : TEXCOORD0, float2 v : VPOS) : COLOR { cover(scaled(t)); return under(v); }\n"
// FASE 5: mezcla exacta sobre un lienzo con alfa: blend_alpha() del procesador, sin la mezcla de la tarjeta (cada marca redondea a su manera). map = lienzo de antes
"float4 over(float2 p, float2 v) { float4 c = tex2Dlod(tex, float4((p + 0.5) * at.xy, 0, 0)); clip(c.a - 0.5 / 255); float4 s = whole(finish(c)), d = whole(tex2Dlod(map, float4((v + 0.5) / float2(2048, 1024), 0, 0)));\n"
"  float3 o = floor((s.rgb * s.a + d.rgb * (255 - s.a) + 127.5) / 255); float a = s.a + floor((d.a * (255 - s.a) + 127.5) / 255); if (a > 254.5 && s.a < 254.5 && d.a < 254.5) a = 254;\n"
"  return s.a > 254.5 ? float4(s.rgb, 255) / 255 : float4(min(o, a), a) / 255; }\n"
"float4 over_ps(float2 t : TEXCOORD0, float2 v : VPOS) : COLOR { return over(floor(t), v); }\n"
"float4 overs_ps(float2 t : TEXCOORD0, float2 v : VPOS) : COLOR { return over(scaled(t), v); }\n";

static void SfPaintRelease()
{
	SfPaintGpu& p = sfPaint;
	for (int i = 0; i < 2; ++i) RELEASE(p.rt[i])
	for (int i = 0; i < SFPT_TINTS; ++i) RELEASE(p.tints[i].t)
	for (int i = 0; i < 4; ++i) { RELEASE(p.q[i].a) RELEASE(p.q[i].b) RELEASE(p.q[i].hz) RELEASE(p.q[i].dj) }
	RELEASE(p.aux) RELEASE(p.behind) RELEASE(p.snap) RELEASE(p.depth) for (int i = 0; i < 2; ++i) { RELEASE(p.mark[i]) RELEASE(p.keep[i]) RELEASE(p.over[i]) }
	RELEASE(p.atlas) RELEASE(p.rows) RELEASE(p.vs) RELEASE(p.plain) RELEASE(p.color) RELEASE(p.scale) RELEASE(p.tint) RELEASE(p.decl) RELEASE(p.saved) RELEASE(p.cpu)
	const bool bad = p.bad, on = p.on; p = SfPaintGpu(); p.bad = bad; p.on = on;
}
static void SfPaintLog(const char* text) { Sf2hdStoreLog((std::string("pintor de la tarjeta: ") + text).c_str()); }
static bool SfPaintInit()
{
	SfPaintGpu& p = sfPaint; LARGE_INTEGER t0, t1, hz; QueryPerformanceCounter(&t0); QueryPerformanceFrequency(&hz);
	const std::string src(sfPaintHlsl); struct { const char* name; const char* profile; IDirect3DPixelShader9** ps; } progs[11] = { { "vs_main", "vs_3_0", NULL }, { "plain_ps", "ps_3_0", &p.plain }, { "color_ps", "ps_3_0", &p.color }, { "scale_ps", "ps_3_0", &p.scale }, { "tint_ps", "ps_3_0", &p.tint },
		{ "mark_ps", "ps_3_0", &p.mark[0] }, { "marks_ps", "ps_3_0", &p.mark[1] }, { "keep_ps", "ps_3_0", &p.keep[0] }, { "keeps_ps", "ps_3_0", &p.keep[1] },
		{ "over_ps", "ps_3_0", &p.over[0] }, { "overs_ps", "ps_3_0", &p.over[1] } };
	for (int k = 0; k < 11; ++k) { std::string code, err; if (!SfCompile(src, progs[k].name, progs[k].profile, code, err)) { SfPaintLog((std::string("no compila ") + progs[k].name + ": " + err).c_str()); return false; }
		if (FAILED(progs[k].ps ? pD3DDevice->CreatePixelShader((const DWORD*)code.data(), progs[k].ps) : pD3DDevice->CreateVertexShader((const DWORD*)code.data(), &p.vs))) { SfPaintLog((std::string("la tarjeta no admite ") + progs[k].name).c_str()); return false; } }
	D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
	for (int i = 0; i < 2; ++i) { IDirect3DSurface9* s = NULL; if (FAILED(pD3DDevice->CreateTexture(SFPT_W, SFPT_H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &p.rt[i], NULL)) || FAILED(p.rt[i]->GetSurfaceLevel(0, &s))) { SfPaintLog("no se pudo crear el lienzo"); return false; }
		pD3DDevice->ColorFill(s, NULL, i ? 0u : 0xff000000u); s->Release(); }      // margen de 1536x896 a 2048x1024: lo toca el filtro al escalar. Negro OPACO en el cuadro (como la textura del procesador, sin alfa), nada en el marcador
	if (FAILED(pD3DDevice->CreateTexture(SFPT_W, SFPT_PH, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &p.atlas, NULL)) || FAILED(pD3DDevice->CreateTexture(256, SFPT_ROWS, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &p.rows, NULL)) ||
		FAILED(pD3DDevice->CreateVertexDeclaration(el, &p.decl)) || FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &p.saved))) { SfPaintLog("no se pudieron crear sus recursos"); return false; }
	sfPaintIdx.resize(SFPT_QUADS * 6); for (int i = 0; i < SFPT_QUADS; ++i) { static const int o[6] = { 0, 1, 2, 2, 1, 3 }; for (int k = 0; k < 6; ++k) sfPaintIdx[i * 6 + k] = WORD(i * 4 + o[k]); }
	QueryPerformanceCounter(&t1); char line[120]; sprintf(line, "listo en %.0f ms", double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(hz.QuadPart)); SfPaintLog(line);
	return p.ok = true;
}

// Cronometro de la tarjeta (solo con SF2HD_GPU_CSV): anillo de 4, sin esperar nunca al resultado.
static FILE* SfPaintCsv() { static FILE* f = NULL; static bool tried = false; if (!tried) { tried = true; const char* n = getenv("SF2HD_GPU_CSV"); if (n && *n) { f = fopen(n, "w"); if (f) { setvbuf(f, NULL, _IOFBF, 65536); fputs("tipo;cuadro;motivo;ordenes;rects;parches;filas_atlas;tenidos;envio_us;tarjeta_us;falta;reloj_ms;tramos\n", f); } } } return f; }
static int SfPaintClockBegin()
{
	SfPaintGpu& p = sfPaint; FILE* f = SfPaintCsv(); if (!f) return -1; SfPaintClock& q = p.q[p.qn];
	if (q.pending) { UINT64 a = 0, b = 0, hz = 0; BOOL dj = TRUE;
		if (q.dj->GetData(&dj, sizeof(dj), 0) != S_OK || q.hz->GetData(&hz, sizeof(hz), 0) != S_OK || q.b->GetData(&b, sizeof(b), 0) != S_OK || q.a->GetData(&a, sizeof(a), 0) != S_OK) return -1;
		if (!dj && hz && b >= a) fprintf(f, "t;%u;;;;;;;;%u;\n", q.frame, unsigned(double(b - a) * 1000000.0 / double(hz))); q.pending = false; }
	if (!q.a && (FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.a)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &q.b)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &q.hz)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &q.dj)))) return -1;
	q.dj->Issue(D3DISSUE_BEGIN); q.a->Issue(D3DISSUE_END); int r = p.qn; p.qn = (p.qn + 1) % 4; q.frame = (unsigned)nCurrentFrame; return r;
}
static void SfPaintClockEnd(int k) { if (k < 0) return; SfPaintClock& q = sfPaint.q[k]; q.b->Issue(D3DISSUE_END); q.hz->Issue(D3DISSUE_END); q.dj->Issue(D3DISSUE_END); q.pending = true; }

static const SfStoreTex* SfPaintFind(const sf2hd::store_ref& r) { auto k = sfStore.map.find(r.id); if (k == sfStore.map.end() || !k->second.ready || k->second.gen != r.gen || !k->second.t) { sfPaint.missing = r.id; return NULL; } return &k->second; }
static bool SfPaintSame(const sf2hd::store_ref& a, const sf2hd::store_ref& b) { return a.id == b.id && a.gen == b.gen; }
// Destino y paso de pixeles (px, px) a la pantalla de w x h, con el medio pixel de Direct3D 9.
// v30f: con luz en 16:9 no se pinta la franja de arriba que queda fuera de la ventana. Se pinta antes de mover la camara, asi que el borde sale del cuadro anterior: la camara sube
// como mucho una fila nativa (4 px HD) por cuadro del juego, mas 24 px que leen los vecinos. Hacia abajo se pinta siempre todo. Si la camara se va a reiniciar, el lienzo entero.
static bool sfPaintTij = false; static RECT sfPaintFilas = { 0, 0, SFPT_VW, SFPT_VH };
static bool SfPaintTarget(IDirect3DTexture9* t, int w, int h)
{
	IDirect3DSurface9* s = NULL; if (FAILED(t->GetSurfaceLevel(0, &s))) return false; HRESULT r = pD3DDevice->SetRenderTarget(0, s); s->Release(); if (FAILED(r)) return false;
	D3DVIEWPORT9 vp = { 0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f }; const float scr[4] = { 2.0f / w, -2.0f / h, -1.0f - 1.0f / w, 1.0f + 1.0f / h };
	const bool tij = sfPaintTij && h == SFPT_VH; if (tij) pD3DDevice->SetScissorRect(&sfPaintFilas); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, tij);
	return SUCCEEDED(pD3DDevice->SetViewport(&vp)) && SUCCEEDED(pD3DDevice->SetVertexShaderConstantF(0, scr, 1));
}
static void SfPaintQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) { SfPaintVertex v[4] = { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x0, y1, u0, v1 }, { x1, y1, u1, v1 } }; sfPaintVerts.insert(sfPaintVerts.end(), v, v + 4); }
static bool SfPaintFlush()
{
	bool ok = true; for (size_t at = 0, n = sfPaintVerts.size() / 4; at < n && ok; at += SFPT_QUADS) { UINT k = UINT(min(n - at, size_t(SFPT_QUADS)));
		ok = SUCCEEDED(pD3DDevice->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, k * 4, k * 2, sfPaintIdx.data(), D3DFMT_INDEX16, &sfPaintVerts[at * 4], sizeof(SfPaintVertex))); sfPaint.quads += int(k); }
	sfPaintVerts.clear(); return ok;
}
// Hueco para un alternativo de w x h: uno donde quepa sin sobrar mas del doble (el que lleva mas tiempo sin usarse) o uno nuevo. No toca los de este cuadro.
static int SfPaintTintSlot(int w, int h, unsigned now)
{
	SfPaintGpu& p = sfPaint; int fit = -1, empty = -1, old = -1;
	for (int i = 0; i < SFPT_TINTS; ++i) { SfPaintTint& e = p.tints[i]; if (!e.t) { if (empty < 0) empty = i; continue; } if (e.used == now) continue;
		if (old < 0 || e.used < p.tints[old].used) old = i;
		if (e.tw >= w && e.th >= h && size_t(e.tw) * e.th <= size_t(w) * h * 2 && (fit < 0 || e.used < p.tints[fit].used)) fit = i; }
	int k = empty >= 0 ? empty : fit >= 0 ? fit : old; if (k < 0) return -1; SfPaintTint& e = p.tints[k];
	if (e.t && k != fit) RELEASE(e.t)
	if (!e.t) { e.tw = (w + 127) & ~127; e.th = (h + 127) & ~127; if (FAILED(pD3DDevice->CreateTexture(e.tw, e.th, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &e.t, NULL))) { e.t = NULL; return -1; } }
	e.guide.id = 0; return k;
}

// FASE 5: superficies de la luz, la primera vez que un cuadro las pide (con la luz apagada no existen: 32 MB menos).
static bool SfPaintLit()
{
	SfPaintGpu& p = sfPaint; if (p.depth) return true; IDirect3DTexture9** t[3] = { &p.aux, &p.behind, &p.snap };
	for (int i = 0; i < 3; ++i) { IDirect3DSurface9* s = NULL; if (FAILED(pD3DDevice->CreateTexture(SFPT_W, SFPT_H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, t[i], NULL)) || FAILED((*t[i])->GetSurfaceLevel(0, &s))) { SfPaintLog("no se pudieron crear los lienzos de la luz"); return false; }
		pD3DDevice->ColorFill(s, NULL, 0u); s->Release(); }
	if (FAILED(pD3DDevice->CreateDepthStencilSurface(SFPT_W, SFPT_H, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &p.depth, NULL))) { p.depth = NULL; SfPaintLog("la tarjeta no tiene estarcido de 8 bits"); return false; }
	return true;
}
static bool SfPaintDraw() { std::vector<SfPaintVertex> held(sfPaintVerts); const bool ok = SfPaintFlush(); sfPaintVerts.swap(held); return ok; }      // dibuja lo acumulado sin olvidarlo
// Geometria de una orden: rectangulos en pantalla y texeles sin dividir. draw() se llama con todo acumulado (en las que llevan escala, una vez por rectangulo).
template <class F> static bool SfPaintGeometry(const sf2hd::gpu_list& L, const sf2hd::gpu_cmd& c, const SfPaintSrc& s, F draw)
{
	using namespace sf2hd; bool ok = true;
	if (c.kind != CMD_IMAGE) { const float z = c.kind == CMD_NATIVE ? 4.0f : 1.0f; SfPaintQuad(c.x * z, c.y * z, (c.x + c.w) * z, (c.y + c.h) * z, float(s.ox), float(s.oy), float(s.ox + c.w), float(s.oy + c.h)); }
	else for (unsigned j = 0; j < c.rects && ok; ++j) { const cmd_rect& r = L.rects[c.first + j]; const float x0 = r.dx, y0 = r.dy, x1 = float(r.dx + r.dw), y1 = float(r.dy + r.dh);
		if (c.scaled) { const float cs[12] = { float(r.sw), float(r.dw), float(r.sh), float(r.dh), float(r.sx), float(r.sy), c.flip_x ? 1.0f : 0.0f, c.flip_y ? 1.0f : 0.0f, 1.0f / s.w, 1.0f / s.h, 0, 0 };
			pD3DDevice->SetPixelShaderConstantF(4, cs, 3); SfPaintQuad(x0, y0, x1, y1, 0, 0, r.dw, r.dh); ok = draw(); continue; }
		const float u0 = r.sx, v0 = r.sy, u1 = float(r.sx + r.sw), v1 = float(r.sy + r.sh); SfPaintQuad(x0, y0, x1, y1, c.flip_x ? u1 : u0, c.flip_y ? v1 : v0, c.flip_x ? u0 : u1, c.flip_y ? v0 : v1); }
	return !sfPaintVerts.empty() ? draw() && ok : ok;
}
// Caja en pantalla de una orden, para copiar solo ese trozo del lienzo.
static void SfPaintBox(const sf2hd::gpu_list& L, const sf2hd::gpu_cmd& c, RECT& b)
{
	auto grow = [&b](int x0, int y0, int x1, int y1) { x0 = max(x0, 0); y0 = max(y0, 0); x1 = min(x1, int(SFPT_VW)); y1 = min(y1, int(SFPT_VH)); if (x0 >= x1 || y0 >= y1) return; b.left = min(b.left, LONG(x0)); b.top = min(b.top, LONG(y0)); b.right = max(b.right, LONG(x1)); b.bottom = max(b.bottom, LONG(y1)); };
	if (c.kind != sf2hd::CMD_IMAGE) { const int z = c.kind == sf2hd::CMD_NATIVE ? 4 : 1; grow(c.x * z, c.y * z, (c.x + c.w) * z, (c.y + c.h) * z); }
	else for (unsigned j = 0; j < c.rects; ++j) { const sf2hd::cmd_rect& r = L.rects[c.first + j]; grow(r.dx, r.dy, r.dx + r.dw, r.dy + r.dh); }
	if (sfPaintTij) b.top = max(b.top, sfPaintFilas.top);
}
static bool SfPaintSurface(IDirect3DTexture9* from, const RECT& r, IDirect3DTexture9* to) { if (r.top >= r.bottom) return true; IDirect3DSurface9 *a = NULL, *b = NULL; bool ok = SUCCEEDED(from->GetSurfaceLevel(0, &a)) && SUCCEEDED(to->GetSurfaceLevel(0, &b)) && SUCCEEDED(pD3DDevice->StretchRect(a, &r, b, &r, D3DTEXF_NONE)); RELEASE(a) RELEASE(b) return ok; }

static sf2hd::gpu_why SfPaintRun(void*, const sf2hd::gpu_list& L)
{
	using namespace sf2hd; SfPaintGpu& p = sfPaint; p.missing = 0; p.quads = p.natives = p.atlasRows = p.tinted = p.runs = 0;
	static const bool refuse = getenv("SF2HD_GPU_NO") != NULL;      // pruebas: se niega siempre (para medir al procesador con la misma lista)
	static int failIn = getenv("SF2HD_PAINT_FAIL") ? atoi(getenv("SF2HD_PAINT_FAIL")) : 0;      // pruebas: la llamada numero N falla a medio dibujar
	if (!p.ok || p.bad || !sfStore.ready || refuse) return GPU_NOT_READY;
	size_t n = 0; for (int i = 0; i < L.passes; ++i) n = max(n, size_t(L.pass[i].first) + L.pass[i].count);
	const bool lit = (L.passes && L.pass[0].aux) || L.behind; if (L.passes > 1 && L.pass[1].aux) return GPU_STEP;      // el marcador nunca lleva material
	std::vector<IDirect3DTexture9*>& maps = sfPaintMaps; maps.assign(n, (IDirect3DTexture9*)NULL);
	// 1) que todo este: texturas, filas de color y sitio para los parches. Hasta aqui no se toca la tarjeta.
	std::vector<SfPaintSrc>& src = sfPaintSrc; src.assign(n, SfPaintSrc()); const unsigned now = ++p.clock; bool tintWork = false;
	struct RowKey { int level, levels, zone; } keys[SFPT_ROWS] = { { 15, 0, 256 } }; int rowsUsed = 1, x = 0, y = 0, shelf = 0; bool anyPatch = false;
	for (size_t k = 0; k < n; ++k) { const gpu_cmd& c = L.cmds[k]; SfPaintSrc& s = src[k]; s.tint = -1; s.mw = s.mh = 0;
		if (c.map.id) { const SfStoreTex* e = SfPaintFind(c.map); if (!e) return GPU_MISSING; maps[k] = e->t; s.mw = e->w; s.mh = e->h; }
		if (c.kind != CMD_IMAGE) {      // parche: a una estanteria del atlas
			if (c.w > SFPT_W) return GPU_NO_ROOM; if (x + c.w > SFPT_W) { x = 0; y += shelf; shelf = 0; } if (y + c.h > SFPT_PH) return GPU_NO_ROOM;
			s.t = p.atlas; s.w = SFPT_W; s.h = SFPT_PH; s.ox = x; s.oy = y; x += c.w; shelf = max(shelf, c.h); anyPatch = true; ++p.natives; continue; }
		if (c.level != 15 || c.levels || c.zone < 256) { int r = 1; while (r < rowsUsed && (keys[r].level != c.level || keys[r].levels != int(c.levels) || keys[r].zone != c.zone)) ++r;
			if (r == rowsUsed) { if (r == SFPT_ROWS) return GPU_NO_ROOM; keys[r].level = c.level; keys[r].levels = c.levels; keys[r].zone = c.zone; ++rowsUsed; } s.row = r; }
		if (c.how == IMG_TINT) {
			for (int i = 0; i < SFPT_TINTS && s.tint < 0; ++i) { SfPaintTint& e = p.tints[i]; if (e.t && SfPaintSame(e.guide, c.tex) && SfPaintSame(e.base, c.base) && SfPaintSame(e.table, c.table)) { s.tint = i; e.used = now; } }
			if (s.tint < 0) { if (!SfPaintFind(c.tex) || !SfPaintFind(c.base) || !SfPaintFind(c.table)) return GPU_MISSING; tintWork = true; }
		} else { const SfStoreTex* e = SfPaintFind(c.tex); if (!e) return GPU_MISSING; s.t = e->t; s.w = e->w; s.h = e->h; } }
	p.atlasRows = y + shelf; if (lit && !SfPaintLit()) { p.bad = true; return GPU_ERROR; }
	// 2) lo que cambia en cada cuadro: tablas de color y parches
	D3DLOCKED_RECT lr;
	if (rowsUsed > 1) { if (FAILED(p.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { p.bad = true; return GPU_ERROR; }
		for (int r = 0; r < rowsUsed; ++r) { unsigned* o = (unsigned*)((unsigned char*)lr.pBits + size_t(r) * lr.Pitch); for (int v = 0; v < 256; ++v) { unsigned q = keys[r].level != 15 ? unsigned(v * (0x0f + 2 * keys[r].level) / 0x2d) : unsigned(v); if (keys[r].levels && L.levels) q = L.levels[q]; if (keys[r].zone < 256) q = q * keys[r].zone >> 8; o[v] = (q & 255) * 0x01010101u; } }
		p.rows->UnlockRect(0); }
	else if (!p.plainRow) {      // la fila 0 (tal cual) hace falta siempre
		if (FAILED(p.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { p.bad = true; return GPU_ERROR; } unsigned* o = (unsigned*)lr.pBits; for (unsigned v = 0; v < 256; ++v) o[v] = v * 0x01010101u; p.rows->UnlockRect(0); }
	p.plainRow = true;
	if (anyPatch) { if (FAILED(p.atlas->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { p.bad = true; return GPU_ERROR; }
		for (size_t k = 0; k < n; ++k) { const gpu_cmd& c = L.cmds[k]; if (c.kind == CMD_IMAGE) continue;
			for (int r = 0; r < c.h; ++r) { unsigned* o = (unsigned*)((unsigned char*)lr.pBits + size_t(src[k].oy + r) * lr.Pitch) + src[k].ox;
				if (c.kind == CMD_NATIVE) { const unsigned* in = L.pixels + c.data + size_t(r) * c.w; for (int i = 0; i < c.w; ++i) o[i] = in[i] >> 24 ? in[i] | 0xff000000u : 0u; }
				else { const unsigned char* in = L.alpha + c.data + size_t(r) * c.w; for (int i = 0; i < c.w; ++i) o[i] = (unsigned(in[i]) << 24) | c.rgb; } } }
		p.atlas->UnlockRect(0); }
	// 3) dibujar
	const int timer = SfPaintClockBegin(); IDirect3DSurface9* back = NULL; pD3DDevice->GetRenderTarget(0, &back); IDirect3DSurface9* oldDepth = NULL; if (lit) pD3DDevice->GetDepthStencilSurface(&oldDepth); p.saved->Capture(); bool ok = true;
	static const DWORD states[][2] = { { D3DRS_ZENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_SCISSORTESTENABLE, FALSE }, { D3DRS_FOGENABLE, FALSE },
		{ D3DRS_SRGBWRITEENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_COLORWRITEENABLE, 15 }, { D3DRS_BLENDOP, D3DBLENDOP_ADD }, { D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD }, { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA },
		{ D3DRS_SRCBLENDALPHA, D3DBLEND_ONE }, { D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA }, { D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_SEPARATEALPHABLENDENABLE, TRUE },
		{ D3DRS_TWOSIDEDSTENCILMODE, FALSE }, { D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE }, { D3DRS_SCISSORTESTENABLE, FALSE } };
	for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) pD3DDevice->SetRenderState(D3DRENDERSTATETYPE(states[i][0]), states[i][1]);
	for (int i = 0; i < 4; ++i) { pD3DDevice->SetTexture(i, NULL); pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE); }
	pD3DDevice->SetVertexDeclaration(p.decl); pD3DDevice->SetVertexShader(p.vs); pD3DDevice->BeginScene(); sfPaintVerts.clear();
	static const float one[4] = { 1, 1, 0, 0 };
	if (tintWork) { pD3DDevice->SetPixelShader(p.tint); pD3DDevice->SetVertexShaderConstantF(1, one, 1);      // alternativos nuevos: se tinen una vez, enteros
		for (size_t k = 0; k < n && ok; ++k) { const gpu_cmd& c = L.cmds[k]; if (c.kind != CMD_IMAGE || c.how != IMG_TINT || src[k].tint >= 0) continue;
			for (size_t j = 0; j < k && src[k].tint < 0; ++j) if (src[j].tint >= 0 && SfPaintSame(L.cmds[j].tex, c.tex) && SfPaintSame(L.cmds[j].base, c.base) && SfPaintSame(L.cmds[j].table, c.table)) src[k].tint = src[j].tint;      // el mismo dibujo en dos ordenes
			if (src[k].tint >= 0) continue;
			const SfStoreTex *g = SfPaintFind(c.tex), *b = SfPaintFind(c.base), *t = SfPaintFind(c.table); int slot = g && b && t ? SfPaintTintSlot(b->w, b->h, now) : -1; if (slot < 0) { ok = false; break; }
			SfPaintTint& e = p.tints[slot]; const float cs[8] = { 1.0f / b->w, 1.0f / b->h, 0, 0, 1.0f / g->w, 1.0f / g->h, 0, 0 };
			ok = SfPaintTarget(e.t, b->w, b->h); pD3DDevice->SetTexture(0, b->t); pD3DDevice->SetTexture(1, g->t); pD3DDevice->SetTexture(2, t->t); pD3DDevice->SetPixelShaderConstantF(4, cs, 2);
			SfPaintQuad(0, 0, float(b->w), float(b->h), 0, 0, float(b->w), float(b->h)); ok = SfPaintFlush() && ok;
			e.guide = c.tex; e.base = c.base; e.table = c.table; e.used = now; src[k].tint = slot; ++p.tinted; }
		pD3DDevice->SetTexture(2, NULL); }
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetTexture(0, NULL); pD3DDevice->SetTexture(1, p.rows);
	auto where = [&](size_t k) { SfPaintSrc s = src[k]; if (s.tint >= 0) { s.t = p.tints[s.tint].t; s.w = p.tints[s.tint].tw; s.h = p.tints[s.tint].th; } return s; };
	auto stencil = [](DWORD func, DWORD bit, DWORD ref, bool write) { pD3DDevice->SetRenderState(D3DRS_STENCILFUNC, func); pD3DDevice->SetRenderState(D3DRS_STENCILREF, ref); pD3DDevice->SetRenderState(D3DRS_STENCILMASK, bit); pD3DDevice->SetRenderState(D3DRS_STENCILWRITEMASK, write ? bit : 0); };
	{ const int pasos = lit && sfLigera ? Sf2hdCameraSteps() : 0; sfPaintTij = pasos > 0; sfPaintFilas.top = sfPaintTij ? max(0L, LONG(sfVisY0) - 24 - 8 * pasos) : 0; }      // v30f
	sfLuchCaja.left = 1536; sfLuchCaja.top = 896; sfLuchCaja.right = sfLuchCaja.bottom = 0; if (lit) for (size_t k = 0; k < n; ++k) if (L.cmds[k].aux && (L.cmds[k].mat == 2 || L.cmds[k].mat == 3)) SfPaintBox(L, L.cmds[k], sfLuchCaja);
	if (lit && ok) { ok = SfPaintTarget(p.behind, SFPT_VW, SFPT_VH) && (!L.behind || SUCCEEDED(pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, 0, 0, 0))) && SUCCEEDED(pD3DDevice->SetDepthStencilSurface(p.depth)) && SUCCEEDED(pD3DDevice->Clear(0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0)); }
	if (ok && L.passes) { const int want = L.pass[0].alpha && !L.pass[0].hud ? 1 : 0; if (p.margin != want) {      // FASE 5: el margen del lienzo va transparente si lo lee el sombreador de luz y negro opaco si se ensena tal cual
		IDirect3DSurface9* s = NULL; if (SUCCEEDED(p.rt[0]->GetSurfaceLevel(0, &s))) { const RECT m[2] = { { SFPT_VW, 0, SFPT_W, SFPT_H }, { 0, SFPT_VH, SFPT_VW, SFPT_H } }; for (int i = 0; i < 2; ++i) pD3DDevice->ColorFill(s, &m[i], want ? 0u : 0xff000000u); s->Release(); p.margin = want; } } }
	for (int i = 0; i < L.passes && ok; ++i) { const cmd_pass& pass = L.pass[i]; IDirect3DTexture9* canvas = p.rt[pass.hud ? 1 : 0]; if (pass.hud) sfPaintTij = false; ok = SfPaintTarget(canvas, SFPT_VW, SFPT_VH) && SUCCEEDED(pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, pass.clear, 0, 0));
		const size_t end = size_t(pass.first) + pass.count, none = ~size_t(0); size_t run = none; sfPaintBoxes.clear();      // run: primera orden del tramo que tapa escenario, con el lienzo de antes ya copiado
		IDirect3DTexture9* tex = NULL; IDirect3DPixelShader9* ps = NULL; float opt[4] = { -1, -1, -1, 0 };
		// Fin de un tramo: behind se queda con la copia en los pixeles que ese tramo tapa por primera vez
		auto keepRun = [&](size_t to) { pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_STENCILENABLE, TRUE); stencil(D3DCMP_NOTEQUAL, 2, 2, true); ok = SfPaintTarget(p.behind, SFPT_VW, SFPT_VH) && ok; pD3DDevice->SetTexture(3, p.snap); pD3DDevice->SetVertexShaderConstantF(1, one, 1);
			for (size_t k = run; k < to && ok; ++k) { const gpu_cmd& c = L.cmds[k]; const SfPaintSrc s = where(k); pD3DDevice->SetTexture(0, s.t); pD3DDevice->SetPixelShader(p.keep[c.kind == CMD_IMAGE && c.scaled ? 1 : 0]); const float cs[4] = { 1.0f / s.w, 1.0f / s.h, 0.5f / 255, 2 }; pD3DDevice->SetPixelShaderConstantF(10, cs, 1); ok = SfPaintGeometry(L, c, s, SfPaintFlush); }
			pD3DDevice->SetTexture(3, NULL); pD3DDevice->SetRenderState(D3DRS_STENCILENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); ok = SfPaintTarget(canvas, SFPT_VW, SFPT_VH) && ok; tex = NULL; ps = NULL; opt[0] = -1; run = none; };
		for (size_t k = pass.first; k < end && ok; ++k) { const gpu_cmd& c = L.cmds[k]; const SfPaintSrc s = where(k);
			if (run != none && !c.keep) { keepRun(k); if (!ok) break; }
			if (run == none && c.keep) { RECT b = { SFPT_VW, SFPT_VH, 0, 0 }; for (size_t j = k; j < end && L.cmds[j].keep; ++j) SfPaintBox(L, L.cmds[j], b); if (b.left < b.right && !SfPaintSurface(canvas, b, p.snap)) { ok = false; break; } run = k; ++p.runs; }
			const bool scaled = c.kind == CMD_IMAGE && c.scaled; bool mixing = c.soft && !c.keep;      // mixing: bordes suaves que behind puede guardar o que caen en un lienzo transparente: mezcla exacta
			if (pass.alpha && !pass.hud) { RECT b = { SFPT_VW, SFPT_VH, 0, 0 }, o; SfPaintBox(L, c, b); if (mixing && !L.behind) { bool over = false; for (size_t j = 0; j < sfPaintBoxes.size() && !over; ++j) over = IntersectRect(&o, &b, &sfPaintBoxes[j]) != 0; mixing = over; } sfPaintBoxes.push_back(b); }      // sin nada debajo la mezcla normal ya es exacta
			if (mixing) { RECT b = { SFPT_VW, SFPT_VH, 0, 0 }; SfPaintBox(L, c, b); if (b.left >= b.right) continue; if (!SfPaintSurface(canvas, b, p.snap)) { ok = false; break; } }
			if (s.t != tex || scaled || mixing) { const bool raw = scaled || mixing; pD3DDevice->SetTexture(0, s.t); const float inv[4] = { raw ? 1.0f : 1.0f / s.w, raw ? 1.0f : 1.0f / s.h, 0, 0 }; pD3DDevice->SetVertexShaderConstantF(1, inv, 1); tex = raw ? NULL : s.t; }
			IDirect3DPixelShader9* want = mixing ? p.over[scaled ? 1 : 0] : c.kind != CMD_IMAGE ? p.plain : c.scaled ? p.scale : c.opaque || s.row || c.desat ? p.color : p.plain; if (want != ps) pD3DDevice->SetPixelShader(ps = want);
			if (want != p.plain) { const float o[4] = { c.opaque ? 1.0f : 0.0f, (s.row + 0.5f) / SFPT_ROWS, float(c.desat), 0 }; if (memcmp(o, opt, sizeof(o))) { memcpy(opt, o, sizeof(o)); pD3DDevice->SetPixelShaderConstantF(0, opt, 1); } }
			if (mixing) { const float cs[4] = { 1.0f / s.w, 1.0f / s.h, 0, 0 }; pD3DDevice->SetPixelShaderConstantF(10, cs, 1); pD3DDevice->SetTexture(3, p.snap); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); }
			ok = SfPaintGeometry(L, c, s, SfPaintFlush);
			if (mixing) { pD3DDevice->SetTexture(3, NULL); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); } }
		if (run != none && ok) keepRun(end);
		if (!pass.aux || !ok) continue;
		// aux: en cada pixel manda la orden que cubre al menos la mitad; si no, la primera sobre pixel sin material. Dos pasadas: firme (siempre) y suave (solo sin material)
		ok = SfPaintTarget(p.aux, SFPT_VW, SFPT_VH) && SUCCEEDED(pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, 0, 0, 0)); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_STENCILENABLE, TRUE); pD3DDevice->SetVertexShaderConstantF(1, one, 1);
		IDirect3DTexture9 *relief = NULL; tex = NULL; ps = NULL;
		for (size_t k = pass.first; k < end && ok; ++k) { const gpu_cmd& c = L.cmds[k]; if (!c.aux) continue; const SfPaintSrc s = where(k); const bool image = c.kind == CMD_IMAGE, solid = c.kind == CMD_NATIVE || (image && c.opaque);
			if (s.t != tex) pD3DDevice->SetTexture(0, tex = s.t); if (maps[k] != relief) pD3DDevice->SetTexture(3, relief = maps[k]); IDirect3DPixelShader9* want = p.mark[image && c.scaled ? 1 : 0]; if (want != ps) pD3DDevice->SetPixelShader(ps = want);
			const unsigned step = s.mw && c.tw ? unsigned((unsigned __int64)(unsigned)s.mw * 65536 / unsigned(c.tw)) : 0;
			float cs[16] = { c.mat / 255.0f, image && c.flip_x ? 1.0f : 0.0f, c.div ? 1.0f : 0.0f, c.s3 ? 1.0f : 0.0f, float(s.mw), float(s.mh), float(max(c.tw, 1)), float(max(c.th, 1)), float(step >> 8), float(step & 255), s.mw ? 1.0f / s.mw : 0, s.mh ? 1.0f / s.mh : 0, 1.0f / s.w, 1.0f / s.h, (solid ? 0.5f : 127.5f) / 255, 2 };
			pD3DDevice->SetPixelShaderConstantF(7, cs, 4); const DWORD some = c.mat ? 1 : 0;
			ok = SfPaintGeometry(L, c, s, [&]() { stencil(D3DCMP_ALWAYS, 1, some, true); if (solid) return SfPaintFlush(); bool r = SfPaintDraw();
				const float soft[4] = { cs[12], cs[13], 0.5f / 255, 127.5f / 255 }; pD3DDevice->SetPixelShaderConstantF(10, soft, 1); stencil(D3DCMP_NOTEQUAL, 1, 1, some != 0); r = SfPaintFlush() && r; pD3DDevice->SetPixelShaderConstantF(10, cs + 12, 1); return r; }); }
		pD3DDevice->SetTexture(3, NULL); pD3DDevice->SetRenderState(D3DRS_STENCILENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); }
	if (failIn > 0 && !--failIn) ok = false;
	sfPaintTij = false; pD3DDevice->EndScene(); if (lit) pD3DDevice->SetDepthStencilSurface(NULL); pD3DDevice->SetRenderTarget(0, back); RELEASE(back) if (lit) { pD3DDevice->SetDepthStencilSurface(oldDepth); RELEASE(oldDepth) }
	for (int i = 0; i < 4; ++i) pD3DDevice->SetTexture(i, NULL);
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); p.saved->Apply(); SfPaintClockEnd(timer);
	if (!ok) { p.bad = true; return GPU_ERROR; }
	return GPU_DONE;
}
#include "sf2hd_paint_check.h"
// Lo que llama el nucleo: pinta y, si se pidio, anota.
static sf2hd::gpu_why SfPaintList(void* user, const sf2hd::gpu_list& L)
{
	FILE* f = SfPaintCsv(); LARGE_INTEGER a, b, hz; if (f) QueryPerformanceCounter(&a); sf2hd::gpu_why r = SfPaintRun(user, L);
	if (f) { QueryPerformanceCounter(&b); QueryPerformanceFrequency(&hz); unsigned n = 0; for (int i = 0; i < L.passes; ++i) n += L.pass[i].count;
		fprintf(f, "e;%u;%d;%u;%d;%d;%d;%d;%u;;%08x;%u;%d\n", (unsigned)nCurrentFrame, int(r), n, sfPaint.quads, sfPaint.natives, sfPaint.atlasRows, sfPaint.tinted, unsigned(double(b.QuadPart - a.QuadPart) * 1000000.0 / double(hz.QuadPart)), sfPaint.missing, unsigned(double(a.QuadPart) * 1000.0 / double(hz.QuadPart)), sfPaint.runs); }
	if (r == sf2hd::GPU_DONE) SfPaintHash(L);
	return r;
}

// Una vez por cuadro pintado, despues del almacen: prepara el pintor la primera vez (o tras perder el dispositivo) y se lo da al nucleo.
static void SfPaintTick()
{
	SfPaintGpu& p = sfPaint; if (!Sf2hdGpuWanted()) { if (p.on) { p.on = false; Sf2hdGpuPainter(NULL); SfPaintRelease(); } return; }
	if (p.bad) { if (p.on) { p.on = false; Sf2hdGpuPainter(NULL); SfPaintLog("APAGADO por un fallo de la tarjeta; pinta el procesador"); SfPaintRelease(); } return; }
	if (!p.ok && sfStore.ready && !SfPaintInit()) { p.bad = true; p.on = true; return; }
	if (p.ok && !p.on) { sf2hd::gpu_painter g; g.paint = SfPaintList; g.check = SfPaintCheck; if (const char* e = getenv("SF2HD_GPU_PASO")) g.step = atoi(e); Sf2hdGpuPainter(&g); p.on = true; }
}
