// ---- SF2HD: dibujo de los guiones de Lua a la resolucion de la ventana (solo presentacion). Se incluye una sola vez, desde
// vid_directx9.cpp, tras sf2hd_versus_draw.h (usa SfLoadV y SfVsCol). La lista la llena sf2hd_lua.h; las medidas son las de siempre
// (384x224, letra de 4x8), asi que cada cosa queda en su sitio y con su ancho; solo cambia la nitidez. Lo que el guion marca con sf2hd.estilo
// lleva ademas su acabado (sf2hd_lua_kit.h). Un unico atlas (letras, contornos,
// iconos suavizados y un punto blanco) y triangulos en una sola tanda.
#include "sf2hd_lua_ui.h"
#include <map>
#include <string>
struct SfLuaGlyph { short x, y, w, h, ox, oy; float adv; bool ok; };		// sitio en el atlas; (ox, oy) desde el cursor en la linea base
struct SfLuaShape { short x, y, w, h; };
static struct {
	IDirect3DTexture9 *tex, *sys; IDirect3DStateBlock9* st; float sx, sy; int aw, ah, px, py, row; bool dirty, full;		// aw, ah: lados del atlas, segun la ventana
	SfLuaGlyph fill[96], edge[96]; std::map<std::string, SfLuaShape> shape; std::map<unsigned, IDirect3DTexture9*> img;
	std::vector<SfLoadV> v; IDirect3DTexture9* cur; float ox, oy, kx, ky, vx0, vy0, vx1, vy1;		// transformacion de la capa y rectangulo visible
} sfLd = {};
static void SfLuaDropImages() { for (std::map<unsigned, IDirect3DTexture9*>::iterator i = sfLd.img.begin(); i != sfLd.img.end(); ++i) if (i->second) i->second->Release(); sfLd.img.clear(); }
static void SfLuaRelease() { RELEASE(sfLd.tex) RELEASE(sfLd.sys) RELEASE(sfLd.st) SfLuaDropImages(); sfLd.shape.clear(); sfLd.sx = 0; }

static bool LdPlace(int w, int h, const unsigned char* a, short* x, short* y)		// a: cobertura w x h
{
	if (sfLd.px + w + 1 > sfLd.aw) { sfLd.px = 1; sfLd.py += sfLd.row + 1; sfLd.row = 0; }
	if (w + 2 > sfLd.aw || sfLd.py + h + 1 > sfLd.ah) { sfLd.full = true; return false; }
	RECT r = { sfLd.px, sfLd.py, sfLd.px + w, sfLd.py + h }; D3DLOCKED_RECT lr; if (FAILED(sfLd.sys->LockRect(0, &lr, &r, 0))) return false;
	for (int j = 0; j < h; ++j) { DWORD* d = (DWORD*)((BYTE*)lr.pBits + j * lr.Pitch); for (int i = 0; i < w; ++i) d[i] = (DWORD(a[j * w + i]) << 24) | 0xffffff; }
	sfLd.sys->UnlockRect(0); *x = (short)sfLd.px; *y = (short)sfLd.py; sfLd.px += w + 1; if (h > sfLd.row) sfLd.row = h; sfLd.dirty = true; return true;
}
static void LdGlyphs(HDC dc, const MAT2& m, float rad, SfLuaGlyph* fill, SfLuaGlyph* edge, const char* only)		// las letras 32-127 (o solo las de `only`) de la fuente puesta en dc, y su contorno
{
	const int pad = int(rad) + 2; std::vector<unsigned char> buf, a, e; GLYPHMETRICS gm;
	for (int c = 0; c < 96; ++c) {
		SfLuaGlyph &g = fill[c], &o = edge[c]; memset(&g, 0, sizeof(g)); memset(&o, 0, sizeof(o)); if (only && !strchr(only, 32 + c)) continue;
		DWORD size = GetGlyphOutlineW(dc, 32 + c, GGO_GRAY8_BITMAP, &gm, 0, NULL, &m); if (size == GDI_ERROR) { g.adv = 4 * sfLd.sx; continue; }
		g.adv = o.adv = float(gm.gmCellIncX); if (!size) continue;
		buf.assign(size, 0); GetGlyphOutlineW(dc, 32 + c, GGO_GRAY8_BITMAP, &gm, size, &buf[0], &m);
		const int w = gm.gmBlackBoxX, h = gm.gmBlackBoxY, p = (w + 3) & ~3, W = w + 2 * pad, H = h + 2 * pad; a.assign(w * h, 0);
		for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { int q = buf[y * p + x] * 255 / 64; a[y * w + x] = (unsigned char)(q > 255 ? 255 : q); }
		g.w = (short)w; g.h = (short)h; g.ox = (short)gm.gmptGlyphOrigin.x; g.oy = (short)-gm.gmptGlyphOrigin.y; g.ok = LdPlace(w, h, &a[0], &g.x, &g.y); if (rad <= 0) continue;
		e.assign(W * H, 0);
		for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) if (int q = a[y * w + x])		// contorno: la letra engordada `rad` pixeles, con borde suave
			for (int j = -pad; j <= pad; ++j) for (int i = -pad; i <= pad; ++i) { float k = rad + 0.5f - sqrtf(float(i * i + j * j)); if (k <= 0) continue; int t = k >= 1 ? q : int(q * k); unsigned char& d = e[(y + pad + j) * W + x + pad + i]; if (t > d) d = (unsigned char)t; }
		o.w = (short)W; o.h = (short)H; o.ox = g.ox - pad; o.oy = g.oy - pad; o.ok = LdPlace(W, H, &e[0], &o.x, &o.y);
	}
}
static bool LdFont();
static bool LdReady(float sx, float sy)
{
	const int aw = sy > 5.05f ? 2048 : 1024, ah = sy > 7.4f ? 2048 : 1024; if (sfLd.tex && (aw != sfLd.aw || ah != sfLd.ah)) { RELEASE(sfLd.tex) RELEASE(sfLd.sys) sfLd.sx = 0; } sfLd.aw = aw; sfLd.ah = ah;
	if (!sfLd.tex && FAILED(pD3DDevice->CreateTexture(sfLd.aw, sfLd.ah, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLd.tex, NULL))) { sfLd.tex = NULL; return false; }
	if (!sfLd.sys && FAILED(pD3DDevice->CreateTexture(sfLd.aw, sfLd.ah, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sfLd.sys, NULL))) { sfLd.sys = NULL; return false; }
	if (!sfLd.st && FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfLd.st))) { sfLd.st = NULL; return false; }
	if (sfLd.full || fabsf(sfLd.sx - sx) > 0.001f || fabsf(sfLd.sy - sy) > 0.001f) {
		sfLd.sx = sx; sfLd.sy = sy; sfLd.px = 5; sfLd.py = 1; sfLd.row = 4; sfLd.full = false; sfLd.shape.clear();
		D3DLOCKED_RECT lr; if (FAILED(sfLd.sys->LockRect(0, &lr, NULL, 0))) return false;
		for (int y = 0; y < sfLd.ah; ++y) { DWORD* d = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch); for (int x = 0; x < sfLd.aw; ++x) d[x] = y < 4 && x < 4 ? 0xffffffff : 0x00ffffff; }
		sfLd.sys->UnlockRect(0); sfLd.dirty = true; if (!LdFont()) return false; sfLd.full = false;
	}
	return true;
}

static void LdFlush()
{
	if (sfLd.v.empty()) return;
	if (sfLd.dirty) { sfLd.dirty = false; pD3DDevice->UpdateTexture(sfLd.sys, sfLd.tex); }
	pD3DDevice->SetTexture(0, sfLd.cur ? sfLd.cur : sfLd.tex);
	for (size_t i = 0; i < sfLd.v.size(); i += 30000) pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(min(size_t(30000), sfLd.v.size() - i) / 3), &sfLd.v[i], sizeof(SfLoadV));
	sfLd.v.clear();
}
static void LdUse(IDirect3DTexture9* t) { if (t != sfLd.cur) { LdFlush(); sfLd.cur = t; } }
static void LdPoly(const float (*p)[4], D3DCOLOR c)		// 4 esquinas: x, y, u, v
{
	SfLoadV q[4]; for (int i = 0; i < 4; ++i) { SfLoadV t = { p[i][0] - 0.5f, p[i][1] - 0.5f, 0, 1, c, p[i][2], p[i][3] }; q[i] = t; }
	const int k[6] = { 0, 1, 2, 2, 1, 3 }; for (int i = 0; i < 6; ++i) sfLd.v.push_back(q[k[i]]);
}
static void LdQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, D3DCOLOR c) { const float p[4][4] = { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x0, y1, u0, v1 }, { x1, y1, u1, v1 } }; LdPoly(p, c); }
static void LdRect(float x0, float y0, float x1, float y1, D3DCOLOR c)		// ventana; bordes ya en pixeles enteros
{
	x0 = max(x0, sfLd.vx0); y0 = max(y0, sfLd.vy0); x1 = min(x1, sfLd.vx1); y1 = min(y1, sfLd.vy1); if (x1 <= x0 || y1 <= y0 || !(c >> 24)) return;
	LdUse(NULL); const float u = 2.0f / sfLd.aw, v = 2.0f / sfLd.ah; LdQuad(x0, y0, x1, y1, u, v, u, v, c);
}
static float LdX(float x) { return floorf(sfLd.ox + x * sfLd.kx + 0.5f); }
static float LdY(float y) { return floorf(sfLd.oy + y * sfLd.ky + 0.5f); }

static void LdBox(const SfLuaCmd& c)
{
	int gx0 = c.x0, gy0 = c.y0, gx1 = c.x1 + 1, gy1 = c.y1 + 1; const bool thin = gx1 - gx0 < 3 || gy1 - gy0 < 3;
	if (!c.world && gx0 <= 0 && gy0 <= 0 && gx1 >= 384 && gy1 >= 224) { LdRect(sfLd.vx0, sfLd.vy0, sfLd.vx1, sfLd.vy1, thin ? c.c1 : c.c0); return; }		// velo a pantalla completa: toda la vista, tambien en 16:9
	const bool l = gx0 < 0, t = gy0 < 0, r = gx1 > 384, b = gy1 > 224; gx0 = max(gx0, 0); gy0 = max(gy0, 0); gx1 = min(gx1, 384); gy1 = min(gy1, 224); if (gx1 <= gx0 || gy1 <= gy0) return;
	float x0 = LdX(float(gx0)), y0 = LdY(float(gy0)), x1 = LdX(float(gx1)), y1 = LdY(float(gy1));
	if (thin || c.c0 == c.c1) { LdRect(x0, y0, x1, y1, c.c1); return; }
	if (!(c.c1 >> 24)) { LdRect(l ? x0 : LdX(gx0 + 1.0f), t ? y0 : LdY(gy0 + 1.0f), r ? x1 : LdX(gx1 - 1.0f), b ? y1 : LdY(gy1 - 1.0f), c.c0); return; }
	const float e = max(1.0f, floorf(0.42f * sfLd.kx + 0.5f)); const float ix0 = l ? x0 : x0 + e, iy0 = t ? y0 : y0 + e, ix1 = r ? x1 : x1 - e, iy1 = b ? y1 : y1 - e;		// borde fino, por dentro del limite exterior
	LdRect(ix0, iy0, ix1, iy1, c.c0);
	LdRect(x0, y0, x1, iy0, c.c1); LdRect(x0, iy1, x1, y1, c.c1); LdRect(x0, iy0, ix0, iy1, c.c1); LdRect(ix1, iy0, x1, iy1, c.c1);
}
static void LdLine(const SfLuaCmd& c)
{
	const float x0 = sfLd.ox + (c.x0 + .5f) * sfLd.kx, y0 = sfLd.oy + (c.y0 + .5f) * sfLd.ky, x1 = sfLd.ox + (c.x1 + .5f) * sfLd.kx, y1 = sfLd.oy + (c.y1 + .5f) * sfLd.ky, dx = x1 - x0, dy = y1 - y0, n = sqrtf(dx * dx + dy * dy); if (n < 0.01f) return;
	const float h = max(0.7f, 0.3f * sfLd.kx), nx = -dy / n * h, ny = dx / n * h, u = 2.0f / sfLd.aw, v = 2.0f / sfLd.ah; LdUse(NULL);
	const float p[4][4] = { { x0 + nx, y0 + ny, u, v }, { x1 + nx, y1 + ny, u, v }, { x0 - nx, y0 - ny, u, v }, { x1 - nx, y1 - ny, u, v } }; LdPoly(p, c.c0);
}
// Iconos hechos con tiras de cajas de una fila (flechas del mando): se juntan en un dibujo pequeno y se amplian con el contorno suavizado.
struct LdStrip { int n, x0, y0, x1, y1; };
static bool LdIsStrip(const SfLuaCmd& c) { return c.op == SLC_BOX && !c.kind && c.y0 == c.y1 && c.x1 - c.x0 < 14 && c.x1 >= c.x0 && (c.c0 >> 24) == 255 && (c.c1 >> 24) == 255 && c.c0 == c.c1; }
static LdStrip LdFindStrips(const SfLuaCmd* c, int n)
{
	LdStrip s = { 0, 0, 0, 0, 0 };
	for (int i = 0; i < n && LdIsStrip(c[i]) && c[i].world == c[0].world; ++i) {
		if (!i) { s.x0 = c[i].x0; s.x1 = c[i].x1; s.y0 = s.y1 = c[i].y0; s.n = 1; continue; }
		int x0 = min(s.x0, c[i].x0), x1 = max(s.x1, c[i].x1), y0 = min(s.y0, c[i].y0), y1 = max(s.y1, c[i].y1);
		if (c[i].x0 > s.x1 + 3 || c[i].x1 < s.x0 - 3 || c[i].y0 < s.y1 || c[i].y0 > s.y1 + 1 || x1 - x0 >= 14 || y1 - y0 >= 14) break;
		s.x0 = x0; s.x1 = x1; s.y0 = y0; s.y1 = y1; s.n = i + 1;
	}
	return s;
}
static const SfLuaShape* LdShape(const unsigned char* m, int w, int h)		// m: mascara w x h (0/1), con un pixel vacio alrededor
{
	std::string key((const char*)m, w * h); key.push_back(char(w)); std::map<std::string, SfLuaShape>::iterator it = sfLd.shape.find(key); if (it != sfLd.shape.end()) return &it->second;
	const int W = int(w * sfLd.kx + 0.5f), H = int(h * sfLd.ky + 0.5f); std::vector<float> s(w * h); std::vector<unsigned char> a(W * H);
	for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { float t = 0, k = 0; for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) { float g = (i ? .5f : 1) * (j ? .5f : 1); k += g; if (x + i >= 0 && y + j >= 0 && x + i < w && y + j < h) t += g * m[(y + j) * w + x + i]; } s[y * w + x] = .45f * m[y * w + x] + .55f * t / k; }
	for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {		// interpolar la mascara difuminada y volver a cortar por la mitad: diagonales limpias
		float fx = (x + .5f) * w / W - .5f, fy = (y + .5f) * h / H - .5f; int ix = int(floorf(fx)), iy = int(floorf(fy)); fx -= ix; fy -= iy; fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
		float q[4]; for (int k = 0; k < 4; ++k) { int u = ix + (k & 1), v = iy + (k >> 1); q[k] = u < 0 || v < 0 || u >= w || v >= h ? 0 : s[v * w + u]; }
		float t = (q[0] * (1 - fx) + q[1] * fx) * (1 - fy) + (q[2] * (1 - fx) + q[3] * fx) * fy, z = .5f + (t - .46f) * .75f * sfLd.kx; a[y * W + x] = (unsigned char)(255 * (z < 0 ? 0 : z > 1 ? 1 : z)); }
	SfLuaShape r = { 0, 0, (short)W, (short)H }; if (!LdPlace(W, H, &a[0], &r.x, &r.y)) return NULL;
	return &(sfLd.shape[key] = r);
}
static bool LdIcon(const SfLuaCmd* c, const LdStrip& s)
{
	const int w = s.x1 - s.x0 + 3, h = s.y1 - s.y0 + 3; unsigned col[4]; int nc = 0; unsigned char idx[18 * 18] = {}, m[18 * 18];
	for (int i = 0; i < s.n; ++i) { int k = 0; while (k < nc && col[k] != c[i].c0) ++k; if (k == nc) { if (nc == 4) return false; col[nc++] = c[i].c0; } for (int x = c[i].x0; x <= c[i].x1; ++x) idx[(c[i].y0 - s.y0 + 1) * w + x - s.x0 + 1] = (unsigned char)(k + 1); }
	const float X = floorf(sfLd.ox + (s.x0 - 1) * sfLd.kx + .5f), Y = floorf(sfLd.oy + (s.y0 - 1) * sfLd.ky + .5f);
	for (int k = 0; k < nc; ++k) {		// el primer color es la silueta entera (el borde); los demas van encima
		for (int i = 0; i < w * h; ++i) m[i] = k ? idx[i] == k + 1 : idx[i] != 0;
		const SfLuaShape* q = LdShape(m, w, h); if (!q) return false;
		LdUse(NULL); LdQuad(X, Y, X + q->w, Y + q->h, float(q->x) / sfLd.aw, float(q->y) / sfLd.ah, float(q->x + q->w) / sfLd.aw, float(q->y + q->h) / sfLd.ah, col[k]);
	}
	return true;
}
static void LdGlyph(const SfLuaGlyph& g, float x, float y, float kx, float ky, D3DCOLOR c)
{
	if (!g.ok || !(c >> 24)) return; const float X = x + g.ox * kx, Y = y + g.oy * ky;
	LdQuad(X, Y, X + g.w * kx, Y + g.h * ky, float(g.x) / sfLd.aw, float(g.y) / sfLd.ah, float(g.x + g.w) / sfLd.aw, float(g.y + g.h) / sfLd.ah, c);
}
#include "sf2hd_lua_kit.h"
// Letra: Barlow Condensed SemiBold (la del lanzador) con las mayusculas de 5 filas de alto, como la original, y un ancho medio de 4 columnas.
static bool LdFont()
{
	if (!sfLoad.fontsAdded) { sfLoad.fontsAdded = true; AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-SemiBold.ttf", FR_PRIVATE, 0); AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-ExtraBoldItalic.ttf", FR_PRIVATE, 0); }
	HDC dc = CreateCompatibleDC(NULL); if (!dc) return false;
	int em = int(5.0f * sfLd.sy / 0.70f + 0.5f); if (em < 9) em = 9;
	HFONT f = CreateFontW(-em, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Barlow Condensed SemiBold");
	HGDIOBJ old = SelectObject(dc, f); MAT2 m = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } }; const MAT2 one = m; GLYPHMETRICS gm; float sum = 0; int n = 0;
	for (const char* s = "TRAININGMODEDUMMYBLOCKSTANCEHITSDAMAGE"; *s; ++s) if (GetGlyphOutlineW(dc, *s, GGO_METRICS, &gm, 0, NULL, &m) != GDI_ERROR) { sum += gm.gmCellIncX; ++n; }
	float hx = n && sum > 0 ? 3.86f * sfLd.sx / (sum / n) : 1; hx = hx < 0.72f ? 0.72f : hx > 1.15f ? 1.15f : hx;
	m.eM11.value = (short)hx; m.eM11.fract = (WORD)((hx - (short)hx) * 65535);
	const float rad = max(1.0f, 0.42f * sfLd.sx); LdGlyphs(dc, m, rad, sfLd.fill, sfLd.edge, NULL); SelectObject(dc, old); DeleteObject(f);
	for (int i = 0; i < LF_N; ++i) {		// las del acabado, cada una a su tamano y con su ancho natural
		f = CreateFontW(-max(9, int(kLkFont[i].cap * sfLd.sy / 0.70f + 0.5f)), 0, 0, 0, kLkFont[i].weight, kLkFont[i].italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, kLkFont[i].face);
		old = SelectObject(dc, f); LdGlyphs(dc, one, kLkFont[i].edge ? rad : 0, sfLk.fill[i], sfLk.edge[i], kLkFont[i].only); SelectObject(dc, old); DeleteObject(f);
	}
	DeleteDC(dc); LkPrepare(); return true;
}
struct LdPos { int c; float x, y, k; };
static void LdText(const SfLuaCmd& c, const char* s)
{
	static std::vector<LdPos> p; p.clear(); const float mx = sfLd.kx / sfLd.sx, my = sfLd.ky / sfLd.sy, cell = 4 * sfLd.kx;		// mx, my: capa del mundo ampliada
	int col = 0, row = 0;
	for (int i = 0; i < c.len;) {
		unsigned ch = (unsigned char)s[i];
		if (ch == '\n') { col = 0; ++row; ++i; continue; } if (ch == '\t') { col += 8 - col % 8; ++i; continue; } if (ch < 32 || ch >= 128) { ++i; continue; } if (ch == 32) { ++col; ++i; continue; }
		int n = 0; float w = 0; bool num = false, onlyNum = true;		// palabra: empieza en su casilla y ocupa las suyas, repartiendo el aire
		while (i + n < c.len) { unsigned d = (unsigned char)s[i + n]; if (d <= 32 || d >= 128) break; w += sfLd.fill[d - 32].adv * mx; if (d >= '0' && d <= '9') num = true; else if (!strchr(".,:+-/%", d)) onlyNum = false; ++n; }
		const float x0 = sfLd.ox + (c.x0 + col * 4) * sfLd.kx, y0 = floorf(sfLd.oy + (c.y0 + row * 8 + 6) * sfLd.ky + .5f);
		if ((num && onlyNum) || n == 1) for (int k = 0; k < n; ++k) { int d = (unsigned char)s[i + k] - 32; float a = sfLd.fill[d].adv * mx, z = min(1.0f, cell * 1.06f / a); LdPos q = { d, floorf(x0 + k * cell + (cell * .94f - a * z) / 2 + .5f), y0, z }; p.push_back(q); }
		else { const float room = n * cell - .3f * sfLd.kx, z = w > room * 1.03f ? room * 1.03f / w : 1, gap = min((room - w * z) / n, .8f * sfLd.kx); float x = x0 + (room - w * z - gap * (n - 1)) * (n < 3 ? .5f : 0);
			for (int k = 0; k < n; ++k) { int d = (unsigned char)s[i + k] - 32; LdPos q = { d, floorf(x + .5f), y0, z }; p.push_back(q); x += sfLd.fill[d].adv * mx * z + gap; } }
		col += n; i += n;
	}
	LdUse(NULL); const bool heavy = (c.style & SLT_NEGRITA) != 0; const float b = heavy ? .30f * sfLd.kx : 0;
	if (c.style & SLT_SOMBRA) { const float dx = -.45f * sfLd.kx, dy = -.45f * sfLd.ky; D3DCOLOR k = (((c.c0 >> 24) * 150 / 255) << 24); for (size_t i = 0; i < p.size(); ++i) LdGlyph(sfLd.edge[p[i].c], p[i].x + dx, p[i].y + dy, mx * p[i].k, my, k); return; }
	for (size_t i = 0; i < p.size(); ++i) { LdGlyph(sfLd.edge[p[i].c], p[i].x, p[i].y, mx * p[i].k, my, c.c1); if (heavy) LdGlyph(sfLd.edge[p[i].c], p[i].x + 2 * b, p[i].y, mx * p[i].k, my, c.c1); }
	for (size_t i = 0; i < p.size(); ++i) { LdGlyph(sfLd.fill[p[i].c], p[i].x + b, p[i].y, mx * p[i].k, my, c.c0); if (heavy) LdGlyph(sfLd.fill[p[i].c], p[i].x + 2 * b, p[i].y, mx * p[i].k, my, c.c0); }
}
// gui.gdoverlay: la imagen ampliada x4 con un filtro cubico (sin escalones ni halos de color en los bordes transparentes)
static IDirect3DTexture9* LdImage(const SfLuaImage& m)
{
	std::map<unsigned, IDirect3DTexture9*>::iterator it = sfLd.img.find(m.key); if (it != sfLd.img.end()) return it->second;
	if (sfLd.img.size() >= 128) { LdFlush(); SfLuaDropImages(); sfLd.cur = NULL; }
	const int z = max(m.w, m.h) > 128 ? 1 : 4, W = m.w * z, H = m.h * z; IDirect3DTexture9 *sys = NULL, *t = NULL; D3DLOCKED_RECT lr;
	if (W > 0 && H > 0 && SUCCEEDED(pD3DDevice->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL)) && SUCCEEDED(sys->LockRect(0, &lr, NULL, 0))) {
		for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
			const float fx = (x + .5f) / z - .5f, fy = (y + .5f) / z - .5f; const int ix = int(floorf(fx)), iy = int(floorf(fy)); float s[4] = {};
			for (int j = -1; j <= 2; ++j) for (int i = -1; i <= 2; ++i) {
				float k = 1; const float d[2] = { fabsf(fx - (ix + i)), fabsf(fy - (iy + j)) }; for (int q = 0; q < 2; ++q) { float a = d[q]; k *= z == 1 ? (a < .5f ? 1.0f : 0.0f) : a < 1 ? (7 * a * a * a - 12 * a * a + 16 / 3.0f) / 6 : a < 2 ? (-7 / 3.0f * a * a * a + 12 * a * a - 20 * a + 32 / 3.0f) / 6 : 0; }
				if (k == 0) continue; const unsigned c = m.px[min(max(iy + j, 0), m.h - 1) * m.w + min(max(ix + i, 0), m.w - 1)]; const float al = float(c >> 24); s[0] += k * al; for (int q = 0; q < 3; ++q) s[q + 1] += k * al * ((c >> (16 - 8 * q)) & 255); }
			int o[4] = { int(s[0] + .5f), 0, 0, 0 }; for (int q = 1; q < 4; ++q) o[q] = s[0] > .5f ? int(s[q] / s[0] + .5f) : 0; for (int q = 0; q < 4; ++q) o[q] = min(max(o[q], 0), 255);
			((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x] = D3DCOLOR_ARGB(o[0], o[1], o[2], o[3]); }
		sys->UnlockRect(0);
		if (SUCCEEDED(pD3DDevice->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, NULL)) && FAILED(pD3DDevice->UpdateTexture(sys, t))) RELEASE(t)
	}
	RELEASE(sys) return sfLd.img[m.key] = t;
}
// world: 1 = lo pegado al mundo (quad = el del cuadro HD, con zoom), 0 = la caja 4:3 del marcador. view = parte visible de la ventana.
static void SfLuaDraw(const d3dvertex* quad, const RECT& view, int world, const d3dvertex* base)
{
	const SfLuaList* l = Sf2hdLuaList(); if (!l || nRotateGame) return;
	bool any = false; for (size_t i = 0; i < l->cmd.size() && !any; ++i) any = l->cmd[i].world == world; if (!any) return;
	if (!LdReady((base[1].x - base[0].x) / 384, (base[2].y - base[0].y) / 224)) return;
	sfLd.ox = quad[0].x + .5f; sfLd.oy = quad[0].y + .5f; sfLd.kx = (quad[1].x - quad[0].x) / 384; sfLd.ky = (quad[2].y - quad[0].y) / 224;
	sfLd.vx0 = float(view.left); sfLd.vy0 = float(view.top); sfLd.vx1 = float(view.right); sfLd.vy1 = float(view.bottom); sfLd.cur = NULL; sfLd.v.clear();
	sfLd.st->Capture();
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	pD3DDevice->SetScissorRect(&view); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	for (int i = 0; i < 2; ++i) { pD3DDevice->SetTextureStageState(0, i ? D3DTSS_ALPHAOP : D3DTSS_COLOROP, D3DTOP_MODULATE); pD3DDevice->SetTextureStageState(0, i ? D3DTSS_ALPHAARG1 : D3DTSS_COLORARG1, D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0, i ? D3DTSS_ALPHAARG2 : D3DTSS_COLORARG2, D3DTA_DIFFUSE); pD3DDevice->SetTextureStageState(1, i ? D3DTSS_ALPHAOP : D3DTSS_COLOROP, D3DTOP_DISABLE); }
	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE); pD3DDevice->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
	pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	const SfLuaCmd* c = &l->cmd[0]; const int n = (int)l->cmd.size();
	for (int i = 0; i < n; ++i) {
		if (c[i].world != world) continue;
		if (c[i].kind) { i += LkDraw(c + i, n - i, l->txt.empty() ? "" : &l->txt[0]) - 1; continue; }
		if (LdIsStrip(c[i])) { LdStrip s = LdFindStrips(c + i, n - i); if (s.n >= 5 && s.y1 - s.y0 >= 3 && LdIcon(c + i, s)) { i += s.n - 1; continue; } }
		switch (c[i].op) {
			case SLC_BOX: LdBox(c[i]); break;
			case SLC_LINE: LdLine(c[i]); break;
			case SLC_TEXT: LdText(c[i], &l->txt[c[i].at]); break;
			case SLC_IMAGE: if (IDirect3DTexture9* t = LdImage(l->img[c[i].at])) { LdUse(t); LdQuad(LdX(float(c[i].x0)), LdY(float(c[i].y0)), LdX(c[i].x1 + 1.0f), LdY(c[i].y1 + 1.0f), 0, 0, 1, 1, 0xffffffff); } break;
		}
	}
	LdFlush(); sfLd.st->Apply();
}
