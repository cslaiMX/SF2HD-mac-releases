// ---- SF2HD: MODO ENTRENAMIENTO, leyenda de como se sale (solo presentacion). Se incluye una sola vez, desde vid_directx9.cpp, tras
// sf2hd_versus_draw.h (usa sus ayudantes). Una linea abajo a la derecha de la imagen, en la franja que queda libre bajo los menus de Ulgrot.
// La logica (ESC y COIN mantenido) esta en sf2hd_training.h.
static struct { ID3DXFont *f, *g; int h, w; IDirect3DStateBlock9* st; } sfTl = {};
static void SfTrainingLegendRelease() { RELEASE(sfTl.f) RELEASE(sfTl.g) RELEASE(sfTl.st) sfTl.h = 0; }
unsigned Sf2hdVolverAviso();		// fuera del entrenamiento: primer ESC de los dos que salen al menu (sf2hd_volver.h)
static void SfTrainingLegend()
{
	const Sf2hdTrainingUi* ui = Sf2hdTrainingGetUi(); const unsigned esc = ui ? ui->esc : Sf2hdVolverAviso(); if (ui ? ui->card != 0 : !esc) return;
	IDirect3DSurface9* bb = NULL; D3DSURFACE_DESC d = {}; if (FAILED(pD3DDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;		// el tamano real de la imagen, no el de la ventana
	bb->GetDesc(&d); bb->Release(); const int W = d.Width, H = d.Height; if (W <= 0 || H <= 0) return;
	const float ratio = Sf2hdWideWanted() && !Sf2hdOriginalView() ? 16.0f / 9.0f : 4.0f / 3.0f, vw = min(float(W), H * ratio), vh = min(float(H), W / ratio), x1 = (W + vw) / 2, y1 = (H + vh) / 2, u = vh / 1080.0f;
	const float fs = ratio > 1.5f ? 42.0f : 32.0f;		// en 16:9 sobra sitio al lado de los menus de Ulgrot; en 4:3 cabe justa junto a su linea de ayuda
	if (sfTl.h != int(vh) || sfTl.w != int(vw)) {
		RELEASE(sfTl.f) RELEASE(sfTl.g)
		if (!sfLoad.fontsAdded) { sfLoad.fontsAdded = true; AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-SemiBold.ttf", FR_PRIVATE, 0); AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-ExtraBoldItalic.ttf", FR_PRIVATE, 0); }
		for (int i = 0; i < 2; ++i) { int px = int((i ? 56 : fs) * u); if (px < 12) px = 12;
			D3DXCreateFontW(pD3DDevice, px, 0, FW_SEMIBOLD, 1, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Barlow Condensed SemiBold"), i ? &sfTl.g : &sfTl.f); }
		sfTl.h = int(vh); sfTl.w = int(vw);
	}
	if (!sfTl.st && FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfTl.st))) { sfTl.st = NULL; return; }
	sfTl.st->Capture();
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	pD3DDevice->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); pD3DDevice->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	if (ui) {
	const wchar_t* t = SfT(ui->modo == 2 ? SFT_TR_SALIR_VER : SFT_TR_SALIR);
	const float w = SfVsWidth(sfTl.f, t), b1 = y1 - 4 * u, b0 = b1 - (fs + 6) * u, bx = x1 - 10 * u, ax = bx - w - 24 * u;
	SfVsBox(ax, b0, bx, b1, VS_TINTA(.74f), VS_TINTA(.74f));
	if (ui->hold) SfVsBox(ax, b0, ax + (bx - ax) * min(1.0f, ui->hold / 60.0f), b1, VS_AMBAR(.85f), SfVsCol(.85f, 236, 156, 44));		// COIN mantenido: se va llenando
	SfVsText(sfTl.f, t, ax, b0, bx, b1, DT_CENTER | DT_VCENTER, VS_HUESO(1));
	}
	if (esc && GetTickCount() - esc < 3000) {		// primer ESC: aviso grande
		const wchar_t* m = SfT(SFT_TR_OTRA); const float mw = SfVsWidth(sfTl.g, m) + 84 * u, cx = W * .5f, c0 = y1 - vh * .30f, c1 = c0 + 92 * u;
		SfVsBox(cx - mw / 2, c0, cx + mw / 2, c1, VS_TINTA(.90f), VS_TINTA(.90f)); SfVsFrame(cx - mw / 2, c0, cx + mw / 2, c1, 3 * u, VS_AMBAR(1));
		SfVsText(sfTl.g, m, cx - mw / 2, c0, cx + mw / 2, c1, DT_CENTER | DT_VCENTER, D3DCOLOR_ARGB(255, 255, 255, 255));
	}
	sfTl.st->Apply();
}
