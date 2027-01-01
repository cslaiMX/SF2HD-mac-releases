// ---- SF2HD: acabado de los menus y del marcador del MODO ENTRENAMIENTO (solo presentacion). Se incluye una sola vez, desde
// sf2hd_lua_draw.h. El guion sigue pidiendo lo mismo de siempre (gui.box, gui.text...) y antes dice QUE es con sf2hd.estilo(nombre, estado);
// aqui cada pieza se pinta con la letra y los colores del menu SF2HD.exe, en su sitio y con su texto. Lo que no lleva estilo no pasa por aqui.
// Medidas en filas y columnas del juego (384x224): U = una fila, C = una columna, en pixeles de la ventana.
#define LK_ORO     0xFFF4B746
#define LK_ORO_A   0xFFFECC6E		// foco: relleno dorado de arriba...
#define LK_ORO_B   0xFFECA12A		// ...a abajo, como los botones del menu
#define LK_TINTA   0xFF1A1106		// letra sobre dorado
#define LK_TINTA_2 0xFF5A3A0C
#define LK_CLARO   0xFFF1ECE1
#define LK_GRIS    0xFFB9B3A8
#define LK_APAGADO 0xFF8C857A
enum { LF_CUERPO, LF_CHICA, LF_NOMBRE, LF_TITULO, LF_GRANDE, LF_N };
static const struct { const wchar_t* face; int weight; bool italic, edge; float cap; const char* only; } kLkFont[LF_N] = {		// cap: alto de las mayusculas, en filas
	{ L"Barlow Condensed SemiBold", FW_SEMIBOLD, false, true, 5.0f, NULL }, { L"Barlow Condensed SemiBold", FW_SEMIBOLD, false, true, 4.3f, NULL },
	{ L"Barlow Condensed ExtraBold", FW_EXTRABOLD, true, true, 5.3f, NULL }, { L"Barlow Condensed ExtraBold", FW_EXTRABOLD, true, false, 6.7f, NULL },
	{ L"Barlow Condensed ExtraBold", FW_EXTRABOLD, true, false, 16.0f, "0123456789GO" } };
enum { SH_DIR = 0, SH_DIR_B = 8, SH_DISCO = 16, SH_DISCO_B, SH_ARO, SH_PALANCA, SH_BOLA, SH_PUNTA, SH_MARCA, SH_SOMBRA, SH_N };
static struct { SfLuaGlyph fill[LF_N][96], edge[LF_N][96]; SfLuaShape sh[SH_N]; float x0, y0, x1, y1; int st; bool two; float rx0, ry0, rx1, ry1; unsigned row; } sfLk = {};		// x0..y1: la caja en la que se esta escribiendo; r: la fila de una lista

// ---- formas: se rasterizan una vez por tamano de ventana, con borde suave, a partir de la distancia al contorno
static float LkSeg(float x, float y, float ax, float ay, float bx, float by) { float dx = bx - ax, dy = by - ay, t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy); t = t < 0 ? 0 : t > 1 ? 1 : t; dx = x - ax - t * dx; dy = y - ay - t * dy; return sqrtf(dx * dx + dy * dy); }
static float LkPoly(float x, float y, const float (*p)[2], int n)
{
	float d = 1e9f; bool in = false;
	for (int i = 0, j = n - 1; i < n; j = i++) { d = min(d, LkSeg(x, y, p[i][0], p[i][1], p[j][0], p[j][1])); if ((p[i][1] > y) != (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0]) in = !in; }
	return in ? -d : d;
}
static float LkDist(int id, float x, float y, float C)		// (x, y) desde el centro, en pixeles; negativo = dentro
{
	const float r = sqrtf(x * x + y * y);
	if (id < SH_DISCO) {		// flecha de direccion: derecha, izquierda, arriba, abajo, y las cuatro diagonales; las _B son el borde oscuro
		static const float ang[8][2] = { { 1, 0 }, { -1, 0 }, { 0, -1 }, { 0, 1 }, { -.70711f, -.70711f }, { .70711f, -.70711f }, { -.70711f, .70711f }, { .70711f, .70711f } };
		static const float a[7][2] = { { 4.5f, 0 }, { .3f, -4.0f }, { .3f, -1.55f }, { -4.1f, -1.55f }, { -4.1f, 1.55f }, { .3f, 1.55f }, { .3f, 4.0f } };
		const float *u = ang[id & 7], q = 1 / C; return LkPoly((x * u[0] + y * u[1]) * q, (y * u[0] - x * u[1]) * q, a, 7) * C - (id & 8 ? max(1.5f, .55f * C) : 0);
	}
	switch (id) {
		case SH_DISCO: return r - 4.95f * C;
		case SH_DISCO_B: return r - 4.95f * C - max(1.5f, .45f * C);
		case SH_ARO: return fabsf(r - 4.75f * C) - max(.6f, .17f * C);
		case SH_PALANCA: return fabsf(r - 6.6f * C) - max(.7f, .2f * C);
		case SH_BOLA: return r - 2.9f * C;
		case SH_PUNTA: return min(LkSeg(x, y, -.9f * C, -1.8f * C, .9f * C, 0), LkSeg(x, y, -.9f * C, 1.8f * C, .9f * C, 0)) - .45f * C;
		case SH_MARCA: return min(LkSeg(x, y, -2.2f * C, .1f * C, -.7f * C, 1.7f * C), LkSeg(x, y, -.7f * C, 1.7f * C, 2.3f * C, -1.8f * C)) - .5f * C;
	}
	return 1;
}
static void LkPrepare()
{
	const float C = sfLd.sx; static const float half[] = { 5.2f, 5.6f, 5.4f, 7.2f, 3.3f, 2.9f, 3.2f }; std::vector<unsigned char> a;
	for (int id = 0; id < SH_N; ++id) {
		SfLuaShape& s = sfLk.sh[id]; int n;
		if (id == SH_SOMBRA) { n = 32; a.assign(n * n, 0); for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) { float u = (x + .5f) / n, v = (y + .5f) / n; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v); a[y * n + x] = (unsigned char)(255 * u * v); } }
		else { n = 2 * int((id < SH_DISCO ? 5.6f : half[id - SH_DISCO]) * C + 1.5f) + 1; a.assign(n * n, 0); for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) { const float d = .5f - LkDist(id, float(x - n / 2), float(y - n / 2), C); a[y * n + x] = (unsigned char)(255 * (d < 0 ? 0 : d > 1 ? 1 : d)); } }
		s.w = s.h = (short)n; if (!LdPlace(n, n, &a[0], &s.x, &s.y)) s.w = 0;
	}
}
static void LkUv(const SfLuaShape& s, float* u0, float* v0, float* u1, float* v1) { *u0 = float(s.x) / sfLd.aw; *v0 = float(s.y) / sfLd.ah; *u1 = float(s.x + s.w) / sfLd.aw; *v1 = float(s.y + s.h) / sfLd.ah; }
static void LkShape(int id, float cx, float cy, D3DCOLOR c, bool flip = false)
{
	const SfLuaShape& s = sfLk.sh[id]; if (!s.w) return; float u0, v0, u1, v1; LkUv(s, &u0, &v0, &u1, &v1); const float x = floorf(cx - s.w * .5f + .5f), y = floorf(cy - s.h * .5f + .5f);
	LdUse(NULL); LdQuad(x, y, x + s.w, y + s.h, flip ? u1 : u0, v0, flip ? u0 : u1, v1, c);
}
static void LkGrad(float x0, float y0, float x1, float y1, D3DCOLOR a, D3DCOLOR b)		// de arriba (a) a abajo (b)
{
	if (x1 <= x0 || y1 <= y0) return; LdUse(NULL); const float u = 2.0f / sfLd.aw, v = 2.0f / sfLd.ah;
	const SfLoadV q[4] = { { x0 - .5f, y0 - .5f, 0, 1, a, u, v }, { x1 - .5f, y0 - .5f, 0, 1, a, u, v }, { x0 - .5f, y1 - .5f, 0, 1, b, u, v }, { x1 - .5f, y1 - .5f, 0, 1, b, u, v } };
	const int k[6] = { 0, 1, 2, 2, 1, 3 }; for (int i = 0; i < 6; ++i) sfLd.v.push_back(q[k[i]]);
}
static void LkFrame(float x0, float y0, float x1, float y1, float e, D3DCOLOR c) { LdRect(x0, y0, x1, y0 + e, c); LdRect(x0, y1 - e, x1, y1, c); LdRect(x0, y0 + e, x0 + e, y1 - e, c); LdRect(x1 - e, y0 + e, x1, y1 - e, c); }
static float LkLine() { return max(1.0f, floorf(.24f * sfLd.ky + .5f)); }		// grosor de un filete
static void LkShadow(float x0, float y0, float x1, float y1, float r, D3DCOLOR c)		// sombra difuminada alrededor de una caja
{
	const SfLuaShape& s = sfLk.sh[SH_SOMBRA]; if (!s.w) return; float u0, v0, u1, v1; LkUv(s, &u0, &v0, &u1, &v1); const float hu = .5f / sfLd.aw, hv = .5f / sfLd.ah; u0 += hu; v0 += hv; u1 -= hu; v1 -= hv;
	const float in = r * .5f, X[4] = { x0 - r, x0 + in, x1 - in, x1 + r }, Y[4] = { y0 - r, y0 + in, y1 - in, y1 + r }, Us[4] = { u0, u1, u1, u0 }, Vs[4] = { v0, v1, v1, v0 };
	LdUse(NULL); for (int j = 0; j < 3; ++j) for (int i = 0; i < 3; ++i) if (i != 1 || j != 1) LdQuad(X[i], Y[j], X[i + 1], Y[j + 1], Us[i], Vs[j], Us[i + 1], Vs[j + 1], c);
}

// ---- letra con su espaciado natural. tr: aire extra entre letras; room: ancho maximo (si no cabe se estrecha, nunca se sale)
static float LkWidth(int f, const char* s, int n, float tr) { float w = 0; for (int i = 0; i < n; ++i) { const unsigned d = (unsigned char)s[i] - 32; if (d < 96) w += sfLk.fill[f][d].adv + tr; } return n ? w - tr : 0; }
static float LkText(int f, float x, float yc, const char* s, int n, D3DCOLOR c, float room = 0, int align = 0, float tr = 0, D3DCOLOR edge = 0, float zoom = 1)		// yc: centro de las mayusculas. align: 0 izquierda, 1 centro, 2 derecha
{
	float w = LkWidth(f, s, n, tr) * zoom; if (room > 0 && w > room && tr > 0) { tr = 0; w = LkWidth(f, s, n, 0) * zoom; }
	float zx = zoom, zy = zoom; if (room > 0 && w > room) { const float k = room / w; zx *= k; if (k < .8f) zy *= k / .8f; w = room; }
	x -= align * .5f * w; const float y = floorf(yc + kLkFont[f].cap * .5f * sfLd.sy * zy + .5f);
	LdUse(NULL);
	for (int pass = edge >> 24 && kLkFont[f].edge ? 0 : 1; pass < 2; ++pass) { float q = x; for (int i = 0; i < n; ++i) { const unsigned d = (unsigned char)s[i] - 32; if (d >= 96) continue; LdGlyph(pass ? sfLk.fill[f][d] : sfLk.edge[f][d], floorf(q + .5f), y, zx, zy, pass ? c : edge); q += (sfLk.fill[f][d].adv + tr) * zx; } }
	return w;
}
// Los colores con significado del guion (verde bien, rojo mal, ambar atencion...), en el tono del menu
static D3DCOLOR LkTone(unsigned c)
{
	switch (c & 0xffffff) { case 0x00ff00: case 0x00ff88: return 0xFF7BE07F; case 0xff0000: case 0xe03030: case 0xff4444: return 0xFFFF5A48; case 0xffaa00: return 0xFFFFBE48; case 0xffffff: return LK_CLARO; case 0xffff00: return 0xFFFFD257; case 0x889999: return LK_GRIS; }
	return c | 0xff000000;
}

// ---- barra de ayuda: «TECLA: accion» (o «TECLA accion» con el estado 1) con la tecla en su recuadro, como al pie del menu
struct LkPart { const char* s; int n; bool key; float w, gap; };
static float LkHelpParse(const char* s, int n, bool first, std::vector<LkPart>& p)
{
	p.clear(); float total = 0; const float U = sfLd.ky;
	for (int i = 0; i < n;) {
		while (i < n && s[i] == ' ') ++i; int e = i; while (e < n && !(s[e] == ' ' && (e + 1 >= n || s[e + 1] == ' '))) ++e; if (e <= i) break;
		int k = i; while (k < e && s[k] != ':') ++k; int a = k + 1; if (k == e) { k = i; if (first) { while (k < e && s[k] != ' ') ++k; } a = k; }
		if (k > i) { LkPart q = { s + i, k - i, true, LkWidth(LF_CHICA, s + i, k - i, 0) + 2.8f * U, p.empty() ? 0 : 5.4f * U }; p.push_back(q); }
		while (a < e && s[a] == ' ') ++a; if (a < e) { LkPart q = { s + a, e - a, false, LkWidth(LF_CHICA, s + a, e - a, .12f * U), p.empty() ? 0 : k > i ? 1.4f * U : 5.4f * U }; p.push_back(q); }
		i = e;
	}
	for (size_t i = 0; i < p.size(); ++i) total += p[i].w + p[i].gap; return total;
}
static void LkHelp(const char* s, int n, bool first, float x, float yc, float room, int align, D3DCOLOR act, D3DCOLOR edge)
{
	static std::vector<LkPart> p; const float w = LkHelpParse(s, n, first, p), U = sfLd.ky, e = LkLine(), z = room > 0 && w > room ? room / w : 1; x -= align * .5f * w * z;
	for (size_t i = 0; i < p.size(); ++i) {
		x += p[i].gap * z;
		if (p[i].key) { const float x0 = floorf(x + .5f), x1 = floorf(x + p[i].w * z + .5f), y0 = floorf(yc - 3.75f * U + .5f), y1 = floorf(yc + 3.75f * U + .5f);
			LdRect(x0 + e, y0 + e, x1 - e, y1 - e, 0xC0221C16); LdRect(x0 + e, y0, x1 - e, y0 + e, 0xFF968F84); LdRect(x0 + e, y1 - e, x1 - e, y1, 0xFF968F84); LdRect(x0, y0 + e, x0 + e, y1 - e, 0xFF968F84); LdRect(x1 - e, y0 + e, x1, y1 - e, 0xFF968F84);
			LkText(LF_CHICA, (x0 + x1) * .5f, yc, p[i].s, p[i].n, LK_CLARO, (p[i].w - 2 * U) * z, 1); }
		else LkText(LF_CHICA, x, yc, p[i].s, p[i].n, act, p[i].w * z, 0, .12f * U, edge);
		x += p[i].w * z;
	}
}

static void LkPlate(float x0, float y0, float x1, float y1) { LdRect(x0, y0, x1, y1, 0xCC0E0B08); LkFrame(x0, y0, x1, y1, LkLine(), 0x59B9A888); }		// fondo de las piezas del marcador
static void LkFocus(float x0, float y0, float x1, float y1) { LkGrad(x0, y0, x1, y1, LK_ORO_A, LK_ORO_B); }
static int LkRun(const SfLuaCmd* c, int n) { int k = 1; while (k < n && c[k].kind == c[0].kind && c[k].world == c[0].world) ++k; return k; }		// piezas seguidas del mismo tipo
static bool LkAhead(const SfLuaCmd* c, int n, int want, int stop) { for (int i = 1; i < n && i < 16; ++i) { if (c[i].kind == want) return true; if (c[i].kind == stop) break; } return false; }

// Pinta la pieza c[0] (y las que formen parte de ella); devuelve cuantas ordenes ha usado
static int LkDraw(const SfLuaCmd* c, int n, const char* txt)
{
	const float U = sfLd.ky, C = sfLd.kx, e = LkLine(); const int k = c->kind, st = c->state; const bool box = c->op == SLC_BOX, text = c->op == SLC_TEXT;
	const float x0 = LdX(float(c->x0)), y0 = LdY(float(c->y0)), x1 = LdX(c->x1 + 1.0f), y1 = LdY(c->y1 + 1.0f);		// caja
	const char* s = text ? txt + c->at : ""; int len = text ? c->len : 0; if (text && (c->style & SLT_SOMBRA)) return 1;		// la sombra del guion: aqui el contraste lo dan la caja o el contorno
	const float tx = sfLd.ox + c->x0 * C, tc = tx + len * 2 * C, tr = tx + len * 4 * C, ty = sfLd.oy + (c->y0 + 3.5f) * U;		// inicio, centro y fin que calculo el guion, y centro de la linea
	switch (k) {
	case SLK_SOMBRA: if (box) LkShadow(x0 + 2 * C, y0 + 3 * U, x1 - 2 * C, y1, 7 * U, 0xD8000000); return 1;
	case SLK_PANEL: if (!box) return 1; if (st) LkShadow(x0, y0 + U, x1, y1 + U, 7 * U, 0xD8000000); LkGrad(x0, y0, x1, y1, 0xFA171310, 0xFB0C0907); LkFrame(x0, y0, x1, y1, e, 0xFF4B4136); sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; sfLk.st = 0; return 1;
	case SLK_AREA: if (box) { sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; sfLk.st = 0; } return 1;		// ya hay panel detras: solo se recuerda donde se escribe
	case SLK_CABECERA: if (!box) return 1; { const float g = max(2.0f, floorf(.42f * U + .5f)); LkGrad(x0, y0, x1, y1 - g, 0xFF2E2419, 0xFF1D1610); LdRect(x0, y1 - g, x1, y1, LK_ORO); sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1 - g; } return 1;
	case SLK_TITULO: if (text) { const float h = sfLk.y1 - sfLk.y0; LkText(h > 11.5f * U ? LF_TITULO : LF_NOMBRE, st ? sfLk.x0 + 5 * C : tc, (sfLk.y0 + sfLk.y1) * .5f, s, len, LK_CLARO, sfLk.x1 - sfLk.x0 - 10 * C, st ? 0 : 1, .1f * U); } return 1;
	case SLK_PIE: if (!box) return 1; LdRect(x0 + e, y0, x1 - e, y0 + e, 0xFF4B4136); sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; return 1;
	case SLK_AYUDA: if (text) LkHelp(s, len, (st & 1) != 0, st & 2 ? tx : (sfLk.x0 + sfLk.x1) * .5f, ty, sfLk.x1 - sfLk.x0 - 6 * C, st & 2 ? 0 : 1, LK_GRIS, 0); return 1;
	case SLK_DIVISOR: if (box) LdRect(floorf((x0 + x1) * .5f), y0, floorf((x0 + x1) * .5f) + e, y1, 0xFF3D352C); return 1;

	case SLK_SECCION: if (!box) return 1;		// 0 normal, 1 abierta (el cursor esta en sus opciones), 2 con el cursor
		sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; sfLk.st = st; sfLk.two = LkAhead(c, n, SLK_SEC_RESUMEN, SLK_SECCION);
		if (st == 2) LkFocus(x0, y0, x1, y1); else { LdRect(x0, y0, x1, y1, st ? 0x2EFFC872 : 0x0BFFF0D8); if (st) LdRect(x0, y0, x0 + max(3.0f, floorf(1.1f * C + .5f)), y1, LK_ORO); } return 1;
	case SLK_SEC_NUM: if (text) LkText(LF_CHICA, tx, sfLk.two ? sfLk.y0 + 7 * U : (sfLk.y0 + sfLk.y1) * .5f, s, len, sfLk.st == 2 ? LK_TINTA_2 : sfLk.st ? LK_ORO : LK_APAGADO); return 1;
	case SLK_SEC_NOMBRE: if (text) LkText(sfLk.st ? LF_NOMBRE : LF_CUERPO, tx, sfLk.two ? sfLk.y0 + 7 * U : (sfLk.y0 + sfLk.y1) * .5f, s, len, sfLk.st == 2 ? LK_TINTA : sfLk.st ? LK_CLARO : 0xFFD2CCC0, sfLk.x1 - tx - 9 * C, 0, sfLk.st ? 0 : .12f * U); return 1;
	case SLK_SEC_RESUMEN: if (text) LkText(LF_CHICA, tx, sfLk.y0 + 14.4f * U, s, len, sfLk.st == 2 ? 0xFF4A2F09 : sfLk.st ? LK_ORO : 0xFFC4954A, sfLk.x1 - tx - 3 * C); return 1;
	case SLK_PUNTA: if (text) LkShape(SH_PUNTA, tx + 2 * C, st & 2 ? (sfLk.y0 + sfLk.y1) * .5f : ty, st & 2 || st & 4 ? LK_TINTA : LK_ORO, (st & 1) != 0); return 1;

	case SLK_OPCION: if (!box) return 1;		// bits: 1 cursor, 2 activa, 4 con grabacion; trials: 8 por hacer, 16 superado, 32 valor largo
		sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; sfLk.st = st; sfLk.two = LkAhead(c, n, SLK_VALOR, SLK_OPCION);
		if (st & 1) LkFocus(x0, y0, x1, y1); else { LdRect(x0, y0, x1, y1, st & 26 ? 0x15FFF0D8 : 0x0BFFF0D8); LkFrame(x0, y0, x1, y1, e, st & 2 ? 0x8CF4B746 : 0x30E8DCC8); }
		if (st & 16) LkShape(SH_MARCA, x1 - 6 * C, y0 + 6.5f * U, st & 1 ? 0xFF14521B : 0xFF7BE07F); return 1;
	case SLK_ETIQUETA: case SLK_VALOR: { if (!text) return 1; const int q = sfLk.st; const bool val = k == SLK_VALOR, big = !(q & 32);
		const float H = (sfLk.y1 - sfLk.y0) / U, l = kLkFont[LF_CHICA].cap, v = kLkFont[big ? LF_TITULO : LF_CHICA].cap; float g = (H - l - v) / 3; g = g < 1 ? 1 : g > 4.4f ? 4.4f : g;
		const float top = sfLk.two ? (H - l - v - g) * .5f + l * .5f : H * .5f, yc = sfLk.y0 + (val ? top + l * .5f + g + v * .5f : top) * U, X = sfLk.x0 + 6 * C, room = sfLk.x1 - X - 4 * C - (q & 16 && !val ? 7 * C : 0);
		if (val) LkText(big ? LF_TITULO : LF_CHICA, X, yc, s, len, q & 1 ? LK_TINTA : big ? (q & 2 ? LK_CLARO : LK_APAGADO) : LK_GRIS, room);
		else LkText(LF_CHICA, X, yc, s, len, q & 1 ? LK_TINTA_2 : q & 4 ? LK_CLARO : q & 16 ? 0xFF7BE07F : q & 10 ? LK_ORO : sfLk.two ? LK_GRIS : LK_APAGADO, room, 0, .22f * U);
		return 1; }
	case SLK_PARRAFO: if (text) { static const struct { int f; D3DCOLOR c; } t[5] = { { LF_CUERPO, 0xFFD9D3C7 }, { LF_NOMBRE, LK_ORO }, { LF_NOMBRE, LK_CLARO }, { LF_CUERPO, LK_APAGADO }, { LF_TITULO, LK_CLARO } }; const int q = st < 0 || st > 4 ? 0 : st; LkText(t[q].f, tc, ty, s, len, t[q].c, sfLk.x1 - sfLk.x0 - 6 * C, 1); } return 1;

	case SLK_LISTA: {		// 0 normal, 1 elegida, 2 apagada; +4 centrada. El guion puede dar la caja de la fila; si no, ocupa el ancho del panel
		const int q = st & 3; if (box) { if (x1 - x0 > 30 * C) { sfLk.rx0 = x0; sfLk.ry0 = y0; sfLk.rx1 = x1; sfLk.ry1 = y1; sfLk.row = c->grp; if (q == 1) LkFocus(x0, y0, x1, y1); else LdRect(x0, y0, x1, y1, 0x12FFF0D8); } return 1; }
		if (!text) return 1; const bool given = sfLk.row == c->grp; if (!given) { sfLk.rx0 = sfLk.x0 + 5 * C; sfLk.rx1 = sfLk.x1 - 5 * C; sfLk.ry0 = floorf(ty - 5 * U + .5f); sfLk.ry1 = floorf(ty + 5 * U + .5f); if (q == 1) LkFocus(sfLk.rx0, sfLk.ry0, sfLk.rx1, sfLk.ry1); }
		const float yc = (sfLk.ry0 + sfLk.ry1) * .5f; const D3DCOLOR col = q == 1 ? LK_TINTA : q == 2 ? 0xFF6E675D : 0xFFD9D3C7; float X = sfLk.rx0 + 5 * C;
		int d = 0; if (len > 2 && (s[0] == '>' || s[0] == ' ') && s[1] == ' ') { s += 2; len -= 2; } else while (d < len && s[d] >= '0' && s[d] <= '9') ++d;		// numero de la fila; tras la marca de cursor va texto («> 1 HIT»)
		if (d && d < len && s[d] == ' ') { LkText(LF_CHICA, X, yc, s, d, q == 1 ? LK_TINTA_2 : LK_APAGADO); X += 8 * C; while (d < len && s[d] == ' ') ++d; s += d; len -= d; }
		LkText(q == 1 ? LF_NOMBRE : LF_CUERPO, st & 4 ? (sfLk.rx0 + sfLk.rx1) * .5f : X, yc, s, len, col, sfLk.rx1 - X - 4 * C, st & 4 ? 1 : 0); return 1; }
	case SLK_CAMPO: if (text) {		// bit 1: fila elegida; bit 2: es el valor, a la derecha
		if (st & 2) LkText(LF_NOMBRE, tr, ty, s, len, st & 1 ? LK_TINTA : LK_CLARO, 0, 2); else { if (st & 1) LkFocus(sfLk.x0 + 2 * C, floorf(ty - 5.5f * U + .5f), sfLk.x1 - 2 * C, floorf(ty + 5.5f * U + .5f)); LkText(LF_CUERPO, tx, ty, s, len, st & 1 ? LK_TINTA : LK_GRIS); } } return 1;

	// ---- marcador
	case SLK_HUD_CAJA: if (box) { LkPlate(x0, y0, x1, y1); sfLk.x0 = x0; sfLk.y0 = y0; sfLk.x1 = x1; sfLk.y1 = y1; } return 1;
	case SLK_HUD_ETIQUETA: if (text) LkText(LF_CHICA, st ? tx : sfLk.x0 + 5 * C, ty, s, len, LK_GRIS, 0, 0, .15f * U, st ? 0xE0000000 : 0); return 1;		// 0 dentro de su caja, 1 suelta
	case SLK_HUD_VALOR: if (text) LkText(LF_TITULO, sfLk.x1 - 5 * C, ty, s, len, LK_ORO, 0, 2); return 1;
	case SLK_HUD_TITULO: if (text) LkText(LF_NOMBRE, tc, ty + .5f * U, s, len, 0xFFFFE3A4, 0, 1, 0, 0xF0000000, .84f); return 1;
	case SLK_HUD_AYUDA: if (!text) return 1;		// 1: con el color que pide el guion y su propio fondo, para lo que cae encima del marcador del juego
		if (st) { const float w = LkWidth(LF_CUERPO, s, len, 0) * .5f + 3 * C; LkPlate(floorf(tc - w + .5f), LdY(c->y0 - .6f), floorf(tc + w + .5f), LdY(c->y0 + 7.8f)); }
		LkText(st ? LF_CUERPO : LF_CHICA, tc, ty, s, len, st ? LkTone(c->c0) : 0xFFE4DED2, 0, 1, st ? 0 : .15f * U, 0xE0000000); return 1;
	case SLK_PALANCA: if (box) { sfLk.rx0 = (x0 + x1) * .5f; sfLk.ry0 = (y0 + y1) * .5f; LkShape(SH_PALANCA, sfLk.rx0, sfLk.ry0, 0xFF8C857A); sfLk.rx1 = float(c->x0 + c->x1); sfLk.ry1 = float(c->y0 + c->y1); } return 1;
	case SLK_BOLA: if (box) { float dx = float(c->x0 + c->x1) - sfLk.rx1, dy = float(c->y0 + c->y1) - sfLk.ry1; dx = dx > 2 ? 1.0f : dx < -2 ? -1.0f : 0; dy = dy > 2 ? 1.0f : dy < -2 ? -1.0f : 0; if (dx != 0 && dy != 0) { dx *= .7071f; dy *= .7071f; }
		LkShape(SH_BOLA, sfLk.rx0 + dx * 4.4f * C, sfLk.ry0 + dy * 4.4f * C, dx != 0 || dy != 0 ? LK_ORO : LK_GRIS); } return 1;
	case SLK_TECLA: if (text) { const float cy = (sfLk.y0 + sfLk.y1) * .5f, Y = cy + (ty - cy) * 1.45f; if (st) LkShape(SH_DISCO, tx + 4 * C, Y, LkTone(c->c0)); else { LkShape(SH_DISCO, tx + 4 * C, Y, 0x18FFF0D8); LkShape(SH_ARO, tx + 4 * C, Y, 0xFF7C756A); } LkText(LF_CHICA, tx + 4 * C, Y, s, len, st ? LK_TINTA : LK_GRIS, 8 * C, 1); } return 1;
	case SLK_BOTON: if (text) { LkShape(SH_DISCO_B, tx + 5.6f * C, ty, 0xD8000000); LkShape(SH_DISCO, tx + 5.6f * C, ty, LkTone(c->c0)); LkText(LF_CHICA, tx + 5.6f * C, ty, s, len, LK_TINTA, 8 * C, 1); } return 1;
	case SLK_DIRECCION: { static const char* const d[8] = { "right", "left", "up", "down", "ul", "ur", "dl", "dr" }; for (int i = 0; i < 8; ++i) if (!strcmp(c->note, d[i])) { const float X = (x0 + x1) * .5f, Y = (y0 + y1) * .5f; LkShape(SH_DIR_B + i, X, Y, 0xE0000000); LkShape(SH_DIR + i, X, Y, 0xFFFFFFFF); } return 1; }
	case SLK_BARRA: if (box) { LdRect(x0, y0, x1, y1, 0xE00E0B08); LkFrame(x0, y0, x1, y1, e, st ? 0xFFA0447C : 0xFFA8483A); sfLk.rx0 = x0 + 2 * e; sfLk.ry0 = y0 + 2 * e; sfLk.rx1 = x1 - 2 * e; sfLk.ry1 = y1 - 2 * e; } return 1;
	case SLK_RELLENO: if (box) LdRect(max(x0, sfLk.rx0), sfLk.ry0, min(x1, sfLk.rx1), sfLk.ry1, st ? 0xFFFF3FB4 : 0xFFFF4433); return 1;
	case SLK_CARGA: case SLK_PASO: {		// listas sobre el escenario: un solo fondo para todas las lineas seguidas
		int m = LkRun(c, n); const bool carga = k == SLK_CARGA; for (int i = 1; i < m; ++i) if (abs(c[i].x0 - c->x0) > 2) m = i; float w = carga ? 66 * C : 0; int a = c->y0, b = c->y0, lx = c->x0;
		for (int i = 0; i < m; ++i) if (c[i].op == SLC_TEXT && !(c[i].style & SLT_SOMBRA)) { const char* q = txt + c[i].at; int l = c[i].len; if (!carga) { for (int j = l - 2; j > 0; --j) if (q[j] == ' ' && q[j + 1] == ' ') { l = j; break; } w = max(w, LkWidth(LF_CUERPO, q, l, 0) + 15 * C); } a = min(a, c[i].y0); b = max(b, c[i].y0); lx = c[i].x0; }
		const float X = sfLd.ox + lx * C; LkPlate(floorf(X - 3 * C + .5f), LdY(a - .6f), floorf(X + w + 3 * C + .5f), LdY(b + 7.8f));
		for (int i = 0; i < m; ++i) if (c[i].op == SLC_TEXT && !(c[i].style & SLT_SOMBRA)) { const char* q = txt + c[i].at; int l = c[i].len, j = l; const float Y = sfLd.oy + (c[i].y0 + 3.5f) * U;
			if (carga) { j = min(l, 11); int g = j; while (g < l && q[g] == ' ') ++g; while (j > 0 && q[j - 1] == ' ') --j; LkText(LF_CHICA, X, Y, q, j, 0xFFD9D3C7, 44 * C); LkText(LF_NOMBRE, X + w, Y, q + g, l - g, (c[i].c0 & 0xffffff) == 0xFF8800 ? 0xFFFF9A35 : 0xFFFFDD88, 0, 2, 0, 0, .9f); }
			else { for (int z = l - 2; z > 0; --z) if (q[z] == ' ' && q[z + 1] == ' ') { j = z; break; } const float r = LkText(LF_CUERPO, X, Y, q, j, LkTone(c[i].c0)); while (j < l && q[j] == ' ') ++j; if (j < l) LkText(LF_NOMBRE, X + r + 3 * C, Y, q + j, l - j, LkTone(c[i].c0), 0, 0, 0, 0, .9f); } }
		return m; }
	case SLK_BANDA: if (box) { LdRect(sfLd.vx0, y0, sfLd.vx1, c->y1 >= 222 ? sfLd.vy1 : y1, 0xD60B0806); LdRect(sfLd.vx0, y0, sfLd.vx1, y0 + e, 0xFFB98A36); if (c->y1 < 222) LdRect(sfLd.vx0, y1 - e, sfLd.vx1, y1, 0xFFB98A36); sfLk.x0 = LdX(0); sfLk.x1 = LdX(384); } return 1;
	case SLK_LINEA: if (text) LkText(st == 1 ? LF_CUERPO : st == 2 ? LF_CHICA : st == 3 ? LF_NOMBRE : LF_TITULO, tc, ty, s, len, LkTone(c->c0), 370 * C, 1); return 1;		// 0 titular, 1 texto, 2 nota, 3 estado
	case SLK_AVISO: {		// avisos centrados sobre el escenario, con su fondo a la medida. 0 aviso, 1 segunda linea (puede llevar teclas)
		static std::vector<LkPart> p; const int m = LkRun(c, n); float w = 0; int a = c->y0, b = c->y0; float X = tc;
		for (int i = 0; i < m; ++i) if (c[i].op == SLC_TEXT && !(c[i].style & SLT_SOMBRA)) { const char* q = txt + c[i].at; w = max(w, memchr(q, ':', c[i].len) ? LkHelpParse(q, c[i].len, false, p) : LkWidth(c[i].state ? LF_CUERPO : LF_NOMBRE, q, c[i].len, 0)); a = min(a, c[i].y0); b = max(b, c[i].y0); X = sfLd.ox + (c[i].x0 + c[i].len * 2) * C; }
		w = min(w, 366 * C); LkPlate(floorf(X - w * .5f - 5 * C + .5f), LdY(a - 2.0f), floorf(X + w * .5f + 5 * C + .5f), min(LdY(b + 9.0f), sfLd.vy1));
		for (int i = 0; i < m; ++i) if (c[i].op == SLC_TEXT && !(c[i].style & SLT_SOMBRA)) { const char* q = txt + c[i].at; const float Y = sfLd.oy + (c[i].y0 + 3.5f) * U; const D3DCOLOR t = LkTone(c[i].c0);
			if (memchr(q, ':', c[i].len)) LkHelp(q, c[i].len, false, X, Y, w, 1, t, 0); else LkText(c[i].state ? LF_CUERPO : LF_NOMBRE, X, Y, q, c[i].len, t, w, 1); }
		return m; }
	case SLK_CUENTA: if (box) { const D3DCOLOR t = LkTone(c->c1); LkPlate(x0, y0, x1, y1); LkFrame(x0, y0, x1, y1, max(2.0f, floorf(.42f * U + .5f)), t); LkText(LF_GRANDE, (x0 + x1) * .5f - .4f * C, (y0 + y1) * .5f, c->note, (int)strlen(c->note), t, x1 - x0 - 6 * C, 1); } return 1;
	}
	return 1;
}
