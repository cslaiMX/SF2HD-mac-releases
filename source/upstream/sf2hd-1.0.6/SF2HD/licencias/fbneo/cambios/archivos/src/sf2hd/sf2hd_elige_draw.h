// ---- SF2HD: SELECCION con los bustos de VERSUS (v30, solo presentacion). Lo incluye sf2hd_globo_draw.h. Sobre el globo pone los dos bustos grandes de
// sf2hd/versus, la colmena de 13 casillas (12 caras y el «al azar»), los aros de 1P y 2P y los nombres (sf2hd/seleccion/colmena.dds), en lugar de los retratos y la barra del juego.
// Todo sale del cuadro vigente (sf2hd_globo.h); aqui solo se guardan los recursos. Si falta un archivo o falla la tarjeta queda la barra de siempre.
// Unidades de 1080 de alto, como en la pantalla de VS. Un hilo lee y comprime (DXT5) los bustos desde el titulo, primero los que se van a ver; se sube uno por cuadro.
#include "sf2hd_elige_datos.h"
#include "sf2hd_azar.h"
static const float SEL_CELDA[13][2] = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 }, { 5, 1 }, { 4, 1 }, { 4, 0 }, { 5, 0 }, { -1, 1 } };		// columna y fila de cada personaje, como en el juego; 12 = la casilla al azar, a la izquierda de Ken
static const float SEL_FRENTE[12] = { 763, 710, 821, 700, 763, 745, 710, 837, 763, 750, 640, 789 };		// hasta donde llega la cara en el dibujo: los que salen mas adelantados se retiran hacia su lado
struct SfSelPieza { volatile LONG st; int ch; std::string dibujo, halo; IDirect3DBaseTexture9 *tex, *texHalo; int w, h, tw, th; };		// st: 0 nada, 1 pedido, 2 leido, 3 en la tarjeta, 4 falta
static struct { SfSelPieza p[14]; volatile LONG hoja, para, quiere[2]; std::string raw; IDirect3DBaseTexture9* texHoja; std::string cod; IDirect3DPixelShader9* ps; HANDLE th; int idle; DWORD t0; } sfSel;		// p: 0..11 traje normal; 12 y 13, el alterno de 1P y de 2P. hoja, como st

// ------------------------------------------------------------------ lectura y compresion (en el hilo)
static void SfSelBloque(const unsigned char p[16][4], unsigned char* o)		// un bloque de 4x4 en DXT5
{
	int hi = 0, lo = 255; for (int i = 0; i < 16; ++i) { hi = max(hi, int(p[i][3])); lo = min(lo, int(p[i][3])); }
	o[0] = (unsigned char)hi; o[1] = (unsigned char)lo; unsigned __int64 b = 0; if (hi > lo) for (int i = 0; i < 16; ++i) { const int t = ((p[i][3] - lo) * 14 + (hi - lo)) / (2 * (hi - lo)); b |= (unsigned __int64)(t == 7 ? 0 : t == 0 ? 1 : 8 - t) << (3 * i); }
	for (int i = 0; i < 6; ++i) o[2 + i] = (unsigned char)(b >> (8 * i));
	float m[3] = { 0, 0, 0 }, W = 0, w[16], c[6] = { 0 }, v[3] = { 1, 1, 1 }; for (int i = 0; i < 16; ++i) { w[i] = p[i][3] + 1.0f; W += w[i]; for (int k = 0; k < 3; ++k) m[k] += w[i] * p[i][k]; } for (int k = 0; k < 3; ++k) m[k] /= W;
	float ca[3] = { m[0], m[1], m[2] }, cb[3] = { m[0], m[1], m[2] };
	if (hi > 0) {		// eje principal de los colores
		for (int i = 0; i < 16; ++i) { const float r = p[i][0] - m[0], g = p[i][1] - m[1], a = p[i][2] - m[2]; c[0] += w[i] * r * r; c[1] += w[i] * r * g; c[2] += w[i] * r * a; c[3] += w[i] * g * g; c[4] += w[i] * g * a; c[5] += w[i] * a * a; }
		for (int n = 0; n < 5; ++n) { const float x = c[0] * v[0] + c[1] * v[1] + c[2] * v[2], y = c[1] * v[0] + c[3] * v[1] + c[4] * v[2], z = c[2] * v[0] + c[4] * v[1] + c[5] * v[2], l = sqrtf(x * x + y * y + z * z); if (l < 1e-6f) break; v[0] = x / l; v[1] = y / l; v[2] = z / l; }
		float t0 = 1e9f, t1 = -1e9f; for (int i = 0; i < 16; ++i) if (p[i][3] > 4) { const float t = (p[i][0] - m[0]) * v[0] + (p[i][1] - m[1]) * v[1] + (p[i][2] - m[2]) * v[2]; t0 = min(t0, t); t1 = max(t1, t); }
		if (t1 > t0) { const float e = (t1 - t0) / 16; for (int k = 0; k < 3; ++k) { ca[k] += v[k] * (t1 - e); cb[k] += v[k] * (t0 + e); } } }
	int q[2][3]; for (int k = 0; k < 3; ++k) { const float n = k == 1 ? 63.0f : 31.0f; q[0][k] = int(max(0.0f, min(n, ca[k] * n / 255 + 0.5f))); q[1][k] = int(max(0.0f, min(n, cb[k] * n / 255 + 0.5f))); }
	unsigned A = q[0][0] << 11 | q[0][1] << 5 | q[0][2], B = q[1][0] << 11 | q[1][1] << 5 | q[1][2]; int s = 0; if (A < B) { const unsigned t = A; A = B; B = t; s = 1; } unsigned bits = 0;
	if (A != B) { float d[3], e[3], l = 0; for (int k = 0; k < 3; ++k) { const float n = k == 1 ? 255 / 63.0f : 255 / 31.0f; e[k] = q[1 - s][k] * n; d[k] = q[s][k] * n - e[k]; l += d[k] * d[k]; }
		static const unsigned ix[4] = { 1, 3, 2, 0 }; for (int i = 0; i < 16; ++i) { const float t = ((p[i][0] - e[0]) * d[0] + (p[i][1] - e[1]) * d[1] + (p[i][2] - e[2]) * d[2]) / l; bits |= ix[max(0, min(3, int(t * 3 + 0.5f)))] << (2 * i); } }
	o[8] = (unsigned char)A; o[9] = (unsigned char)(A >> 8); o[10] = (unsigned char)B; o[11] = (unsigned char)(B >> 8); memcpy(o + 12, &bits, 4);
}
static void SfSelComprime(const unsigned char* a, int w, int h, int W, int H, std::string& s)		// imagen w x h, ampliada a W x H repitiendo el borde
{
	const int bw = (W + 3) / 4, bh = (H + 3) / 4; const size_t z = s.size(); s.resize(z + size_t(bw) * bh * 16); unsigned char* o = (unsigned char*)&s[z], p[16][4];
	for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x, o += 16) { for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) memcpy(p[j * 4 + i], a + (size_t(min(h - 1, y * 4 + j)) * w + min(w - 1, x * 4 + i)) * 4, 4); SfSelBloque(p, o); }
}
static void SfSelCabecera(std::string& s, int w, int h, int mips, DWORD cc) { DWORD k[32] = { 0 }; memcpy(k, "DDS ", 4); k[1] = 124; k[3] = h; k[4] = w; k[7] = mips; k[21] = cc; s.assign((const char*)k, 128); }
static bool SfSelLee(SfSelPieza& q, bool alterno)		// busto de VERSUS con su mascara: dibujo en DXT5 (entero y a la mitad) y halo oscuro a 1/8, para despegarlo del cielo
{
	char f[64]; int w = 0, h = 0, mw = 0, mh = 0, c = 0; sprintf(f, "sf2hd/versus/busto-%02d-%c.jpg", q.ch, alterno ? 'a' : 'n'); unsigned char* a = stbi_load(f, &w, &h, &c, 4); sprintf(f, "sf2hd/versus/busto-%02d-m.png", q.ch); unsigned char* m = a ? stbi_load(f, &mw, &mh, &c, 3) : NULL;
	const bool ok = a && m && mw == w && mh == h && w >= 64 && h >= 64 && w <= 2048 && h <= 2048;
	if (ok) {
		for (int i = 0; i < w * h; ++i) a[i * 4 + 3] = m[i * 3]; q.w = w; q.h = h; q.tw = (w + 3) & ~3; q.th = (h + 3) & ~3; SfSelCabecera(q.dibujo, q.tw, q.th, 2, D3DFMT_DXT5); SfSelComprime(a, w, h, q.tw, q.th, q.dibujo);
		const int w2 = q.tw / 2, h2 = q.th / 2; std::vector<unsigned char> b(size_t(w2) * h2 * 4);
		for (int y = 0; y < h2; ++y) for (int x = 0; x < w2; ++x) { int s[4] = { 0 }, n = 0; for (int j = 0; j < 4; ++j) { const unsigned char* p = a + (size_t(min(h - 1, y * 2 + (j >> 1))) * w + min(w - 1, x * 2 + (j & 1))) * 4; const int k = p[3] + 1; n += k; for (int i = 0; i < 3; ++i) s[i] += p[i] * k; s[3] += p[3]; }
			unsigned char* o = &b[(size_t(y) * w2 + x) * 4]; for (int i = 0; i < 3; ++i) o[i] = (unsigned char)(s[i] / n); o[3] = (unsigned char)((s[3] + 2) / 4); }
		SfSelComprime(&b[0], w2, h2, w2, h2, q.dibujo);
		const int hw = q.tw / 8 + 13, hh = q.th / 8 + 13; std::vector<float> A(size_t(hw) * hh, 0.0f), B(A); for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) A[size_t(y / 8 + 6) * hw + x / 8 + 6] += a[(size_t(y) * w + x) * 4 + 3] / 64.0f;
		for (int n = 0; n < 6; ++n) { const int dx = n & 1 ? hw : 1; for (int y = 0; y < hh; ++y) for (int x = 0; x < hw; ++x) { float s = 0; for (int k = -2; k <= 2; ++k) { const int u = n & 1 ? y + k : x + k; if (u >= 0 && u < (n & 1 ? hh : hw)) s += A[size_t(y) * hw + x + k * dx]; } B[size_t(y) * hw + x] = s / 5; } A.swap(B); }		// tres pasadas en cada sentido: casi una campana
		SfSelCabecera(q.halo, hw, hh, 1, 0); for (size_t i = 0; i < A.size(); ++i) { const DWORD v = DWORD(min(255.0f, A[i] * 0.42f + 0.5f)) << 24 | 0xffffff; q.halo.append((const char*)&v, 4); }
	}
	if (a) stbi_image_free(a); if (m) stbi_image_free(m); return ok;
}
// Casillas: c8.x = color (0 = gris), c8.y = brillo del gris, c8.z = destello. Sale premultiplicado y con el brillo que el juego le da a la pantalla, como dibujo_ps del globo.
static const char SEL_PS[] = "sampler2D s : register(s4); float4 pix : register(c2); float4 k : register(c8);\n"
	"float4 main(float4 c : COLOR0, float2 u : TEXCOORD0) : COLOR0 { float4 t = tex2D(s, u); float g = dot(t.rgb, float3(0.30, 0.59, 0.11)) * k.y; t.rgb = lerp(lerp(float3(g, g, g), t.rgb, k.x), float3(1, 1, 1), k.z); t.a *= c.a; return float4(t.rgb * t.a * pix.y, t.a); }\n";
static bool SfSelEsta(const char* f) { FILE* h = fopen(f, "rb"); if (h) fclose(h); return h != NULL; }
static unsigned __stdcall SfSelThread(void*)
{
	if (sfSel.hoja == 1) { char f[64]; bool ok = sfglobo::leer("sf2hd/seleccion/colmena.dds", sfSel.raw) && sfSel.raw.size() > 128 && !memcmp(sfSel.raw.data(), "DDS ", 4); std::string err; ok = ok && SfCompile(SEL_PS, "main", "ps_3_0", sfSel.cod, err);
		for (int i = 0; ok && i < 12; ++i) for (int k = 0; ok && k < 3; ++k) { sprintf(f, "sf2hd/versus/busto-%02d-%s", i, k == 0 ? "n.jpg" : k == 1 ? "a.jpg" : "m.png"); ok = SfSelEsta(f); }
		InterlockedExchange(&sfSel.hoja, ok ? 2 : 4); if (!ok) return 0; }
	while (!sfSel.para) { int k = sfSel.p[12].st == 1 ? 12 : sfSel.p[13].st == 1 ? 13 : -1; for (int j = 0; j < 2 && k < 0; ++j) { const int c = sfSel.quiere[j]; if (c >= 0 && c < 12 && sfSel.p[c].st == 1) k = c; } for (int i = 0; i < 12 && k < 0; ++i) if (sfSel.p[i].st == 1) k = i;
		if (k < 0) break; InterlockedExchange(&sfSel.p[k].st, SfSelLee(sfSel.p[k], k >= 12) ? 2 : 4); }
	return 0;
}

// ------------------------------------------------------------------ recursos (en cada cuadro, desde SfGloboLoad)
static void SfSelSuelta(SfSelPieza& p) { RELEASE(p.tex) RELEASE(p.texHalo) std::string().swap(p.dibujo); std::string().swap(p.halo); p.st = 0; }
static void SfSelRelease()		// antes de cada Reset, y al dejar la seleccion
{
	if (sfSel.th) { sfSel.para = 1; WaitForSingleObject(sfSel.th, INFINITE); CloseHandle(sfSel.th); sfSel.th = NULL; }
	for (int i = 0; i < 14; ++i) SfSelSuelta(sfSel.p[i]); RELEASE(sfSel.texHoja) RELEASE(sfSel.ps) std::string().swap(sfSel.raw); std::string().swap(sfSel.cod); if (sfSel.hoja != 4) sfSel.hoja = 0;
}
static void SfSelLoad(const Sf2hdGlobo* q)
{
	sfSelVista[0] = 0; nSf2hdColmena = 0; if (sfSel.th && WaitForSingleObject(sfSel.th, 0) != WAIT_TIMEOUT) { CloseHandle(sfSel.th); sfSel.th = NULL; }
	if (sfSel.hoja == 4) { if (!sfSel.th && (sfSel.texHoja || sfSel.raw.size() || sfSel.p[0].st)) { SfLitLog("seleccion: queda la barra de siempre (falta un archivo de sf2hd/seleccion o de sf2hd/versus, o la tarjeta no pudo)"); SfSelRelease(); } return; }
	if (!q || !(q->warm || q->on)) { if (sfSel.hoja && ++sfSel.idle > 20) { if (sfSel.th) sfSel.para = 1; else SfSelRelease(); } return; }
	sfSel.idle = 0; if (!sfSel.hoja) { sfSel.hoja = 1; sfSel.t0 = GetTickCount(); for (int i = 0; i < 12; ++i) { sfSel.p[i].ch = i; sfSel.p[i].st = 1; } }
	bool pide = sfSel.hoja == 1; for (int i = 0; i < 2; ++i) { sfSel.quiere[i] = q->human[i] ? q->cursor[i] : -1; const int ch = q->on && q->human[i] && q->alt[i] ? q->cursor[i] : -1; SfSelPieza& p = sfSel.p[12 + i];
		if (ch >= 0 && (p.st == 0 || (p.st >= 3 && p.ch != ch))) { SfSelSuelta(p); p.ch = ch; p.st = 1; } }		// el traje alterno se pide cuando el juego ya lo sabe; mientras llega se ve el normal
	for (int i = 0; i < 14; ++i) pide |= sfSel.p[i].st == 1;
	if (pide && !sfSel.th) { sfSel.para = 0; sfSel.th = (HANDLE)_beginthreadex(NULL, 0, SfSelThread, NULL, 0, NULL); if (!sfSel.th) { sfSel.hoja = 4; return; } SetThreadPriority(sfSel.th, THREAD_PRIORITY_BELOW_NORMAL); }
	sfglobo::Globo t = sfglobo::Globo(); t.dev = pD3DDevice;		// se sube una cosa por cuadro
	if (sfSel.hoja == 2) { sfSel.texHoja = sfglobo::textura(&t, sfSel.raw); std::string().swap(sfSel.raw); if (sfSel.texHoja && FAILED(pD3DDevice->CreatePixelShader((const DWORD*)sfSel.cod.data(), &sfSel.ps))) { sfSel.ps = NULL; RELEASE(sfSel.texHoja) } sfSel.hoja = sfSel.texHoja ? 3 : 4; return; }
	int k = -1; for (int i = 13; i >= 0; --i) { if (sfSel.p[i].st == 4 && i < 12) { sfSel.hoja = 4; return; } if (sfSel.p[i].st == 2 && (k < 12 || i >= 12)) k = i; } for (int i = 0; i < 2 && k < 12; ++i) if (q->human[i] && sfSel.p[q->cursor[i]].st == 2) k = q->cursor[i];
	if (sfSel.hoja != 3 || k < 0) return; SfSelPieza& p = sfSel.p[k]; p.tex = sfglobo::textura(&t, p.dibujo); p.texHalo = sfglobo::textura(&t, p.halo); std::string().swap(p.dibujo); std::string().swap(p.halo); if (!p.tex || !p.texHalo) { RELEASE(p.tex) RELEASE(p.texHalo) } p.st = p.tex ? 3 : 4;
	if (sfSel.t0) { for (int i = 0; i < 12; ++i) if (sfSel.p[i].st != 3) return; char s[96]; sprintf(s, "seleccion: 12 bustos listos en %u ms", unsigned(GetTickCount() - sfSel.t0)); sfSel.t0 = 0; SfLitLog(s); }
}
static bool SfSelLista(const Sf2hdGlobo&) { return sfSel.hoja == 3; }

// ------------------------------------------------------------------ dibujo (dentro de pinta: sombreadores del globo, salida premultiplicada y con el brillo del juego)
namespace sfglobo {
struct Lienzo { Globo* g; float W, k; };		// ancho en unidades y pixeles por unidad
static float selX(const Lienzo& l, float x, bool justo) { x *= l.k; if (justo) x = floorf(x + 0.5f); return x / (l.W * l.k) * 2 - 1; }
static float selY(const Lienzo& l, float y, bool justo) { y *= l.k; if (justo) y = floorf(y + 0.5f); return 1 - y / (1080 * l.k) * 2; }
static void selRec(const Lienzo& l, float x0, float y0, float x1, float y1, const float* h, D3DCOLOR c, bool justo = false, bool gx = false, bool gy = false, D3DCOLOR abajo = 0)		// recuadro de la hoja; justo = a pixeles enteros
{
	float u0 = h[0] / SEL_ANCHO, v0 = h[1] / SEL_ALTO, u1 = (h[0] + h[2]) / SEL_ANCHO, v1 = (h[1] + h[3]) / SEL_ALTO; if (gx) std::swap(u0, u1); if (gy) std::swap(v0, v1); if (!abajo) abajo = c;
	const float a = selX(l, x0, justo), b = selX(l, x1, justo), t = selY(l, y0, justo), d = selY(l, y1, justo); const Pt p[4] = { { a, t, 0.5f, 1 }, { b, t, 0.5f, 1 }, { a, d, 0.5f, 1 }, { b, d, 0.5f, 1 } };
	punto(l.g, p[0], c, u0, v0); punto(l.g, p[1], c, u1, v0); punto(l.g, p[2], abajo, u0, v1); punto(l.g, p[3], abajo, u1, v1); tira(l.g, P_DIBUJO);
}
static float selFunde(float x, float y, bool ancha)		// el pecho se deshace hacia el centro y, en 4:3, hacia abajo. x = distancia a su lado de la pantalla
{
	if (ancha) return mezcla(1, 1 - suave(520, 680, x), sat((y - 990) / 60)); return (1 - suave(790, 924, y)) * mezcla(1, 1 - suave(380, 470, x), sat((y - 560) / 60));
}
static void selMalla(const Lienzo& l, IDirect3DBaseTexture9* t, float x0, float y0, float x1, float y1, float u1, float v1, bool espejo, bool ancha, float r, float g, float b, float a)
{
	const int N = 24; l.g->dev->SetTexture(4, t);
	for (int j = 0; j < N; ++j) { for (int i = 0; i <= N; ++i) for (int k = 0; k < 2; ++k) { const float u = float(i) / N, v = float(j + k) / N, x = mezcla(x0, x1, u), y = mezcla(y0, y1, v); const Pt p = { selX(l, espejo ? l.W - x : x, false), selY(l, y, false), 0.5f, 1 }; punto(l.g, p, col(r, g, b, a * selFunde(x, y, ancha)), u * u1, v * v1); } tira(l.g, P_DIBUJO); }
}
// ---- colmena. Memoria solo del dibujo: cuanto ha crecido cada casilla, las que acaba de pisar un cursor al azar y el destello al confirmar. Si se
// salta de cuadro (estado cargado, rebobinado largo) arranca ya colocada; en el rollback corto no retrocede.
static struct { unsigned cuadro; bool viva; float t[13], eco[2][13], fl[2]; int cho[2], sel[2], ult; } sfCol;
static void selCapa(const Lienzo& l, float x, float y, float e, float px, const float* h, float a, float color = 1, float destello = 0, int mitad = -1)		// capa de la hoja centrada en x, y. mitad 0 = solo la izquierda, 1 = la derecha, fundida en el centro
{
	const float k[4] = { color, 0.72f, destello, 0 }, an = h[2] / px * e, al = h[3] / px * e, s = 0.02f, c[2][3] = { { 0, 0.5f + s, 0.5f + s }, { 0.5f - s, 0.5f + s, 1 } }; if (a <= 0.004f) return; l.g->dev->SetPixelShaderConstantF(8, k, 1);
	for (int n = 0; n < 3; ++n) { const float u = mitad < 0 ? n * 0.5f : c[mitad][n]; const D3DCOLOR z = col(1, 1, 1, mitad == 1 && n == 0 ? 0 : sat(a)); const float X = selX(l, x + (u - 0.5f) * an, false), U = (h[0] + u * h[2]) / SEL_ANCHO;
		const Pt p[2] = { { X, selY(l, y - al / 2, false), 0.5f, 1 }, { X, selY(l, y + al / 2, false), 0.5f, 1 } }; punto(l.g, p[0], z, U, h[1] / SEL_ALTO); punto(l.g, p[1], z, U, (h[1] + h[3]) / SEL_ALTO); }
	l.g->dev->SetPixelShader(sfSel.ps); l.g->dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, UINT(l.g->v.size()) - 2, &l.g->v[0], sizeof(Vert)); l.g->v.clear();
}
static void selColmena(const Lienzo& l, const Sf2hdGlobo& q, bool an)
{
	int sel[2]; bool gira[2]; for (int p = 0; p < 2; ++p) { gira[p] = q.pick && q.human[p] && !q.chosen[p] && nSf2hdGira[p]; sel[p] = !q.human[p] ? -1 : gira[p] ? 12 : q.cursor[p]; }
	int n = int(q.frame - sfCol.cuadro); const bool sigue = sfCol.viva && n >= -30 && n <= 90; sfCol.cuadro = q.frame; sfCol.viva = true; if (!sigue) sfCol.ult = 1; for (int p = 0; p < 2; ++p) { if (sigue && sel[p] != sfCol.sel[p]) sfCol.ult = p; sfCol.sel[p] = sel[p]; }		// ult: el ultimo que se movio queda encima
	for (int i = 0; i < 13; ++i) { const float m = sel[0] == i || sel[1] == i ? 1.0f : 0.0f; if (!sigue) sfCol.t[i] = m; for (int k = 0; sigue && k < n; ++k) sfCol.t[i] += (m - sfCol.t[i]) * 0.42f; }		// 96 % en 6 cuadros
	for (int p = 0; p < 2; ++p) { for (int i = 0; i < 13; ++i) { float& e = sfCol.eco[p][i]; if (!sigue) e = 0; for (int k = 0; k < n && sigue; ++k) e *= 0.80f; if (gira[p] && i == q.cursor[p]) e = 1; else if (e < 0.02f || !q.human[p]) e = 0; }
		if (!sigue) sfCol.fl[p] = 0; else if (q.human[p] && q.chosen[p] && !sfCol.cho[p]) sfCol.fl[p] = 1; else if (n > 0) sfCol.fl[p] = mayor(0, sfCol.fl[p] - n / 10.0f); sfCol.cho[p] = q.chosen[p]; }
	const float E = an ? 1.0f : 0.93f, w = 148 * E, h = w * 1.18f, y0 = an ? 776.0f : 786.0f, pulso = 0.84f + 0.16f * sinf(float(q.frame % 52u) / 52 * 6.2832f); float X[13], Y[13], s[13], z[13]; int orden[13];
	for (int i = 0; i < 13; ++i) { const float c = SEL_CELDA[i][0], f = SEL_CELDA[i][1], eco = mayor(sfCol.eco[0][i], sfCol.eco[1][i]); X[i] = l.W / 2 + (c - (f > 0 ? 2.0f : 2.5f)) * (w + 8); Y[i] = y0 + f * (h * 0.75f + 8); s[i] = mayor(sfCol.t[i], 0.4f * eco);
		z[i] = s[i] + (sel[sfCol.ult] == i ? 4 : sel[1 - sfCol.ult] == i ? 2 : 0); int j = i; while (j > 0 && z[i] < z[orden[j - 1]]) { orden[j] = orden[j - 1]; --j; } orden[j] = i; }		// las elegidas, encima de todas; entre las demas, la mas crecida
	for (int i = 0; i < 13; ++i) selCapa(l, X[i], Y[i] + 7 * E, E * (1 + (SEL_CRECE - 1) * s[i]), 0.5f, SEL_SOMBRA, 1);
	for (int o = 0; o < 13; ++o) { const int i = orden[o]; const float e = E * (1 + (SEL_CRECE - 1) * s[i]), eg = e / SEL_CRECE, vivo = i < 12 && ((q.beaten >> i) & 1) ? 0.0f : 1.0f; float luz = 0, fl = 0; const float a[2] = { sel[0] == i ? 1 : sfCol.eco[0][i], sel[1] == i ? 1 : sfCol.eco[1][i] }; const int pr = a[1] > a[0] ? 1 : 0; int mi[2] = { -1, -1 }; if (a[0] >= 1 && a[1] >= 1) { mi[0] = 0; mi[1] = 1; } else if (a[0] > 0 && a[1] > 0) mi[1 - pr] = 1 - pr;		// color 0 = vencido, en gris, como en el juego
		for (int k = 0; k < 2; ++k) { const int p = k ? 1 - pr : pr; const bool mia = sel[p] == i; const float f = mia ? sfCol.fl[p] : 0; luz = mayor(luz, mia ? mayor(0.55f, sfCol.t[i]) : 0.85f * a[p]); fl = mayor(fl, f); selCapa(l, X[i], Y[i], eg * (1 + 0.10f * f), 0.5f, SEL_HALO[p], a[p] * (mia && !q.chosen[p] && q.pick ? pulso : 1), 1, 0.6f * f, mi[p]); }
		luz = mayor(luz, sfCol.t[i]); selCapa(l, X[i], Y[i], e, SEL_PX, SEL_REPOSO[i], 1, vivo);
		for (int k = 0; k < 2; ++k) { const int p = k ? 1 - pr : pr; selCapa(l, X[i], Y[i], eg, SEL_PX, SEL_ARO[p], a[p], 1, 0.8f * (sel[p] == i ? sfCol.fl[p] : 0), mi[p]); }		// si los dos la encienden, mitad azul y mitad roja
		selCapa(l, X[i], Y[i], eg, SEL_PX, SEL_ELEGIDA[i], luz, vivo, 0.85f * fl * fl); }
	for (int p = 0; p < 2; ++p) if (sel[p] >= 0) selCapa(l, X[sel[p]] + (sel[0] == sel[1] ? (p ? 0.27f : -0.27f) * w : 0), Y[sel[p]] + h * 0.57f, E, 2, SEL_ROTULO[p], 1);
}
// lo que se retira cada busto hacia su lado para que las casillas de los extremos no le tapen la cara (4:3 y 16:9; mismo orden que el cursor)
static const float SEL_APARTA[2][12] = { { 0, 0, 60, 0, 0, 0, 28, 14, 0, 42, 0, 0 }, { 0, 8, 80, 0, 0, 42, 24, 46, 0, 50, 0, 40 } };
static void SfSelDibuja(Globo* G, const Sf2hdGlobo& q, int W, int H)
{
	IDirect3DDevice9* D = G->dev; const Lienzo l = { G, W * 1080.0f / H, H / 1080.0f }; const bool an = l.W > 1600; const D3DCOLOR blanco = col(1, 1, 1, 1); D->SetSamplerState(4, D3DSAMP_MIPFILTER, D3DTEXF_POINT); { float s = -0.5f; D->SetSamplerState(4, D3DSAMP_MIPMAPLODBIAS, *(DWORD*)&s); }
	for (int i = 0; i < 2; ++i) if (q.human[i]) {		// bustos: halo oscuro y dibujo
		const int ch = q.cursor[i]; const SfSelPieza& alt = sfSel.p[12 + i]; const SfSelPieza& p = q.alt[i] && alt.st == 3 && alt.ch == ch ? alt : sfSel.p[ch]; if (p.st != 3) continue;
		const float e = an ? 0.80f : 0.64f, x = -20 + menor(0, (an ? 548 : 392) - (SEL_FRENTE[ch] * e - 20)) - SEL_APARTA[an][ch], y = (an ? 1094 : 924) - p.h * e;
		selMalla(l, p.texHalo, x - 48 * e, y - 48 * e, x + (p.tw + 56) * e, y + (p.th + 56) * e, 1, 1, i != 0, an, 4 / 255.0f, 10 / 255.0f, 34 / 255.0f, 1); selMalla(l, p.tex, x, y, x + p.w * e, y + p.h * e, float(p.w) / p.tw, float(p.h) / p.th, i != 0, an, 1, 1, 1, 1); }
	D->SetTexture(4, sfSel.texHoja); D->SetSamplerState(4, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR); { float s = -0.25f; D->SetSamplerState(4, D3DSAMP_MIPMAPLODBIAS, *(DWORD*)&s); }
	{ const float y0 = an ? 880.0f : 800.0f, a = an ? 0.60f : 0.80f; for (int i = 0; i < 12; ++i) selRec(l, 0, mezcla(y0, 1080, i / 12.0f), l.W, mezcla(y0, 1080, (i + 1) / 12.0f), SEL_LISO, col(2 / 255.0f, 6 / 255.0f, 26 / 255.0f, a * suave(0, 12, float(i))), false, false, false, col(2 / 255.0f, 6 / 255.0f, 26 / 255.0f, a * suave(0, 12, i + 1.0f))); }		// abajo se oscurece para que se lean los nombres
	selColmena(l, q, an); nSf2hdColmena = 1; nSf2hdColmenaCuadro = q.frame;		// la casilla al azar solo acepta entradas si se esta viendo (sf2hd_azar.h)
	for (int i = 0; i < 2; ++i) if (q.human[i]) {		// 1P o 2P (solo eligiendo, como en el juego) y nombre
		const float mar = an ? 34.0f : 24.0f, y = an ? 1046.0f : 1040.0f, al = an ? 74.0f : 62.0f, u = al * 0.78f / 88, *h = SEL_NOMBRE[q.cursor[i]], *h2 = SEL_ROTULO[i], w = al * h[2] / h[3] * 0.7778f, w2 = h2[2] * u, x = i ? l.W - mar - w : mar, x2 = i ? l.W - mar - w2 + 24 * u : mar - 24 * u, y2 = y - al - 6 + 24 * u;
		selRec(l, x, y - al, x + w, y, h, blanco); if (q.pick) selRec(l, x2, y2 - h2[3] * u, x2 + w2, y2, h2, blanco); }		// el rotulo trae 24 pixeles de sombra alrededor
	D->SetTexture(4, G->tex[T_HOJA]); D->SetSamplerState(4, D3DSAMP_MIPMAPLODBIAS, 0);
}
}
