// ---- SF2HD: GLOBO, dibujo (v27, solo presentacion). Se incluye una sola vez, desde vid_directx9.cpp. Sustituye el mapa de la pantalla de
// seleccion por la Tierra en 3D: gira hacia el pais del cursor y el avion viaja de pais en pais; encima va la interfaz del juego (barra, fotos
// y textos), que el compositor entrega sin mapa y con alfa. Archivos en sf2hd/globo; si falta alguno queda la pantalla de siempre.
// La Tierra se ve con teleobjetivo (16 grados de campo vertical): su silueta es un circulo en 16:9 y en 4:3.
#include "sf2hd_globo.h"
#include "sf2hd_globo_datos.h"
#include <process.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <locale.h>
namespace sfglobo {
// ------------------------------------------------------------------ geometria (sistema de la Tierra: radio 1, X = 0 grados, Z = polo norte)
struct V3 { float x, y, z; };
static V3 operator+(V3 a, V3 b) { V3 r = { a.x + b.x, a.y + b.y, a.z + b.z }; return r; }
static V3 operator-(V3 a, V3 b) { V3 r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static V3 operator*(V3 a, float s) { V3 r = { a.x * s, a.y * s, a.z * s }; return r; }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cruz(V3 a, V3 b) { V3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
static float largo(V3 a) { return sqrtf(dot(a, a)); }
static V3 uni(V3 a) { const float l = largo(a); V3 x = { 1, 0, 0 }; return l > 1e-9f ? a * (1.0f / l) : x; }
static V3 tangente(V3 v, V3 n) { return uni(v - n * dot(v, n)); }
static V3 gira(V3 v, V3 e, float a) { const float c = cosf(a), s = sinf(a); return v * c + cruz(e, v) * s + e * (dot(e, v) * (1 - c)); }      // alrededor de e
static float menor(float a, float b) { return a < b ? a : b; }
static float mayor(float a, float b) { return a > b ? a : b; }
static float sat(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static float acota(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static float suave(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * (3 - 2 * t); }
static float mezcla(float a, float b, float t) { return a + (b - a) * t; }
static V3 mezcla(V3 a, V3 b, float t) { return a + (b - a) * t; }
static float suave5(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * t * (t * (6 * t - 15) + 10); }      // arranca y frena sin tiron
static float rebote(float t) { t = sat(t); const float s = 1.2f, u = t - 1; return u * u * ((s + 1) * u + s) + 1; }      // entra pasandose un poco
static const float PI = 3.14159265f, GR = PI / 180;

// ------------------------------------------------------------------ banderas: latitud y longitud. Los vecinos van algo separados, como en el mapa del juego, para que se distingan
enum { JAPAN, BRAZIL, USA, CHINA, USSR, INDIA, THAILAND, SPAIN };
static const struct { float lat, lon; int pais; } LUGAR[12] = {
	{ 31.9f, 130.9f, JAPAN }, { 37.6f, 140.2f, JAPAN }, { -6.5f, -56.0f, BRAZIL }, { 31.0f, -86.5f, USA }, { 47.3f, -121.9f, USA }, { 32.5f, 111.5f, CHINA },
	{ 55.8f, 40.0f, USSR }, { 23.0f, 78.6f, INDIA }, { 15.2f, 101.5f, THAILAND }, { 15.2f, 101.5f, THAILAND }, { 36.2f, -115.1f, USA }, { 40.3f, -3.9f, SPAIN } };
static const float* const BANDERA[8] = { H_B_JAPAN, H_B_BRAZIL, H_B_USA, H_B_CHINA, H_B_USSR, H_B_INDIA, H_B_THAILAND, H_B_SPAIN };
static const float* const NOMBRE[8] = { H_N_JAPAN, H_N_BRAZIL, H_N_USA, H_N_CHINA, H_N_USSR, H_N_INDIA, H_N_THAILAND, H_N_SPAIN };
static V3 punto3(float lat, float lon) { const float a = lat * GR, o = lon * GR; V3 r = { cosf(a) * cosf(o), cosf(a) * sinf(o), sinf(a) }; return r; }
static V3 lugar(int i) { return punto3(LUGAR[i].lat, LUGAR[i].lon); }

// ------------------------------------------------------------------ encuadre: g = punto de la Tierra que se mira, u = arriba en pantalla. El punto queda 20 grados por encima del centro del disco
struct Base { V3 g, u; };
struct Camara { V3 o, f, r, u, c, sol; float tx, ty, oy, pix, radio, cx, cy; };      // c = direccion del centro del disco; oy = desplazamiento de la lente; radio, cx, cy en pixeles
struct Pt { float x, y, z, w; };
static const float CAMPO = 8.0f * GR, ALTO_DISCO = 0.472f, RADIO = 0.372f, MIRA = 20.0f * GR;
static Base norteArriba(float lat, float lon) { Base b; b.g = punto3(lat, lon); V3 n = { 0, 0, 1 }; b.u = tangente(n, b.g); return b; }
static Camara camara(const Base& b, float zoom, int W, int H) {
	Camara k; const V3 r = cruz(b.u, b.g); k.c = uni(b.g * cosf(MIRA) - b.u * sinf(MIRA)); k.u = cruz(k.c, r); k.r = r; k.f = k.c * -1.0f;
	k.ty = tanf(CAMPO); k.tx = k.ty * W / H; const float s = 1 / (2 * RADIO * zoom * k.ty); k.o = k.c * sqrtf(1 + s * s); k.oy = 1 - 2 * ALTO_DISCO; k.pix = 2 * k.ty / H; k.radio = RADIO * zoom * H; k.cx = W * 0.5f; k.cy = H * ALTO_DISCO;
	k.sol = uni(k.r * -0.52f + k.u * 0.58f + k.c * 0.70f); return k; }
static Pt proyecta(const Camara& c, V3 p) { const V3 v = p - c.o; const float w = dot(v, c.f); Pt r = { dot(v, c.r) / c.tx, dot(v, c.u) / c.ty + c.oy * w, w * 0.5f, w }; return r; }

// ------------------------------------------------------------------ viaje: circulo maximo hasta tocar una vuelta alrededor de la bandera de destino. Todo es funcion del reloj del juego
static const float PASO = 0.0025f;
struct Viaje { int o, d; float fin; bool avion; float w0, lq, rho, giro, sale, band, llega, v, lado, tam, c, w, kw, wl, nace; V3 O, D, N;      // c, w, kw, wl: reloj de la vuelta, w en el cuadro c y kw por cuadro
	 Base ini, dest; std::vector<V3> p, t; std::vector<float> k; };
static void prepara(Viaje& r, int o, int d, float fin) {
	r.o = o; r.d = d; r.fin = fin; r.O = lugar(o); r.D = lugar(d); r.p.clear(); r.t.clear(); r.k.clear(); r.w0 = acosf(acota(dot(r.O, r.D), -1, 1)); r.avion = r.w0 > 0.03f;
	r.ini = norteArriba(LUGAR[o].lat, LUGAR[o].lon); r.dest = norteArriba(LUGAR[d].lat, LUGAR[d].lon); r.N = r.avion ? uni(cruz(r.O, r.D)) : r.dest.u;
	{ const V3 u = r.avion ? gira(r.ini.u, r.N, r.w0) : r.dest.u; r.giro = atan2f(dot(cruz(u, r.dest.u), r.D), dot(u, r.dest.u)); }      // lo que falta para acabar con el norte arriba: se reparte por el camino
	if (!r.avion) { r.sale = r.band = r.llega = 4; return; }
	r.sale = 5; r.llega = fin - 50; r.band = fin - 63; r.rho = acota(r.w0 * 0.9f, 0.13f, 0.235f); r.tam = acota(r.w0 * 0.85f, 0.23f, 0.42f); r.lq = acosf(acota(cosf(r.w0) / cosf(r.rho), -1, 1)); if (r.w0 < r.rho * 1.05f) r.lq = r.w0; r.v = r.rho * 0.050f;
	{ const V3 h = tangente(r.D, r.O), dir = gira(h, r.N, r.w0); r.lado = dot(cruz(r.dest.u, dir), r.D) > 0 ? 1.0f : -1.0f; }      // da la vuelta por detras de la bandera
	V3 p = r.O, t = { 0, 0, 0 }; float ks = 0; const float kmax = 1.35f / r.rho; const int n = int((r.lq + r.v * 170) / PASO) + 8;
	for (int i = 0; i < n; ++i) {
		const float q = acosf(acota(dot(p, r.D), -1, 1)); const V3 hacia = tangente(r.D, p), der = cruz(hacia, p) * r.lado;
		float psi = q > r.rho ? asinf(menor(1.0f, sinf(r.rho) / mayor(sinf(q), 0.01f))) : PI * 0.5f + (1 - q / r.rho) * 1.42f; if (q > PI * 0.5f) psi = asinf(menor(1.0f, sinf(r.rho) / mayor(sinf(q), 0.12f)));
		const V3 quiero = hacia * cosf(psi) + der * sinf(psi); if (i == 0) t = quiero;
		const V3 izq = cruz(p, t); const float e = atan2f(dot(quiero, izq), dot(quiero, t)), ff = r.lado / tanf(r.rho) * suave(r.rho * 1.60f, r.rho * 1.02f, q), k = acota(ff + e * 9.0f, -kmax, kmax); ks += (k - ks) * 0.045f; r.p.push_back(p); r.t.push_back(t); r.k.push_back(ks);
		const float a = ks * PASO; t = uni(t * cosf(a) + izq * sinf(a)); const V3 p2 = uni(p * cosf(PASO) + t * sinf(PASO)); t = tangente(uni(t * cosf(PASO) - p * sinf(PASO)), p2); p = p2; } }
static float rodar(float x) { return x <= 0 ? 0 : (x < 20 ? x * x * 0.025f : x - 10); }      // cuadros a velocidad de vuelta, ganada poco a poco
static float manso(const Viaje& r, float c) { return r.w + (c - r.c) * r.kw; }      // el mismo reloj sin pasar del doble de velocidad: la vuelta a la bandera no se da a toda prisa aunque se mantenga un boton
static float recorrido(const Viaje& r, float c) { const float x = mayor(0.0f, r.lq - r.v * rodar(r.wl - r.sale)); return r.v * rodar(manso(r, c) - r.sale) + x * suave5(r.sale, r.llega, c); }      // radianes volados: despega, cruza, frena y entra en la vuelta ya a su paso
static void enRuta(const Viaje& r, float l, V3& p, V3& t, float& k) {
	if (l <= 0) { p = uni(r.p[0] * cosf(l) + r.t[0] * sinf(l)); t = uni(r.t[0] * cosf(l) - r.p[0] * sinf(l)); k = r.k[0]; return; }
	float u = l / PASO; const int i = (std::min)(int(u), int(r.p.size()) - 2); u = menor(u - i, 1.0f); p = uni(mezcla(r.p[i], r.p[i + 1], u)); t = tangente(mezcla(r.t[i], r.t[i + 1], u), p); k = mezcla(r.k[i], r.k[i + 1], u); }
static Base enViaje(const Viaje& r, float c) {      // hacia donde se mira en el cuadro c
	if (!r.avion) return r.dest; const float s = suave5(r.sale + 1, r.llega + 5, c); Base b; b.g = gira(r.O, r.N, r.w0 * s); b.u = gira(gira(r.ini.u, r.N, r.w0 * s), b.g, r.giro * s); return b; }
struct Pose { V3 p, f, u, r; float alt, tam; };      // centro, morro, arriba, ala derecha, altura y tamano
static float altura(const Viaje& r, float c) { const float m = manso(r, c); return 0.030f + 0.060f * suave(r.sale - 4, r.sale + 26, m) + 0.055f * menor(r.w0, 1.6f) / 1.6f * suave(r.sale, r.sale + 34, m) * (1 - suave5(r.llega - 60, r.llega + 10, c)); }
static float tamano(const Viaje& r, float c) { return r.nace * r.tam * mezcla(0.42f, 1.0f, suave(r.sale - 5, r.sale + 28, manso(r, c))) * mezcla(1.0f, menor(1.0f, 0.285f / r.tam), suave5(r.llega - 50, r.llega + 30, c)); }
static float curva(const Viaje& r, float c) { float s = 0; for (int j = -3; j <= 3; ++j) { V3 g, t; float k; enRuta(r, recorrido(r, c + j * 5.0f), g, t, k); s += k * (4 - abs(j)); } return s / 16; }      // giro del rumbo, repartido en el tiempo: el avion se inclina antes de virar y se endereza despues
static Pose avion(const Viaje& r, float c, const Base& b) {
	Pose q; V3 g, t; float k; enRuta(r, recorrido(r, c), g, t, k); q.alt = altura(r, c); q.tam = tamano(r, c); const float dl = (recorrido(r, c + 7) - recorrido(r, c - 7)) / 7, dh = (altura(r, c + 7) - altura(r, c - 7)) / 7;
	const float cab = acota(atan2f(dh, mayor(dl, 0.004f)) * 0.8f, -0.20f, 0.30f) + 0.012f * sinf(c * 0.071f), al = acota(curva(r, c) * r.rho * 0.50f, -0.55f, 0.55f) + 0.07f * sinf(c * 0.052f + 0.6f);
	V3 f = t * cosf(cab) + g * sinf(cab), u = g * cosf(cab) - t * sinf(cab), d = cruz(f, u); q.p = g * (1 + q.alt); const V3 u2 = u * cosf(al) - d * sinf(al), r2 = d * cosf(al) + u * sinf(al);
	const V3 eje = tangente(cruz(b.g, b.u), g); const float in = 0.66f; q.f = gira(f, eje, in); q.u = gira(u2, eje, in); q.r = gira(r2, eje, in); return q; }      // inclinado hacia quien mira: se ve en tres cuartos, no en planta

// ------------------------------------------------------------------ direccion: lo unico que se recuerda es hacia donde mira el globo mientras se elige (un muelle) y las luces de las banderas
struct Memoria { bool viva; unsigned cuadro; float lat, lon, vlat, vlon; int foco, cur[2]; float luz[12]; float nombre[12]; float t, ex, tg, c, u, vf, mz, na; int o, d; };
struct Escena { Base b; float zoom, t, u; bool viaja; int foco; float luz[12], nombre[12]; };
static V3 entre(V3 a, V3 b, float t) { const float w = acosf(acota(dot(a, b), -1, 1)); const V3 e = cruz(a, b); return w < 0.001f || largo(e) < 1e-4f ? uni(mezcla(a, b, t)) : gira(a, uni(e), w * t); }      // por el camino mas corto de la esfera, a paso igual
static float vuelta(float a) { while (a > 180) a -= 360; while (a < -180) a += 360; return a; }
static void dirige(Memoria& m, Viaje& r, const Sf2hdGlobo& q, Escena& e) {
	int n = int(q.frame - m.cuadro); const bool sigue = m.viva && n >= -30 && n <= 90; n = sigue ? (std::max)(0, n) : 0; m.cuadro = q.frame; float paso = float(n);
	const bool viaja = q.phase == 2 && q.from >= 0 && q.from < 12 && q.to >= 0 && q.to < 12; int foco = m.foco;
	if (!sigue) { m.t = -999; m.ex = 0; for (int i = 0; i < 12; ++i) m.luz[i] = m.nombre[i] = 0; m.vlat = m.vlon = 0; m.cur[0] = m.cur[1] = -1; foco = -1; }
	if (q.phase == 0) { for (int i = 0; i < 2; ++i) if (q.human[i]) { if (q.cursor[i] != m.cur[i] || foco < 0) foco = q.cursor[i]; m.cur[i] = q.cursor[i]; } else m.cur[i] = -1; }      // con dos jugadores sigue al ultimo cursor que se movio
	else if (viaja) foco = q.from; else if (q.from >= 0) foco = q.from;
	if (foco < 0 || foco > 11) foco = 0;
	const float la = LUGAR[foco].lat, lo = LUGAR[foco].lon; if (!sigue) { m.lat = la; m.lon = lo; }
	for (int i = 0; i < n; ++i) {      // muelle critico con tope de velocidad: 2,7 grados por cuadro, y hasta 4 si el pais queda casi al otro lado del mundo
		const float w = 0.135f, tope = 2.7f + 1.3f * suave(60, 130, fabsf(vuelta(lo - m.lon))); m.vlat = acota(m.vlat + (la - m.lat) * w * w - 2 * w * m.vlat, -2.0f, 2.0f); m.vlon = acota(m.vlon + vuelta(lo - m.lon) * w * w - 2 * w * m.vlon, -tope, tope); m.lat += m.vlat; m.lon = vuelta(m.lon + m.vlon); }
	m.foco = foco; m.viva = true; e.foco = foco; e.viaja = viaja; e.b = norteArriba(m.lat, m.lon); e.zoom = 1; e.t = 0;
	if (viaja) {
		if (r.o != q.from || r.d != q.to || r.p.empty() == r.avion || fabsf(r.fin - q.end) > 0.5f) prepara(r, q.from, q.to, q.end);
		// reloj del dibujo. El del juego va a 1 por cuadro, y a 5 mientras alguien mantiene un boton de golpe (medido: espera, vuelo y pausa final); en el fundido se para y aqui sigue.
		// El dibujo lo persigue ganando y perdiendo velocidad en unos pocos cuadros. Solo se coloca de golpe si la escena es otra: viaje nuevo, estado cargado o rebobinado largo.
		const bool mismo = sigue && m.o == q.from && m.d == q.to; m.mz = !sigue ? 1 : mismo ? m.mz : 0; m.na = !sigue ? 10 : mismo ? menor(m.na + n, 10.0f) : 0; r.nace = suave5(0, 10, m.na);      // el avion nace de la bandera: crece desde nada en 10 cuadros
		if (mismo && q.t == m.t && q.t >= q.end - 1.5f) m.ex = menor(m.ex + n, 90.0f); else if (q.t != m.t) m.ex = 0;
		const float tg = q.t + m.ex, dt = tg - m.tg; if (!mismo || dt < -4 || dt > 5.0f * n + 12) { m.c = tg; m.u = m.vf = 1; r.w = tg; r.wl = r.llega; }
		else { const float c0 = m.c, w = 0.24f; for (int i = 1; i <= n; ++i) { m.vf += (dt / n - m.vf) * 0.45f; m.u = acota(m.u + acota(w * w * (m.tg + dt * i / n - m.c) + 2 * w * (m.vf - m.u), -0.8f, 0.8f), 0.55f, 9.0f); m.c += m.u; r.w += menor(m.u, 2.0f); } paso = m.c - c0; }
		r.c = m.c; r.kw = m.u > 2 ? 2 / m.u : 1; if (m.c < r.llega) r.wl += acota((manso(r, r.llega) - r.wl) * 0.12f, -3.0f, 0.4f) * n;      // al soltar cambia despacio, para que el avion nunca retroceda
		m.tg = tg; m.t = q.t; m.o = q.from; m.d = q.to; e.t = m.c; e.u = m.u; const Base v = enViaje(r, e.t); if (mismo) m.mz = menor(1, m.mz + menor(paso, 3.0f * n) / 26); const float x = suave5(0, 1, m.mz); const V3 g0 = e.b.g, u0 = e.b.u; e.b.g = entre(g0, v.g, x); e.b.u = tangente(mezcla(u0, v.u, x), e.b.g);      // si el globo aun venia girando hacia el pais elegido, se une al viaje poco a poco
		e.zoom = r.avion ? 1 - 0.045f * menor(r.w0, 1.2f) / 1.2f * suave(r.sale, r.sale + 30, e.t) * (1 - suave(r.llega - 40, r.llega + 10, e.t)) + 0.065f * suave(r.llega - 40, r.llega + 40, e.t) : 1 + 0.065f * suave(0, 52, e.t); }
	else { m.t = -999; m.ex = 0; m.o = m.d = -1; e.u = 1; }
	for (int i = 0; i < 12; ++i) {      // luces de las banderas y nombres
		bool on = false; if (q.phase == 0) on = (q.human[0] && q.cursor[0] == i) || (q.human[1] && q.cursor[1] == i); else if (viaja) on = i == q.to ? e.t >= r.band : (i == q.from && r.avion && e.t < (r.w0 < 0.35f ? 8 : r.band)); else on = i == q.from;
		const float v = viaja && i == q.to ? 1.0f / 24 : 1.0f / 9; m.luz[i] = acota(m.luz[i] + (on ? v : -1.0f / 9) * paso, 0, 1); if (!sigue && on) m.luz[i] = 1;
		const bool nom = on && (q.phase == 0 || (viaja && i == q.to)); m.nombre[i] = acota(m.nombre[i] + (nom ? 1.0f / 12 : -1.0f / 5) * paso, 0, 1); if (!sigue && nom) m.nombre[i] = 1; e.luz[i] = m.luz[i]; e.nombre[i] = m.nombre[i]; } }

// ------------------------------------------------------------------ recursos en la tarjeta
typedef bool (*Compilador)(const std::string& fuente, const char* entrada, const char* perfil, std::string& codigo, std::string& error);
enum { T_COLOR, T_DATOS, T_NUBES, T_RUIDO, T_HOJA, T_AVION, T_N };
enum { P_TIERRA, P_AVION, P_COMPONE, P_DIBUJO, P_LUZ, P_ESTELA, P_RUTA, P_N };
static const int RTW = 768, RTH = 640; static const float HW = 2048, HH = 1024;
struct Vert { float x, y, z, w; D3DCOLOR c; float u, v; };
struct Crudo { std::string tex[T_N], malla, vs[3], ps[P_N], error; };      // lo que lee y compila el hilo de carga
struct Globo {
	IDirect3DDevice9* dev; IDirect3DBaseTexture9* tex[T_N]; IDirect3DTexture9* rt; IDirect3DSurface9 *rts, *prof; IDirect3DStateBlock9* est;
	IDirect3DVertexShader9* vs[3]; IDirect3DPixelShader9* ps[P_N]; IDirect3DVertexDeclaration9* dec[3]; IDirect3DVertexBuffer9* vb; IDirect3DIndexBuffer9* ib; int nv, ni, paso; size_t mem; bool mide;
	Memoria m; Viaje viaje; std::vector<Vert> v; Camara k; Escena e; };
static bool leer(const std::string& f, std::string& s) { FILE* h = fopen(f.c_str(), "rb"); if (!h) return false; fseek(h, 0, SEEK_END); const long n = ftell(h); fseek(h, 0, SEEK_SET); bool ok = n > 0; if (ok) { s.resize(n); ok = fread(&s[0], 1, n, h) == size_t(n); } fclose(h); return ok; }
static bool lee_todo(const char* carpeta, Compilador comp, Crudo& c, const char* extra = "") {      // disco y compilador; sin tocar la tarjeta: puede ir en un hilo
	const std::string d = std::string(carpeta) + "/"; static const char* const f[T_N] = { "tierra-color", "tierra-datos", "nubes", "ruido", "hoja", "avion" };
	for (int i = 0; i < T_N; ++i) if (!leer(d + f[i] + ".dds", c.tex[i]) || c.tex[i].size() < 128 || memcmp(c.tex[i].data(), "DDS ", 4)) { c.error = d + f[i] + ".dds"; return false; }
	if (!leer(d + "avion.bin", c.malla) || c.malla.size() < 16 || memcmp(c.malla.data(), "AVN1", 4)) { c.error = d + "avion.bin"; return false; }
	std::string s; if (!leer(d + "globo.hlsl", s)) { c.error = d + "globo.hlsl"; return false; } char pre[200]; _locale_t loc = _create_locale(LC_NUMERIC, "C"); _snprintf_l(pre, 199, "#define HOJA_SOMBRA float4(%.7f, %.7f, %.7f, %.7f)\n", loc, H_SOMBRA[0] / HW, H_SOMBRA[1] / HH, H_SOMBRA[2] / HW, H_SOMBRA[3] / HH); pre[199] = 0; _free_locale(loc); s = std::string(extra) + pre + s;
	static const char* const nv[3] = { "rayo_vs", "dibujo_vs", "avion_vs" }; static const char* const np[P_N] = { "tierra_ps", "avion_ps", "compone_ps", "dibujo_ps", "luz_ps", "estela_ps", "ruta_ps" };
	for (int i = 0; i < 3; ++i) if (!comp(s, nv[i], "vs_3_0", c.vs[i], c.error)) return false; for (int i = 0; i < P_N; ++i) if (!comp(s, np[i], "ps_3_0", c.ps[i], c.error)) return false; return true; }
static IDirect3DBaseTexture9* textura(Globo* g, const std::string& s) {      // DDS DXT1, DXT5 o ARGB; textura o cubo, con sus mips
	const DWORD* h = (const DWORD*)s.data(); const int H = h[3], W = h[4], M = h[7]; const DWORD cc = h[21]; const bool cubo = (h[28] & 0x200) != 0; const D3DFORMAT f = cc ? (D3DFORMAT)cc : D3DFMT_A8R8G8B8; const int blk = cc == D3DFMT_DXT1 ? 8 : 16;
	IDirect3DCubeTexture9 *cs = 0, *cd = 0; IDirect3DTexture9 *ts = 0, *td = 0; HRESULT a, b;
	if (cubo) { a = g->dev->CreateCubeTexture(W, M, 0, f, D3DPOOL_SYSTEMMEM, &cs, 0); b = g->dev->CreateCubeTexture(W, M, 0, f, D3DPOOL_DEFAULT, &cd, 0); } else { a = g->dev->CreateTexture(W, H, M, 0, f, D3DPOOL_SYSTEMMEM, &ts, 0); b = g->dev->CreateTexture(W, H, M, 0, f, D3DPOOL_DEFAULT, &td, 0); }
	const char *p = s.data() + 128, *fin = s.data() + s.size(); bool ok = SUCCEEDED(a) && SUCCEEDED(b);
	for (int c = 0; ok && c < (cubo ? 6 : 1); ++c) for (int m = 0; ok && m < M; ++m) {
		const int w = (std::max)(1, W >> m), al = (std::max)(1, H >> m), fil = cc ? (std::max)(1, (w + 3) / 4) * blk : w * 4, nf = cc ? (std::max)(1, (al + 3) / 4) : al; D3DLOCKED_RECT lr;
		if (p + size_t(fil) * nf > fin || FAILED(cubo ? cs->LockRect((D3DCUBEMAP_FACES)c, m, &lr, 0, 0) : ts->LockRect(m, &lr, 0, 0))) { ok = false; break; }
		for (int y = 0; y < nf; ++y) memcpy((char*)lr.pBits + y * lr.Pitch, p + size_t(y) * fil, fil); p += size_t(fil) * nf; g->mem += size_t(fil) * nf; if (cubo) cs->UnlockRect((D3DCUBEMAP_FACES)c, m); else ts->UnlockRect(m); }
	IDirect3DBaseTexture9 *S = cubo ? (IDirect3DBaseTexture9*)cs : ts, *R = cubo ? (IDirect3DBaseTexture9*)cd : td; if (ok) ok = SUCCEEDED(g->dev->UpdateTexture(S, R)); if (S) S->Release(); if (!ok && R) { R->Release(); R = 0; } return R; }
template<class T> static void suelta(T*& p) { if (p) { p->Release(); p = 0; } }
static void libera(Globo* g) { if (!g) return; for (int i = 0; i < T_N; ++i) suelta(g->tex[i]); suelta(g->rts); suelta(g->rt); suelta(g->prof); suelta(g->est); for (int i = 0; i < 3; ++i) { suelta(g->vs[i]); suelta(g->dec[i]); } for (int i = 0; i < P_N; ++i) suelta(g->ps[i]); suelta(g->vb); suelta(g->ib); delete g; }
static Globo* nuevo(IDirect3DDevice9* dev) { Globo* g = new Globo(); g->dev = dev; return g; }
static int sube(Globo* g, Crudo& c) {      // una textura por llamada (para no dar tirones). 1 = listo, 0 = sigue, -1 = no se pudo
	IDirect3DDevice9* D = g->dev; if (g->paso < T_N) { if (!(g->tex[g->paso] = textura(g, c.tex[g->paso]))) return -1; std::string().swap(c.tex[g->paso]); ++g->paso; return 0; }
	for (int i = 0; i < 3; ++i) if (FAILED(D->CreateVertexShader((const DWORD*)c.vs[i].data(), &g->vs[i]))) return -1; for (int i = 0; i < P_N; ++i) if (FAILED(D->CreatePixelShader((const DWORD*)c.ps[i].data(), &g->ps[i]))) return -1;
	const D3DVERTEXELEMENT9 F = D3DDECL_END(); const BYTE P = D3DDECLUSAGE_POSITION, T = D3DDECLUSAGE_TEXCOORD, C = D3DDECLUSAGE_COLOR, N = D3DDECLUSAGE_NORMAL;
	const D3DVERTEXELEMENT9 d0[] = { { 0, 0, D3DDECLTYPE_FLOAT4, 0, P, 0 }, { 0, 16, D3DDECLTYPE_FLOAT3, 0, T, 0 }, F }, d1[] = { { 0, 0, D3DDECLTYPE_FLOAT4, 0, P, 0 }, { 0, 16, D3DDECLTYPE_D3DCOLOR, 0, C, 0 }, { 0, 20, D3DDECLTYPE_FLOAT2, 0, T, 0 }, F }, d2[] = { { 0, 0, D3DDECLTYPE_FLOAT3, 0, P, 0 }, { 0, 12, D3DDECLTYPE_FLOAT3, 0, N, 0 }, { 0, 24, D3DDECLTYPE_FLOAT2, 0, T, 0 }, F };
	if (FAILED(D->CreateVertexDeclaration(d0, &g->dec[0])) || FAILED(D->CreateVertexDeclaration(d1, &g->dec[1])) || FAILED(D->CreateVertexDeclaration(d2, &g->dec[2]))) return -1;
	const std::string& m = c.malla; g->nv = ((const int*)m.data())[1]; g->ni = ((const int*)m.data())[2]; void* q; const size_t bv = size_t(g->nv) * 32, bi = size_t(g->ni) * 2; if (m.size() < 16 + bv + bi) return -1;
	if (FAILED(D->CreateVertexBuffer(UINT(bv), D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &g->vb, 0)) || FAILED(D->CreateIndexBuffer(UINT(bi), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &g->ib, 0))) return -1;
	if (FAILED(g->vb->Lock(0, 0, &q, 0))) return -1; memcpy(q, m.data() + 16, bv); g->vb->Unlock(); if (FAILED(g->ib->Lock(0, 0, &q, 0))) return -1; memcpy(q, m.data() + 16 + bv, bi); g->ib->Unlock();
	if (FAILED(D->CreateTexture(RTW, RTH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g->rt, 0)) || FAILED(g->rt->GetSurfaceLevel(0, &g->rts)) || FAILED(D->CreateDepthStencilSurface(RTW, RTH, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, TRUE, &g->prof, 0))) return -1;
	g->mem += size_t(RTW) * RTH * 6; return SUCCEEDED(D->CreateStateBlock(D3DSBT_ALL, &g->est)) ? 1 : -1; }

// ------------------------------------------------------------------ dibujo
static D3DCOLOR col(float r, float g, float b, float a) { const float v[4] = { a, r, g, b }; DWORD c = 0; for (int i = 0; i < 4; ++i) c = (c << 8) | DWORD(sat(v[i]) * 255 + 0.5f); return c; }
static void punto(Globo* g, Pt p, D3DCOLOR c, float u, float v) { const Vert q = { p.x, p.y, p.z, p.w, c, u, v }; g->v.push_back(q); }
static void tira(Globo* g, int ps) { if (g->v.size() >= 4) { g->dev->SetPixelShader(g->ps[ps]); g->dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, UINT(g->v.size()) - 2, &g->v[0], sizeof(Vert)); } g->v.clear(); }
static void cuadro(Globo* g, V3 c, V3 x, V3 y, const float* h, D3DCOLOR t, int ps) {      // rectangulo en el espacio con un dibujo de la hoja (h) o entero (0..1)
	float u0 = 0, v0 = 0, u1 = 1, v1 = 1; if (h) { u0 = h[0] / HW; v0 = h[1] / HH; u1 = u0 + h[2] / HW; v1 = v0 + h[3] / HH; } const Camara& k = g->k;
	punto(g, proyecta(k, c - x + y), t, u0, v0); punto(g, proyecta(k, c + x + y), t, u1, v0); punto(g, proyecta(k, c - x - y), t, u0, v1); punto(g, proyecta(k, c + x - y), t, u1, v1); tira(g, ps); }
static void plano(Globo* g, float cx, float cy, float alto, const float* h, D3DCOLOR t, int W, int H) {      // dibujo de la hoja en pantalla: centro y alto en alturas de pantalla
	const float hy = alto, hx = alto * h[2] / h[3] * H / W, x = cx, y = 1 - 2 * cy, u0 = h[0] / HW, v0 = h[1] / HH, u1 = u0 + h[2] / HW, v1 = v0 + h[3] / HH;
	const Pt a = { x - hx, y + hy, 0.5f, 1 }, b = { x + hx, y + hy, 0.5f, 1 }, c = { x - hx, y - hy, 0.5f, 1 }, d = { x + hx, y - hy, 0.5f, 1 }; punto(g, a, t, u0, v0); punto(g, b, t, u1, v0); punto(g, c, t, u0, v1); punto(g, d, t, u1, v1); tira(g, P_DIBUJO); }
static float visible(const Camara& k, V3 p) { return sat((dot(uni(p), k.c) - 0.13f) * 9); }      // 0 en la cara de atras
// bandera en su asta, clavada en el suelo y de pie en la pantalla. luz: 0 apagada, 1 encendida (crece y ondea)
static void bandera(Globo* g, int i, float luz, float grande, float c, bool vencido, const float* rotulo, const float* rotulo2) {
	const Camara& k = g->k; const V3 D = lugar(i); float ve = visible(k, D); if (ve <= 0) return; const float e = rebote(luz), alto = mezcla(0.108f, grande, e), an = alto * 0.90f, al = an * 216 / 344 * 1.02f, br = mezcla(0.60f, 1.0f, sat(luz * 1.5f));
	const V3 up = uni(D * 0.28f + k.u), x = uni(k.r + k.c * 0.10f), z = cruz(up, x), pie = D * 1.002f;
	{ const Pt a = proyecta(k, pie + up * (alto + 0.02f)), b = proyecta(k, pie + up * alto + x * an); const float y = (1 - a.y / a.w) * 0.5f, x0 = a.x / a.w * k.tx / k.ty * 0.5f, x1 = b.x / b.w * k.tx / k.ty * 0.5f; ve *= 1 - (1 - suave(0.082f, 0.108f, y)) * suave(-0.200f, -0.172f, x1) * (1 - suave(0.172f, 0.200f, x0)); if (ve <= 0) return; }      // detras del titulo PLAYER SELECT se apaga
	if (luz > 0.02f) for (int j = 0; j < 2; ++j) { const float q = fmodf(c + j * 27, 54.0f) / 54, R = (0.02f + alto * 0.62f * q) * e; cuadro(g, D * 1.004f, tangente(k.r, D) * R, tangente(k.u, D) * R, H_ARO, col(1, 0.86f, 0.35f, (1 - q) * 0.95f * sat(luz * 2) * ve), P_DIBUJO); }
	cuadro(g, pie + up * (alto * 0.5f), k.r * (0.0042f + 0.012f * alto), up * (alto * 0.5f), H_ASTA, col(br, br, br, ve), P_DIBUJO);
	const float* b = BANDERA[LUGAR[i].pais]; const int N = luz > 0.02f ? 18 : 1, F = luz > 0.02f ? 3 : 1; const float pu = 2.0f / 344, pv = 2.0f / 216;
	for (int f = 0; f < F; ++f) { for (int n = 0; n <= N; ++n) for (int j = 0; j < 2; ++j) { const float u = -pu + (1 + 2 * pu) * n / N, v = -pv + (1 + 2 * pv) * (f + j) / F, w = u * 5.2f - c * 0.155f + v * 0.7f, am = an * 0.075f * powf(sat(u), 0.8f) * sat(luz), s = cosf(w) * sat(u * 2.2f) * sat(luz);
			const V3 p = pie + up * (alto * 0.985f - v * al) + x * (0.002f + u * an) + (up * 0.55f - z * 0.6f) * (sinf(w) * am); const float q = (0.92f + 0.13f * s) * br; punto(g, proyecta(k, p), col(q, q, q, ve), (b[0] + u * b[2]) / HW, (b[1] + v * b[3]) / HH); } tira(g, P_DIBUJO); }
	cuadro(g, pie + up * (alto + 0.004f), k.r * (0.006f + 0.022f * alto), k.u * (0.006f + 0.022f * alto), H_BOLA, col(br, br, br, ve), P_DIBUJO);
	if (vencido) { const float t = 0.040f + 0.14f * alto; cuadro(g, pie + up * (alto * 0.985f - al * 0.5f) + x * (an * 0.5f), k.r * t, k.u * t, H_ASPA, col(1, 1, 1, ve), P_DIBUJO); }
	const Pt al2 = proyecta(k, pie + up * (alto + 0.07f)); const float th = 0.052f, vt = ve * sat(((1 - al2.y / al2.w) * 0.5f - 0.095f) * 30); float tx = 0.006f; for (int r = 0; r < 2; ++r) { const float* h = r ? rotulo2 : rotulo; if (!h) continue; const float w = th * h[2] / h[3]; cuadro(g, pie + up * (alto + 0.020f + th) + x * (tx + w), k.r * w, k.u * th, h, col(1, 1, 1, sat(luz * 2 - 1) * vt), P_DIBUJO); tx += w * 2 + 0.01f; } }
static void dibujaAvion(Globo* g, float c, int W, int H, IDirect3DSurface9* destino, const D3DVIEWPORT9& vp, const float* med) {
	IDirect3DDevice9* D = g->dev; const Camara& k = g->k; const Viaje& r = g->viaje; const Base& b = g->e.b; const Pose a = avion(r, c, b); const float T = a.tam;
	// estelas de los motores: donde estaba cada uno en los cuadros anteriores
	static const V3 mot[2] = { { 0.02f, -0.062f, 0.162f }, { 0.02f, -0.062f, -0.162f } }; const int K = 40; const float pe = 1.15f * acota(g->e.u, 1.0f, 3.0f), br = acota(1 + (g->e.u - 1) * 0.12f, 1.0f, 1.4f);      // al acelerar, mas larga y mas densa
	for (int m = 0; m < 2; ++m) { V3 ant = {}, pts[K + 1]; for (int j = 0; j <= K; ++j) { const Pose q = avion(r, c - j * pe, b); const V3 l = mot[m] * q.tam; pts[j] = q.p + q.f * l.x + q.u * l.y + q.r * l.z; }
		float lon = 0; for (int j = 0; j <= K; ++j) { const V3 t = uni(pts[(std::max)(j - 1, 0)] - pts[(std::min)(j + 1, K)]), lado = uni(cruz(t, k.c)); const float e = float(j) / K, w = (0.010f + 0.055f * powf(e, 0.75f)) * T * br, al = 0.80f * br * sat(j * 0.5f) * (1 - e) * (1 - e * 0.3f) * visible(k, pts[j]) * sat((c - j * pe - r.sale) * 0.2f); if (j) lon += largo(pts[j] - ant); ant = pts[j];
			const D3DCOLOR z = col(1, 0.96f, 0.88f, al); punto(g, proyecta(k, pts[j] - lado * w), z, 0, lon * 2.2f + m * 0.31f); punto(g, proyecta(k, pts[j] + lado * w), z, 1, lon * 2.2f + m * 0.31f); } tira(g, P_ESTELA); }
	// el avion se dibuja aparte, 1,6 veces mas grande y con profundidad propia, y se reduce sobre la escena: bordes suaves sin multimuestreo
	float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (int i = 0; i < 8; ++i) { const V3 l = { (i & 1 ? 0.492f : -0.525f) * T, (i & 2 ? 0.258f : -0.096f) * T, (i & 4 ? 0.48f : -0.48f) * T }; Pt p = proyecta(k, a.p + a.f * l.x + a.u * l.y + a.r * l.z); p.x /= p.w; p.y /= p.w; x0 = menor(x0, p.x); x1 = mayor(x1, p.x); y0 = menor(y0, p.y); y1 = mayor(y1, p.y); }
	const int px0 = int(floorf((x0 * 0.5f + 0.5f) * W)) - 1, px1 = int(ceilf((x1 * 0.5f + 0.5f) * W)) + 1, py0 = int(floorf((0.5f - y1 * 0.5f) * H)) - 1, py1 = int(ceilf((0.5f - y0 * 0.5f) * H)) + 1; if (px1 <= 0 || py1 <= 0 || px0 >= W || py0 >= H) return;
	const float ss = menor(1.6f, menor(float(RTW) / (px1 - px0), float(RTH) / (py1 - py0))); const int rw = (std::min)(RTW, int((px1 - px0) * ss)), rh = (std::min)(RTH, int((py1 - py0) * ss));
	const float cx = float(px0 + px1) / W - 1, cy = 1 - float(py0 + py1) / H, sx = float(W) / (px1 - px0), sy = float(H) / (py1 - py0), w0 = dot(a.p - k.o, k.f), cerca = w0 - T, lejos = w0 + T;
	const V3 ej[4] = { a.f * T, a.u * T, a.r * T, a.p - k.o }; float M[7][4]; for (int i = 0; i < 4; ++i) { const float Z = dot(ej[i], k.f), X = dot(ej[i], k.r) / k.tx, Y = dot(ej[i], k.u) / k.ty + k.oy * Z;
		M[0][i] = (X - cx * Z) * sx; M[1][i] = (Y - cy * Z) * sy; M[2][i] = (Z - (i == 3 ? cerca : 0)) * lejos / (lejos - cerca); M[3][i] = Z; const V3 e = i == 3 ? a.p : ej[i]; M[4][i] = e.x; M[5][i] = e.y; M[6][i] = e.z; }
	const float mr[4] = { -1.0f / rw, 1.0f / rh, 0, 0 }, reb[4] = { 0.16f, 0.27f, 0.42f, 0 };
	D->SetRenderTarget(0, g->rts); D->SetDepthStencilSurface(g->prof); const D3DVIEWPORT9 v2 = { 0, 0, DWORD(rw), DWORD(rh), 0, 1 }; D->SetViewport(&v2); D->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0);
	D->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); D->SetRenderState(D3DRS_ZENABLE, TRUE); D->SetRenderState(D3DRS_ZWRITEENABLE, TRUE); D->SetVertexDeclaration(g->dec[2]); D->SetVertexShader(g->vs[2]); D->SetPixelShader(g->ps[P_AVION]); D->SetVertexShaderConstantF(0, &M[0][0], 7); D->SetVertexShaderConstantF(7, mr, 1); D->SetPixelShaderConstantF(7, reb, 1);
	D->SetStreamSource(0, g->vb, 0, 32); D->SetIndices(g->ib); D->SetTexture(5, g->tex[T_AVION]); D->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR); D->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, g->nv, 0, g->ni / 3);
	D->SetRenderTarget(0, destino); D->SetDepthStencilSurface(0); D->SetViewport(&vp); D->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); D->SetRenderState(D3DRS_ZENABLE, FALSE); D->SetRenderState(D3DRS_ZWRITEENABLE, FALSE); D->SetVertexDeclaration(g->dec[1]); D->SetVertexShader(g->vs[1]); D->SetVertexShaderConstantF(7, med, 1);
	D->SetTexture(5, g->rt); D->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_NONE); const float U = float(rw) / RTW, V = float(rh) / RTH, nx0 = 2.0f * px0 / W - 1, nx1 = 2.0f * px1 / W - 1, ny0 = 1 - 2.0f * py0 / H, ny1 = 1 - 2.0f * py1 / H; const Pt q[4] = { { nx0, ny0, 0.5f, 1 }, { nx1, ny0, 0.5f, 1 }, { nx0, ny1, 0.5f, 1 }, { nx1, ny1, 0.5f, 1 } };
	punto(g, q[0], ~0u, 0, 0); punto(g, q[1], ~0u, U, 0); punto(g, q[2], ~0u, 0, V); punto(g, q[3], ~0u, U, V); tira(g, P_COMPONE);
	const struct { V3 l; float t; D3DCOLOR z; } luz[3] = { { { -0.175f, 0.03f, -0.472f }, 0.045f, col(1, 0.16f, 0.10f, 1) }, { { -0.175f, 0.03f, 0.472f }, 0.045f, col(0.15f, 1, 0.35f, 1) }, { { -0.505f, 0.05f, 0 }, 0.11f, 0 } };      // luces de posicion y destello
	for (int i = 0; i < 3; ++i) { const float de = fmodf(c, 44.0f), z = 1 - de / 5; if (i == 2 && z <= 0) continue; const V3 l = luz[i].l * T; cuadro(g, a.p + a.f * l.x + a.u * l.y + a.r * l.z, k.r * (luz[i].t * T), k.u * (luz[i].t * T), 0, i == 2 ? col(z, z, z, 1) : luz[i].z, P_LUZ); } }
}
#ifdef SF2HD_TEXTURE_WIDTH
#include "sf2hd_elige_draw.h"		// v30: bustos de VERSUS y cuadricula grande
#endif
namespace sfglobo {
// Pinta la escena y la interfaz en la vista (x0, y0, W, H) del lienzo actual, dentro de BeginScene, y deja el dispositivo como estaba. ui = interfaz premultiplicada de 384x224 px nativos, en la esquina (uw x uh) de la textura.
static bool pinta(Globo* g, const Sf2hdGlobo& q, int x0, int y0, int W, int H, IDirect3DTexture9* ui, float uw, float uh) {
	IDirect3DDevice9* D = g->dev; if (W < 16 || H < 16) return false; Escena& e = g->e; dirige(g->m, g->viaje, q, e); g->k = camara(e.b, e.zoom, W, H); const Camara& k = g->k; const Viaje& r = g->viaje; const float c = float(q.frame % 14080u), br = sat(q.light); const bool vuela = e.viaja && r.avion, avi = vuela && r.nace > 0.01f;
	IDirect3DSurface9 *destino = 0, *profAnt = 0; if (FAILED(D->GetRenderTarget(0, &destino))) return false; D->GetDepthStencilSurface(&profAnt); g->est->Capture(); D3DVIEWPORT9 antes; D->GetViewport(&antes);
	const D3DVIEWPORT9 vp = { DWORD(x0), DWORD(y0), DWORD(W), DWORD(H), 0, 1 }; D->SetDepthStencilSurface(0); D->SetViewport(&vp);
	static const DWORD rs[][2] = { { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_SCISSORTESTENABLE, FALSE }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SRGBWRITEENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 15 }, { D3DRS_SEPARATEALPHABLENDENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD }, { D3DRS_SRCBLEND, D3DBLEND_ONE }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA }, { D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_CLIPPING, TRUE }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_MULTISAMPLEANTIALIAS, FALSE }, { D3DRS_DEPTHBIAS, 0 }, { D3DRS_SLOPESCALEDEPTHBIAS, 0 } };
	for (size_t i = 0; i < sizeof(rs) / sizeof(rs[0]); ++i) D->SetRenderState((D3DRENDERSTATETYPE)rs[i][0], rs[i][1]); D->SetStreamSourceFreq(0, 1);
	for (int i = 0; i < T_N; ++i) { D->SetTexture(i, g->tex[i]); const DWORD di = i == T_RUIDO ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP; D->SetSamplerState(i, D3DSAMP_ADDRESSU, di); D->SetSamplerState(i, D3DSAMP_ADDRESSV, di); D->SetSamplerState(i, D3DSAMP_ADDRESSW, di); D->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); D->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); D->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR); D->SetSamplerState(i, D3DSAMP_MIPMAPLODBIAS, 0); D->SetSamplerState(i, D3DSAMP_MAXMIPLEVEL, 0); D->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, 0); }
	const float med[4] = { -1.0f / W, 1.0f / H, 0, 0 }, gn = NUBES_GIRO + c * 0.00012f; float ps[7][4] = { { k.o.x, k.o.y, k.o.z, c }, { k.sol.x, k.sol.y, k.sol.z, cosf(gn) }, { k.pix, br, 1.0f / W, 1.0f / H }, { 0, 0, 0, 1 }, { 0, 0, 0, 0 }, { 0, 0, 0, sinf(gn) }, { x0 + k.cx, y0 + k.cy, 1 / k.radio, 0 } };
	if (avi) { const Pose a = avion(r, e.t, e.b); const float bs = dot(a.p, k.sol), ds = bs * bs - (dot(a.p, a.p) - 1); const V3 sc = ds > 0 && bs > 0 ? uni(a.p - k.sol * (bs - sqrtf(ds))) : uni(a.p), sf = tangente(a.f, sc), sr = tangente(a.r - sf * dot(a.r, sf), sc); const float t[3][4] = { { sc.x, sc.y, sc.z, 1 / (1.14f * a.tam) }, { sf.x, sf.y, sf.z, 0.62f }, { sr.x, sr.y, sr.z, ps[5][3] } }; memcpy(ps[3], t, sizeof(t)); }
	D->SetPixelShaderConstantF(0, &ps[0][0], 7); D->SetVertexShaderConstantF(7, med, 1);
	{ float v[4][7]; for (int i = 0; i < 4; ++i) { const float x = i & 1 ? 1.f : -1.f, y = i & 2 ? -1.f : 1.f; const V3 d = k.f + k.r * (x * k.tx) + k.u * ((y - k.oy) * k.ty); const float z[7] = { x, y, 0.5f, 1, d.x, d.y, d.z }; memcpy(v[i], z, sizeof z); } D->SetVertexDeclaration(g->dec[0]); D->SetVertexShader(g->vs[0]); D->SetPixelShader(g->ps[P_TIERRA]); D->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, 28); }
	if (g->mide) { g->est->Apply(); D->SetViewport(&antes); destino->Release(); if (profAnt) profAnt->Release(); return true; }      // banco: solo la silueta
	D->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); D->SetVertexDeclaration(g->dec[1]); D->SetVertexShader(g->vs[1]);
	if (vuela) {      // linea roja que se va trazando: de la bandera de origen hasta el avion, y al llegar hasta la bandera de destino
		const float l = recorrido(r, e.t), b = suave(r.llega - 40, r.llega, e.t), s = menor(1.0f, l / r.lq); const V3 h = tangente(r.D, r.O); const int n = 64; V3 P[n + 1];
		for (int i = 0; i <= n; ++i) { V3 p, t; float kk; enRuta(r, menor(l, r.lq) * i / n, p, t, kk); const float w = r.w0 * s * i / n; P[i] = uni(mezcla(p, r.O * cosf(w) + h * sinf(w), b)) * 1.004f; }
		for (int i = 0; i <= n; ++i) { const V3 t = P[(std::min)(i + 1, n)] - P[i ? i - 1 : 0], la = uni(cruz(t, k.c)) * (6.2f / 1080 * H * k.pix * largo(k.o)); const D3DCOLOR z = col(1, 1, 1, visible(k, P[i])); if (l < 0.01f) break; punto(g, proyecta(k, P[i] - la), z, 0, 0); punto(g, proyecta(k, P[i] + la), z, 1, 0); } tira(g, P_RUTA); }
	// banderas, de arriba abajo en pantalla; Tailandia es la misma para Bison y Sagat. El avion y su estela van despues: vuelan por encima de todas
	int orden[12], n = 0; float yy[12]; for (int i = 0; i < 12; ++i) { if (i == 9) continue; yy[i] = dot(lugar(i), k.u); int j = n++; while (j > 0 && yy[orden[j - 1]] < yy[i]) { orden[j] = orden[j - 1]; --j; } orden[j] = i; }
	const int fin = e.viaja ? (q.to == 9 ? 8 : q.to) : -1;
	for (int a = 0; a < n; ++a) { const int i = orden[a];
		float luz = e.luz[i]; bool ven = ((q.beaten >> i) & 1) != 0; const float *r1 = 0, *r2 = 0; int id = i; if (i == 8) { luz = mayor(luz, e.luz[9]); ven = ven && ((q.beaten >> 9) & 1); if (e.luz[9] > e.luz[8]) id = 9; }
		if (q.phase == 0 && q.human[0] && q.human[1]) { if (q.cursor[0] == i || (i == 8 && q.cursor[0] == 9)) r1 = H_1P; if (q.cursor[1] == i || (i == 8 && q.cursor[1] == 9)) r2 = H_2P; }
		(void)id; bandera(g, i, luz, i == fin ? 0.31f : 0.185f, c, ven && luz < 0.3f, r1, r2); }
	if (avi) dibujaAvion(g, e.t, W, H, destino, vp, med);
#ifdef SF2HD_TEXTURE_WIDTH
	const bool grande = SfSelLista(q); if (grande) { SfSelDibuja(g, q, W, H); sfSelVista[0] = 1; sfSelVista[1] = float(y0); sfSelVista[2] = float(H); }		// v30
#else
	const bool grande = false;
#endif
	const bool ancha = W * 9 > H * 14; const float pdos[3] = { grande && !ancha ? 0.35f : 0.40f, !grande ? 0.592f : ancha ? 0.558f : 0.575f, grande && !ancha ? 0.052f : 0.056f }, puno[4] = { !grande ? 0.590f : ancha ? 0.556f : 0.572f, !grande ? 0.072f : ancha ? 0.066f : 0.060f, grande ? 0.548f : 0.580f, grande ? 0.086f : 0.092f };		// v30: la cuadricula grande empieza mas arriba
	// nombre del pais, justo encima de la barra de personajes; con dos jugadores en paises distintos, uno a cada lado
	{ int a[2] = { -1, -1 }; float f[2] = { 0, 0 }; for (int i = 0; i < 12; ++i) if (e.nombre[i] > 0) { const int p = LUGAR[i].pais; int s = a[0] < 0 || a[0] == p ? 0 : 1; if (e.nombre[i] > f[s] || a[s] < 0) { a[s] = p; f[s] = mayor(f[s], e.nombre[i]); } }
		const bool dos = q.phase == 0 && q.human[0] && q.human[1] && LUGAR[q.cursor[0]].pais != LUGAR[q.cursor[1]].pais;
		if (dos) for (int s = 0; s < 2; ++s) { const float x = e.nombre[q.cursor[s]]; plano(g, (s ? pdos[0] : -pdos[0]) * H / W, pdos[1], pdos[2] * mezcla(1.35f, 1.0f, rebote(x)), NOMBRE[LUGAR[q.cursor[s]].pais], col(1, 1, 1, sat(x * 1.6f)), W, H); }
		else { int m = 0; for (int i = 1; i < 12; ++i) if (e.nombre[i] > e.nombre[m]) m = i; const float x = e.nombre[m]; if (x > 0) plano(g, 0, puno[e.viaja ? 2 : 0], puno[e.viaja ? 3 : 1] * mezcla(1.5f, 1.0f, rebote(x)), NOMBRE[LUGAR[m].pais], col(1, 1, 1, sat(x * 1.6f)), W, H); } }
	// interfaz del juego: en 16:9 lo de 1P va pegado al borde izquierdo, lo de 2P al derecho y la barra en el centro
	if (ui && grande) { D->SetTexture(5, ui); D->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_NONE); const float bw = H * 4 / 3.0f, mar = mayor(0.0f, W - bw), in = mar > 0 ? uw / 1536 : 0;		// v30: del juego solo queda la fila de arriba: el titulo y, a los lados, PUSH START o INSERT COIN (mas abajo asoman los marcos del mapa viejo)
		static const float tr[3][3] = { { 0, 128, 16 }, { 128, 256, 22 }, { 256, 384, 16 } };
		for (int t = 0; t < 3; ++t) { const float a = tr[t][0], b = tr[t][1], dx = mar * t * 0.5f, xa = (dx + a / 384 * bw) / W * 2 - 1, xb = (dx + b / 384 * bw) / W * 2 - 1, yb = 1 - 2 * tr[t][2] / 224, ua = a / 384 * uw + (a > 0 ? in : 0), ub = b / 384 * uw - (b < 384 ? in : 0), vb = tr[t][2] / 224 * uh;
			const Pt p[4] = { { xa, 1, 0.5f, 1 }, { xb, 1, 0.5f, 1 }, { xa, yb, 0.5f, 1 }, { xb, yb, 0.5f, 1 } }; for (int i = 0; i < 4; ++i) punto(g, p[i], ~0u, i & 1 ? ub : ua, i & 2 ? vb : 0); tira(g, P_COMPONE); } }
	else if (ui) { D->SetTexture(5, ui); D->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_NONE); const float bw = H * 4 / 3.0f, mar = mayor(0.0f, W - bw); static const float corte[2][4] = { { 0, 128, 256, 384 }, { 0, 96, 288, 384 } }, fila[3] = { 0, 28, 224 };
		for (int f = 0; f < 2; ++f) for (int t = 0; t < 3; ++t) { const float a = corte[f][t], b = corte[f][t + 1], dx = mar * t * 0.5f, xa = (dx + a / 384 * bw) / W * 2 - 1, xb = (dx + b / 384 * bw) / W * 2 - 1, ya2 = 1 - 2 * fila[f] / 224, yb = 1 - 2 * fila[f + 1] / 224; const Pt p[4] = { { xa, ya2, 0.5f, 1 }, { xb, ya2, 0.5f, 1 }, { xa, yb, 0.5f, 1 }, { xb, yb, 0.5f, 1 } };
			const float in = mar > 0 ? uw / 1536 : 0, ua = a / 384 * uw + (a > 0 ? in : 0), ub = b / 384 * uw - (b < 384 ? in : 0); for (int i = 0; i < 4; ++i) punto(g, p[i], ~0u, i & 1 ? ub : ua, fila[f + (i >> 1)] / 224 * uh); tira(g, P_COMPONE); } }
	D->SetRenderTarget(0, destino); D->SetDepthStencilSurface(profAnt); g->est->Apply(); D->SetViewport(&antes); destino->Release(); if (profAnt) profAnt->Release(); return true; }
}
#ifdef SF2HD_TEXTURE_WIDTH
// ------------------------------------------------------------------ dentro del motor (vid_directx9.cpp). Un hilo lee los archivos y compila los sombreadores (o los toma de sf2hd/cache) desde el titulo;
// aqui se sube una textura por cuadro. Se suelta todo al dejar la seleccion (VS y pelea) y antes de cada Reset. Si falta un archivo no se avisa Sf2hdGloboReady y queda el mapa de siempre.
static struct { sfglobo::Globo* g; sfglobo::Crudo* c; HANDLE th; int st, idle; } sfGl = {};		// st: 0 nada, 1 leyendo, 2 subiendo, 3 listo, 4 falta algo
static unsigned __stdcall SfGloboThread(void*) { return sfglobo::lee_todo("sf2hd/globo", SfCompile, *sfGl.c) ? 1 : 0; }
static void SfGloboRelease()
{
	if (sfGl.th) { WaitForSingleObject(sfGl.th, INFINITE); CloseHandle(sfGl.th); sfGl.th = NULL; } if (sfGl.st == 3) Sf2hdGloboReady(0);
	sfglobo::libera(sfGl.g); sfGl.g = NULL; delete sfGl.c; sfGl.c = NULL; if (sfGl.st != 4) sfGl.st = 0;
}
static void SfGloboLoad()
{
	const Sf2hdGlobo* q = Sf2hdGloboGet(); SfSelLoad(sfGl.st == 4 ? NULL : q); if (sfGl.st == 4) return;
	if (!q || !(q->warm || q->on)) { if (sfGl.st && ++sfGl.idle > 20 && (!sfGl.th || WaitForSingleObject(sfGl.th, 0) != WAIT_TIMEOUT)) SfGloboRelease(); return; }
	sfGl.idle = 0; if (sfGl.st == 3) { Sf2hdGloboReady(sfSel.hoja >= 3); return; }		// v30: el globo y la cuadricula grande entran a la vez (sin su hoja, el globo con la barra de siempre)
	if (sfGl.st == 0) { sfGl.c = new sfglobo::Crudo(); sfGl.st = 1; sfGl.th = (HANDLE)_beginthreadex(NULL, 0, SfGloboThread, NULL, 0, NULL); if (!sfGl.th) { sfGl.c->error = "hilo"; sfGl.st = 4; } else SetThreadPriority(sfGl.th, THREAD_PRIORITY_BELOW_NORMAL); }
	else if (sfGl.st == 1) { if (WaitForSingleObject(sfGl.th, 0) == WAIT_TIMEOUT) return; DWORD ok = 0; GetExitCodeThread(sfGl.th, &ok); CloseHandle(sfGl.th); sfGl.th = NULL; sfGl.st = ok ? 2 : 4; }
	else { if (!sfGl.g) sfGl.g = sfglobo::nuevo(pD3DDevice); const int r = sfglobo::sube(sfGl.g, *sfGl.c); if (r > 0) { delete sfGl.c; sfGl.c = NULL; sfGl.st = 3; Sf2hdGloboReady(sfSel.hoja >= 3); } else if (r < 0) { sfGl.c->error = "la tarjeta no pudo crear los recursos"; sfGl.st = 4; } }
	if (sfGl.st == 4) { SfLitLog(("globo: queda el mapa de siempre: " + sfGl.c->error).c_str()); SfGloboRelease(); }
}
// El cuadro vigente es la interfaz de la seleccion con alfa. 0 = no toca, 1 = lista en la tarjeta, -1 = no se puede (sale el cuadro original).
static int SfGloboUpload(const unsigned int* frame, int w, int h)
{
	const Sf2hdGlobo* q = Sf2hdGloboGet(); if (!q || !q->on) return 0; if (sfGl.st != 3) return -1; if (Sf2hdFrameOnGpu()) return sfPaint.ok && sfPaint.rt[0] ? 1 : -1;
	if (!sf2hdHudTexture && FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sf2hdHudTexture, NULL))) { sf2hdHudTexture = NULL; return -1; }
	D3DLOCKED_RECT lr; sf2hdHudUploaded.clear(); if (FAILED(sf2hdHudTexture->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) return -1;		// se comparte con el marcador de la pelea, que nunca coincide con esta pantalla
	for (int y = 0; y < h; ++y) memcpy((unsigned char*)lr.pBits + y * lr.Pitch, frame + size_t(y) * w, w * 4); sf2hdHudTexture->UnlockRect(0); return 1;
}
static bool SfGloboDraw()		// dentro de BeginScene
{
	const Sf2hdGlobo* q = Sf2hdGloboGet(); if (!q || !q->on || sfGl.st != 3) return false; RECT box; GetClientRect(hVidWnd, &box); const float bw = float(box.right - box.left), bh = float(box.bottom - box.top), asp = q->wide ? 16.0f / 9 : 4.0f / 3; if (bw <= 0 || bh <= 0) return false;
	float vw = bw, vh = vw / asp; if (vh > bh) { vh = bh; vw = vh * asp; } const int W = int(vw + 0.5f), H = int(vh + 0.5f);
	return sfglobo::pinta(sfGl.g, *q, int((bw - W) / 2), int((bh - H) / 2), W, H, Sf2hdFrameOnGpu() ? sfPaint.rt[0] : sf2hdHudTexture, 1535.5f / 2048, 895.5f / 1024);
}
#endif
