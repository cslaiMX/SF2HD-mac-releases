// ---- SF2HD: VERSUS LOCAL, dibujo (solo presentacion). Se incluye una sola vez, desde vid_directx9.cpp, tras la pantalla de carga (usa
// SfLoadQuad y SfLoadImage). Va sobre la ventana, a su resolucion, con la tipografia del lanzador. Sin modo versus no hace nada.
#include "sf2hd_versus_ui.h"
struct SfVsUi { IDirect3DTexture9* mini[12]; int w[12], h[12]; bool tried[12]; ID3DXFont *title, *big, *name, *hint; int fontH; IDirect3DStateBlock9* st; };
static SfVsUi sfVs = {};
static float sfSelVista[3] = {};		// v30: la seleccion con bustos se ve en este cuadro, y el borde de arriba y el alto de su imagen (lo pone sf2hd_globo_draw.h)
static void SfVsDropMinis() { for (int i = 0; i < 12; ++i) { RELEASE(sfVs.mini[i]) sfVs.tried[i] = false; } }
static void SfVsRelease() { SfVsDropMinis(); RELEASE(sfVs.title) RELEASE(sfVs.big) RELEASE(sfVs.name) RELEASE(sfVs.hint) RELEASE(sfVs.st) sfVs.fontH = 0; }
static D3DCOLOR SfVsCol(float a, int r, int g, int b) { return D3DCOLOR_ARGB(int(a < 0 ? 0 : a > 1 ? 255 : a * 255), r, g, b); }
#define VS_AMBAR(a) SfVsCol(a, 255, 190, 72)
#define VS_HUESO(a) SfVsCol(a, 236, 231, 220)
#define VS_TINTA(a) SfVsCol(a, 6, 8, 14)
static void SfVsBox(float x0, float y0, float x1, float y1, D3DCOLOR top, D3DCOLOR bot) { SfLoadQuad(NULL, x0, y0, x1, y1, 0, 0, 0, 0, top, top, bot, bot); }
static void SfVsFrame(float x0, float y0, float x1, float y1, float b, D3DCOLOR c) { SfVsBox(x0 - b, y0 - b, x1 + b, y0, c, c); SfVsBox(x0 - b, y1, x1 + b, y1 + b, c, c); SfVsBox(x0 - b, y0, x0, y1, c, c); SfVsBox(x1, y0, x1 + b, y1, c, c); }
static void SfVsText(ID3DXFont* f, const wchar_t* t, float x0, float y0, float x1, float y1, DWORD flags, D3DCOLOR c) { if (!f) return; RECT r = { LONG(x0), LONG(y0), LONG(x1), LONG(y1) }; f->DrawTextW(NULL, t, -1, &r, flags | DT_SINGLELINE | DT_NOCLIP, c); }
static float SfVsWidth(ID3DXFont* f, const wchar_t* t) { if (!f) return 0; RECT r = { 0, 0, 0, 0 }; f->DrawTextW(NULL, t, -1, &r, DT_SINGLELINE | DT_CALCRECT, 0); return float(r.right); }
static void SfVsCover(int i, float x0, float y0, float x1, float y1, D3DCOLOR c)		// miniatura recortada para llenar el hueco
{
	float s = max((x1 - x0) / sfVs.w[i], (y1 - y0) / sfVs.h[i]), u = (x1 - x0) / (s * sfVs.w[i]) / 2, v = (y1 - y0) / (s * sfVs.h[i]) / 2;
	SfLoadQuad(sfVs.mini[i], x0, y0, x1, y1, 0.5f - u, 0.5f - v, 0.5f + u, 0.5f + v, c, c, c, c);
}
// «J1  3 – 2  J2»; el numero del ultimo ganador en ambar. Devuelve el ancho.
static float SfVsScore(ID3DXFont* f, const Sf2hdVersusUi* ui, float x, float y0, float y1, float a, bool draw)
{
	wchar_t n[2][8]; _snwprintf(n[0], 7, L"%d", ui->win[0]); _snwprintf(n[1], 7, L"%d", ui->win[1]); n[0][7] = n[1][7] = 0;
	const wchar_t* part[5] = { SfT(SFT_VS_J1), n[0], L"\x2013", n[1], SfT(SFT_VS_J2) }; float gap = (y1 - y0) * 0.20f, at = x;
	for (int i = 0; i < 5; ++i) {
		bool num = i == 1 || i == 3; int side = i == 1 ? 1 : 2; float w = SfVsWidth(f, part[i]);
		if (draw) SfVsText(f, part[i], at, y0, at + w, y1, DT_LEFT | DT_VCENTER, num ? (ui->last == side ? VS_AMBAR(a) : VS_HUESO(a)) : VS_HUESO(a * 0.62f));
		at += w + (i == 0 || i == 3 ? gap * 1.7f : gap);
	}
	return at - gap - x;
}
static void SfVsButton(ID3DXFont* f, const wchar_t* t, float x0, float y0, float x1, float y1, float u, bool on, float a)
{
	SfVsBox(x0, y0, x1, y1, on ? VS_AMBAR(a) : SfVsCol(a * 0.78f, 24, 29, 42), on ? SfVsCol(a, 236, 156, 44) : SfVsCol(a * 0.78f, 16, 20, 31));
	SfVsText(f, t, x0, y0, x1, y1, DT_CENTER | DT_VCENTER, on ? SfVsCol(a, 20, 14, 6) : VS_HUESO(a * 0.9f));
}
static void SfVsDraw()
{
	const Sf2hdVersusUi* ui = Sf2hdVersusGetUi(); if (!ui) return;
	if (!ui->stageOpen && !ui->warm) { if (sfVs.tried[0]) SfVsDropMinis(); if (!ui->scoreOn) return; }
	RECT box; GetClientRect(hVidWnd, &box); int W = box.right - box.left, H = box.bottom - box.top; if (W <= 0 || H <= 0) return;
	for (int i = 0; i < 12; ++i) if (!sfVs.tried[i]) {		// una por cuadro mientras se elige personaje: sin tirones
		char p[96]; _snprintf(p, 95, "sf2hd/lanzador/escenarios/mini-%02d.jpg", i); p[95] = 0; sfVs.tried[i] = true; sfVs.mini[i] = SfLoadImage(p, &sfVs.w[i], &sfVs.h[i]); if (!ui->stageOpen) break; }
	if (!ui->stageOpen && !ui->scoreOn) return;
	if (sfVs.fontH != H) {
		RELEASE(sfVs.title) RELEASE(sfVs.big) RELEASE(sfVs.name) RELEASE(sfVs.hint)
		if (!sfLoad.fontsAdded) { sfLoad.fontsAdded = true; AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-SemiBold.ttf", FR_PRIVATE, 0); AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-ExtraBoldItalic.ttf", FR_PRIVATE, 0); }
		struct { ID3DXFont** f; int px; bool heavy; } k[4] = { { &sfVs.title, 92, true }, { &sfVs.big, 64, true }, { &sfVs.name, 38, false }, { &sfVs.hint, 34, false } };
		for (int i = 0; i < 4; ++i) { int px = MulDiv(k[i].px, H, 1080); if (px < 13) px = 13;
			D3DXCreateFontW(pD3DDevice, px, 0, k[i].heavy ? FW_EXTRABOLD : FW_SEMIBOLD, 1, k[i].heavy, DEFAULT_CHARSET, OUT_TT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(k[i].heavy ? L"Barlow Condensed ExtraBold" : L"Barlow Condensed SemiBold"), k[i].f); }
		sfVs.fontH = H;
	}
	if (!sfVs.st && FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfVs.st))) { sfVs.st = NULL; return; }
	sfVs.st->Capture();
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	pD3DDevice->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); pD3DDevice->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
	pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	const float u = H / 1080.0f, vw = min(float(W), H * 16.0f / 9.0f), cx = W * 0.5f; const unsigned now = GetTickCount();
	if (!ui->stageOpen) {		// seleccion de personaje: solo el contador, en la franja libre bajo los retratos pequenos (v30: con la cuadricula grande, bajo el titulo)
		const float gh = min(float(H), W * 0.75f), h = gh * 0.052f, y1 = sfSelVista[0] ? sfSelVista[1] + sfSelVista[2] * 0.092f + h : (H + gh) * 0.5f - gh * 0.008f, y = y1 - h, w = SfVsScore(sfVs.name, ui, 0, y, y1, 1, false), x = cx - w / 2;
		SfVsBox(x - h * 0.45f, y, x + w + h * 0.45f, y1, VS_TINTA(0.72f), VS_TINTA(0.72f));
		SfVsScore(sfVs.name, ui, x, y, y1, 1, true);
		sfVs.st->Apply(); return;
	}
	static const wchar_t* names[12] = { L"RYU", L"E. HONDA", L"BLANKA", L"GUILE", L"KEN", L"CHUN-LI", L"ZANGIEF", L"DHALSIM", L"M. BISON", L"SAGAT", L"BALROG", L"VEGA" };
	float a = min(1.0f, (now - ui->tOpen) / 160.0f), pop = min(1.0f, (now - ui->tFocus) / 110.0f); a *= a * (3 - 2 * a);
	static int bg = 0; if (ui->focus < 12) bg = ui->focus;
	SfVsBox(0, 0, float(W), float(H), VS_TINTA(a), VS_TINTA(a));
	if (sfVs.mini[bg]) SfVsCover(bg, 0, 0, float(W), float(H), SfVsCol(a * 0.34f, 255, 255, 255));
	SfVsBox(0, H * 0.55f, float(W), float(H), VS_TINTA(0), VS_TINTA(a * 0.85f));
	const float m = vw * 0.04f, x0 = cx - vw / 2 + m, x1 = cx + vw / 2 - m, gap = 16 * u;
	SfVsText(sfVs.title, SfT(SFT_VS_ELIGE), x0, 44 * u, x1, 136 * u, DT_LEFT | DT_VCENTER, VS_HUESO(a));
	{ float w = SfVsScore(sfVs.big, ui, 0, 0, 92 * u, a, false); SfVsScore(sfVs.big, ui, x1 - w, 44 * u, 136 * u, a, true); }
	const float tw = (x1 - x0 - 3 * gap) / 4, th = min(tw * 0.66f, 206 * u), y0 = 166 * u + (206 * u - th) * 1.2f;
	for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < 12; ++i) {		// el enfocado, al final y por encima
		bool on = i == ui->focus; if (on != (pass == 1)) continue;
		float x = x0 + (i % 4) * (tw + gap), y = y0 + (i / 4) * (th + gap), g = on ? 7 * u * pop : 0;
		if (sfVs.mini[i]) SfVsCover(i, x - g, y - g, x + tw + g, y + th + g, on ? SfVsCol(a, 255, 255, 255) : SfVsCol(a, 186, 187, 193));
		else SfVsBox(x - g, y - g, x + tw + g, y + th + g, SfVsCol(a, 30, 36, 50), SfVsCol(a, 18, 22, 33));
		SfVsBox(x - g, y + th * 0.52f, x + tw + g, y + th + g, VS_TINTA(0), VS_TINTA(a * 0.92f));
		SfVsText(sfVs.name, names[i], x + 14 * u, y + th - 48 * u, x + tw, y + th - 4 * u, DT_LEFT | DT_VCENTER, on ? VS_AMBAR(a) : VS_HUESO(a));
		if (on) SfVsFrame(x - g, y - g, x + tw + g, y + th + g, 4 * u, VS_AMBAR(a));
	}
	const wchar_t* opt[3] = { SfT(SFT_VS_ALEATORIO), SfT(SFT_VS_REINICIAR), SfT(SFT_VS_VOLVER) };
	const float bw = (x1 - x0 - 2 * gap) / 3, by = y0 + 3 * th + 2 * gap + 34 * u;
	for (int i = 0; i < 3; ++i) SfVsButton(sfVs.name, opt[i], x0 + i * (bw + gap), by, x0 + i * (bw + gap) + bw, by + 72 * u, u, ui->focus == 12 + i, a);
	SfVsText(sfVs.hint, SfT(SFT_VS_AYUDA), x0, by + 92 * u, x1, by + 140 * u, DT_CENTER | DT_VCENTER, VS_HUESO(a * 0.72f));
	if (ui->dialog) {
		SfVsBox(0, 0, float(W), float(H), VS_TINTA(0.72f), VS_TINTA(0.72f));
		float pw = min(vw * 0.9f, 940 * u), ph = 330 * u, px = cx - pw / 2, py = (H - ph) / 2;
		SfVsBox(px, py, px + pw, py + ph, SfVsCol(1, 24, 29, 42), SfVsCol(1, 14, 17, 27)); SfVsBox(px, py, px + pw, py + 5 * u, VS_AMBAR(1), VS_AMBAR(1));
		SfVsText(sfVs.big, SfT(ui->dialog == 1 ? SFT_VS_PREGUNTA_REINICIO : SFT_VS_PREGUNTA_SALIR), px, py + 34 * u, px + pw, py + 106 * u, DT_CENTER | DT_VCENTER, VS_HUESO(1));
		wchar_t t[96]; _snwprintf(t, 95, SfT(ui->dialog == 1 ? SFT_VS_AVISO_REINICIO : SFT_VS_AVISO_SALIR), ui->win[0], ui->win[1]); t[95] = 0;
		SfVsText(sfVs.name, t, px, py + 112 * u, px + pw, py + 162 * u, DT_CENTER | DT_VCENTER, VS_HUESO(0.75f));
		float w = (pw - 3 * 40 * u) / 2, y = py + 208 * u;
		SfVsButton(sfVs.name, SfT(SFT_VS_NO), px + 40 * u, y, px + 40 * u + w, y + 78 * u, u, !ui->yes, 1);
		SfVsButton(sfVs.name, SfT(SFT_VS_SI), px + 80 * u + w, y, px + 80 * u + 2 * w, y + 78 * u, u, ui->yes != 0, 1);
	}
	sfVs.st->Apply();
}
