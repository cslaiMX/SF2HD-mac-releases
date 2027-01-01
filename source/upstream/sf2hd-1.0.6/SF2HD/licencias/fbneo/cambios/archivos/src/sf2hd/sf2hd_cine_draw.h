// ---- SF2HD: ESCENAS A PANTALLA COMPLETA, dibujo (v27, solo presentacion). Se incluye una sola vez, desde vid_directx9.cpp, tras la pantalla
// de carga. Pantalla de VS «Miradas»: los ojos de cada uno en dos franjas y despues el choque. Arte en sf2hd/versus; si falta un archivo no se
// dibuja nada y queda la pantalla de siempre. Se trabaja en unidades de 1080 de alto y 1920 (16:9) o 1440 (4:3) de ancho.
#include "sf2hd_cine.h"
#include "sf2hd_cine_datos.h"
#include <process.h>
enum { CI_CHOQUE, CI_RAYOS, CI_TEXTOS, CI_VS, CI_BUSTO1, CI_BUSTO2, CI_OJOS1, CI_OJOS2, CI_CANAL, CI_N };		// CI_CANAL: aviso del canal de YouTube y firma, en el idioma elegido
struct SfCineSlot { int key; char file[64], mask[64]; volatile LONG state; unsigned char *px, *rim; int w, h; IDirect3DTexture9 *tex, *texRim; };	// state: 0 vacio, 1 pedido, 2 leido, 3 en la tarjeta, 4 falta
static struct { SfCineSlot s[CI_N]; HANDLE th; IDirect3DTexture9 *dot, *vig; IDirect3DStateBlock9* st; int wait, last; bool idle; float bx, by, k, W; } sfCi = {};
static unsigned __stdcall SfCineThread(void*)
{
	for (int i = 0; i < CI_N; ++i) { SfCineSlot& s = sfCi.s[i]; if (s.state != 1) continue;
		int w = 0, h = 0, c = 0; unsigned char* p = stbi_load(s.file, &w, &h, &c, 4); bool ok = p != NULL;
		if (ok && s.mask[0]) { int mw = 0, mh = 0; unsigned char* m = stbi_load(s.mask, &mw, &mh, &c, 3); ok = m && mw == w && mh == h;
			if (ok) { for (int k = 0; k < w * h; ++k) p[k * 4 + 3] = m[k * 3];
				if (i == CI_BUSTO1 || i == CI_BUSTO2) { int rw = w / 2, rh = h / 2; s.rim = (unsigned char*)malloc(size_t(rw) * rh); if (s.rim) for (int y = 0; y < rh; ++y) for (int x = 0; x < rw; ++x) s.rim[y * rw + x] = m[(y * 2 * w + x * 2) * 3 + 1]; } }
			if (m) stbi_image_free(m); }
		if (!ok) { if (p) stbi_image_free(p); InterlockedExchange(&s.state, 4); continue; }
		s.px = p; s.w = w; s.h = h; InterlockedExchange(&s.state, 2); }
	return 0;
}
static bool SfCineBusy() { if (!sfCi.th) return false; if (WaitForSingleObject(sfCi.th, 0) == WAIT_TIMEOUT) return true; CloseHandle(sfCi.th); sfCi.th = NULL; return false; }
static void SfCineDrop(SfCineSlot& s) { RELEASE(s.tex) RELEASE(s.texRim) if (s.px) stbi_image_free(s.px); if (s.rim) free(s.rim); s.px = s.rim = NULL; s.state = 0; s.key = 0; }
static void SfCineClear() { if (sfCi.th) { WaitForSingleObject(sfCi.th, INFINITE); CloseHandle(sfCi.th); sfCi.th = NULL; } for (int i = 0; i < CI_N; ++i) SfCineDrop(sfCi.s[i]); sfCi.idle = true; }
static void SfCineRelease() { SfCineClear(); RELEASE(sfCi.dot) RELEASE(sfCi.vig) RELEASE(sfCi.st) }
static IDirect3DTexture9* SfCineTexture(int w, int h, const unsigned char* rgba, const unsigned char* a8)		// RGBA, o blanco con ese alfa
{
	IDirect3DTexture9 *sys = NULL, *t = NULL; D3DLOCKED_RECT lr;
	if (FAILED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL))) return NULL;
	if (SUCCEEDED(sys->LockRect(0, &lr, NULL, 0))) { for (int y = 0; y < h; ++y) { DWORD* d = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
			if (rgba) { const unsigned char* p = rgba + size_t(y) * w * 4; for (int x = 0; x < w; ++x, p += 4) d[x] = D3DCOLOR_ARGB(p[3], p[0], p[1], p[2]); }
			else { const unsigned char* p = a8 + size_t(y) * w; for (int x = 0; x < w; ++x) d[x] = (DWORD(p[x]) << 24) | 0xffffff; } }
		sys->UnlockRect(0);
		if (SUCCEEDED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, NULL)) && FAILED(pD3DDevice->UpdateTexture(sys, t))) RELEASE(t) }
	sys->Release(); return t;
}
// Pide lo que haga falta para esos dos personajes (-1 = todavia no). Un hilo lee del disco; aqui solo se sube a la tarjeta, una imagen por cuadro
// mientras no urge. Devuelve 1 = listo, 0 = aun no, -1 = falta algun archivo.
static int SfCineLoad(const int* ch, const int* alt, bool now)
{
	bool busy = SfCineBusy(), ask = false, all = true;
	if (!busy) for (int i = 0; i < CI_N; ++i) { SfCineSlot& s = sfCi.s[i]; int p = i & 1, key = i < CI_BUSTO1 || i == CI_CANAL ? 1 : (ch[p] < 0 ? 0 : 100 + ch[p] * 2 + (alt[p] ? 1 : 0));
		if (!key || s.key == key) { ask |= s.state == 1; continue; }
		SfCineDrop(s); s.key = key; s.mask[0] = 0; static const char* f[4] = { "choque.jpg", "rayos.jpg", "textos.png", "vs.png" };
		if (i < CI_BUSTO1) sprintf(s.file, "sf2hd/versus/%s", f[i]);
		else if (i == CI_CANAL) { static const char* len[SF_LENGUAS] = { "es", "en", "pt", "fr", "it", "de", "ja", "zh-tw", "ko" }; sprintf(s.file, "sf2hd/versus/canal-%s.png", len[SfIdioma()]); }
		else { const char* n = i < CI_OJOS1 ? "busto" : "ojos"; sprintf(s.file, "sf2hd/versus/%s-%02d-%c.jpg", n, ch[p], alt[p] ? 'a' : 'n'); sprintf(s.mask, "sf2hd/versus/%s-%02d-m.png", n, ch[p]); }
		s.state = 1; ask = true; sfCi.idle = false; }
	if (ask && !busy) sfCi.th = (HANDLE)_beginthreadex(NULL, 0, SfCineThread, NULL, 0, NULL);
	for (int i = 0; i < CI_N; ++i) { SfCineSlot& s = sfCi.s[i]; if (s.state == 4) return -1;
		if (s.state == 2) { s.tex = SfCineTexture(s.w, s.h, s.px, NULL); if (s.rim) s.texRim = SfCineTexture(s.w / 2, s.h / 2, NULL, s.rim); stbi_image_free(s.px); s.px = NULL; if (s.rim) free(s.rim); s.rim = NULL; s.state = s.tex ? 3 : 4; if (!now) return 0; }
		int p = i & 1; if (s.state != 3 || (i >= CI_BUSTO1 && i != CI_CANAL && s.key != 100 + ch[p] * 2 + (alt[p] ? 1 : 0))) all = false; }
	return all ? 1 : 0;
}
static D3DCOLOR CiCol(float a, float r, float g, float b) { int v[4] = { int(a * 255 + .5f), int(r * 255 + .5f), int(g * 255 + .5f), int(b * 255 + .5f) }; for (int i = 0; i < 4; ++i) v[i] = v[i] < 0 ? 0 : v[i] > 255 ? 255 : v[i]; return D3DCOLOR_ARGB(v[0], v[1], v[2], v[3]); }
static float CiSm(float t, float a, float b) { float q = (t - a) / (b - a); q = q < 0 ? 0 : q > 1 ? 1 : q; return q * q * (3 - 2 * q); }
static float CiOut(float t, float a, float b) { float q = (t - a) / (b - a); q = q < 0 ? 0 : q > 1 ? 1 : q; q = 1 - q; return 1 - q * q * q; }
static float CiRnd(unsigned n) { n = (n ^ 61) ^ (n >> 16); n *= 9; n ^= n >> 4; n *= 0x27d4eb2d; n ^= n >> 15; return float(n & 0xffffff) / 16777216.0f; }
static float CiMod(float a, float m) { a = fmodf(a, m); return a < 0 ? a + m : a; }
static void CiBlend(bool add) { pD3DDevice->SetRenderState(D3DRS_DESTBLEND, add ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA); }
static void CiTex(IDirect3DTexture9* tex)
{
	pD3DDevice->SetTexture(0, tex); DWORD op = tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2;
	pD3DDevice->SetTextureStageState(0, D3DTSS_COLOROP, op); pD3DDevice->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, op); pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
}
static SfLoadV CiV(float x, float y, D3DCOLOR c, float u, float v) { SfLoadV q = { sfCi.bx + x * sfCi.k - 0.5f, sfCi.by + y * sfCi.k - 0.5f, 0, 1, c, u, v }; return q; }
static void CiRect(IDirect3DTexture9* tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, D3DCOLOR top, D3DCOLOR bot)
{
	SfLoadV q[4] = { CiV(x0, y0, top, u0, v0), CiV(x1, y0, top, u1, v0), CiV(x0, y1, bot, u0, v1), CiV(x1, y1, bot, u1, v1) }; CiTex(tex); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV));
}
// dibujo w x h con su punto (ax, ay) en (x, y), a escala e; flip = reflejado
static void CiSprite(IDirect3DTexture9* tex, float w, float h, float ax, float ay, float x, float y, float e, bool flip, D3DCOLOR c) { if (flip) ax = w - ax; CiRect(tex, x - ax * e, y - ay * e, x + (w - ax) * e, y + (h - ay) * e, flip ? 1.0f : 0.0f, 0, flip ? 0.0f : 1.0f, 1, c, c); }
static void CiGlow(float x, float y, float rx, float ry, D3DCOLOR c) { CiRect(sfCi.dot, x - rx * 2.6f, y - ry * 2.6f, x + rx * 2.6f, y + ry * 2.6f, 0, 0, 1, 1, c, c); }
static void CiShade(float a, float r, float g, float b) { if (a <= 0.002f) return; D3DCOLOR c = CiCol(a, r, g, b); CiRect(NULL, 0, 0, sfCi.W, 1080, 0, 0, 0, 0, c, c); }
// fondo que llena la vista: escala z, punto (cx, cy) de la imagen en el centro. Franja inclinada si hh > 0 (centro yb, media altura hh, pendiente inc)
static void CiCover(const SfCineSlot& s, float z, float cx, float cy, float dx, float dy, D3DCOLOR c, float yb, float hh, float inc)
{
	const float W = sfCi.W, H = 1080, e = max(W / s.w, H / s.h) * z; SfLoadV q[4];
	for (int i = 0; i < 4; ++i) { float x = (i & 1) ? W : 0, y = hh > 0 ? yb + (x - W / 2) * inc + (i & 2 ? hh : -hh) : (i & 2 ? H : 0); q[i] = CiV(x, y, c, cx + (x - W / 2 - dx) / (e * s.w), cy + (y - H / 2 - dy) / (e * s.h)); }
	CiTex(s.tex); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_MIRROR);
	pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV)); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}
static void CiTexto(int i, float x, float y, bool right, float a)		// texto de la hoja, apoyado en su esquina inferior
{
	const float* r = kCineTexto[i]; D3DCOLOR c = CiCol(a, 1, 1, 1); if (right) x -= r[2];
	CiRect(sfCi.s[CI_TEXTOS].tex, x, y - r[3], x + r[2], y, r[0] / kCineTextoW, r[1] / kCineTextoH, (r[0] + r[2]) / kCineTextoW, (r[1] + r[3]) / kCineTextoH, c, c);
}
static void CiBrasas(float t, float f)
{
	static SfLoadV v[170 * 12]; int n = 0; const float W = sfCi.W, H = 1080;
	for (int i = 0; i < 170; ++i) { float q[6]; for (int k = 0; k < 6; ++k) q[k] = CiRnd(i * 6 + k + 1); const float z = .5f + q[2] * 1.6f, d = q[0] > .5f ? 1.0f : -1.0f;
		const float x = CiMod(q[0] * W * 1.2f - W * .1f + sinf(t * .03f * (1 + q[3]) + q[4] * 6) * 30 * z + t * 1.6f * z * d, W * 1.1f), y = CiMod(q[1] * H * 1.2f - t * (1.4f + 3 * q[3]) * z, H * 1.1f);
		const bool blue = x < W * .5f + (H * .5f - y) * .45f; const float b = (.6f + .4f * sinf(t * .4f + q[4] * 9)) * f, s = max(1.0f, float(int(1.2f * z + q[5] * 2)));
		const float ex = -d * 4 * z, ey = 7 * z, len = sqrtf(ex * ex + ey * ey), ux = ex / len, uy = ey / len, mx = x + ex / 2, my = y + ey / 2;
		for (int k = 0; k < 2; ++k) { const float L = k ? len * .5f + 11 : len * .5f + 2, R = k ? 11.0f : s * 1.3f; const D3DCOLOR c = CiCol(k ? b * .30f : b, blue ? .35f : 1, blue ? .72f : .5f, blue ? 1 : .14f);
			SfLoadV p[4]; for (int j = 0; j < 4; ++j) { float a = j & 1 ? 1.0f : -1.0f, g = j & 2 ? 1.0f : -1.0f; p[j] = CiV(mx + ux * L * a - uy * R * g, my + uy * L * a + ux * R * g, c, a * .5f + .5f, g * .5f + .5f); }
			v[n++] = p[0]; v[n++] = p[1]; v[n++] = p[2]; v[n++] = p[2]; v[n++] = p[1]; v[n++] = p[3]; } }
	CiBlend(true); CiTex(sfCi.dot); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, v, sizeof(SfLoadV)); CiBlend(false);
}
// v27: en 16:9 el emblema cae a la altura de las caras; Blanka, Dhalsim y Sagat salen mas adelantados y se retiran hacia su lado para que no se las tape (en 4:3 el emblema va arriba y no hace falta)
static const float kCineAparta[12] = { 0, 0, 125, 0, 0, 0, 0, 105, 0, 30, 0, 0 };
static void SfCineVersus(const Sf2hdCine* g, float t)
{
	const float W = sfCi.W, H = 1080, imp = 96; const float T = g->out > 10 ? 188.0f + g->out : min(t, 197.0f);
	const float pic = min(t, 200.0f), k = t >= imp ? max(0.0f, 1 - (t - imp) / 16) : 0, jx = (CiRnd(unsigned(t) * 2 + 5000) - .5f) * 46 * k * k, jy = (CiRnd(unsigned(t) * 2 + 5001) - .5f) * 46 * k * k;
	const float fin = CiSm(T, 198, 216), emp = 1 + .05f * CiSm(t, imp, 200) + .9f * fin * fin, c = CiOut(t, 74, 86), av = 16 * CiSm(t, 16, 200); SfCineSlot* s = sfCi.s;
	const D3DCOLOR white = D3DCOLOR_ARGB(255, 255, 255, 255);
	{ float l = .93f * (1 + .10f * sinf(t * .9f) * sinf(t * .37f)); CiCover(s[CI_CHOQUE], 1.06f + .10f * pic / 224 + .7f * fin * fin, .5f, .5f, jx * .5f, jy * .5f, CiCol(1, l, l, l), 0, 0, 0); }
	if (c >= 1) { int q = int(CiRnd(unsigned(t) / 3 + 900) * 8) & 7; float u = (q & 3) * .25f, v = (q >> 2) * .5f; D3DCOLOR a = CiCol(int(t) % 7 < 3 ? .55f : .22f, 1, 1, 1); CiBlend(true); CiRect(s[CI_RAYOS].tex, W / 2 - 480, 0, W / 2 + 480, H, u + .001f, v + .002f, u + .249f, v + .498f, a, a); CiBlend(false); }
	if (c > 0) for (int p = 0; p < 2; ++p) {		// los dos bustos: sombra, estela de entrada, dibujo y filo de luz del lado del choque
		const SfCineSlot& b = s[CI_BUSTO1 + p]; const float* m = kCineBusto[g->ch[p]]; const float d = p ? -1.0f : 1.0f, x = (p ? W + 20 : -20) + d * (av - (W > 1500 ? kCineAparta[g->ch[p]] : 0) - (1 - c) * W * .62f) + jx, y = H + 14 + jy, e = min(1.0f, W / 1720) * emp;
		CiSprite(b.tex, m[0], m[1], m[2], m[3], x + d * 26, y + 10, e * 1.02f, p != 0, CiCol(.45f, 0, 0, 0));
		if (c < 1) for (int i = 5; i > 0; --i) CiSprite(b.tex, m[0], m[1], m[2], m[3], x - d * (1 - c) * 60 * i, y, e, p != 0, CiCol(.22f, 1, 1, 1));
		CiSprite(b.tex, m[0], m[1], m[2], m[3], x, y, e, p != 0, c < 1 ? CiCol(.8f, 1, 1, 1) : white);
		if (b.texRim) { CiBlend(true); CiSprite(b.texRim, m[0], m[1], m[2], m[3], x, y, e, p != 0, p ? CiCol(.85f, 1, .50f, .14f) : CiCol(.85f, .35f, .72f, 1)); CiBlend(false); } }
	CiRect(NULL, 0, H * .7f, W, H, 0, 0, 0, 0, 0, CiCol(.61f * c, 0, 0, 0));
	if (t >= imp - 9) {		// el emblema cae
		const float vy = H * (W > 1500 ? .56f : .25f), z = (1 + 2.6f * (1 - CiOut(t, imp - 9, imp))) * (1 + .015f * sinf(t * .12f)) * (W > 1500 ? .62f : .50f) * (1 + .8f * fin * fin);
		CiBlend(true); CiGlow(W / 2, vy, W * .21f, H * .24f, CiCol(1, .30f * (1 + k), .22f * (1 + k), .20f * (1 + k))); CiBlend(false);
		CiSprite(s[CI_VS].tex, kCineVs[0], kCineVs[1], kCineVs[0] / 2, kCineVs[1] / 2, W / 2 + jx * 1.4f, vy + jy * 1.4f, z, false, CiCol(min(1.0f, (t - imp + 10) / 5), 1, 1, 1)); }
	const float a = CiOut(t, imp + 4, imp + 18);
	if (a > 0) for (int p = 0; p < 2; ++p) { const float d = p ? -1.0f : 1.0f, x = p ? W - W * .035f - 16 : W * .035f + 16; CiTexto(g->ch[p], x - d * (1 - a) * 500 + jx, H * .965f - 16 + jy, p != 0, a); CiTexto(12 + g->ch[p], x + d * 16 - d * (1 - a) * 640 + jx, H * .965f - 162 + jy, p != 0, a); }
	if (t < 84) {		// miradas: dos franjas inclinadas con los ojos
		const float sal = CiSm(t, 70, 80); CiShade(1 - (1 - (1 - sal) * .93f) * (t < 70 ? .6f : 1.0f), 0, 0, 0);
		for (int p = 0; p < 2; ++p) { const float al = p ? CiOut(t, 22, 36) : CiOut(t, 4, 18), hh = H * .16f * al * (1 - sal), yb = H * (p ? .73f : .27f), inc = -.055f, d = p ? -1.0f : 1.0f; if (hh < 3) continue;
			CiCover(s[CI_CHOQUE], 1.5f, p ? .8f : .25f, .5f, 0, 0, CiCol(1, .55f, .55f, .55f), yb, hh, inc);
			const float x0 = W * (p ? .53f : .47f) + d * (t * 1.1f - 40) - d * (1 - al) * 700; SfLoadV q[4];
			for (int i = 0; i < 4; ++i) { float x = (i & 1) ? W : 0, y = yb + (x - W / 2) * inc + (i & 2 ? hh : -hh); q[i] = CiV(x, y, white, (kCineOjos[2] + (x - x0) * d) / kCineOjos[0], (kCineOjos[3] + y - yb) / kCineOjos[1]); }
			CiTex(s[CI_OJOS1 + p].tex); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV));
			const D3DCOLOR l = p ? CiCol(1, 1, .50f, .14f) : CiCol(1, .35f, .72f, 1); CiTex(NULL);
			for (int e = -1; e <= 1; e += 2) { for (int i = 0; i < 4; ++i) { float x = (i & 1) ? W : 0; q[i] = CiV(x, yb + (x - W / 2) * inc + e * hh + (i & 2 ? 7 : -7), l, 0, 0); } pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV)); } } }
	CiBrasas(t, c >= 1 ? .9f : .25f);
	CiRect(sfCi.vig, 0, 0, W, H, 0, 0, 1, 1, D3DCOLOR_ARGB(255, 0, 0, 0), D3DCOLOR_ARGB(255, 0, 0, 0));
	{ const float q = CiSm(t, 6, 18) * (1 - fin), d = (1 - CiOut(t, 6, 24)) * 60; const D3DCOLOR l = CiCol(q, 1, 1, 1);		// pedido de user (28-dic-2026): su canal arriba a la derecha y «por user C.» arriba a la izquierda; caben en los 108 de alto que dejan libres las franjas
		CiRect(s[CI_CANAL].tex, W * 0.5f - 680, 8 - d, W * 0.5f + 680, 72 - d, 0, 0, 1, 1, l, l); }
	float fl = t >= imp ? max(0.0f, 1 - (t - imp) / 9) : 0; if (t >= 84 && t < 90) fl = max(fl, .6f * (1 - (t - 84) / 6));
	const float w = fl * fl + CiSm(T, 206, 214) * (1 - CiSm(T, 214, 223)); CiBlend(true); CiShade(w, 1, .97f, .92f); CiBlend(false);
	CiShade(t < 2 ? 1.0f : CiSm(T, 214, 223), 0, 0, 0);
}
// Deja listo el lienzo de 1080 de alto (vista 16:9 o 4:3), con los estados del dispositivo guardados en sfCi.st (Apply al terminar).
static bool SfCineBegin(bool wide)
{
	RECT box; GetClientRect(hVidWnd, &box); const float bw = float(box.right - box.left), bh = float(box.bottom - box.top); if (bw <= 0 || bh <= 0) return false;
	const float asp = wide ? 16.0f / 9.0f : 4.0f / 3.0f; float vw = bw, vh = vw / asp; if (vh > bh) { vh = bh; vw = vh * asp; }
	if (!sfCi.dot || !sfCi.vig) {		// punto de luz y vineta, por formula
		static unsigned char q[64 * 64]; for (int k = 0; k < 2; ++k) { for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) { float u = (x - 31.5f) / 31.5f, v = (y - 31.5f) / 31.5f, r = k ? powf(min(1.0f, u * u * .65f + v * v * .482f), 1.5f) * .45f : (u * u + v * v >= 1 ? 0 : max(0.0f, expf(-(u * u + v * v) * 6.76f) - .0012f)); q[y * 64 + x] = (unsigned char)(r * 255 + .5f); }
			IDirect3DTexture9*& t = k ? sfCi.vig : sfCi.dot; if (!t) t = SfCineTexture(64, 64, NULL, q); } }
	if (!sfCi.st && FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfCi.st))) { sfCi.st = NULL; return false; }
	sfCi.st->Capture(); sfCi.bx = (bw - vw) / 2; sfCi.by = (bh - vh) / 2; sfCi.k = vh / 1080; sfCi.W = vw / sfCi.k;
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	RECT clip = { LONG(sfCi.bx + .5f), LONG(sfCi.by + .5f), LONG(sfCi.bx + vw + .5f), LONG(sfCi.by + vh + .5f) }; pD3DDevice->SetScissorRect(&clip); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); CiBlend(false);
	pD3DDevice->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); pD3DDevice->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE); pD3DDevice->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
	pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	return true;
}
#include "sf2hd_training_draw.h"		// tarjeta del modo entrenamiento
static void SfCineDraw()
{
	if (SfTrainingDraw()) return;
	const Sf2hdCine* g = Sf2hdCineGet(); 
	if (!g || (!g->scene && g->warm[0] < 0 && g->warm[1] < 0)) { if (!sfCi.idle && !SfCineBusy()) SfCineClear(); sfCi.wait = 0; return; }
	if (!g->scene) { SfCineLoad(g->warm, g->alt, false); sfCi.wait = 0; return; }
	const int ready = SfCineLoad(g->ch, g->alt, true); if (ready < 0) return;		// sin arte: queda la pantalla de siempre
	if (g->t < sfCi.last) sfCi.wait = 0; sfCi.last = g->t; if (!ready) sfCi.wait = g->t;
	if (!SfCineBegin(g->wide != 0)) return;
	if (ready) SfCineVersus(g, float(g->t - sfCi.wait)); else CiShade(1, 0, 0, 0);
	sfCi.st->Apply();
}
