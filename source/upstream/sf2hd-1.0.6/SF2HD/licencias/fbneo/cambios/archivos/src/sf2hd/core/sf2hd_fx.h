// SF2HD v24v - PARTICULAS DE IMPACTO SIN ESTADO (port de assets\generated\particulas-impacto-v4\codigo\efectos.py).
// Hadouken (variante A: estallido radial + anillo), Sonic Boom, Tiger Shot, Yoga Fire/Flame (bolitas), electricidad de Blanka (v4,
// compacta) y Psycho Crusher (v3: helice + estallido de cono hueco).
// SOLO PRESENTACION: fx::events() es una funcion PURA de (RAM del cuadro, linea del suelo, camara presentada). No guarda nada entre
// cuadros, no tiene reloj propio ni azar: toda variacion sale de un hash de enteros con semilla de la RAM. Asi el rollback de GGPO
// no puede desincronizarla. Unidades: px HD del lienzo 1536x896 (4 x nativo); tiempo en cuadros de 60 Hz.
// Diferencias con el prototipo (medidas en _temp\particulas-v2-integracion, ver v24-luz\LEER-RESULTADO.txt seccion v24v):
//  - proyectil / fuego: la victima debe llevar la marca "golpeado por proyectil" (+0x71 = 1). La reaccion 20 sola NO basta: la dan
//    tambien el Shoryuken, el Flash Kick, el Tiger Uppercut y el Tiger Knee; y la 6 (bloqueo) la da cualquier golpe bloqueado.
//    Con la marca, el proyectil que golpea en el aire da 18 (no 20) y el bloqueado agachado 8: tambien llevan su efecto.
//  - KO: el estado +0x03 no pasa a 14 (queda en 0 / 4 / 12): se reconoce por la vida negativa (+0x2A). La camara lenta del KO cuenta
//    180 -> 0 (1 paso cada 3 cuadros) en vez de 60 -> 0 (1 paso cada 2).
//  - ranuras de proyectil: se asignan hacia ABAJO desde 0xFF98B6 (la segunda bola va a 0xFF97F6).
//  - Psycho Crusher: se exige el puntero de animacion del Psycho (el Head Stomp tambien usa estado 12 y fases 6/8); velocidad y
//    cuenta de vuelo segun la fuerza (5 / 7 / 9 px por paso; cuenta 32 / 36 / 62).
//  - Blanka: orientacion del byte +0x12 (1 = mira a la derecha).
//  - desfase RAM-imagen (lag cuadros, medido en el nucleo: 3): la edad de cada evento se retrasa lag cuadros; en el Psycho Crusher
//    (Bison se mueve 5-9 px por paso) se deshacen los pasos que Bison avanzo en esos cuadros.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sf2hd { namespace fx {

// v25h: pl >= 10 = estela de movimiento (ver 'estelas_t')
// primitiva: capsula cola -> cabeza con perfil gaussiano. pl = 1: arco (perfil constante); 0: chispa (cometa). w = centro blanco, h = halo
struct quad { float x, y, xt, yt, r, i, cr, cg, cb, suelo, pl, w, h; };
struct dip { float x, y, baja, radio; };            // bajada local de exposicion
struct light { float x, y, i, r, g, b; };           // luz tenue del evento (va a light_packet::lights)
enum { MAX_QUADS = 1024, MAX_DIPS = 4, MAX_LIGHTS = 6, MAX_INFO = 8 };
enum { EV_HADOUKEN = 1, EV_SONIC, EV_TIGER, EV_FUEGO, EV_ELECTROCUTADO, EV_BLANKA, EV_ESTELA, EV_PSYCHO, EV_LARIAT, EV_SPD, EV_RODADO, EV_SBK, EV_RAFAGA, EV_BLOQUEO = 16 };
struct info_t { int tipo, jugador; float edad; };
struct frame { int nquads = 0; quad quads[MAX_QUADS]; int ndips = 0; dip dips[MAX_DIPS]; int nlights = 0; light lights[MAX_LIGHTS];
	int ninfo = 0; info_t info[MAX_INFO]; };
struct est_nivel { double g, r, velo, largo, borde; int hilos; };      // v25h estelas: ganancia, grosor, ganancia extra del velo, largo, borde oscuro, hilos por hebra
struct notas;
struct params { const notas *ap = nullptr; /* v30h: apuntes de estallido (bloqueos y choques) */ int lag = 3; unsigned azules = 0, viejas = 0; /* v30: ver hadouken_rojo */ bool hadouken = true, sonic = true, tiger = true, yoga = true, blanka = true, psycho = true;
	int flash = 3;      // v26: efecto del Flash Kick: 3 = F, hilos y polvo (elegido por user); 0 apagado, 1 = D solo hilos, 2 = E solo polvo
	double estelas = 0;      // v25h: fuerza de las estelas de movimiento (1 = normal; 0 = apagadas)
	int elec = 0;      // v25h: halo de la electricidad sobre el cuerpo de Blanka: 0 como la v25g, 1 suave, 2 medio (aprobado)
	const est_nivel *nivel = nullptr;      // solo pruebas contra el prototipo
	int nsh = 0; double shx[2] = { 0, 0 }, sh_off = 20.0;      // v25h: x HD de las sombras de contacto presentadas (para la x del Double Lariat)
	bool celeste[2] = { false, false };      // v25l: rayos celestes de este Blanka (ini blanka_rayos_alt=1 y traje alterno en uso)
	bool elec_dib[2] = { false, false };      // v25k: el dibujo que se VE de este jugador es el del cuerpo electrico de Blanka (o su silueta negra)
	bool emparejada = false;      // emparejada: la RAM ya es la del dibujo (solo pruebas contra el prototipo): no se retrasa nada
	bool proto = false; };         // solo pruebas: la electricidad de Blanka arranca con la RAM, como en el prototipo

namespace detail {
const double PI = 3.14159265358979323846;
typedef std::uint32_t u32;
struct rgb { double r, g, b; };
inline double lin8(double c) { c /= 255.0; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
inline rgb L(double r, double g, double b) { rgb c = { lin8(r), lin8(g), lin8(b) }; return c; }
struct pal_t { rgb c0, c1, c2, luz; };
inline const pal_t &pal(int k) {      // 0 hadouken (energia), 1 sonic, 2 tiger, 3 yoga, 4 blanka, 5 psycho, 6 psycho fuego, 7 tiger amarillo, 8 blanka celeste (traje alterno del original: plumas 1-3 eeeeee/bbeeff/99ccff), 9 hadouken rojo
	static const pal_t P[10] = {
		{ L(228, 248, 255), L(84, 188, 255), L(34, 112, 255), L(70, 150, 255) },
		{ L(255, 246, 150), L(255, 214, 30), L(240, 150, 10), L(255, 222, 60) },
		{ L(255, 215, 90), L(255, 135, 18), L(215, 55, 5), L(255, 160, 40) },
		{ L(255, 222, 110), L(255, 128, 14), L(185, 38, 4), L(255, 140, 30) },
		{ L(255, 250, 170), L(255, 224, 30), L(240, 168, 10), L(255, 232, 70) },
		{ L(255, 232, 255), L(196, 96, 255), L(112, 44, 232), L(190, 110, 255) },
		{ L(255, 226, 120), L(255, 132, 22), L(205, 48, 6), L(255, 140, 40) },
		{ L(255, 242, 130), L(255, 212, 40), L(255, 150, 10), L(255, 160, 40) },
		{ L(238, 250, 255), L(110, 208, 255), L(60, 140, 255), L(130, 205, 255) },
		{ L(255, 238, 120), L(255, 118, 24), L(214, 34, 4), L(255, 60, 14) } };
	return P[k]; }
// hash (identico al prototipo): uniforme [0, 1)
inline double U(u32 seed, u32 i, int k) {
	u32 h = 0x9e3779b9u * (i + 1u) ^ 0x85ebca6bu * u32(k + 1) ^ 0xc2b2ae35u * (seed + 7u);
	h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
	return double(h & 0xffffffu) / 16777216.0; }
inline u32 Hn(const u32 *v, int n) { u32 h = 0x811c9dc5u; for (int q = 0; q < n; ++q) h = (h ^ v[q]) * 0x01000193u; return h; }
inline u32 H(u32 a) { u32 v[1] = { a }; return Hn(v, 1); }
inline u32 H(u32 a, u32 b) { u32 v[2] = { a, b }; return Hn(v, 2); }
inline u32 H(u32 a, u32 b, u32 c) { u32 v[3] = { a, b, c }; return Hn(v, 3); }
inline u32 H(u32 a, u32 b, u32 c, u32 d) { u32 v[4] = { a, b, c, d }; return Hn(v, 4); }
inline u32 I(double v) { return u32(std::int32_t(v)); }      // int(x) & 0xFFFFFFFF del prototipo (trunca hacia cero)
inline double clip01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline double hyp(double x, double y) { return std::sqrt(x * x + y * y); }      // std::hypot es lento y aqui no hace falta su rango
// parabola con rebotes amortiguados en y = G (y crece hacia abajo), forma cerrada. Nunca devuelve y > G. nb = botes dados
inline void rebote(double x0, double y0, double vx, double vy, double t, double G, double g, double e, double fr, int nmax, double &x, double &y, double &nb) {
	y0 = std::min(y0, G); double h = G - y0;
	double t1 = (-vy + std::sqrt(vy * vy + 2.0 * g * h)) / g, v1 = e * (vy + g * t1), T0 = std::max(2.0 * v1 / g, 1e-6), tp = std::max(t - t1, 0.0);
	double arg = std::max(1.0 - tp * (1.0 - e) / T0, 1e-9), n = std::floor(std::log(arg) / std::log(e)); n = n < 0 ? 0 : (n > nmax ? nmax : n);
	double en = std::pow(e, n), tn = n >= nmax ? 0.0 : tp - T0 * (1.0 - en) / (1.0 - e), ef = e * fr;
	double xb = x0 + vx * t1 + vx * fr * T0 * (1.0 - std::pow(ef, n)) / (1.0 - ef) + vx * std::pow(fr, n + 1.0) * tn;
	double yb = G - std::max(v1 * en * tn - 0.5 * g * tn * tn, 0.0);
	bool aire = t < t1;
	x = aire ? x0 + vx * t : xb; y = std::min(aire ? y0 + vy * t + 0.5 * g * t * t : yb, G); nb = aire ? 0.0 : n + 1.0; }
inline void flota(double x0, double y0, double vx, double vy, double t, double k, double sube, double &x, double &y) {
	double s = (1.0 - std::exp(-k * t)) / k; x = x0 + vx * s; y = y0 + vy * s - sube * t; }
inline rgb rampa(const rgb &c0, const rgb &c1, const rgb &c2, double k) { k = clip01(k); rgb o;
	if (k < 0.35) { double t = k / 0.35; o.r = c0.r + (c1.r - c0.r) * t; o.g = c0.g + (c1.g - c0.g) * t; o.b = c0.b + (c1.b - c0.b) * t; }
	else { double t = (k - 0.35) / 0.65; o.r = c1.r + (c2.r - c1.r) * t; o.g = c1.g + (c2.g - c1.g) * t; o.b = c1.b + (c2.b - c1.b) * t; }
	return o; }
inline rgb rampa(const pal_t &p, double k) { return rampa(p.c0, p.c1, p.c2, k); }

struct builder {
	frame &f; explicit builder(frame &fr) : f(fr) {}
	void raw(double x, double y, double xt, double yt, double r, const rgb &c, double i, double suelo, double pl, double w, double h) {
		if (f.nquads >= MAX_QUADS) return; quad &q = f.quads[f.nquads++];
		q.x = float(x); q.y = float(y); q.xt = float(xt); q.yt = float(yt); q.r = float(r); q.i = float(i); q.cr = float(c.r); q.cg = float(c.g); q.cb = float(c.b);
		q.suelo = float(suelo); q.pl = float(pl); q.w = float(w); q.h = float(h); }
	// _pack del prototipo: solo las vivas con intensidad apreciable
	void pack(double x, double y, double xt, double yt, double r, const rgb &c, double i, double suelo, bool vivo, double w = 1.0, double h = 0.46) {
		if (vivo && i > 0.004) raw(x, y, xt, yt, r, c, i, suelo, 0.0, w, h); }
	void dip_(double x, double y, double baja, double radio) { if (baja <= 0 || f.ndips >= MAX_DIPS) return; dip &d = f.dips[f.ndips++]; d.x = float(x); d.y = float(y); d.baja = float(baja); d.radio = float(radio); }
	void light_(double x, double y, const rgb &c, double i) { if (i <= 0.01 || f.nlights >= MAX_LIGHTS) return; light &l = f.lights[f.nlights++]; l.x = float(x); l.y = float(y); l.i = float(i); l.r = float(c.r); l.g = float(c.g); l.b = float(c.b); }
	// UNA luz por evento: centroide de las primitivas [a, nquads) ponderado por su intensidad
	void luz_de(int a, const rgb &color, double ganancia, double ex = 0, double ey = 0, double ei = 0, double fd = 1.0) {
		double sw = 0, sx = 0, sy = 0; for (int q = a; q < f.nquads; ++q) { double w = double(f.quads[q].i) * f.quads[q].r; sw += w; sx += w * f.quads[q].x; sy += w * f.quads[q].y; }
		double lx = 0, ly = 0, inten = 0;
		if (sw > 1e-6) { lx = sx / sw; ly = sy / sw; inten = ganancia * std::min(1.0, sw / 60.0); }
		if (ei > 0) { double t = ei / (ei + inten + 1e-6); lx = lx * (1 - t) + ex * t; ly = ly * (1 - t) + ey * t; inten += ei; }
		if (inten <= 0.01) return; light_(lx, ly, color, inten * fd); }
	void anillo(double x, double y, double R, double rx, double grosor, const rgb &col, double inten, double G, int n = 28) {
		double px0 = x + rx * R, py0 = std::min(y, G - 2.0);
		for (int k = 1; k <= n; ++k) { double th = 2.0 * PI * k / n, px = x + rx * R * std::cos(th), py = std::min(y - R * std::sin(th), G - 2.0);
			raw(px, py, px0, py0, grosor, col, inten, G, 1.0, 0.8, 0.40); px0 = px; py0 = py; } }
};

// ---- arco fractal por desplazamiento del punto medio (determinista)
struct seg { double xa, ya, xb, yb, g; int nv; };
struct segs { seg s[40]; int n = 0; void add(double xa, double ya, double xb, double yb, double g, int nv) { if (n < 40) { seg &q = s[n++]; q.xa = xa; q.ya = ya; q.xb = xb; q.yb = yb; q.g = g; q.nv = nv; } } };
inline void rayo(segs &out, double x0, double y0, double x1, double y1, u32 seed, int niveles, double amp, int ramas, int prof, double ymax) {
	double px[40], py[40], nx[40], ny[40]; int np = 2; px[0] = x0; py[0] = y0; px[1] = x1; py[1] = y1;
	double Ln = hyp(x1 - x0, y1 - y0), a = amp * Ln;
	for (int lv = 0; lv < niveles && np * 2 - 1 <= 40; ++lv) { int m = 0;
		for (int s = 0; s < np - 1; ++s) { double dx = px[s + 1] - px[s], dy = py[s + 1] - py[s], ln = hyp(dx, dy) + 1e-6;
			double o = (U(seed, u32(lv * 131 + s), 20 + prof) - 0.5) * 2.0 * a;
			nx[m] = px[s]; ny[m] = py[s]; ++m; nx[m] = (px[s] + px[s + 1]) * 0.5 - dy / ln * o; ny[m] = (py[s] + py[s + 1]) * 0.5 + dx / ln * o; ++m; }
		nx[m] = px[np - 1]; ny[m] = py[np - 1]; ++m; np = m; for (int q = 0; q < np; ++q) { px[q] = nx[q]; py[q] = ny[q]; } a *= 0.52; }
	for (int q = 0; q < np; ++q) py[q] = std::min(py[q], ymax);
	double g0 = prof == 0 ? 1.0 : std::pow(0.55, prof);
	for (int s = 0; s < np - 1; ++s) out.add(px[s], py[s], px[s + 1], py[s + 1], g0 * (1.0 - 0.45 * s / np), prof);
	if (prof < 2) for (int b = 0; b < ramas; ++b) {
		int idx = np > 6 ? 2 + int(U(seed, u32(b), 40 + prof) * (np - 5)) : 1; int j = std::min(idx + 1, np - 1);
		double ang = std::atan2(py[j] - py[idx], px[j] - px[idx]) + (0.35 + 0.65 * U(seed, u32(b), 41 + prof)) * (U(seed, u32(b), 42 + prof) < 0.5 ? 1.0 : -1.0);
		double ln = Ln * (0.22 + 0.30 * U(seed, u32(b), 43 + prof)) * (1.0 - 0.5 * idx / np);
		if (ln > 14) rayo(out, px[idx], py[idx], px[idx] + std::cos(ang) * ln, py[idx] + std::sin(ang) * ln, H(seed, u32(b), u32(99 + prof)), std::max(niveles - 2, 2), amp * 1.15, prof == 0 ? 1 : 0, prof + 1, ymax); }
}
inline void put_segs(builder &B, const segs &S, const rgb &col, double inten, double radio, double G) {
	for (int q = 0; q < S.n; ++q) { const seg &s = S.s[q]; B.raw(s.xb, s.yb, s.xa, s.ya, radio * s.g, col, inten * (0.55 + 0.45 * s.g) * (s.nv > 0 ? 0.8 : 1.0), G, 1.0, 1.0, 0.46); } }

// ---- 1) impacto de proyectil con chispas que caen y rebotan (Sonic Boom, Tiger Shot y el estallido del Yoga). tipo: 1 sonic, 2 tiger, 3 yoga
struct imp_cfg { double t0; int n; double v0, v1, vida0, vida1, g, r0, r1; int motas; double e, cola; bool plano; };
inline const imp_cfg &impacto_cfg(int tipo) {
	static const imp_cfg C[4] = { { 9, 28, 7.0, 23.0, 22, 50, 0.50, 3.8, 7.6, 10, 0.50, 3.0, false }, { 10, 30, 10.0, 28.0, 16, 38, 0.55, 3.2, 6.4, 0, 0.42, 3.6, true },
		{ 4, 30, 6.0, 21.0, 26, 56, 0.50, 4.0, 8.2, 8, 0.55, 2.8, false }, { 2, 12, 5.0, 15.0, 20, 40, 0.46, 3.6, 7.0, 4, 0.45, 2.4, false } };
	return C[tipo]; }
// devuelve el destello fl (para la luz); con_luz: anade la luz y la bajada local
inline void chispas_impacto(builder &B, int tipo, double edad, double x, double y, double d, double G, u32 seed, int F, double fuerza, bool con_luz, double fd) {
	const pal_t &p = pal(tipo); const imp_cfg &c = impacto_cfg(tipo); int a0 = B.f.nquads;
	if (edad >= 0 && edad < c.t0 + 2) for (int j = 0; j < 6; ++j) {      // la bola de impacto del juego chisporrotea antes de reventar
		double ph = std::fmod(edad + j * 1.37, 8.0), cyc = std::floor((edad + j * 1.37) / 8.0); u32 sd = H(seed, 31u, u32(j), I(cyc));
		double ang = U(sd, 0, 0) * 2 * PI, sp = 5.0 + 7.0 * U(sd, 0, 1), pm = std::max(ph - 1.6, 0.0);
		B.pack(x + std::cos(ang) * (44 + sp * ph), std::min(y - std::sin(ang) * (40 + sp * ph) + 0.25 * ph * ph, G - 2), x + std::cos(ang) * (44 + sp * pm), std::min(y - std::sin(ang) * (40 + sp * pm), G - 2),
			2.4 + 1.6 * U(sd, 0, 2), rampa(p, ph / 8.0), 2.2 * (1 - ph / 8.0) * fuerza, G, ph < 8); }
	double e2 = edad - c.t0; int n = int(std::lround(c.n * fuerza));
	for (int i = 0; i < n; ++i) { auto u = [&](int k) { return U(seed, u32(i), k); };
		double nac = std::floor(u(0) * 3.0), tau = e2 - nac, vida = c.vida0 + u(1) * (c.vida1 - c.vida0);
		double lado = u(2) < 0.58 ? 1.0 : -1.0, th = (0.12 + 1.45 * std::pow(u(3), c.plano ? 1.6 : 0.9)) * (c.plano ? 0.62 : 1.0);
		double sp = c.v0 + std::pow(u(4), 1.4) * (c.v1 - c.v0); bool paso = u(5) < 0.20;
		double vx = (paso ? d : -d) * std::cos(th) * sp * (paso ? 0.8 : 1.0), vy = -lado * std::sin(th) * sp - (1.0 + 2.0 * u(6));
		double x0 = x + (u(7) - 0.5) * 30.0, y0 = y + (u(8) - 0.5) * 70.0, Gi = G + (u(9) - 0.3) * 30.0, px, py, nb, tx, ty, nb2;
		rebote(x0, y0, vx, vy, std::max(tau, 0.0), Gi, c.g, c.e, 0.62, 4, px, py, nb); rebote(x0, y0, vx, vy, std::max(tau - c.cola, 0.0), Gi, c.g, c.e, 0.62, 4, tx, ty, nb2);
		double k = tau / vida, par = 0.75 + 0.25 * U(H(seed, u32(F >> 1)), u32(i), 10);
		double inten = std::pow(clip01(1.0 - k), 1.1) * 3.0 * par * (1.0 - 0.22 * std::min(nb, 2.0)) * (0.6 + 0.4 * fuerza);
		double r = (c.r0 + u(11) * (c.r1 - c.r0)) * (1.0 - 0.40 * clip01(k)); rgb col = rampa(p, k * (0.8 + 0.4 * u(12)));
		if (tipo == 2 && u(13) < 0.45) col = rampa(pal(7), k);
		B.pack(px, py, tx, ty, r, col, inten, Gi, tau >= 0 && tau < vida); }
	for (int j = 0; j < c.motas; ++j) { auto w = [&](int k) { return U(seed ^ 0x5bd1e995u, u32(j), k); };      // motas / pavesas: flotan, sin rebote
		double nac = std::floor(w(0) * 6.0), tau = e2 - nac, vida = 26 + w(1) * 30, ang = (w(2) * 2 - 1) * PI, sp = 4.0 + 9.0 * w(3);
		double mvx = std::cos(ang) * sp - d * 3.0, mvy = -std::sin(ang) * sp - 1.0, sube = tipo >= 2 ? 0.75 : 0.22, x0 = x + (w(4) - 0.5) * 40, y0 = y + (w(5) - 0.5) * 60, px, py, tx, ty;
		flota(x0, y0, mvx, mvy, std::max(tau, 0.0), 0.085, sube, px, py); flota(x0, y0, mvx, mvy, std::max(tau - 1.2, 0.0), 0.085, sube, tx, ty);
		py = std::min(py, G - 4); ty = std::min(ty, G - 4);
		double k = tau / vida, tw = 0.5 + 0.5 * U(H(seed, u32(F >> 1), 77u), u32(j), 6);
		B.pack(px, py, tx, ty, (3.0 + 3.0 * w(7)) * (1.0 - 0.3 * clip01(k)), rampa(p, 0.25 + 0.6 * k), std::pow(std::sin(clip01(k) * PI), 0.8) * 2.2 * tw, G, tau >= 0 && tau < vida); }
	double fl = e2 >= 0 ? std::pow(std::max(0.0, 1.0 - e2 / 6.0), 1.5) : 0.0;
	if (fl > 0) B.raw(x, y, x, y, 24.0 + 9.0 * e2, p.c1, 0.8 * fl * fuerza, G, 0.0, 0.0, 0.46);
	if (!con_luz) return;
	B.luz_de(a0, p.luz, 2.2 * fuerza, x, y, 2.0 * fl + ((edad >= 0 && edad < c.t0) ? 0.6 : 0.0), fd);
	if (fd < 1.0) for (int q = a0; q < B.f.nquads; ++q) B.f.quads[q].i *= float(fd);
	double baja = 0.30 * fuerza * (e2 < 0 ? std::min(1.0, std::max(edad, 0.0) / 3.0) : std::max(0.0, 1.0 - e2 / 26.0));
	if (baja > 0.01 && edad >= 0) B.dip_(x, y, baja, 330.0);
}

// ---- 1b) Hadouken: ENERGIA, variante A (estallido radial + anillo de choque; sin gravedad ni rebote)
inline void energia_hadouken(builder &B, double edad, double x, double y, double d, double G, u32 seed, int F, double fuerza, double fd, bool rojo = false) {
	const pal_t &p = pal(rojo ? 9 : 0); const double t0 = 9; int a0 = B.f.nquads;
	if (edad >= 0 && edad < t0 + 2) for (int j = 0; j < 6; ++j) {
		double ph = std::fmod(edad + j * 1.37, 8.0), cyc = std::floor((edad + j * 1.37) / 8.0); u32 sd = H(seed, 31u, u32(j), I(cyc));
		double ang = U(sd, 0, 0) * 2 * PI, sp = 5.0 + 7.0 * U(sd, 0, 1), pm = std::max(ph - 1.6, 0.0);
		B.pack(x + std::cos(ang) * (44 + sp * ph), std::min(y - std::sin(ang) * (40 + sp * ph), G - 2), x + std::cos(ang) * (44 + sp * pm), std::min(y - std::sin(ang) * (40 + sp * pm), G - 2),
			2.4 + 1.6 * U(sd, 0, 2), rampa(p, ph / 8.0), 2.2 * (1 - ph / 8.0) * fuerza, G, ph < 8); }
	double e2 = edad - t0; int n = int(std::lround(32 * fuerza));
	for (int i = 0; i < n; ++i) { auto u = [&](int k) { return U(seed, u32(i), k); };
		double nac = std::floor(u(0) * 2.0), tau = e2 - nac, vida = 13.0 + 14.0 * u(1), ang = 2.0 * PI * (i + u(2)) / std::max(n, 1);
		double sp = 13.0 + 23.0 * std::pow(u(4), 1.2), kd = 0.15 + 0.07 * u(5), vx = std::cos(ang) * sp, vy = -std::sin(ang) * sp, x0 = x + std::cos(ang) * 18.0, y0 = y - std::sin(ang) * 24.0, px, py, tx, ty;
		flota(x0, y0, vx, vy, std::max(tau, 0.0), kd, 0.10, px, py); flota(x0, y0, vx, vy, std::max(tau - 2.4, 0.0), kd, 0.10, tx, ty);
		double k = tau / vida, r = (3.4 + 3.6 * u(11)) * (1.0 - 0.5 * clip01(k)), par = 0.72 + 0.28 * U(H(seed, u32(F >> 1)), u32(i), 10);
		B.pack(px, std::min(py, G - 3.0), tx, std::min(ty, G - 3.0), r, rampa(p, k * 0.75), std::pow(clip01(1.0 - k), 1.1) * 3.2 * par * (0.6 + 0.4 * fuerza), G, tau >= 0 && tau < vida); }
	static const double AN[2][3] = { { 0.0, 1.0, 1.0 }, { 3.0, 0.62, 0.4 } };      // anillo de choque: elipse vertical que se abre y se apaga
	for (int q = 0; q < 2; ++q) { double te = e2 - AN[q][0];
		if (te >= 0 && te < 16) B.anillo(x - d * 6.0, y, AN[q][1] * (34.0 + 150.0 * (1.0 - std::exp(-te / 5.5))), 0.40, 3.0 * (1.0 - 0.5 * te / 16.0), p.c1, 2.3 * AN[q][2] * std::pow(1.0 - te / 16.0, 1.4) * fuerza, G); }
	int m = int(std::lround(10 * fuerza));
	for (int j = 0; j < m; ++j) { auto w = [&](int k) { return U(seed ^ 0x5bd1e995u, u32(j), k); };      // motas de energia que suben y titilan
		double nac = std::floor(w(0) * 7.0), tau = e2 - nac, vida = 24 + w(1) * 26, ang = (w(2) * 2 - 1) * PI, sp = 4.0 + 9.0 * w(3);
		double mvx = std::cos(ang) * sp, mvy = -std::sin(ang) * sp - 1.0, x0 = x + (w(4) - 0.5) * 50, y0 = y + (w(5) - 0.5) * 70, px, py, tx, ty;
		flota(x0, y0, mvx, mvy, std::max(tau, 0.0), 0.085, 0.75, px, py); flota(x0, y0, mvx, mvy, std::max(tau - 1.2, 0.0), 0.085, 0.75, tx, ty);
		double k = tau / vida, tw = 0.45 + 0.55 * U(H(seed, u32(F >> 1), 77u), u32(j), 6);
		B.pack(px, std::min(py, G - 4), tx, std::min(ty, G - 4), (2.8 + 2.8 * w(7)) * (1.0 - 0.3 * clip01(k)), rampa(p, 0.15 + 0.5 * k), std::pow(std::sin(clip01(k) * PI), 0.8) * 2.3 * tw, G, tau >= 0 && tau < vida); }
	double fl = e2 >= 0 ? std::pow(std::max(0.0, 1.0 - e2 / 6.0), 1.5) : 0.0;
	if (fl > 0) B.raw(x, y, x, y, 24.0 + 9.0 * e2, p.c1, 0.9 * fl * fuerza, G, 0.0, 0.6, 0.46);
	B.luz_de(a0, p.luz, 2.2 * fuerza, x, y, 2.0 * fl + ((edad >= 0 && edad < t0) ? 0.6 : 0.0), fd);
	if (fd < 1.0) for (int q = a0; q < B.f.nquads; ++q) B.f.quads[q].i *= float(fd);
	double baja = 0.30 * fuerza * (e2 < 0 ? std::min(1.0, std::max(edad, 0.0) / 3.0) : std::max(0.0, 1.0 - e2 / 26.0));
	if (baja > 0.01 && edad >= 0) B.dip_(x, y, baja, 330.0);
}

// ---- 2) fuego (Yoga Fire / Yoga Flame): bolitas que saltan del quemado, caen y rebotan. cpp = cuadros por paso de juego (2; KO 3)
inline void bolitas_fuego(builder &B, double edad, double x, double y, double d, double G, u32 seed, int F, bool cin, double vxv, double vy0, double gv, double apaga, double cpp) {
	const pal_t &p = pal(3); int a0 = B.f.nquads;
	for (int i = 0; i < 24; ++i) { auto u = [&](int k) { return U(seed, u32(i), k); };
		double nac = 2.0 + std::floor(std::pow(u(0), 1.3) * 26.0), tau = edad - nac, vida = 38 + u(1) * 22, s = std::max(nac - 15.0, 0.0) / cpp, cx = x, cy = y;
		if (cin) { cx = x + 4.0 * vxv * s; cy = y - 4.0 * (vy0 * s - 0.5 * gv * s * s); }
		double lado = u(2) < 0.5 ? 1.0 : -1.0, ang = (-0.06 + 0.36 * u(3)) * PI, sp = 7.0 + 8.0 * std::pow(u(4), 1.2);
		double vx = lado * std::cos(ang) * sp + d * 1.5, vy = -std::sin(ang) * sp, x0 = cx + lado * (40.0 + 50.0 * u(5)), y0 = std::min(cy + 20.0 + (u(6) - 0.5) * 120.0, G - 8), Gi = G + (u(7) - 0.3) * 34.0;
		double px, py, nb, tx, ty, nb2; rebote(x0, y0, vx, vy, std::max(tau, 0.0), Gi, 0.50, 0.52, 0.62, 3, px, py, nb); rebote(x0, y0, vx, vy, std::max(tau - 1.7, 0.0), Gi, 0.50, 0.52, 0.62, 3, tx, ty, nb2);
		double k = tau / vida, par = 0.65 + 0.35 * U(H(seed, u32(F >> 1), 3u), u32(i), 8); bool enpiso = nb >= 3;
		double inten = clip01((1.0 - k) * 2.2) * 3.4 * par * (enpiso ? 0.8 : 1.0) * apaga, r = (9.0 + 6.5 * u(9)) * (1.0 - 0.55 * std::pow(clip01(k), 1.5));
		if (enpiso) { ty = py - (10.0 + 16.0 * par) * clip01(1.0 - k); tx = px + (par - 0.82) * 6.0; }      // rescoldo: llamita vertical que titila
		B.pack(px, py, tx, ty, r, rampa(p, k * 0.8), inten, Gi, tau >= 0 && tau < vida, 0.30, 0.30); }
	B.luz_de(a0, p.luz, 1.3);
	if (edad >= 0 && edad < 70) B.dip_(x, y, 0.24 * std::min(1.0, edad / 4.0) * std::min(1.0, (70 - edad) / 20.0) * apaga, 460.0);
}
// brasas que deja el quemado mientras vuela (emision periodica con el contador de cuadros de la ROM). atras = pasos de desfase
inline void brasas_estela(builder &B, double x, double y, double vx, double vy, double g_v, double G, u32 seed, int F, double apaga, double cpp, double atras) {
	const pal_t &p = pal(3);
	for (int j = 0; j < 10; ++j) { int fase = (F + j * 5) % 16, ciclo = (F + j * 5) / 16; u32 sd = H(seed, u32(ciclo), u32(j)); auto w = [&](int k) { return U(sd, 0, k); };
		double tau = fase, vida = 9 + w(0) * 6, s = tau / cpp + atras, bx = x - vx * s * 4.0, by = y + (vy * s + 0.5 * g_v * s * s) * 4.0;
		double px = bx + (w(1) - 0.5) * 70, py = std::min(by + (w(2) - 0.5) * 120 - 0.9 * tau, G - 2), k = tau / vida, par = 0.7 + 0.3 * w(3);
		B.pack(px, py, px + (w(5) - 0.5) * 3, py + 5.0, (2.6 + 2.6 * w(4)) * (1.0 - 0.5 * clip01(k)), rampa(p, 0.1 + 0.5 * k), clip01(1.0 - k) * 1.8 * par * apaga, G, tau < vida, 0.5, 0.25); }
}

// ---- 3) electricidad de Blanka v4 (compacta): nada pasa del area del sprite ORIGINAL + 8 px nativos (nota de test)
inline double blanka_orig(double th, double cara) {      // radio (px HD) del area original en el angulo th; cara +1 derecha, -1 izquierda
	static const double T[48] = { 45.5, 49.0, 49.0, 44.5, 47.5, 47.5, 47.0, 46.5, 46.0, 46.0, 40.0, 40.0, 40.0, 37.0, 37.5, 37.5, 40.0, 41.0, 41.0, 42.0, 42.0, 42.5, 46.0, 49.5, 50.5, 50.5, 55.0, 55.5, 55.5,
		55.5, 50.5, 50.5, 50.5, 47.5, 31.0, 31.0, 33.0, 33.0, 26.5, 27.0, 27.5, 30.0, 49.0, 57.0, 57.0, 54.5, 51.0, 46.5 };
	if (cara < 0) th = PI - th;
	double m = th; while (m < 0) m += 2.0 * PI; while (m >= 2.0 * PI) m -= 2.0 * PI; double a = m / (2.0 * PI) * 48.0; int i = int(a) % 48; double t = a - int(a);
	return 4.0 * (T[i] * (1.0 - t) + T[(i + 1) % 48] * t); }
const double BLANKA_CY = 29.0, BLANKA_MARGEN = 8.0;
inline double blanka_lim(double th, double cara) { return blanka_orig(th, cara) + 4.0 * BLANKA_MARGEN; }
inline void electricidad_blanka(builder &B, double x, double y, double cara, double G, u32 anim, int tmr, int F, double t_on, double env, u32 seed, bool celeste = false) {
	const pal_t &p = pal(celeste ? 8 : 4); int a0 = B.f.nquads;
	u32 sd = H(anim & 0xffffu, u32(tmr >> 1), seed); double fuerte = 0.70 + 0.30 * U(sd, 0, 1);
	int na = 5 + int(U(sd, 0, 2) * 2); if (U(sd, 0, 3) < 0.18) na = 3;      // cuadro "flojo" (estrobo)
	double giro = U(sd, 0, 30), giro2 = U(sd, 0, 32);
	for (int a = 0; a < na; ++a) {      // rayos gruesos: nacen repartidos por el cuerpo y llegan solo hasta el limite de alcance
		double fi = 2.0 * PI * std::fmod(a + U(sd, u32(a), 31) + giro2, double(na)) / na, ro = 0.20 + 0.50 * U(sd, u32(a), 33);
		double ox = x + std::cos(fi) * ro * blanka_orig(fi, cara), oy = std::min(y - std::sin(fi) * ro * blanka_orig(fi, cara), G - 12.0);
		double ang = 2.0 * PI * std::fmod(a + 0.15 + 0.7 * U(sd, u32(a), 4) + giro, double(na)) / na; if (std::sin(ang) < -0.45) ang = -ang;
		double t = 0;
		for (int intento = 0; intento < 2; ++intento) { t = 0.0; const double ca = std::cos(ang), sa = std::sin(ang);
			while (t < 600.0) { double qx = ox + ca * (t + 6.0) - x, qy = oy - sa * (t + 6.0) - y; if (hyp(qx, qy) > blanka_lim(std::atan2(-qy, qx), cara) - 4.0) break; t += 6.0; }
			if (t >= 80.0 || intento) break;
			ang += PI; if (std::sin(ang) < -0.45) ang = -ang; }
		double ln = t * (0.82 + 0.18 * U(sd, u32(a), 5)); segs S;
		rayo(S, ox, oy, ox + std::cos(ang) * ln, std::min(oy - std::sin(ang) * ln, G - 2.0), H(sd, u32(a)), 4, 0.24, 2, 0, G - 2);
		put_segs(B, S, p.c1, 2.4 * fuerte * env, 4.4, G); }
	for (int j = 0; j < 6; ++j) {      // ramitas que se desprenden y se apagan cerca del cuerpo: 6 ranuras de 16 cuadros de la ROM
		int ph = (F + 3 * j) % 16, cyc = (F + 3 * j) / 16; u32 s = H(seed, u32(500 + j), u32(cyc)); double vida = 10 + 4 * U(s, 0, 0);
		if (ph >= vida || ph > t_on) continue;
		double ang = (0.02 + 0.96 * U(s, 0, 1)) * PI, sp = 3.0 + 2.0 * U(s, 0, 2), r0 = 0.90 * blanka_orig(ang, cara), cx, cy;
		flota(x + std::cos(ang) * r0, y - std::sin(ang) * r0, std::cos(ang) * sp, -std::sin(ang) * sp, double(ph), 0.18, 0.4, cx, cy); cy = std::min(cy, G - 20);
		double k = ph / vida, ln = (44.0 + 20.0 * U(s, 0, 5)) * (1.0 - 0.30 * k), a2 = ang + 0.5 * PI + (U(s, 0, 6) - 0.5) * 0.8 + (U(H(s, u32(F >> 1)), 0, 6) - 0.5) * 0.35; segs S;
		rayo(S, cx - std::cos(a2) * ln * 0.5, cy + std::sin(a2) * ln * 0.5, cx + std::cos(a2) * ln * 0.5, cy - std::sin(a2) * ln * 0.5, H(s, u32(F >> 1), 7u), 3, 0.30, 1, 0, G - 2);
		put_segs(B, S, p.c1, 2.0 * std::pow(1.0 - k, 0.7) * env, 3.0, G); }
	for (int j = 0; j < 12; ++j) {      // chispas cortas: saltan del borde, frenan en 6-11 px nativos y se apagan
		int ph = (F + j * 5) % 16, cyc = (F + j * 5) / 16; u32 s = H(seed, u32(900 + j), u32(cyc)); auto w = [&](int k) { return U(s, 0, k); };
		double tau = ph, vida = 7 + 4 * w(0), fi = (-0.05 + 1.10 * w(1)) * PI, r0 = 0.92 * blanka_orig(fi, cara), x0 = x + std::cos(fi) * r0, y0 = std::min(y - std::sin(fi) * r0, G - 6.0);
		double ang = fi + (w(2) - 0.5) * 0.8, sp = 6.0 + 5.0 * w(3), px, py, tx, ty;
		flota(x0, y0, std::cos(ang) * sp, -std::sin(ang) * sp, tau, 0.24, -0.2, px, py); flota(x0, y0, std::cos(ang) * sp, -std::sin(ang) * sp, std::max(tau - 1.4, 0.0), 0.24, -0.2, tx, ty);
		double k = tau / vida;
		B.pack(px, std::min(py, G - 3.0), tx, std::min(ty, G - 3.0), 2.6 + 1.8 * w(6), rampa(p, k), std::pow(clip01(1 - k), 1.1) * 2.2 * env, G, tau < vida && tau <= t_on); }
	for (int q = a0; q < B.f.nquads; ++q) { quad &Q = B.f.quads[q]; double exc = 0;      // limite de alcance: el extremo que se sale se trae al limite y se apaga
		for (int e = 0; e < 2; ++e) { float &qx = e ? Q.xt : Q.x, &qy = e ? Q.yt : Q.y; double dx = qx - x, dy = qy - y, r = hyp(dx, dy); if (r < 1e-6) continue;
			double rl = blanka_lim(std::atan2(-dy, dx), cara); if (r > rl) { exc = std::max(exc, r - rl); qx = float(x + dx * rl / r); qy = float(y + dy * rl / r); } }
		if (exc > 0) Q.i *= float(std::max(0.0, 1.0 - exc / 8.0)); }
	if (env > 0.02) { B.light_(x, y - 60, p.luz, 2.0 * fuerte * env); B.dip_(x, y - 40, 0.22 * env, 420.0); }
}
// victima electrocutada: arco Blanka -> victima, rayos que salen de ella y chispas que caen y rebotan
inline void electrocutado(builder &B, double edad, double x, double y, double bx, double by, double G, u32 seed, int F, bool shock, bool celeste = false) {
	const pal_t &p = pal(celeste ? 8 : 4); int a0 = B.f.nquads;
	if (shock) { u32 sd = H(seed, u32(int(edad) >> 1)); segs S;
		rayo(S, bx + 50 * (x > bx ? 1 : -1), by + (U(sd, 0, 1) - 0.5) * 60, x + (U(sd, 0, 2) - 0.5) * 40, y + (U(sd, 0, 3) - 0.5) * 120, H(sd, 5u), 4, 0.24, 2, 0, G - 2);
		put_segs(B, S, p.c1, 2.4, 4.2, G);
		for (int a = 0; a < 3; ++a) { double an = (0.05 + 0.9 * ((a + U(sd, u32(a), 12)) / 3.0)) * PI, ln = 110 + 120 * U(sd, u32(a), 13), ax = x + std::cos(an) * 50, ay = y - std::sin(an) * 110; segs R;
			rayo(R, ax, std::min(ay, G - 4), ax + std::cos(an) * ln, std::max(std::min(ay - std::sin(an) * ln, G - 2), 150.0), H(sd, u32(a), 15u), 4, 0.28, 1, 0, G - 2);
			put_segs(B, R, p.c1, 2.0, 3.0, G); } }
	for (int i = 0; i < 34; ++i) { auto u = [&](int k) { return U(seed, u32(i), k); };
		double nac = i < 20 ? std::floor(u(0) * 56.0) : 60.0 + std::floor(u(0) * 3.0), tau = edad - nac, vida = 20 + 18 * u(1), ang = (0.04 + 0.92 * u(2)) * PI, sp = 7.0 + 14.0 * std::pow(u(3), 1.3);
		double x0 = x + std::cos(ang) * 50, y0 = y - std::sin(ang) * 110, Gi = G + (u(6) - 0.3) * 30, px, py, nb, tx, ty, nb2;
		rebote(x0, y0, std::cos(ang) * sp, -std::sin(ang) * sp, std::max(tau, 0.0), Gi, 0.50, 0.5, 0.6, 4, px, py, nb); rebote(x0, y0, std::cos(ang) * sp, -std::sin(ang) * sp, std::max(tau - 2.0, 0.0), Gi, 0.50, 0.5, 0.6, 4, tx, ty, nb2);
		double k = tau / vida;
		B.pack(px, py, tx, ty, 3.0 + 2.8 * u(7), rampa(p, k), std::pow(clip01(1 - k), 1.1) * 2.7 * (0.8 + 0.2 * U(H(seed, u32(F >> 1)), u32(i), 8)), Gi, tau >= 0 && tau < vida); }
	B.luz_de(a0, p.luz, 2.0, x, y, shock ? 1.4 : 0.0);
}

// ---- 4) Psycho Crusher v3: estela en doble helice + estallido de cono hueco
const double PC_EJE = 54.0, PC_CABEZA = 46.0, PC_GIRO = 0.80, PC_PIES = 62.0;
// punto de la estela nacido en el paso de vuelo b, con edad a pasos, en la hebra 0/1. v = px nativos por paso de Bison
inline void helice(double b, double a, int hebra, double xw, double yw, double d, double v, double cam, double G, double dr, double &x, double &y, double &prof) {
	double th = PC_GIRO * b + hebra * PI + 0.10 * a, ro = 22.0 + 100.0 * (1.0 - std::exp(-a / 8.0)) + dr;
	x = 4.0 * (xw - d * v * a - d * PC_PIES - cam) + d * 40.0 * (1.0 - std::exp(-a / 5.0)) + 0.22 * ro * std::cos(th);
	y = std::min(G - 4.0 * (yw + PC_EJE - 40.0) - 0.9 * ro * std::sin(th) - 0.5 * a, G - 3.0); prof = std::cos(th); }
inline void estela_psycho(builder &B, double N, double extra, double apaga, double xw, double yw, double d, double v, double cam, double G, u32 seed, int F) {
	const pal_t &pv = pal(5), &pf = pal(6); int a0 = B.f.nquads; double Ni = std::floor(N); const double VC = 24.0;
	double tw = 0.80 + 0.20 * U(H(seed, u32(F >> 1)), 0, 20);
	for (int hebra = 0; hebra < 2; ++hebra) { double x0 = 0, y0 = 0, pr0 = 0;      // 1) cintas: la helice misma (segmentos cada medio paso)
		for (int m = 0; m <= 48; ++m) { double q = 0.5 * m, bq = Ni - q, aq = q + extra, x, y, pr; helice(bq, aq, hebra, xw, yw, d, v, cam, G, 0.0, x, y, pr);
			if (m > 0 && bq >= 0.0 && aq < VC) { double k = aq / VC;
				B.raw(x0, y0, x, y, 3.4 * (1.0 - 0.55 * k) * (0.8 + 0.2 * pr), pv.c1, 1.25 * std::pow(clip01(1.0 - k), 1.2) * (0.60 + 0.40 * pr) * tw * apaga * clip01(q / 1.5), G, 1.0, 0.5, 0.40); }
			x0 = x; y0 = y; pr0 = pr; } (void)pr0; }
	for (int m = 0; m < 26; ++m) { double b = Ni - m, a = m + extra; if (b < 1) continue; int bi = int(b);      // 2) brasas: una por paso de vuelo
		auto ub = [&](int k) { return U(H(seed, u32(bi)), 0, k); }; bool naranja = (bi % 2) == 1; int hebra = (bi / 2) % 2;
		double vida = naranja ? 16.0 + 8.0 * ub(0) : 19.0 + 7.0 * ub(0); if (a >= vida) continue;
		double dr = naranja ? 14.0 + 22.0 * ub(2) : (ub(2) - 0.5) * 16.0, px, py, pr, tx, ty, pr2;
		helice(b, a, hebra, xw, yw, d, v, cam, G, dr, px, py, pr); helice(b, std::max(a - 1.6, 0.0), hebra, xw, yw, d, v, cam, G, dr, tx, ty, pr2);
		// la cola del prototipo usa el mismo paso de nacimiento con menos edad: se desplaza con Bison (N - b cambia); aqui igual
		double k = a / vida, par = 0.70 + 0.30 * U(H(seed, u32(bi), u32(F >> 1)), 0, 9);
		B.pack(px, py, tx, ty, (6.0 + 4.5 * ub(3)) * (0.75 + 0.25 * pr) * (1.0 - 0.45 * clip01(k)), naranja ? rampa(pf, k * 0.9) : rampa(pv, k * 0.8),
			clip01((1.0 - k) * 1.6) * 3.4 * (0.70 + 0.30 * pr) * par * apaga, G, true, 0.6, 0.34); }
	for (int j = 0; j < 8; ++j) { int ph = (int(Ni) + j * 5) % 12, cyc = (int(Ni) + j * 5) / 12; u32 s = H(seed, u32(700 + j), u32(cyc)); auto w = [&](int k) { return U(s, 0, k); };      // 3) chispas rapidas
		double t = ph + extra, vida = 8.0 + 4.0 * w(0), psi = (0.45 + 0.95 * w(1)) * (w(2) < 0.6 ? 1.0 : -1.0), sp = 14.0 + 12.0 * w(3);
		double x0 = 4.0 * (xw - d * v * ph - d * (PC_PIES - 30.0 + 40.0 * w(4)) - cam), y0 = G - 4.0 * (yw + PC_EJE - 40.0) - std::sin(psi) * 40.0;
		double vx = d * 11.0 - d * std::cos(psi) * sp * 0.3, vy = -std::sin(psi) * sp, px, py, tx, ty;
		flota(x0, y0, vx, vy, t, 0.16, 0.3, px, py); flota(x0, y0, vx, vy, std::max(t - 2.0, 0.0), 0.16, 0.3, tx, ty);
		double k = t / vida;
		B.pack(px, std::min(py, G - 3.0), tx, std::min(ty, G - 3.0), 3.4 + 2.2 * w(5), rampa(pv, k * 0.7), clip01(1.0 - k) * 3.2 * apaga, G, t < vida && ph <= Ni); }
	B.luz_de(a0, pv.luz, 0.9);
}
inline void impacto_psycho(builder &B, double edad, double x, double y, double d, double G, u32 seed, int F, double fuerza) {
	const pal_t &pv = pal(5), &pf = pal(6); int a0 = B.f.nquads; int n = int(std::lround(22 * fuerza));
	for (int i = 0; i < n; ++i) { auto u = [&](int k) { return U(seed, u32(i), k); };      // energia violeta rapida en cono hueco (nada sale por el eje)
		double nac = std::floor(u(0) * 3.0), tau = edad - nac, vida = 14.0 + 14.0 * u(1), phi = (0.30 + 0.95 * u(2)) * (u(3) < 0.60 ? 1.0 : -1.0);
		double sp = 20.0 + 28.0 * std::pow(u(4), 1.2), kd = 0.14 + 0.06 * u(5), vx = d * std::cos(phi) * sp, vy = -std::sin(phi) * sp, x0 = x + d * 10.0, y0 = y - std::sin(phi) * 26.0, px, py, tx, ty;
		flota(x0, y0, vx, vy, std::max(tau, 0.0), kd, 0.15, px, py); flota(x0, y0, vx, vy, std::max(tau - 3.4, 0.0), kd, 0.15, tx, ty);
		double k = tau / vida, par = 0.72 + 0.28 * U(H(seed, u32(F >> 1)), u32(i), 10);
		B.pack(px, std::min(py, G - 3.0), tx, std::min(ty, G - 3.0), (4.6 + 3.8 * u(11)) * (1.0 - 0.5 * clip01(k)), rampa(pv, k * 0.8), std::pow(clip01(1.0 - k), 1.1) * 3.8 * par * (0.6 + 0.4 * fuerza), G, tau >= 0 && tau < vida); }
	int m = int(std::lround(14 * fuerza));
	for (int j = 0; j < m; ++j) { auto w = [&](int k) { return U(seed ^ 0x2545F491u, u32(j), k); };      // brasas de fuego: mas lentas, suben y titilan
		double nac = std::floor(w(0) * 6.0), tau = edad - nac, vida = 24.0 + 16.0 * w(1), phi = (0.40 + 1.50 * w(2)) * (w(3) < 0.68 ? 1.0 : -1.0), sp = 6.0 + 10.0 * w(4);
		double vx = d * std::cos(phi) * sp, vy = -std::sin(phi) * sp, sube = 0.5 + 0.4 * w(5), x0 = x + (w(6) - 0.5) * 40.0, y0 = y - std::sin(phi) * 30.0, px, py, tx, ty;
		flota(x0, y0, vx, vy, std::max(tau, 0.0), 0.10, sube, px, py); flota(x0, y0, vx, vy, std::max(tau - 1.8, 0.0), 0.10, sube, tx, ty);
		double k = tau / vida, tw = 0.6 + 0.4 * U(H(seed, u32(F >> 1), 5u), u32(j), 7);
		B.pack(px, std::min(py, G - 3.0), tx, std::min(ty, G - 3.0), (6.5 + 4.5 * w(8)) * (1.0 - 0.5 * clip01(k)), rampa(pf, k * 0.85), clip01((1.0 - k) * 2.0) * 3.4 * tw, G, tau >= 0 && tau < vida, 0.3, 0.30); }
	if (edad >= 0 && edad < 14) B.anillo(x + d * 8.0, y, 40.0 + 150.0 * (1.0 - std::exp(-edad / 5.0)), 0.38, 3.0 * (1.0 - 0.5 * edad / 14.0), pv.c1, 2.2 * std::pow(1.0 - edad / 14.0, 1.4) * fuerza, G);
	double fl = edad >= 0 ? std::pow(std::max(0.0, 1.0 - edad / 6.0), 1.5) : 0.0;
	if (fl > 0) B.raw(x, y, x, y, 26.0 + 10.0 * edad, pv.c1, 1.0 * fl * fuerza, G, 0.0, 0.7, 0.46);
	B.luz_de(a0, pv.luz, 2.0 * fuerza, x, y, 2.2 * fl);
	double baja = 0.20 * fuerza * std::max(0.0, 1.0 - edad / 22.0);
	if (baja > 0.01 && edad >= 0) B.dip_(x, y, baja, 360.0);
}
// ============================================================================================================================
// v25h: ESTELAS DE MOVIMIENTO (port de assets\generated\estelas-movimiento-v1\codigo\estelas.py). Aire semitransparente por donde paso el
// brazo, la pierna o el cuerpo: Double Lariat y SPD de Zangief, Rolling Attack de Blanka, Spinning Bird Kick y Lightning Kick de Chun-Li.
// Igual que lo demas: funcion pura de la RAM del cuadro (fase = puntero de animacion + temporizador; posicion = velocidad o parabola), sin
// memoria, reloj ni azar. No dan luz, no bajan la exposicion y no se reflejan en el piso.
// Codificacion en quad: pl = 10 + capa (0 delante; 1 detras de P1; 2 detras de los dos; 3 detras de P2) y h = opacidad por unidad de
// intensidad (con pl >= 10 no hay halo). Exige el sombreador que entiende pl >= 10 (light_fx_shader en sf2hd.ini).
//                              ganancia grosor velo largo borde hilos      (nivel elegido por user: "marcada" 1,60 / 1 / 1 / 1 / 0 / 3, reforzada)
const est_nivel EST_LARIAT = { 2.25, 1.60, 1.35, 1.12, 0.30, 3 }, EST_SPD = { 2.00, 1.35, 1.20, 1.00, 0.22, 3 }, EST_RODADO = { 2.30, 1.60, 1.25, 1.30, 0.26, 3 },
	EST_SBK = { 2.20, 1.42, 1.35, 1.00, 0.50, 3 }, EST_RAFAGA = { 1.95, 1.25, 1.25, 1.00, 0.42, 3 };
struct estelas_t {
	builder &B; const double G, cam; const est_nivel N; const double fuerza;
	double x0 = 0, c = 1; int jug = 0;      // espejo: x pantalla = x0 + c * x ; jug = atacante (capa "detras de el")
	estelas_t(builder &b, double g, double cm, const est_nivel &n, double f) : B(b), G(g), cam(cm), N(n), fuerza(f) {}
	static double suave(double x) { x = clip01(x); return x * x * (3.0 - 2.0 * x); }
	static double perfil(double s, double cab, double pot) { return suave(s / cab) * std::pow(clip01(1.0 - s), pot); }
	enum { NMAX = 40 };
	double px[NMAX], py[NMAX], pr[NMAX], pi[NMAX]; int cp[NMAX];      // n + 1 puntos; cp[k] = capa del tramo k (1 = detras del atacante)
	// polilinea -> capsulas. Cada una se recorta 0,83 r por extremo: las puntas gaussianas vecinas suman 1 (sin cuentas brillantes)
	void cinta(int n, const rgb &col, double op = 1.1) {
		const double mx = std::max(col.r, std::max(col.g, col.b));
		for (int k = 0; k < n; ++k) { const double xa = px[k], ya = py[k], xb = px[k + 1], yb = py[k + 1], L = hyp(xb - xa, yb - ya) + 1e-6, rm = 0.5 * (pr[k] + pr[k + 1]), t = std::min(0.83 * rm / L, 0.49);
			double im = 0.5 * (pi[k] + pi[k + 1]) * std::min(1.0, 0.35 + 0.65 * L / (1.67 * rm)) * suave((0.5 * (ya + yb) - 95.0) / 80.0);      // 95..175: bajo el marcador se apagan
			if (!(im > 0.012) || rm <= 0.3) continue;
			const double dx = xb - xa, dy = yb - ya; const int capa = cp[k] == 1 ? 1 + 2 * jug : cp[k];
			B.raw(x0 + c * (xb - dx * t), std::min(yb - dy * t, G + 14.0), x0 + c * (xa + dx * t), std::min(ya + dy * t, G + 14.0), rm, col, im * fuerza, G, 10.0 + capa, 0.0, op * mx); } }
	// borde: la misma linea, mas ancha y solo opaca (oscurece un poco lo de detras): hace legible el hilo claro sobre fondos claros
	void hilo(int n, const rgb &col, const rgb &sombra) {
		if (N.borde > 0) { double r0[NMAX], i0[NMAX]; for (int k = 0; k <= n; ++k) { r0[k] = pr[k]; i0[k] = pi[k]; pr[k] = pr[k] * 1.7 + 2.5; pi[k] = std::min(pi[k], 1.4) * N.borde; }
			cinta(n, sombra, 1.0 / std::max(sombra.r, std::max(sombra.g, sombra.b)));
			for (int k = 0; k <= n; ++k) { pr[k] = r0[k]; pi[k] = i0[k]; } }
		cinta(n, col); }
	// arco de elipse horizontal: la mano / el pie en th_cab y la estela por donde paso. sen(th) > 0 = lado cercano (delante del cuerpo)
	void aro(double cy, double a, double b, double th_cab, double largo, double r, double i, const rgb &col, const rgb *sombra, int n, double frente, double dy, double ro, double pot) {
		double sn0 = 0; for (int k = 0; k <= n; ++k) { const double s = double(k) / n, th = th_cab + s * largo, sn = std::sin(th), prof = 0.80 + 0.20 * sn;
			px[k] = a * ro * std::cos(th); py[k] = cy + dy + b * ro * sn; pr[k] = r * prof * (1.0 - 0.45 * s); pi[k] = i * prof * perfil(s, 0.10, pot) * (sn > 0 ? frente : 1.0);
			if (k) cp[k - 1] = 0.5 * (sn + sn0) < 0 ? 1 : 0; sn0 = sn; }
		if (sombra) hilo(n, col, *sombra); else cinta(n, col); }
	void giro(double cy, double a, double b, double th0, double th1, double largo, const rgb &fino, const rgb &velo, const rgb &sombra, double k, double frente) {
		static const double H[3][5] = { { -15.0, 1.00, 1.00, 3.4, 0.95 }, { 13.0, 0.955, 0.80, 2.8, 0.75 }, { -2.0, 0.885, 0.62, 2.4, 0.60 } };      // dy, radio, largo, grosor, intensidad
		const double g = N.g * k;
		for (int e = 0; e < 2; ++e) { const double th = e ? th1 : th0; aro(cy, a, b, th, largo * 0.86, 26.0, 0.22 * g * N.velo, velo, 0, 7, frente, 0.0, 0.93, 1.1);
			for (int q = 0; q < N.hilos; ++q) aro(cy, a, b, th, largo * H[q][2] * N.largo, H[q][3] * N.r, H[q][4] * g, fino, &sombra, 12 - 2 * q, frente, H[q][0], H[q][1], 1.4); } }
};
// datos del atacante leidos de la RAM. L = pasos de juego entre este cuadro de RAM y el cuadro presentado (lag menos el congelado del golpe)
struct est_ram { int anim, f4, tmr, x, y, vx, vy, hs; double L, lag, c; };
// ---- HADOUKEN ROJO. La ROM lo decide al crear el proyectil (0x317DE, tipo 0, igual para Ryu y Ken): si el numero al azar (0x344) sale 0,
// ranura +0x13 = 1 y +0x16 = 15 (paleta de fuego en vez de la 14). Mientras la ranura esta viva manda +0x13. Al soltarla la ROM borra +0x13 pero
// no +0x16, asi que la ranura ya suelta todavia dice que era roja. Funcion pura de la RAM del cuadro (rollback).
// v30: un Hadouken azul tampoco borra el +0x16, asi que tras uno rojo en el mismo asalto y ranura el estallido azul salia rojo. En la RAM no queda otra
// senal: el adaptador apunta, mientras el proyectil vive, su color (azules, un bit por ranura) y cual es la ultima ranura de cada jugador (viejas = las demas).
// Con las dos mascaras a 0 (sin apuntes, p. ej. tras cargar un estado) decide solo la RAM, como antes.
template <class R8> bool hadouken_rojo(R8 &r8, u32 s, unsigned azules) { return r8(s + 0x16) == 0 && r8(s + 0x17) == 15 && (r8(s) ? r8(s + 0x13) == 1 : !(azules >> ((0xff98b6u - s) / 0xc0u) & 1u)); }
}      // namespace detail

// Estallido de un Hadouken en la x de mundo wx: es rojo si la ranura de proyectil de Ryu o Ken mas cercana (en su impacto o ya suelta) era roja.
template <class R8> bool impacto_rojo(R8 &r8, double x_pant, unsigned azules, unsigned viejas) {
	using namespace detail; auto r16 = [&](u32 a) { return (int(r8(a)) << 8) | int(r8(a + 1)); };
	const double wx = x_pant + std::int16_t(r16(0xff8bc4u)); double mejor = 1e9; u32 cual = 0;
	for (int k = 0; k < 8; ++k) { const u32 s = 0xff98b6u - u32(k) * 0xc0u; const int ow = r16(s + 0x26); const int c = ow == 0x83be ? r8(0xff864fu) : (ow == 0x86be ? r8(0xff894fu) : -1);
		if ((c != 0 && c != 4) || (r8(s) && r8(s + 2) < 4) || (viejas >> k & 1u)) continue;
		const double d = std::fabs(std::int16_t(r16(s + 6)) - wx); if (d < mejor) { mejor = d; cual = s; } }
	return cual && mejor < 110.0 && hadouken_rojo(r8, cual, azules); }

// v28b: reparto de los creditos (2/6/6, personaje en 0xFF89D9), turno de Ryu: su Hadouken contra el barril es siempre el rojo, pero esa escena no usa las
// ranuras de proyectil y la ROM pinta el estallido azul. user lo quiere rojo.
template <class R8> bool creditos_ryu(R8 &r8) { auto r16 = [&](std::uint32_t a) { return (int(r8(a)) << 8) | int(r8(a + 1)); };
	return r16(0xff8000u) == 2 && r16(0xff8004u) == 6 && r16(0xff8008u) == 6 && r8(0xff89d9u) == 0; }

// ---- v30h: APUNTES DE ESTALLIDO. Las particulas de un proyectil bloqueado o que choca con otro duran mas que lo que la ROM recuerda del golpe:
// al chocar suelta la ranura en 1 cuadro, y el objeto del estallido (animacion 0290A2 energia, 02911E fuego; 5 cuadros por dibujo) vive solo 16-21.
// El anfitrion llama a apuntar() en cada cuadro emulado, tambien en los que el rollback recalcula, y aqui queda EL CUADRO DE JUEGO (contador 0xFF82F9)
// en que nacio cada estallido. La edad sale de restar contadores, asi que al volver atras el apunte se corrige o desaparece solo. No toca la partida.
struct nota { bool vivo = false, rojo = false, golpe = false, bloqueo = false; std::uint8_t f0 = 0, duenio = 0; int tipo = 0, ch = -1, x = 0, y = 0, xo = 0; double d = 1; std::uint32_t obj = 0; };
struct notas { nota n[8]; std::uint8_t F = 0; bool hay = false; };
template <class R8> void apuntar(R8 &&r8, notas &N) {
	using namespace detail; auto r16s = [&](u32 a) { return int(std::int16_t((int(r8(a)) << 8) | int(r8(a + 1)))); };
	const std::uint8_t F = std::uint8_t(r8(0xff82f9u)); const int salto = std::int8_t(F - N.F);
	if (!N.hay || salto > 1 || salto < -40) for (auto &q : N.n) q.vivo = false;      // otro momento de la partida (estado cargado, otra pelea)
	N.F = F; N.hay = true;
	// edad del objeto del estallido (0..14: tres dibujos de 5 cuadros), -1 si no lo es
	auto edad_obj = [&](u32 b) { if (r8(b) != 1 || r8(b + 2) != 2 || r8(b + 0x1a) != 0 || r8(b + 0x1b) != 2) return -1; const int an = (int(r8(b + 0x1c)) << 8) | int(r8(b + 0x1d)), t = r8(b + 0x19);
		const int q = an >= 0x911e ? an - 0x911e : an - 0x90a2; return q < 0 || q > 0x30 || q % 0x18 || t < 1 || t > 5 ? -1 : q / 0x18 * 5 + 5 - t; };
	for (auto &q : N.n) if (q.vivo) { const int e = std::int8_t(F - q.f0); if (e <= 0 || e > 75 || (e <= 14 && (edad_obj(q.obj) != e || r16s(q.obj + 6) != q.xo))) q.vivo = false; }
	for (u32 b = 0xffc136u; b <= 0xffd7b6u; b += 0xc0u) { const int e = edad_obj(b); if (e < 0 || e > 2) continue;
		const std::uint8_t f0 = std::uint8_t(F - e); bool ya = false; for (auto const &q : N.n) ya = ya || (q.vivo && q.obj == b && q.f0 == f0); if (ya) continue;
		const int xo = r16s(b + 6), cara = r8(b + 0x12); u32 s = 0; int mejor = 71;      // el proyectil que revienta: su ranura sigue activa (fase 4 golpe, 6 choque) el cuadro en que nace el estallido
		for (int k = 0; k < 8; ++k) { const u32 q = 0xff98b6u - u32(k) * 0xc0u; const int ow = r16s(q + 0x26) & 0xffff; if ((ow != 0x83be && ow != 0x86be) || !r8(q) || r8(q + 0x12) != cara) continue;
			const int an = (int(r8(q + 0x1b)) << 16) | (int(r8(q + 0x1c)) << 8) | int(r8(q + 0x1d)); const bool llama = r8(q + 2) == 2 && an >= 0x0329ae && an < 0x033560; if (r8(q + 2) < 4 && !llama) continue;      // el Yoga Flame no revienta: sigue vivo mientras toca al rival
			const int dx = std::abs(r16s(q + 6) - xo); if (dx > 40 && !llama) continue; if (dx < mejor) { mejor = dx; s = q; } }
		if (!s) continue;
		const int j = (r16s(s + 0x26) & 0xffff) == 0x86be, ch = r8(j ? 0xff894fu : 0xff864fu); const int tipo = ch == 0 || ch == 4 ? 0 : (ch == 3 ? 1 : (ch == 9 ? 2 : (ch == 7 ? 3 : -1))); if (tipo < 0) continue;
		nota *p = &N.n[0]; int viejo = -1; for (auto &q : N.n) { const int v = q.vivo ? std::int8_t(F - q.f0) : 999; if (v > viejo) { viejo = v; p = &q; } }
		const u32 vb = j ? 0xff83beu : 0xff86beu; const int react = r8(vb + 0x4b); const bool toca = r8(vb + 0x71) == 1 && r8(vb + 0x47) > 0 && std::abs(r16s(vb + 6) - xo) <= 110;
		p->vivo = true; p->rojo = tipo == 0 && r8(s + 0x13) == 1; p->bloqueo = toca && (react == 6 || react == 8); p->golpe = toca && !p->bloqueo; p->f0 = f0; p->duenio = std::uint8_t(j); p->tipo = tipo; p->ch = ch;
		p->x = xo; p->y = r16s(b + 10); p->xo = xo; p->d = cara ? 1.0 : -1.0; p->obj = b; }
}
// apunte del estallido que se dibuja en la x nativa de pantalla ix (volteo = su dibujo mira a la derecha): de quien era el proyectil, sin adivinarlo por la distancia a los jugadores
template <class R8> const nota *nota_en(R8 &&r8, const notas *N, double ix, bool volteo) { if (!N) return nullptr;
	const double wx = ix + std::int16_t((int(r8(0xff8bc4u)) << 8) | int(r8(0xff8bc5u))); const int F = r8(0xff82f9u); const nota *p = nullptr; double mejor = 40.0;
	for (auto const &q : N->n) { if (!q.vivo) continue; const int e = std::int8_t(std::uint8_t(F) - q.f0); if (e < 0 || e > 32) continue; const double c = std::fabs(q.x - wx) + (volteo == (q.d > 0) ? 0.0 : 12.0); if (c < mejor) { mejor = c; p = &q; } }
	return p; }

// ---- EVENTOS: de la RAM del cuadro a las primitivas. r8(addr) lee un byte de la RAM principal (solo lectura).
// G = linea de plantas (px HD); cam = camara del cuadro PRESENTADO (px nativos): x pantalla = x mundo - cam.
template <class R8> void events(R8 &&r8, double G, double cam, const params &P, frame &out) {
	using namespace detail;
	auto r16 = [&](u32 a) { return (int(r8(a)) << 8) | int(r8(a + 1)); };
	auto r16s = [&](u32 a) { return int(std::int16_t(r16(a))); };
	auto r24 = [&](u32 a) { return (u32(r8(a + 1)) << 16) | (u32(r8(a + 2)) << 8) | u32(r8(a + 3)); };      // puntero de animacion (+0x1A, 32 bits): 24 bits bajos
	const u32 PB[2] = { 0xff83beu, 0xff86beu }, PC[2] = { 0xff864fu, 0xff894fu }, SLOWMO = 0xff82e2u, FRAMEC = 0xff82f9u, SLOT0 = 0xff98b6u, SLOT_SZ = 0xc0u;
	enum { O_ST = 0x03, O_F4 = 0x04, O_F5 = 0x05, O_X = 0x06, O_Y = 0x0a, O_YF = 0x0c, O_CARA = 0x12, O_TMR = 0x19, O_ANIM = 0x1a, O_SHOCK = 0x1e, O_HP = 0x2a, O_VX = 0x3c, O_VY = 0x3e, O_G = 0x42,
		O_HSTOP = 0x47, O_REACT = 0x4b, O_PROY = 0x71, O_ENV = 0x99, O_RESTO = 0x97, O_TON = 0xa9, O_PCC = 0xab, O_MAQ = 0x81 };
	// v25p (nota 43): los ataques especiales de la MAQUINA van en el estado 10 (los de un jugador, en el 12), con las mismas animaciones y otras cuentas
	const bool humano[2] = { r8(0xff864cu) != 0, r8(0xff894cu) != 0 };
	auto especial = [&](int j) { const int e = r8(PB[j] + O_ST); return e == 12 || (e == 10 && !humano[j]); };
	builder B(out); const int F = r8(FRAMEC); const double lag = P.emparejada ? 0.0 : double(P.lag);
	auto pant_x = [&](double wx) { return 4.0 * (wx - cam); }; auto pant_y = [&](double wy) { return G - 4.0 * (wy - 40.0); };
	auto info = [&](int tipo, int jugador, double edad) { if (out.ninfo < MAX_INFO) { info_t &q = out.info[out.ninfo++]; q.tipo = tipo; q.jugador = jugador; q.edad = float(edad); } };
	// pasos de juego desde que la victima despego (fase 4), de su altura y velocidad (nota del motor)
	struct vuelo_t { double t, vx, vy, g, y; };
	auto vuelo = [&](u32 vb) { vuelo_t o; o.y = r16s(vb + O_Y) + r8(vb + O_YF) / 256.0; o.vy = r16s(vb + O_VY) / 256.0; o.g = r16s(vb + O_G) / 256.0; o.vx = r16s(vb + O_VX) / 256.0; o.t = 0.0;
		if (o.g > 0.01) { double h = o.y - 56.0, b = o.vy - 0.5 * o.g, dsc = b * b + 2.0 * o.g * h; o.t = dsc > 0 ? std::max(0.0, (-b + std::sqrt(dsc)) / o.g) : 0.0; }
		return o; };
	// ---- v30h: proyectil bloqueado o que choca con otro (el que acierta lleva su efecto con la victima, abajo)
	if (P.ap) for (auto const &q : P.ap->n) { if (!q.vivo || q.golpe) continue;
		if (!(q.tipo == 0 ? P.hadouken : (q.tipo == 1 ? P.sonic : (q.tipo == 2 ? P.tiger : P.yoga)))) continue;
		const double edad = double(std::int8_t(std::uint8_t(F) - q.f0)) - lag, fuerza = q.tipo == 3 ? 1.6 : (q.bloqueo ? 0.75 : 0.8); if (edad < 0) continue;      // en un choque revientan las dos bolas en el mismo sitio; el fuego lleva pocas chispas (12), por eso va mas fuerte
		const double ix = pant_x(q.x), iy = pant_y(q.y); const u32 seed = H(0xA512u, q.duenio, u32(q.x), u32(q.f0));
		if (q.tipo == 0) energia_hadouken(B, edad, ix, iy, q.d, G, seed, F, fuerza, 1.0, q.rojo); else chispas_impacto(B, q.tipo, edad, ix, iy, q.d, G, seed, F, fuerza, true, 1.0);
		info((q.tipo == 0 ? EV_HADOUKEN : (q.tipo == 1 ? EV_SONIC : (q.tipo == 2 ? EV_TIGER : EV_FUEGO))) | EV_BLOQUEO, 1 - q.duenio, edad); }
	int elec_q[2] = { -1, -1 }; double elec_x[2] = { 0, 0 }, elec_c[2] = { 1, 1 };      // v25h: que jugador es un Blanka electrificado en este cuadro
	for (int v = 0; v < 2; ++v) {
		const u32 vb = PB[v], ab = PB[1 - v]; const int st = r8(vb + O_ST), react = r8(vb + O_REACT), chv = r8(PC[v]), cha = r8(PC[1 - v]);
		const int f4 = r8(vb + O_F4), f5 = r8(vb + O_F5), hs = r8(vb + O_HSTOP), S = r8(SLOWMO); const bool ko = r16s(vb + O_HP) < 0;
		const double vwx = r16s(vb + O_X); const double d = r16s(ab + O_X) <= vwx ? 1.0 : -1.0;
		const u32 vanim = r24(vb + O_ANIM); const bool golpeado = st == 14 || ko;
		const double S0 = ko ? 180.0 : 60.0, cpp = ko ? 3.0 : 2.0;      // camara lenta tras el golpe: cuenta y cuadros por paso de juego
		// ---- proyectiles y fuego: la victima lleva la marca de "golpeado por proyectil" (+0x71)
		int tipo = -1; if (cha == 0 || cha == 4) tipo = 0; else if (cha == 3) tipo = 1; else if (cha == 9) tipo = 2; else if (cha == 7) tipo = 3;
		bool on = tipo == 0 ? P.hadouken : (tipo == 1 ? P.sonic : (tipo == 2 ? P.tiger : (tipo == 3 ? P.yoga : false)));
		// reaccion (+0x4B) con proyectil: 20 de pie o agachado, 18 en el aire, 24 quemado, 6 / 8 bloqueado de pie / agachado. Con la marca
		// +0x71 basta: cualquier otra reaccion a un proyectil se trata como golpe.
		if (on && golpeado && r8(vb + O_PROY) == 1) do {
			const bool bloqueo = react == 6 || react == 8, fuego = !bloqueo && (react == 24 || (tipo == 3 && react == 20));
			const bool quemado = vanim >= 0x003bf6u && vanim < 0x003d16u;      // animacion de quemado (comun a todos los personajes)
			if (bloqueo && P.ap) break;      // v30h: los bloqueados van con los apuntes (abajo): aqui se cortaban a los 2 cuadros de reventar, al acabar la pausa del golpe
			double edad;
			if (f4 == 0 && hs == 14) edad = 0.0; else if (hs > 0) edad = 15.0 - hs; else if (bloqueo) break; else if (S > 0) edad = 15.0 + (S0 - S);
			else if (fuego && f5 == 4 && quemado) edad = 15.0 + S0 + (vuelo(vb).t - (ko ? 48.0 : 30.0)); else break;
			edad -= lag;
			// punto de impacto: restos de la ranura del proyectil del atacante (ya inactiva o en sus cuadros de impacto)
			bool rp = false; double rx = 0, ry = 0; u32 rs = 0;
			for (int k = 0; k < 8 && !rp; ++k) { u32 s = SLOT0 - u32(k) * SLOT_SZ; if (u32(r16(s + 0x26)) != (ab & 0xffffu) || (tipo == 0 && (P.viejas >> k & 1u))) continue;
				int act = r8(s), sst = r8(s + 2); if (act && sst < 4) continue;
				int x = r16s(s + O_X), y = r16s(s + O_Y); if (std::abs(x - int(vwx)) > 110 || y < 40 || y > 200) continue;
				rp = true; rx = x; ry = y; rs = s; }
			double ix, iy; if (rp) { ix = pant_x(rx) + d * 44.0; iy = pant_y(ry); } else { ix = pant_x(vwx) - d * 40.0; iy = pant_y(96.0); }      // respaldo: delante del pecho
			// semilla del evento: datos fijos mientras dura (restos de la ranura; sin ranura, la vida de la victima tras el golpe)
			u32 seed = (rp || P.proto) ? H(0xA511u, u32(v), I(rp ? rx : vwx), I(rp ? ry : 0)) : H(0xA511u, u32(v), u32(r16s(vb + O_HP)), 1u);
			if (fuego) {
				vuelo_t w = { 0.0, 0.0, 0.0, 0.0, 56.0 }; const bool aire = f5 == 4; if (aire) w = vuelo(vb);
				double bx = pant_x(vwx - w.vx * w.t), by = pant_y(56.0 + 46.0), apaga = 1.0;      // cuerpo donde se quemo (posicion de despegue)
				if (aire && S == 0 && w.g > 0.01) { double resta = (w.vy + std::sqrt(std::max(w.vy * w.vy + 2.0 * w.g * (w.y - 40.0), 0.0))) / w.g; apaga = std::min(1.0, resta / 8.0); }
				if (edad >= 0) {
					bolitas_fuego(B, edad, bx, by, d, G, seed, F, aire, w.vx, w.vy + w.g * w.t, w.g, apaga, cpp);
					chispas_impacto(B, 3, edad, ix, iy, d, G, seed ^ 0x77u, F, 0.8, false, 1.0);
					if (aire) brasas_estela(B, pant_x(vwx), pant_y(w.y + 46.0), w.vx, w.vy, w.g, G, seed, F, apaga, cpp, lag / cpp);
					info(EV_FUEGO, v, edad); }
			} else if (edad >= 0) {
				double fuerza = bloqueo ? 0.4 : 1.0, fd = (bloqueo || edad + lag < 15.0) ? 1.0 : clip01((57.0 - lag - edad) / 10.0);      // el tambaleo acaba con la cuenta en 18 (RAM): ahi ya esta apagado
				if (fd > 0) { if (tipo == 0) energia_hadouken(B, edad, ix, iy, d, G, seed, F, fuerza, fd, rp && hadouken_rojo(r8, rs, P.azules)); else chispas_impacto(B, tipo, edad, ix, iy, d, G, seed, F, fuerza, true, fd);
					info((tipo == 0 ? EV_HADOUKEN : (tipo == 1 ? EV_SONIC : EV_TIGER)) | (bloqueo ? EV_BLOQUEO : 0), v, edad); }
			}
		} while (false);
		// ---- victima electrocutada (reaccion 26, Blanka)
		if (P.blanka && st == 14 && react == 26 && cha == 2) do {
			const bool shock = f5 == 0 && hs == 14; double edad, t = 0.0, vx = 0.0;
			if (shock && f4 == 0) break;      // primer cuadro: el contador +0x1E aun no esta puesto
			else if (shock) edad = 60.0 - r8(vb + O_SHOCK);
			else if (f4 == 6 && f5 == 2) edad = 60.0;      // cuadro de despegue
			else if (f4 == 6 && f5 == 4) { vuelo_t w = vuelo(vb); t = w.t; vx = w.vx; edad = 61.0 + t; }
			else break;
			if (edad - lag < 0 || edad >= 100) break;
			edad -= lag;
			double x = pant_x(vwx - vx * t), y = pant_y(40.0 + 46.0), bx = pant_x(r16s(ab + O_X)), by = pant_y(40.0 + 36.0);
			electrocutado(B, edad, x, y, bx, by, G, P.proto ? H(0xE1ECu, u32(v), I(shock ? vwx : double(int(vwx - vx * t)))) : H(0xE1ECu, u32(v), u32(r16s(vb + O_HP))), F, shock && edad < 58, P.celeste[1 - v]);
			info(EV_ELECTROCUTADO, v, edad);
		} while (false);
		// ---- atacante: electricidad de Blanka (este jugador)
		// v25k (nota 25): 1) la electricidad son TRES ataques con la misma forma (13 pasos de 0x18): punetazo debil 0598B6 (4 cuadros por paso),
		// medio 0599F2 (2) y fuerte 059B2E (1). Hasta la v25j solo se reconocia el debil: con medio y fuerte no habia rayos ni luz, en los dos colores.
		// +0x99/+0x9A, +0x9B/+0x9C y +0x9D/+0x9E = plazo y cuenta de pulsaciones de cada boton (el plazo vuelve a empezar solo); +0x97 = lo que le queda
		// al ataque en la fase 4. 2) el final va con el DIBUJO, que llega "lag" cuadros despues que la RAM: cola = cuadros desde el final, sin memoria.
		int cola = -1; const int vtmr = r8(vb + O_TMR); const bool elec_ram = especial(v) && vanim >= 0x0598b6u && vanim < 0x059c66u, maq = st == 10;      // v25p: la maquina no pulsa: +0x81 = cuadros que le quedan (64 -> 0)
		const u32 fza = elec_ram ? (vanim - 0x0598b6u) / 0x13cu : 0u; const int plazo = maq ? r8(vb + O_MAQ) : f4 == 4 && r8(vb + O_ENV + 1 + 2 * fza) == 0 ? r8(vb + O_RESTO) : r8(vb + O_ENV + 2 * fza);
		if (P.blanka && chv == 2 && !P.proto) {
			if (elec_ram && f4 == 6) cola = 1;
			else if (st == 0 && vanim == 0x059f2au && 7 - vtmr >= 0 && 7 - vtmr < lag && P.elec_dib[v]) cola = 2 + 7 - vtmr;      // levantarse: 7 pasos, y el dibujo aun es el electrico
			else if (!humano[v] && st == 2 && r8(vb + O_MAQ) == 0 && P.elec_dib[v]) cola = vanim == 0x059f8eu ? 3 - vtmr : ((vanim == 0x059fa6u || vanim == 0x059ff2u) && vtmr == 2 ? 3 : -1); }      // v25p: la maquina pasa a agacharse
		if (P.blanka && chv == 2 && (elec_ram || cola >= 0)) {
			double t_on = (maq ? 64.0 - std::min(64, plazo) : f4 == 2 ? double(255 - r8(vb + O_TON)) : 999.0) - (P.proto ? 0.0 : lag), env = std::min(1.0, (plazo + (P.proto ? 0.0 : lag)) / 9.0); if (cola >= 0) env = 0.40 - 0.07 * cola;
			u32 ritmo = vanim; int rtmr = vtmr; if (fza == 1) rtmr = 0; else if (fza == 2) { rtmr = 0; ritmo = 0x059b2eu + 0x18u * (((vanim - 0x059b2eu) / 0x18u + 1) / 2); }      // el dibujo de los rayos cambia cada 2 cuadros, como en el debil
			if (t_on >= 0) { double cara = r8(vb + O_CARA) ? 1.0 : -1.0;
				electricidad_blanka(B, pant_x(vwx), pant_y(40.0 + BLANKA_CY), cara, G, ritmo, rtmr, F, t_on, env, H(0xB1Au, u32(v)), P.celeste[v]);
				elec_q[v] = 1; elec_x[v] = pant_x(vwx); elec_c[v] = cara; info(EV_BLANKA, v, t_on); }
		}
	}
	// ---- v25h: menos halo encima del cuerpo de Blanka (el halo de los rayos es opaco y tapaba el dibujo). Solo los rayos (pl = 1) del cuadro
	// en que Blanka esta electrificado; en el borde de la silueta (ro = 1) siguen vivos.
	if (P.elec > 0) for (int v = 0; v < 2; ++v) if (elec_q[v] > 0) {
		static const double E[2][4] = { { 0.17, 0.36, 0.92, 0.92 }, { 0.07, 0.28, 0.72, 0.80 } };      // halo dentro, halo en el borde, intensidad dentro, grosor dentro
		const double *e = E[P.elec > 1 ? 1 : 0], ex = elec_x[v], ey = pant_y(40.0 + BLANKA_CY);
		for (int q = 0; q < B.f.nquads; ++q) { quad &Q = B.f.quads[q]; if (!(Q.pl > 0.5f)) continue;
			double mx = 0.5 * (double(Q.x) + Q.xt) - ex, my = ey - 0.5 * (double(Q.y) + Q.yt), k = clip01((hyp(mx, my) / blanka_orig(std::atan2(my, mx), elec_c[v]) - 0.70) / 0.30); k = k * k * (3.0 - 2.0 * k);
			Q.h = float(e[0] + (e[1] - e[0]) * k); Q.i *= float(e[2] + (1.0 - e[2]) * k); Q.r *= float(e[3] + (1.0 - e[3]) * k); } }
	// ---- v25h: ESTELAS de movimiento (atacante en estado 12, por la animacion exacta de cada ataque)
	if (P.estelas > 0) for (int a = 0; a < 2; ++a) {
		const u32 ab = PB[a], vb = PB[1 - a]; const int ch = r8(PC[a]); const bool hum = humano[a]; if (ch != 6 && ch != 2 && ch != 5 && ch != 1 && ch != 3) continue;
		// v25p (nota 44): caida del Rolling Attack: estado 4 durante 6 pasos (+0x1E = 6..1) sin avance y con la velocidad final del rebote (o sin ella si fallo)
		const int avy0 = r16s(ab + O_VY), ag = r16s(ab + O_G); int posa = ch == 2 && r8(ab + O_ST) == 4 && r24(ab + O_ANIM) == 0x05a8f2u && r16s(ab + O_VX) == 0 && ((avy0 == -2560 && ag == 128) || (avy0 == 0 && ag == 0)) ? r8(ab + O_SHOCK) : 0; if (posa > 6) posa = 0;
		if (!especial(a) && !posa) continue;
		if (r16s(ab + O_HP) < 0 || ((ch == 5 || ch == 6) && r16s(vb + O_HP) < 0)) continue;      // KO: sin estelas (el que cae conserva el estado 12 y la camara va lenta). v25p: el Rolling que gana sigue rodando y la conserva. v26: tambien Honda y Guile
		est_ram R; R.anim = int(r24(ab + O_ANIM)); R.f4 = r8(ab + O_F4); R.tmr = r8(ab + O_TMR); R.x = r16s(ab + O_X); R.y = r16s(ab + O_Y); R.vx = r16s(ab + O_VX); R.vy = r16s(ab + O_VY); R.hs = r8(ab + O_HSTOP);
		R.lag = lag; R.c = r8(ab + O_CARA) ? 1.0 : -1.0; { const int vhs = r8(vb + O_HSTOP);
			R.L = lag <= 0 ? 0.0 : (R.hs > 0 ? std::max(0.0, lag - (14.0 - R.hs)) : ((r8(vb + O_ST) == 14 && vhs > 0 && vhs < lag) ? std::max(0.0, lag - 1.0 - vhs) : lag)); }
		const double c = R.c;
		static const rgb ZF = L(255, 244, 226), ZV = L(238, 178, 140), SF = L(255, 240, 220), SV = L(240, 150, 105), BF = L(248, 246, 96), BV = L(132, 222, 48), CF = L(240, 250, 255), CV = L(120, 190, 255);
		static const rgb ZS = L(58, 34, 22), BS = L(20, 44, 10), CS = L(14, 46, 104);      // bordes oscuros
		// ---- v26: HONDA (Hundred Hand Slap y Sumo Headbutt) y GUILE (Flash Kick, solo si P.flash)
		if (ch == 1 || ch == 3) {
			static const rgb HF = L(255, 248, 232), HV = L(255, 112, 60), HS = L(66, 20, 14), PV = L(214, 178, 138), PF = L(246, 226, 198), PA = L(255, 172, 112);
			const bool cpu = r8(ab + O_ST) == 10; const int vhs = r8(vb + O_HSTOP); const bool ko = r16s(vb + O_HP) < 0;
			// bocanada redonda, blanda y opaca (polvo); se apaga antes de llegar al marcador
			auto bola = [&](double x, double y, double r, const rgb &col, double i, double op, int capa) { i *= estelas_t::suave((y - r - 105.0) / 70.0); if (i < 0.012 || r < 1) return;
				B.raw(x + 0.5, y, x - 0.5, y, r, col, i * P.estelas, G, 10.0 + (capa == 1 ? 1 + 2 * a : capa), 0.0, op); };
			// KO: el efecto sigue y se apaga solo. Tras el congelado hay dos pasos seguidos y luego camara lenta (SLOWMO 180..1): un paso cada 3 cuadros
			if (ko) { const int SL = r8(SLOWMO); if (R.hs == 0) R.L = std::min(lag, vhs > 0 ? std::max(0.0, 2.0 - vhs) : (SL >= 179 ? 2.0 : (SL > 0 ? 1.0 : lag))); }
			else if (R.hs == 0 && r8(vb + O_ST) == 14 && lag > 0) {      // pasos dados desde que acabo el congelado del golpe (si no, la estela da un salto atras de un cuadro)
				if (ch == 3 && vhs == 0 && r8(vb + O_F4) == 2 && r8(vb + O_F5) == 4) R.L = std::min(R.L, vuelo(vb).t + 1.0); else if (ch == 3 && vhs > 0) R.L = 0.0;
				else if (ch == 1 && R.f4 == 8) R.L = std::min(R.L, (1024.0 * c + R.vx) / 32.0); else if (ch == 1 && vhs > 0 && vhs < lag) R.L = lag - vhs; }
			int f = -1;
			if (ch == 1) {
				static const int MB[3][3] = { { 0x052b2a, 4, 75 }, { 0x052bee, 2, 72 }, { 0x052cb2, 1, 69 } }, CB[3] = { 0x052e12, 0x052f4e, 0x05308a };      // animacion, pasos por dibujo y cuenta +0x93 de la maquina al empezar el bucle
				for (int q = 0; q < 3; ++q) if (R.anim >= MB[q][0] + 0x30 && R.anim <= MB[q][0] + 0xa8) f = q;
				// KO: el juego corta el bucle y pasa al remate (2 dibujos de 1 / 3 / 5 pasos): las ultimas manos se van apagando ahi, sin ninguna nueva
				static const int FM[3][2] = { { 0x052d76, 1 }, { 0x052daa, 3 }, { 0x052dde, 5 } }; double rem = -1.0, apaga = 1.0;
				if (ko && f < 0) for (int q = 0; q < 3; ++q) if (R.anim == FM[q][0] || R.anim == FM[q][0] + 0x18) { const int SL = r8(SLOWMO); const double p6 = FM[q][1], lr = std::min(lag, vhs > 0 ? std::max(0.0, 3.0 - vhs) : (SL == 180 ? 3.0 : (SL == 179 ? 2.0 : (SL > 0 ? 1.0 : lag))));
					f = q; rem = 1.0 + (R.anim - FM[q][0]) / 0x18 * p6 + p6 - R.tmr - lr; apaga = estelas_t::suave((2.0 * p6 - 0.7 - std::max(0.0, rem)) / (2.0 * p6 - 0.7)); }
				if (f >= 0) {      // HUNDRED HAND SLAP: bucle de 6 dibujos, una palma en cada uno. Manos residuales: quedan las palmas de los golpes anteriores (la que esta puesta la pinta el dibujo)
					const est_nivel n = { 3.1, 1.30, 1.10, 1.0, 0.34, 3 }; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = c; E.x0 = pant_x(R.x); const double y0 = pant_y(R.y), CX = 112.0, CY = 216.0;
					static const double PALMA[6][2] = { { 480, 234 }, { 308, 334 }, { 428, 148 }, { 350, 202 }, { 458, 330 }, { 262, 94 } }, DE[4][4] = { { -13, 20, -20, 66 }, { -4, 24, -7, 76 }, { 6, 24, 6, 74 }, { 14, 20, 19, 62 } };
					const int pd = MB[f][1]; const double ciclo = 6.0 * pd, paso = double((R.anim - MB[f][0] - 0x30) / 0x18 * pd + pd - R.tmr), vida = pd == 1 ? 8.0 : 7.0 + 2.0 * pd; double t = rem >= 0.0 ? ciclo - 1.0 + rem : paso - R.L;
					// primera vuelta EN PANTALLA (aun no hay golpes de una vuelta anterior). Jugador: fase 2, o los primeros pasos de la fase 4, cuando su plazo +0x97 aun va 14, 13, 12... Maquina: su cuenta +0x93
					bool primera; if (cpu) primera = MB[f][2] - r8(ab + 0x93) - R.L < ciclo; else { primera = R.f4 == 2; if (R.f4 == 4 && t < 0 && r8(ab + O_RESTO) == 14 - int(paso)) { primera = true; } } if (rem >= 0.0) primera = true;
					if (rem < 0.0 && t < 0 && (R.f4 == 4 || cpu) && !(cpu && MB[f][2] - r8(ab + 0x93) - R.L < 0)) t += ciclo; if (t < 0) continue;
					for (int q = 0; q < 6; ++q) { double e = t - q * pd; if (e < 0) { if (primera) continue; e += ciclo; }
						for (int vu = 0; vu < 2; ++vu, e += ciclo) { if (e >= vida || e < pd * 0.9 || (vu && primera)) continue;
							const double dx = PALMA[q][0] - CX, dy = -(PALMA[q][1] - CY), M = hyp(dx, dy), ux = dx / M, uy = dy / M, nx = uy, ny = -ux, k0 = e / vida, i = 1.75 * apaga * std::pow(1.0 - k0, 1.05), at = -26.0 * k0, es = 0.98 - 0.10 * k0; bool sombra = true;      // u = brazo, n = hacia arriba
							auto pt = [&](int k, double m, double h, double r, double in, int capa) { E.px[k] = CX + ux * m + nx * h; E.py[k] = y0 - CY + uy * m + ny * h; E.pr[k] = r; E.pi[k] = in; E.cp[k] = capa; };
							auto dedo = [&](double m0, double h0, double m1, double h1, double r, double q0, double op) { pt(0, M - 12 + at + es * m1, es * h1, r, i * q0, 0); pt(1, M - 12 + at + es * m0, es * h0, r, i * q0, 0); E.cinta(1, sombra ? HS : PA, sombra ? 1.0 / HS.r * 0.5 : op); };
							for (int k = 0; k <= 4; ++k) { const double s = k / 4.0; pt(k, M - 12 + at - 8 - 120 * s, -6.0, 17.0 - 5.0 * s, 0.40 * i * (1.0 - s), 1); } E.cinta(4, HV);
							for (int z = 0; z < 2; ++z) { sombra = !z; const double g = z ? 0.0 : 3.5, w = z ? 1.0 : 0.55; dedo(0, -26, 2, 18, 17.0 + g, w, 0.9); for (int k = 0; k < 4; ++k) dedo(DE[k][0], DE[k][1], DE[k][2], DE[k][3], 6.4 + g, w, 1.0); dedo(-2, -8, -28, 22, 6.4 + g, w, 1.0); }
							for (int j = -1; j < 2; j += 2) { for (int k = 0; k <= 4; ++k) { const double s = k / 4.0; pt(k, M - 14 + at - 20 - 110 * s, j * (24.0 - 8 * s), 2.6 * n.r, 0.30 * n.g * i * (1.0 - s) * E.suave(s / 0.2), 0); } E.hilo(4, HF, HS); } } }
					info(EV_RAFAGA, a, t); continue; }
				for (int q = 0; q < 3; ++q) if (R.anim >= CB[q] && R.anim <= CB[q] + 0xd8 && (R.f4 == 4 || R.f4 == 6 || R.f4 == 8)) f = q;
				if (f < 0) continue;
				// SUMO HEADBUTT: lineas finas desde la silueta hacia atras y polvo tenue en el piso; nada delante de la cabeza. Avanza 6 / 8 / 10 px por paso.
				// Jugador: fases 4 (10 pasos) y 6 (40), cuenta +0xA6. Maquina: solo la fase 4 (40 pasos), cuenta +0x92. Fase 8 = rebote: 4 px por paso hacia atras y +1/8 por paso siempre hacia la derecha
				const est_nivel n = { 3.0, 1.15, 1.10, 1.0, 0.16, 3 }; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = 1.0; E.x0 = 0.0;
				const double v = 6.0 + 2.0 * f, fin = cpu ? 40.0 : 50.0, tf = cpu ? fin - r8(ab + 0x92) : (R.f4 == 4 ? 10.0 : 50.0) - r8(ab + 0xa6), tr = R.f4 == 8 ? (1024.0 * c + R.vx) / 32.0 : 0.0, T = tf + tr - R.L; if (T < 0) continue;
				auto X = [&](double s) { const double k = std::max(0.0, s - tf); return v * std::min(s, tf) - (R.f4 == 8 ? k * (4.0 - c * k / 16.0) : 0.0); };
				auto sx = [&](double s, double lx) { return 4.0 * (R.x + c * (X(s) - X(tf + tr)) - cam) + c * lx; };      // punto lx del cuerpo hace T - s pasos
				const double y0 = pant_y(40.0), sale = R.f4 == 8 ? 1.0 : E.suave((fin - tf + 1.0) / 7.0), env = E.suave((T + 1.0) / 4.0) * sale * (R.f4 == 8 ? 1.0 - E.suave((T - tf) / 6.0) : 1.0), pv = 13.0;
				static const double S[7][5] = { { 60, 322, 11.0, 2.8, 0.80 }, { -50, 318, 13.0, 3.4, 1.0 }, { -215, 246, 14.0, 3.0, 0.95 }, { -225, 214, 10.0, 2.4, 0.75 }, { -90, 184, 12.0, 2.8, 0.85 }, { 60, 164, 9.0, 3.0, 0.90 }, { -120, 276, 9.0, 2.4, 0.70 } };
				for (int k = 0; k <= 6; ++k) { const double s = k / 6.0; E.px[k] = sx(T - s * std::min(10.0, T), -120.0); E.py[k] = y0 - 235.0; E.pr[k] = 34.0 * (1.0 - 0.45 * s); E.pi[k] = 0.11 * n.g * env * E.perfil(s, 0.10, 1.1); E.cp[k] = 1; } E.cinta(6, HV);
				for (int q = 0; q < 7; ++q) { const double *d = S[q], l = std::min(d[2] * 6.6 / v * (0.80 + 0.20 * std::sin(1.1 * T + 2.3 * q)) * 1.35, T + 0.2);
					for (int k = 0; k <= 9; ++k) { const double s = k / 9.0; E.px[k] = sx(T - s * l, d[0]); E.py[k] = y0 - d[1] - 7.0 * s * std::sin(0.7 * (T - s * l) + q); E.pr[k] = d[3] * n.r * (1.0 - 0.55 * s); E.pi[k] = 0.50 * d[4] * n.g * env * E.perfil(s, 0.10, 1.1); E.cp[k] = 1; } E.hilo(9, HF, HS); }
				for (int q = int(std::floor(std::min(T, tf) / 1.5)); q >= 0; --q) { const double sk = 1.5 * q, e = T - sk; if (e > pv) break; const u32 h = H(0x4011u, u32(q), u32(f));
					for (int j = 0; j < 2; ++j) { const double u1 = U(h, u32(j), 0), u2 = U(h, u32(j), 1), u3 = U(h, u32(j), 2), k = e / pv, ab1 = 1.0 - std::exp(-e / 5.0);
						bola(sx(sk, 20.0 - 240.0 * u1 - (7.0 + 5.0 * u3) * e), y0 + 4.0 - 12.0 * j - (10.0 + 52.0 * u2 * u2) * ab1, 12.0 + (16.0 + 18.0 * u3) * ab1, j ? PF : PV, 0.58 * std::pow(1.0 - k, 1.2) * E.suave((e + 1.0) / 2.0) * sale, 0.95, j ? 2 : 0); } }
				if (T < 14.0) for (int q = 0; q < 8; ++q) { const u32 h = H(0x4012u, u32(q), u32(f)); const double an = PI * (0.04 + 0.92 * q / 7.0), d = (55.0 + 120.0 * U(h, 0, 0)) * (1.0 - std::exp(-T / 4.5)); bola(sx(0.0, -60.0) - c * d * std::cos(an), y0 - 4.0 - 0.28 * d * std::sin(an), 14.0 + 20.0 * (1.0 - std::exp(-T / 5.0)), q & 1 ? PF : PV, 0.56 * std::pow(1.0 - T / 14.0, 1.3), 0.95, 2); }
				info(EV_RODADO, a, T); continue; }
			// FLASH KICK (P.flash: 0 apagado, 1 = D dos hilos, 2 = E arco que se deshace en polvo, 3 = F los dos, mas tenues). Vuelo balistico: vy0 8 / 9 / 10 px por paso, -0,375 por paso; adelante 1,5; la patada es el 7.o dibujo (paso 12 / 11 / 10)
			static const int FB[3] = { 0x060938, 0x060a5c, 0x060b80 }; if (P.flash > 0) for (int q = 0; q < 3; ++q) if (R.anim >= FB[q] && R.anim <= FB[q] + 0x120 && R.f4 == 4) f = q;
			if (f < 0) continue;
			static const rgb GF = L(252, 240, 208), GS = L(70, 54, 38), DA = L(206, 196, 182), DB = L(240, 232, 218), DV = L(226, 214, 196);
			const est_nivel n = { 2.9, 1.10, 1.0, 1.0, 0.13, 3 }; estelas_t E(B, G, cam, n, P.estelas); E.jug = a;
			const double V0 = 2048.0 + 256.0 * f, tq = (V0 - R.vy) / 96.0, T = tq - R.L, Tc = 12.0 - f; if (T < 1.0) continue;
			auto YW = [&](double s) { return 40.0 + (V0 * s - 48.0 * s * (s + 1.0)) / 256.0; }; auto XW = [&](double s) { return R.x + c * 1.5 * (s - tq); };
			auto cat = [&](const double (*Q)[2], int m, double u, double &x, double &y) { u = clip01(u) * (m - 1); const int i = std::min(int(u), m - 2); const double w = u - i, w2 = w * w, w3 = w2 * w; const double *p0 = Q[std::max(i - 1, 0)], *p1 = Q[i], *p2 = Q[i + 1], *p3 = Q[std::min(i + 2, m - 1)]; double o[2];
				for (int z = 0; z < 2; ++z) o[z] = 0.5 * (2 * p1[z] + (p2[z] - p0[z]) * w + (2 * p0[z] - 5 * p1[z] + 4 * p2[z] - p3[z]) * w2 + (3 * p1[z] - p0[z] - 3 * p2[z] + p3[z]) * w3); x = o[0]; y = o[1]; };
			if (P.flash != 2) {      // D: el camino de las dos botas durante la voltereta
				static const double P1[9][2] = { { 50, 12 }, { 180, 66 }, { 262, 110 }, { 370, 112 }, { 448, 206 }, { 380, 334 }, { 190, 392 }, { -50, 380 }, { -232, 296 } }, P2[9][2] = { { -40, 0 }, { 30, 26 }, { 96, 44 }, { 176, 40 }, { 250, 72 }, { 288, 140 }, { 276, 200 }, { 240, 224 }, { 216, 210 } };
				static const double DH[3][4] = { { 0.0, 18.0, 0.10, 1.0 }, { -4.0, 2.7, 0.52, 1.0 }, { 7.0, 2.1, 0.34, 0.80 } }; const double k3 = P.flash == 3 ? 0.68 : 1.0, t0 = 1.0, t1 = Tc + 2.0, s1 = std::min(T, t1); auto uw = [&](double w) { return w < Tc - 2.0 ? 0.375 * (w - t0) / (Tc - 2.0 - t0) : 0.375 + 0.625 * (w - Tc + 2.0) / 4.0; }; E.c = 1.0; E.x0 = 0.0;
				for (int h = 0; h < 2; ++h) for (int q = 0; q < 3; ++q) { const double *d = DH[q], vida = 12.0 * d[3], s0 = std::max(t0, T - vida); const int ns = q ? 24 : 14; if (s1 - s0 < 0.3) continue;
					auto en = [&](double w, double &ox, double &oy) { double lx, ly; cat(h ? P2 : P1, 9, uw(w), lx, ly); ox = pant_x(XW(w)) + c * lx; oy = pant_y(YW(w)) - ly; };
					for (int k = 0; k <= ns; ++k) { const double ua = uw(s1), ub = uw(s0), uu = ua + (ub - ua) * k / ns, s = uu < 0.375 ? t0 + uu / 0.375 * (Tc - 2.0 - t0) : Tc - 2.0 + (uu - 0.375) / 0.625 * 4.0, ed = (T - s) / vida; double x, y, xb, yb, xc, yc; en(s, x, y); en(std::min(s + 0.3, t1), xb, yb); en(std::max(s - 0.3, t0), xc, yc); const double tx = xb - xc, ty = yb - yc, tl = hyp(tx, ty) + 1e-6;
						E.px[k] = x - ty / tl * d[0]; E.py[k] = y + tx / tl * d[0]; E.pr[k] = d[1] * (q ? n.r : 1.0) * (1.0 - 0.5 * ed) * (h ? 0.85 : 1.0); E.pi[k] = k3 * d[2] * n.g * (h ? 0.75 : 1.0) * std::pow(clip01(1.0 - ed), 1.1) * E.suave(double(k) / ns / 0.08 + (T > t1 ? 0.0 : 0.1)); E.cp[k] = 1; }
					if (q) E.hilo(ns, GF, GS); else E.cinta(ns, DV); } }
			if (P.flash >= 2) {      // E: el arco del pie, que se deshace en polvo
				static const double PC7[8][2] = { { 196, -16 }, { 385, 46 }, { 462, 190 }, { 400, 312 }, { 250, 382 }, { 60, 398 }, { -110, 372 }, { -232, 296 } };      // arco del pie (px HD desde x, planta), de abajo delante a detras
				const double k3 = P.flash == 3 ? 0.62 : 1.0, fija = std::min(T, Tc + 4.0), xa = pant_x(XW(fija)), ya = pant_y(YW(fija)), ini = Tc - 0.6, cab = clip01((T - ini) / 2.6), ap = std::pow(clip01(1.0 - std::max(0.0, T - Tc - 2.0) / 7.0), 1.2); if (cab <= 0.02) continue; E.c = c; E.x0 = xa;      // va con Guile mientras dura el dibujo de la patada y luego se queda en el aire
				if (ap > 0) for (int q = 0; q < 2; ++q) { const int ns = q ? 20 : 12; for (int k = 0; k <= ns; ++k) { const double s = double(k) / ns, u = cab * (1.0 - s); double x, y; cat(PC7, 8, u, x, y); E.px[k] = x; E.py[k] = ya - y; E.pr[k] = (q ? 3.0 : 20.0) * (0.45 + 0.55 * std::sin(PI * (0.08 + 0.84 * s))); E.pi[k] = k3 * (q ? 0.42 : 0.17) * n.g * ap * E.suave(s / 0.07) * std::pow(1.0 - s, 0.5); E.cp[k] = u > 0.60 ? 1 : 0; } if (q) E.hilo(ns, GF, GS); else E.cinta(ns, DV); }
				for (int q = 0; q < 44; ++q) { const u32 h = H(0xF1A5u, u32(q), u32(f)); const double u = 0.03 + 0.94 * (q + U(h, 0, 0)) / 44.0, ed = T - ini - 2.6 * u, vi = 13.0 + 11.0 * U(h, 1, 0); if (ed < 0 || ed >= vi) continue; double x, y, xb, yb; cat(PC7, 8, u, x, y); cat(PC7, 8, u + 0.015, xb, yb);
					const double tx = xb - x, ty = yb - y, tl = hyp(tx, ty) + 1e-6, z = 1.0 - std::exp(-ed / 6.0), vt = 14.0 + 34.0 * U(h, 2, 0), vn = -10.0 + 34.0 * U(h, 3, 0), k = ed / vi;
					bola(xa + c * (x + (tx / tl * vt + ty / tl * vn) * z), ya - (y + (ty / tl * vt - tx / tl * vn) * z) + 0.05 * ed * ed, 8.0 + (12.0 + 14.0 * U(h, 4, 0)) * z, q & 1 ? DB : DA, k3 * 0.56 * std::pow(1.0 - k, 1.25) * E.suave((ed + 0.6) / 2.5), 0.95, u > 0.60 ? 1 : 0); } }
			info(EV_SBK, a, T); continue; }
		if (ch == 6 && R.anim >= 0x073c18 && R.anim <= 0x073d20) {      // DOUBLE LARIAT: 12 dibujos cada 0x18 (7 pasos el primero, 5 los demas, el ultimo se corta a los 3)
			const int k = (R.anim - 0x073c18) / 0x18; const double t = (k == 0 ? 7.0 - R.tmr : 7.0 + 5.0 * (k - 1) + 5.0 - R.tmr) - R.L; if (t < 2.0) continue;
			const est_nivel &n = P.nivel ? *P.nivel : EST_LARIAT; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = c;
			const double cuerpo = -0.5 * PI * ((t - 7.0) / 5.0 - 0.5), env = E.suave((t - 2.0) / 6.0) * E.suave((60.0 - t) / 8.0), largo = std::min(0.86 * PI, 0.5 * PI * (t - 1.0) / 5.0);
			// x presentada: el Lariat se mueve con la palanca y su velocidad no esta en la RAM conocida -> la de su sombra de contacto (dibujada con el mismo desfase)
			double xp = pant_x(R.x), mejor = 60.0; const double x_ram = xp; for (int q = 0; q < P.nsh; ++q) { const double xs = P.shx[q] - P.sh_off * c; if (std::fabs(xs - x_ram) < mejor) { mejor = std::fabs(xs - x_ram); xp = xs; } }
			E.x0 = xp + 24.0 * c; E.giro(pant_y(40.0) - 334.0, 262.0, 40.0, cuerpo + 0.5 * PI, cuerpo - 0.5 * PI, largo, ZF, ZV, ZS, env, 0.75); info(EV_LARIAT, a, t);
		} else if (ch == 6) {      // SPINNING PILEDRIVER: fase 4 sube (vy 1792, -40 por paso, 45 pasos), 6 cae (-144 por paso), 8 / 10 golpe, 12 rebote
			const bool vuela = R.anim >= 0x073dcc && R.anim <= 0x073e44 && (R.f4 == 4 || R.f4 == 6), golpe = R.anim >= 0x07369c && R.anim <= 0x0736b4 && (R.f4 == 8 || R.f4 == 10 || R.f4 == 12); if (!vuela && !golpe) continue;
			const double TS = 45.0, Tc = 68.0; double T, xi;
			if (vuela) { T = R.f4 == 4 ? (1792.0 - R.vy) / 40.0 : TS - R.vy / 144.0; xi = R.x + c * T; }      // retrocede 1 px por paso
			else if (R.f4 == 8) { T = Tc; xi = R.x + c * Tc; } else if (R.f4 == 10) { T = Tc + 13.0 - R.hs; xi = R.x + c * Tc; }
			else { T = Tc + 14.0 + (2048.0 - R.vy) / 96.0; xi = R.x + c * Tc + c * 3.0 * std::max(T - Tc - 14.0, 0.0); }
			T -= R.lag; if (T < 1.0) continue;
			const est_nivel &n = P.nivel ? *P.nivel : EST_SPD; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = 1.0; E.x0 = 0.0; const bool corta = P.nivel != 0;
			const double cola = corta ? 6.0 : 9.0;      // pasos que la helice tarda en irse tras tocar el suelo
			if (T < Tc + cola) {      // doble helice: cada punto nacio en el paso b a la altura de la cadera y se queda en el mundo
				const double vs = corta ? 12.5 : 19.0, vc = corta ? 9.0 : 14.0; const bool cae = T > TS;
				const double vida = (!cae ? vs : vs - (vs - vc) * std::min(1.0, (T - TS) / 10.0)) * n.largo, env = E.suave(T / 6.0) * (T <= Tc ? 1.0 : 1.0 - (T - Tc) / cola), Tn = std::min(T, Tc);
				static const double D[4][8] = { { 0.0, 0.94, 0.0, 24.0, 0.21, 8, 1, 0.9 }, { -0.10, 1.0, 3.0, 3.4, 0.95, 18, 0, 1.0 }, { 0.32, 0.93, -2.0, 2.8, 0.75, 15, 0, 0.8 }, { 0.70, 0.86, 1.0, 2.4, 0.60, 12, 0, 0.6 } };      // giro, radio, alto, grosor, intensidad, tramos, velo, largo
				for (int h = 0; h < 2; ++h) for (int q = 0; q < 1 + n.hilos; ++q) { const double *d = D[q]; const int ns = std::min(int(corta ? d[5] : d[5] * 1.45 + 0.5), int(estelas_t::NMAX) - 1); double sn0 = 0;
					for (int k = 0; k <= ns; ++k) { const double s = double(k) / ns, edad = s * vida * d[7], b = Tn - edad, bp = std::max(b, 0.0), fi = -PI / 4.8 * b + h * PI + d[0], ro = (88.0 + 66.0 * (1.0 - std::exp(-edad / 5.0))) * d[1], sn = std::sin(fi);
						const double sb = std::min(bp, TS), fb = std::max(bp - TS, 0.0), yb = 40.0 + (1792.0 * sb - 20.0 * sb * (sb + 1.0)) / 256.0 - 72.0 * fb * (fb + 1.0) / 256.0, pf = 0.78 + 0.22 * sn;
						E.px[k] = 4.0 * (xi - c * bp - cam) + c * (44.0 + ro * std::cos(fi)); E.py[k] = G - 4.0 * (yb + 42.0 + d[2] - 40.0) + 0.26 * ro * sn;
						E.pr[k] = d[3] * (q ? n.r : 1.0) * pf * (1.0 - 0.4 * s); E.pi[k] = d[4] * n.g * (q ? 1.0 : n.velo) * env * pf * E.perfil(s, 0.14, 1.2) * (sn > 0 ? 0.70 : 1.0) * (b > 0 ? 1.0 : 0.0);
						if (k) E.cp[k - 1] = 0.5 * (sn + sn0) < 0 ? 2 : 0; sn0 = sn; }
					if (q) E.hilo(ns, SF, ZS); else E.cinta(ns, SV); } }
			if (T >= Tc && T < Tc + 17.0) {      // remate: dos anillos de aire a ras de piso y 8 trazos cortos
				const double e = T - Tc, x1 = 4.0 * (xi - c * Tc - cam) + c * 20.0;
				for (int j = 0; j < 2; ++j) { const double te = e - (j ? 3.0 : 0.0), esc = j ? 0.66 : 1.0, gan = j ? 0.6 : 1.0; if (te < 0 || te >= 13.0) continue;
					const double Ra = esc * (70.0 + 190.0 * (1.0 - std::exp(-te / 5.0))), fd = std::pow(1.0 - te / 13.0, 1.3); double sn0 = 0;
					for (int k = 0; k <= 22; ++k) { const double th = 2.0 * PI * k / 22.0, sn = std::sin(th); E.px[k] = x1 + Ra * std::cos(th); E.py[k] = G - 4.0 + 0.17 * Ra * sn; E.pr[k] = 4.2 * n.r * (1.0 - 0.4 * te / 13.0); E.pi[k] = 0.85 * n.g * gan * fd * (0.75 + 0.25 * sn);
						if (k) E.cp[k - 1] = 0.5 * (sn + sn0) < 0 ? 2 : 0; sn0 = sn; }
					E.hilo(22, SF, ZS); }
				for (int q = 0; q < 8; ++q) { const double an = PI * (0.06 + 0.88 * (q + 0.5) / 8.0), v = 26.0 + 10.0 * ((q * 5) % 3), d1 = 60.0 + v * 6.0 * (1.0 - std::exp(-e / 6.0)), d0 = 60.0 + v * 6.0 * (1.0 - std::exp(-std::max(e - 2.5, 0.0) / 6.0)), ca = std::cos(an), sa = 0.42 * std::sin(an);
					E.px[0] = x1 + ca * d0; E.px[1] = x1 + ca * d1; E.py[0] = G - 8.0 - sa * d0; E.py[1] = G - 8.0 - sa * d1; E.pr[0] = E.pr[1] = 3.4 * n.r; E.pi[0] = E.pi[1] = 0.8 * n.g * std::pow(std::max(0.0, 1.0 - e / 14.0), 1.3); E.cp[0] = 2; E.cinta(1, SV); } }
			info(EV_SPD, a, T);
		} else if (ch == 2) {      // ROLLING ATTACK: fase 4 avanza, 6 rebote (vy 10, -0,5 por paso, 40 pasos) y caida (estado 4, 6 pasos)
			// v25p (nota 44): UNA sola linea de tiempo: t = pasos de avance (ta, de su cuenta, que se queda quieta al chocar) + pasos de rebote (tr, de vy). La estela
			// sigue el camino real hacia atras (rebote -> punto del choque -> avance): no se corta en el golpe, en el bloqueo ni en el KO, y se apaga al terminar de rodar.
			static const int RB[3][5] = { { 0x05963a, 3, 24, 2, 6 }, { 0x059716, 2, 25, 2, 8 }, { 0x0597f2, 1, 60, 1, 10 } };      // primer dibujo, pasos por dibujo, pasos de avance (cuenta inicial), vueltas visuales por vuelta, px por paso
			static const int EMP[24] = { 0, 0, 0, 8, 16, 24, 31, 38, 45, 51, 56, 61, 65, 68, 70, 71, 72, 73, 74, 75, 76, 77, 78, 78 };      // empuje acumulado en el rebote cuando el rival esta contra la pared
			int f = -1; if (posa) f = hum ? std::min(r8(ab + 0x87), 2) : 2; else for (int q = 0; q < 3; ++q) if (R.anim >= RB[q][0] && R.anim <= RB[q][0] + 0xc0) f = q;
			if (f < 0 || (!posa && R.f4 != 4 && R.f4 != 6)) continue;
			const bool reb = posa ? R.vy != 0 : R.f4 == 6; const int SL = r8(SLOWMO); const double pd = RB[f][1], N = RB[f][2], TR = 40.0;
			double ta = std::max(0.0, N - r8(ab + (hum ? 0xa7 : 0x83))), tr = !reb ? 0.0 : (posa ? TR + 6.0 - posa : std::max(0.0, (2560.0 - R.vy) / 128.0)); if (posa && !reb) ta = N + 6.0 - posa;
			const double Lr = reb ? std::min(SL > 0 && SL < 179 ? 1.0 : lag, tr) : (posa ? lag : R.L), ts = tr - Lr * (reb ? 1.0 : 0.0), t = ta + (reb ? ts : -Lr);      // lo que se VE: pasos de rebote y pasos en total. Camara lenta del KO: 1 paso cada 3 cuadros
			if (t < 0) continue;
			const double fin = reb ? ((SL > 0 ? TR : TR + 3.0) - ts) / 9.0 : (N + 3.0 - t) / 6.0, env = estelas_t::suave((t + 1.0) / 4.0) * estelas_t::suave(fin);
			const double fase = (posa ? (ta + ts) / pd : (R.anim - RB[f][0]) / 24.0 + (pd - R.tmr) / pd - Lr / pd) / 8.0 * RB[f][3];
			const est_nivel &n = P.nivel ? *P.nivel : EST_RODADO; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = 1.0; E.x0 = 0.0;
			const double dir = R.vx != 0 ? ((R.vx > 0) == reb ? -1.0 : 1.0) : c, va = RB[f][4] * dir, vr = -2.0 * dir, xv = r16s(vb + O_X) - cam;      // avance y rebote, px por paso
			double xs = reb ? R.x - vr * (std::min(tr, TR) - std::min(ts, TR)) : R.x - va * (posa ? std::max(0.0, N - 1.0 - t) : Lr);      // x que se ve
			if (reb && (dir > 0 ? xv >= 330.0 : xv <= 54.0)) xs += dir * (EMP[int(std::min(tr, 23.0))] - EMP[int(std::max(0.0, std::min(ts, 23.0)))]);
			const double u0 = std::min(ts, TR);
			auto donde = [&](double e, double &x, double &y) {      // centro de la bola hace e pasos
				double h = 0.0, av; if (reb) { const double u = std::min(ts - e, TR); h = std::max(u, 0.0); av = vr * (h - u0) + va * std::min(u, 0.0); } else av = va * (std::min(t - e, N - 1.0) - std::min(t, N - 1.0));
				x = 4.0 * (xs + av - cam) + 8.0 * c; y = G - 4.0 * (std::max(10.0 * h - 0.25 * h * (h + 1.0), 0.0) + 61.0); };
			const double w = 2.0 * PI / 13.0, fe0 = w * t, fi0 = 2.0 * PI * fase, gg = 1.35 * n.g * env, vida = std::min((f == 2 ? 9.0 : 12.0) * n.largo, t + 0.5);
			static const double D[4][7] = { { 0.0, 0.92, 25.0, 0.24, 7, 1, 0.9 }, { 0.0, 1.0, 3.8, 1.0, 15, 0, 1.0 }, { -0.45, 0.88, 3.0, 0.80, 12, 0, 0.8 }, { -0.9, 0.74, 2.6, 0.62, 10, 1, 0.65 } };      // giro, radio, grosor, intensidad, tramos, velo, largo
			static const double A[3][5] = { { 146.0, 1.75, 6.5, 0.85, 1 }, { 156.0, 1.2, 3.0, 0.8, 1 }, { 104.0, 1.1, 5.0, 0.26, 0 } };      // arcos del borde de la bola: radio, largo, grosor, intensidad, capa
			for (int h = 0; h < 2; ++h) {
				for (int q = 0; q < 1 + n.hilos; ++q) { const double *d = D[q]; const int ns = int(d[4]);      // doble espiral clavada al mundo: una vuelta cada 13 pasos
					for (int k = 0; k <= ns; ++k) { const double s = double(k) / ns, e = s * vida * d[6], fi = fe0 - w * e + h * PI + d[0], ro = (128.0 - 5.0 * e) * d[1], sn = std::cos(fi); double x, y; donde(e, x, y);
						E.px[k] = x + c * 0.30 * ro * sn; E.py[k] = y + ro * std::sin(fi); E.pr[k] = d[2] * (q ? n.r : 1.0) * (1.0 - 0.5 * s) * (0.85 + 0.15 * sn); E.pi[k] = d[3] * gg * (q ? 1.0 : n.velo) * E.perfil(s, 0.12, 1.1) * (0.8 + 0.2 * sn); E.cp[k] = 1; }
					if (q) E.hilo(ns, d[5] ? BV : BF, BS); else E.cinta(ns, BV); }
				double x, y; donde(0.0, x, y);
				for (int q = 0; q < 3; ++q) { const double *d = A[q]; for (int k = 0; k <= 9; ++k) { const double s = k / 9.0, fi = fi0 + h * PI - d[1] * s; E.px[k] = x + c * d[0] * 1.02 * std::cos(fi); E.py[k] = y + d[0] * 0.92 * std::sin(fi);
						E.pr[k] = d[2] * n.r * (1.0 - 0.5 * s); E.pi[k] = d[3] * gg * E.perfil(s, 0.12, 1.1); E.cp[k] = int(d[4]); }
					if (q < 2) E.hilo(9, BF, BS); else E.cinta(9, BF); } }
			info(EV_RODADO, a, t);
		} else {
			const int base = R.anim >= 0x06cb1e ? 0x06cb1e : (R.anim >= 0x06ca5a ? 0x06ca5a : 0x06c996);
			if (R.anim >= base && R.anim <= base + 0xa8 && (R.f4 == 6 || R.f4 == 8 || R.f4 == 10)) {      // SPINNING BIRD KICK: 8 dibujos; +0x88 = duracion x 256, +0x8C = pasos que le quedan
				const int k = (R.anim - base) / 0x18, W = r16(ab + 0x88), D = std::max(1, W >> 8); const double fr = R.f4 != 10 ? clip01(double(D - r8(ab + 0x8c)) / D) : 0.5;
				double p = k + fr, q = R.L; int Dq = D, Wq = W;      // deshacer L pasos: en el arranque cada dibujo dura menos que el anterior (5, 4, 4, 3, 3, 3, 2, 2...)
				for (int it = 0; it < 8 && q > 1e-9; ++it) { const double fl = std::floor(p), falta = p > fl ? (p - fl) * Dq : 0.0; if (falta >= q) { p -= q / Dq; q = 0; break; }
					q -= falta; p = fl; if (R.f4 == 6 && W > 0x100) Wq = std::min(0x500, Wq + 0x5c); Dq = std::max(1, Wq >> 8); const double u = std::min(q, double(Dq)); p -= u / Dq; q -= u; }
				double env = 1.0, hechos = 99.0; if (R.f4 == 6 && W >= 0x110) hechos = (0x500 - W) / 92.0 + fr - (k + fr - p); if (hechos < 0.05) continue;
				if (R.f4 == 10) env = clip01(1.0 - (W - 0x180) / 576.0); env *= estelas_t::suave(hechos / 1.6);
				const est_nivel &n = P.nivel ? *P.nivel : EST_SBK; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = c;
				const double pier = -0.25 * PI * (p - 3.5), largo = std::min(0.80 * PI, 0.25 * PI * hechos), vx = R.vx / 256.0, vy = R.vy / 256.0;
				E.x0 = pant_x(R.x - (R.f4 == 10 ? 0.0 : vx * R.L)); E.giro(pant_y(R.y - std::max(vy, 0.0) * R.L) - 334.0, 268.0, 40.0, pier, pier + PI, largo, CF, CV, CS, env, 0.62); info(EV_SBK, a, hechos);
				continue; }
			// LIGHTNING KICK: bucle de 8 dibujos (patadas en los pares); entrada + 0x30 + 0x18 k
			static const int KB[3][2] = { { 0x06ccaa, 4 }, { 0x06cd9e, 2 }, { 0x06ce92, 1 } }; static const double PIES[4][2] = { { 314.0, 372.0 }, { 326.0, 222.0 }, { 330.0, 246.0 }, { 322.0, 118.0 } };      // pie en px HD desde (x, planta)
			if (r8(ab + O_ST) == 10) R.f4 = r8(ab + 0x85) > 56 ? 2 : 4;      // v25p: la maquina no cambia de fase: +0x85 = pasos que le quedan (80 -> 0; 8 de entrada y 16 por vuelta)
			int f = -1; for (int q = 0; q < 3; ++q) if (R.anim >= KB[q][0] + 0x30 && R.anim <= KB[q][0] + 0xd8) f = q; if (f < 0 || (R.f4 != 2 && R.f4 != 4)) continue;
			const int pd = KB[f][1]; const double CX = 56.0, CY = 262.0, t = double((R.anim - KB[f][0] - 0x30) / 0x18 * pd + pd - R.tmr) - R.L, ciclo = 8.0 * pd, vida = pd == 1 ? 7.0 : 6.0 + 1.5 * pd, y = pant_y(R.y);
			const est_nivel &n = P.nivel ? *P.nivel : EST_RAFAGA; estelas_t E(B, G, cam, n, P.estelas); E.jug = a; E.c = c; E.x0 = pant_x(R.x);
			static const double D[4][5] = { { 0.0, 0.42, 0.96, 17.0, 0.20 }, { -17.0, 0.40, 0.98, 3.0, 0.85 }, { 15.0, 0.50, 0.94, 2.6, 0.72 }, { -3.0, 0.62, 1.0, 2.2, 0.55 } };      // separacion, desde, hasta, grosor, intensidad
			for (int q = 0; q < 4; ++q) { double e = t - 2.0 * q * pd; if (e < 0 && R.f4 == 2) continue;      // primera vuelta: aun no la ha dado
				e -= ciclo * std::floor(e / ciclo); if (e >= vida) continue;
				const double dx = PIES[q][0] - CX, dy = -(PIES[q][1] - CY), M = hyp(dx, dy), ux = dx / M, uy = dy / M, ap = n.g * std::pow(1.0 - e / vida, 1.5), av = 26.0 * (1.0 - std::exp(-e / 2.5));
				for (int j = 0; j < 1 + n.hilos; ++j) { const double *d = D[j]; const int ns = j ? 4 : 2;
					for (int k = 0; k <= ns; ++k) { const double s = double(k) / ns, m = std::min(M * (d[1] + (d[2] - d[1]) * s) + av * (0.4 + 0.6 * s), M + 6.0), of = d[0] * (0.55 + 0.45 * s);      // nunca pasa del pie: no agranda el alcance
						E.px[k] = CX + ux * m - uy * of; E.py[k] = y - CY + uy * m + ux * of; E.pr[k] = d[3] * (j ? n.r : 1.0) * (0.55 + 0.45 * s); E.pi[k] = d[4] * ap * (j ? 1.0 : n.velo) * E.suave(s / 0.55) * (1.0 - 0.55 * E.suave((s - 0.8) / 0.2)); E.cp[k] = j ? 0 : 1; }
					if (j) E.hilo(ns, CF, CS); else E.cinta(ns, CV); } }
			const int nn = t >= 0 ? int(t / (2.0 * pd)) : -1;      // abanico: el arco que barre el pie entre la patada anterior y esta
			if (nn >= 0 && (R.f4 == 4 || nn >= 1)) { const double e = t - 2.0 * pd * nn; const double *p0 = PIES[(nn + 3) % 4], *p1 = PIES[nn % 4], a0 = std::atan2(-(p0[1] - CY), p0[0] - CX), a1 = std::atan2(-(p1[1] - CY), p1[0] - CX);
				for (int j = 0; j < 2; ++j) { const double ro = j ? 276.0 : 250.0, r = j ? 3.0 : 2.4, i = j ? 0.62 : 0.42;
					for (int k = 0; k <= 6; ++k) { const double s = k / 6.0, th = a1 + (a0 - a1) * s; E.px[k] = CX + ro * std::cos(th); E.py[k] = y - CY + ro * std::sin(th); E.pr[k] = r * n.r * (1.0 - 0.4 * s); E.pi[k] = i * n.g * E.perfil(s, 0.15, 0.9) * (1.0 - 0.5 * e / (2.0 * pd)); E.cp[k] = 1; }
					E.cinta(6, CF); } }
			info(EV_RAFAGA, a, t); } }
	// ---- Psycho Crusher de Bison
	if (P.psycho) for (int a = 0; a < 2; ++a) {
		const u32 ab = PB[a], vb = PB[1 - a]; if (r8(PC[a]) != 8) continue;
		const u32 anim = r24(ab + O_ANIM); const int af4 = r8(ab + O_F4) + (r8(ab + O_ST) == 10 ? 2 : 0), avx = r16s(ab + O_VX), avy = r16s(ab + O_VY);
		const double axw = r16s(ab + O_X), ayw = r16s(ab + O_Y), vel = std::abs(avx) / 256.0, d = avx > 0 ? 1.0 : -1.0;
		// vuelo: estado 12, animacion del Psycho Crusher (0x080C86..0x080F7E) y fase 6 despegue / 8 vuelo / 10-12 aterrizaje
		bool vuela = especial(a) && anim >= 0x080c86u && anim < 0x080f7eu && avx != 0 && (af4 == 6 || af4 == 8 || af4 == 10 || af4 == 12);
		double T = 0, n8 = 0; bool fin = false;      // T = pasos desde el despegue (reloj de la ROM); n8 = pasos de vuelo al aterrizar
		if (vuela) { int ab0 = std::abs(avx) >= 2304 ? 62 : (std::abs(avx) >= 1792 ? 36 : 32); n8 = 7.0 + (ab0 - r8(ab + O_PCC));
			if (af4 == 6) T = std::min(7.0, std::max(0.0, (1024 - avy) / 192.0)); else if (af4 == 8) T = n8;
			else if (af4 == 10) T = n8 - 1.0 + std::min(5.0, std::max(0.0, -avy / 192.0)); else { T = n8 + 4.0; fin = true; } }      // la cuenta baja 1 mas al empezar a aterrizar
		// pasos que Bison avanzo en los ultimos lag cuadros. Medido (psycho-01): se para durante su congelado del golpe (+0x47: 14 en el
		// cuadro del golpe, que aun avanza, y 13..1 parado) y reanuda 2 cuadros antes de que acabe el congelado de la victima.
		double k = lag; if (lag > 0) { int ahs = r8(ab + O_HSTOP), vhs = r8(vb + O_HSTOP), vre = r8(vb + O_REACT);
			if (ahs > 0) k = std::max(0.0, lag - double(14 - ahs)); else if ((vre == 34 || vre == 6 || vre == 8) && vhs > 0 && vhs < lag) k = lag - vhs; }
		if (vuela) { double Td = T - k;
			if (Td >= 0) { double N, extra, apaga; if (fin) { N = n8; extra = 5.0; apaga = 0.35; } else if (af4 >= 10 && Td > n8 - 1.0) { N = n8; extra = Td - (n8 - 1.0); apaga = 1.0 - 0.13 * extra; } else { N = Td; extra = 0.0; apaga = 1.0; }
				// x presentada: se deshace lo que avanzo en esos pasos (el cuadro en que pasa de despegue a vuelo no avanza; al aterrizar va a 6 px
				// por paso y en la fase 12 ya esta quieto)
				double atras = vel * k; if (af4 == 8 && n8 - 7.0 < k) atras = vel * std::max(0.0, k - 1.0);
				else if (af4 == 10) { double e = std::min(5.0, std::max(0.0, -avy / 192.0)), q = std::min(k, e); atras = 6.0 * q + vel * (k - q); } else if (fin) atras = 0.0;
				estela_psycho(B, N, extra, apaga, axw - d * atras, ayw, d, vel, cam, G, H(0x9Cu, u32(a)), F); info(EV_ESTELA, a, N); } }
		const int st = r8(vb + O_ST), react = r8(vb + O_REACT), hs = r8(vb + O_HSTOP), f4 = r8(vb + O_F4), f5 = r8(vb + O_F5), S = r8(SLOWMO); const bool ko = r16s(vb + O_HP) < 0;
		if (!(st == 14 || ko)) continue;
		const u32 vanim = r24(vb + O_ANIM);
		if (react == 34) { double t = 0.0, vxv = 0.0, edad;
			if (f4 == 0 && hs == 14) edad = 0.0; else if (hs > 0) edad = 15.0 - hs;
			else if (f5 == 4 && vanim >= 0x003d1au && vanim < 0x003e3au) { vuelo_t w = vuelo(vb); t = w.t; vxv = w.vx; edad = (ko && S > 0) ? 15.0 + (180.0 - S) : 15.0 + t; }
			else continue;
			edad -= lag; if (edad < 0) continue;
			double dd = vxv != 0 ? (vxv > 0 ? 1.0 : -1.0) : d, x0 = r16s(vb + O_X) - vxv * t;      // donde estaba la victima al recibir el golpe
			impacto_psycho(B, edad, pant_x(x0 - dd * (PC_CABEZA + 4.0)), pant_y(48.0 + PC_EJE), dd, G, (P.proto || P.emparejada) ? H(0x9C1u, u32(a), I(x0)) : H(0x9C1u, u32(a), u32(r16s(vb + O_HP))), F, 1.0); info(EV_PSYCHO, 1 - a, edad);
		} else if ((react == 6 || react == 8) && hs > 0 && vuela && r8(vb + O_PROY) == 0) { double edad = ((f4 == 0 && hs >= 13) ? 0.0 : 15.0 - hs) - lag; if (edad < 0) continue;
			impacto_psycho(B, edad, pant_x(axw + d * PC_CABEZA), pant_y(ayw + PC_EJE), d, G, H(0x9C2u, u32(a), I(axw)), F, 0.4); info(EV_PSYCHO | EV_BLOQUEO, 1 - a, edad); }
	}
}

} }      // namespace sf2hd::fx
