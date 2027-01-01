// ---- SF2HD: tarjeta de presentacion del MODO ENTRENAMIENTO (solo presentacion). Se incluye una sola vez, desde
// sf2hd_cine_draw.h: comparte su arte (sf2hd/versus) y sus ayudantes. El guion de entrenamiento es de Ulgrot: la
// tarjeta dice «TRAINING MODE / by Ulgrot». Dura 3,8 s o hasta que se pulsa un boton (sf2hd_training.h).
static const float kTrTexto[3][5] = { { 0, 0, 881, 215, 195 }, { 0, 217, 521, 215, 195 }, { 0, 434, 409, 134, 96 } };      // x, y, ancho, alto y linea base de cada texto (entrenamiento.png)
static const int kTrPj = 6;		// luchador de la tarjeta: Zangief
static const float kTrTextoW = 1024, kTrTextoH = 652;
static struct { IDirect3DTexture9* tex; bool tried; } sfTr = {};
static void SfTrainingRelease() { RELEASE(sfTr.tex) sfTr.tried = false; }
static void TrTexto(int i, float x, float y, float e, float a)		// (x, y) = inicio de la linea base
{
	if (a <= 0) return; const float* r = kTrTexto[i]; const D3DCOLOR c = CiCol(a, 1, 1, 1);
	CiRect(sfTr.tex, x, y - r[4] * e, x + r[2] * e, y + (r[3] - r[4]) * e, r[0] / kTrTextoW, r[1] / kTrTextoH, (r[0] + r[2]) / kTrTextoW, (r[1] + r[3]) / kTrTextoH, c, c);
}
static void TrEscena(float s)		// s: segundos desde que el arte esta listo
{
	const float W = sfCi.W, H = 1080, t = s * 60; const bool wide = W > 1500; SfCineSlot* a = sfCi.s; const float* m = kCineBusto[kTrPj];
	const float hit = 16, k = t >= hit ? max(0.0f, 1 - (t - hit) / 14) : 0, jx = (CiRnd(unsigned(t) * 2 + 7000) - .5f) * 30 * k * k, jy = (CiRnd(unsigned(t) * 2 + 7001) - .5f) * 30 * k * k;
	{ const float l = .95f * (1 + .07f * sinf(t * .31f) * sinf(t * .13f)); CiCover(a[CI_CHOQUE], (wide ? 1.34f : 1.12f) + .07f * t / 210, wide ? .375f : .43f, .5f, jx * .5f, jy * .5f, CiCol(1, l, l, l), 0, 0, 0); }
	const float in = CiOut(t, 2, 24), x = W + (wide ? 60 : 210) + (1 - in) * W * .5f - 14 * CiSm(t, 20, 210) + jx, y = H + 14 + jy, e = (wide ? 1.10f : .98f) * (1 + .03f * CiSm(t, 16, 210));
	for (int i = 1; i < 7; ++i) CiSprite(a[CI_BUSTO1].tex, m[0], m[1], m[2], m[3], x - 5 * i, y + 2 * i, e * (1 + .003f * i), true, CiCol(.10f * in, 0, 0, 0));		// sombra suave: detras esta el destello blanco
	CiSprite(a[CI_BUSTO1].tex, m[0], m[1], m[2], m[3], x, y, e, true, CiCol(in, 1, 1, 1));
	if (a[CI_BUSTO1].texRim) { CiBlend(true); CiSprite(a[CI_BUSTO1].texRim, m[0], m[1], m[2], m[3], x, y, e, true, CiCol(.85f * in, .35f, .72f, 1)); CiBlend(false); }
	{ const float b = wide ? .62f : .72f; SfLoadV q[4] = { CiV(0, 0, CiCol(wide ? b : .15f, .01f, .02f, .07f), 0, 0), CiV(W * .62f, 0, CiCol(0, .01f, .02f, .07f), 0, 0), CiV(0, H, CiCol(b, .01f, .02f, .07f), 0, 0), CiV(W * .62f, H, CiCol(0, .01f, .02f, .07f), 0, 0) };
		CiTex(NULL); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV)); CiRect(NULL, 0, H * .52f, W, H, 0, 0, 0, 0, 0, CiCol(.66f, 0, 0, .02f)); }
	CiBrasas(t, .55f);
	const float z = wide ? 1.0f : .84f, X = wide ? 104.0f : 64.0f, Y = wide ? 566.0f : 688.0f;		// linea base de «MODE»
	for (int i = 0; i < 2; ++i) { const float d = CiOut(t, 8 + i * 5.0f, 22 + i * 5.0f), xx = X - (1 - d) * 900 + jx * 1.3f, yy = Y - (1 - i) * 188 * z + jy * 1.3f;
		if (d > 0 && d < 1) for (int j = 3; j > 0; --j) TrTexto(i, xx - (1 - d) * 90 * j, yy, z, .20f); TrTexto(i, xx, yy, z, min(1.0f, d * 1.6f)); }
	{ const float d = CiOut(t, 26, 44), y0 = Y + 40 * z, w = 760 * z * d; if (d > 0) { SfLoadV q[4] = { CiV(X + 10, y0, CiCol(1, 1, .78f, .30f), 0, 0), CiV(X + 10 + w, y0, CiCol(.0f, 1, .55f, .12f), 0, 0), CiV(X + 8, y0 + 9 * z, CiCol(1, 1, .66f, .16f), 0, 0), CiV(X + 8 + w, y0 + 9 * z, CiCol(.0f, 1, .55f, .12f), 0, 0) }; CiTex(NULL); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV)); } }
	{ const float d = CiOut(t, 32, 50); TrTexto(2, X - (1 - d) * 60, Y + 166 * z, z, d); }
	CiRect(sfCi.vig, 0, 0, W, H, 0, 0, 1, 1, D3DCOLOR_ARGB(200, 0, 0, 0), D3DCOLOR_ARGB(200, 0, 0, 0));
	const float fl = t >= hit ? max(0.0f, 1 - (t - hit) / 9) : 0; CiBlend(true); CiShade(.45f * fl * fl, .80f, .90f, 1); CiBlend(false);
	CiShade(1 - CiSm(t, 0, 5), 0, 0, 0);
}
static float SfTrainingClock() { static LARGE_INTEGER f = {}; LARGE_INTEGER n; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&n); static LONGLONG z = n.QuadPart; return float(double(n.QuadPart - z) / double(f.QuadPart)); }
// true = la tarjeta (o su salida) ocupa la pantalla; el resto de escenas no se dibuja
static bool SfTrainingDraw()
{
	Sf2hdTrainingUi* ui = Sf2hdTrainingGetUi(); if (!ui || !ui->card) { if (sfTr.tex) SfTrainingRelease(); return false; }
	if (!sfTr.tried) { sfTr.tried = true; int w, h; sfTr.tex = SfLoadImage("sf2hd/versus/entrenamiento.png", &w, &h); }
	static const int ch[2] = { kTrPj, -1 }, alt[2] = { 0, 0 }; const int got = SfCineLoad(ch, alt, true); if (got < 0 || !sfTr.tex) { ui->card = 0; return false; }		// falta arte: se entra sin tarjeta
	const bool ready = sfCi.s[CI_CHOQUE].state == 3 && sfCi.s[CI_BUSTO1].state == 3; const float now = SfTrainingClock();
	if (ready && ui->tIn < 0) ui->tIn = now;
	if (!SfCineBegin(Sf2hdWideWanted() != 0)) return true;
	const float s = ready ? now - ui->tIn : 0, out = ui->tOut < 0 ? 0 : now - ui->tOut; ui->now = now;
	if (!ready) CiShade(1, 0, 0, 0); else if (out < .26f) { TrEscena(s); CiShade(CiSm(out, 0, .24f), 0, 0, 0); } else CiShade(1 - CiSm(out, .26f, .55f), 0, 0, 0);
	sfCi.st->Apply(); return true;
}
