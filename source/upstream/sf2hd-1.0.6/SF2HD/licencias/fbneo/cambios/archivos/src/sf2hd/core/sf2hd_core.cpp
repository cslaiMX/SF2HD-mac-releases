// SF2HD portable presentation core - implementacion (hito 2: cuerpos de combate con varias
// filas de paleta, lienzo extendido con ancla y mapas de propiedad por comando OBJ).
// Derivado de la logica de native/mame/src/mame/capcom/sf2hd_multipart.inc (firmas, anclas,
// paleta, fallback), sin tipos de emulador y sin estado de simulacion entre cuadros.
#include "sf2hd_core.h"
#include "sf2hd_json.h"
#include "sf2hd_guard.h"
#include "sf2hd_cycle.h"
#include "sf2hd_cmd.h"      // v25w FASE 2: lista de ordenes de dibujo
#include "sf2pak.h"      // v23c: lector SF2HDPAK (CARGA-B), solo cabecera, C++11 portable
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <chrono>
#include <emmintrin.h>      // v25v: tint_texture
#include <unordered_map>      // v25g: firmas vencidas
#include <unordered_set>

namespace sf2hd {

namespace {
struct command { int dx = 0, dy = 0; unsigned code = 0, mapped = 0, attr = 0, group = 0; };
}      // v25w: texture sale del espacio anonimo (la nombra sf2hd_cmd.h)
// row_kind: por fila de la textura, 0 = toda transparente, 1 = toda opaca, 2 = mezcla (dato inmutable del arte)
// Filas con mezcla de texturas grandes (escena): tramos [x0,x1) opacos (opaque) o semitransparentes, en orden;
// lo que queda entre tramos es transparente. row_runs[y]..row_runs[y+1] indexa runs.
struct texture_run { int x0, x1; bool opaque; };
// Los metadatos (ruta, tamano, recorte, a quien sirve) se conocen al leer el paquete; los pixeles (argb y sus
// indices) pueden estar o no en memoria: ready. Recorte: el PNG guarda solo la caja de alfa del lienzo original;
// (cx, cy) es su esquina dentro del lienzo full_w x full_h (docs/FBNEO-PACK-V2.txt seccion 8).
struct texture {
	std::vector<std::uint32_t> argb; int width = 0, height = 0; std::vector<std::uint8_t> row_kind; std::vector<texture_run> runs; std::vector<std::uint32_t> row_runs;
	std::string path; int cx = 0, cy = 0, full_w = 0, full_h = 0;
	bool ready = false, failed = false, broken = false;      // broken: fallo permanente (archivo o recorte invalidos)
	bool tint_late = false;    // v25y FASE 5: alterno tenido SIN pixeles todavia (pinta la tarjeta); su alfa es el de tint_base. Ver tint_fill
	mutable signed char soft = -1;      // v25y FASE 5: 1 = tiene pixeles semitransparentes, -1 = sin mirar (gpu_soft)
	bool lit_sub = false;      // v24p: con la luz encendida se pinta su sustitucion: el original no hace falta (no se carga)
	bool lit_have = false;     // v24p: y esa sustitucion ya esta en memoria (la escena se puede pintar sin el original)
	bool loading = false;      // hito 12: un hilo de carga la esta decodificando ahora
	std::uint16_t store_gen = 0;      // v25y FASE 3: generacion de sus pixeles en el almacen de la tarjeta (en un hueco de alineacion: no ocupa mas)
	unsigned chars = 0;        // bit n = la usa alguna pose del personaje n
	int scene = -1;            // indice de escena (regiones y OBJ de escena), -1 = no es de escena
	bool always = false;       // hito 9: arte de pantallas (seleccion, VS): siempre en memoria, fuera de la carga por pelea
	bool alt = false;          // hito 15: textura de COLOR ALTERNATIVO (solo se carga si un jugador de ese personaje lo lleva)
	std::uint16_t store_no = 0;       // v25y FASE 3: su numero estable en el almacen; 0 = sin numero (otro hueco de alineacion)
	int pack = -1;             // primer paquete que la lista (para el recuento de memoria)
	int pak = -1;              // v23c: .sf2hdpak que la contiene (indice de impl::paks), -1 = solo PNG suelto
	// v25v FASE 1: pantallas a peticion (ver impl::screens). scr = grupos a los que sirve; post_char/post_alt = de quien es un retrato de
	// Continue; asked = la pidio el propio cuadro (su firma caso y no estaba); direct = se lee suelta (su bloque del pak o su PNG), sin abrir el pak.
	unsigned char scr = 0; signed char post_char = -1; bool post_alt = false, asked = false, direct = false;
	std::shared_ptr<const std::vector<unsigned char>> held;      // su bloque QOI del pak, guardado al arrancar (portada y cuenta de Continue): pedirla no toca el disco
	bool superseded = false;   // v25g: ningun dibujo vigente la usa (su firma la gano un paquete posterior, o nada la referencia): no se carga
	// v25v (alt_por_programa): alterno SIN pixeles propios: guia (pesos de 4 zonas, 1 texel por 4x4 px) + tablas del personaje sobre su
	// textura normal (tint_base). tint = se carga asi; si algo no cuadra vuelve a cargarse entero (alt_pak).
	bool tint = false; int guide_w = 0, guide_h = 0, alt_pak = -1; std::string tint_name; std::vector<std::uint32_t> guide;
	std::shared_ptr<texture> tint_base; std::shared_ptr<const std::vector<std::uint32_t>> tint_lut;
	bool usable() const { return ready && (guide.empty() || (tint_base && tint_base->ready)); }
	const std::uint32_t *mask() const { return argb.empty() && tint_late && tint_base ? tint_base->argb.data() : argb.data(); }      // FASE 5: SOLO para mirar el alfa
	std::uint64_t size_bytes() const { return tint ? std::uint64_t(guide_w) * guide_h * 4 : std::uint64_t(width) * height * 4; }
};
namespace {
struct palette_ref { int row = 0; std::uint32_t pens[16] = {}; };   // row < 0: cualquier fila (se liga al reconocer)
// Mapa de propiedad: para cada celda nativa del rectangulo que ocupa el arte, que comando OBJ
// de la firma es su dueno (el del pixel opaco original mas cercano). Es un dato inmutable,
// funcion solo de la firma y de los graficos del juego; se calcula la primera vez que hace
// falta y se reutiliza. No depende del historial de cuadros.
struct owner_map { bool ready = false; int gx0 = 0, gy0 = 0, gw = 0, gh = 0; std::vector<std::uint8_t> label; };
struct pose {
	std::string key;
	int actor = -1, character = 0, width = 0, height = 0, error = REASON_ART_ERROR;   // width/height: caja de tiles de la firma
	int anchor_y = 0; bool anchor_valid = false; // 0038d: metadata fisica, no afecta al dibujo
	int ox = 0, oy = 0;             // origen del arte respecto al origen de la firma, en pixeles HD
	bool flip = false;
	bool flip_v = false;            // v24 0036: el arte se pinta volteado en vertical ("flip": "v" / "hv")
	std::vector<command> commands;
	std::vector<palette_ref> palettes;
	std::shared_ptr<texture> art;
	mutable owner_map owner;
	// Guardia de pie: letra del dibujo (A..E) y, por letra de la pose SIGUIENTE, el intermedio x2 hacia ella.
	// El intermedio usa el mismo lienzo y el mismo origen que la pose (mismo tamano: obligatorio).
	char guard_letter = 0;
	std::vector<std::pair<char, std::shared_ptr<texture>>> guard_next;
	// Ciclo por fase (hito 8): ciclo al que pertenece este dibujo original, su indice de dibujo dentro del ciclo
	// y el origen del LIENZO del ciclo (ya espejado si flip) respecto al origen de la firma, en pixeles HD.
	int cycle = -1, cycle_drawing = 0, cyc_ox = 0, cyc_oy = 0;
	// Hito 19: otros ciclos del MISMO dibujo (pose con firma identica en otro paquete): {ciclo, dibujo, ox, oy}
	std::vector<std::array<int, 4>> cycle_alts;
	// Rectangulo HD (relativo al origen de la firma) que cubre todos los lienzos que esta pose puede pintar:
	// el suyo, los intermedios de guardia (mismo lienzo) y el del ciclo. Es el dominio del mapa de propiedad.
	int ex0 = 0, ey0 = 0, ex1 = 0, ey1 = 0;
};
// Ciclo por fase: guion ROM (dato del paquete), lista de cuadros HD con lienzo comun y tabla tick -> cuadro.
struct cycle_def { std::string id; cycle_script script; int cw = 0, ch = 0; std::vector<std::shared_ptr<texture>> frames; std::vector<std::uint8_t> table; };
// ---- Regiones de escena ("sf2hd-scene-pack-v2", docs/FBNEO-PACK-V2.txt seccion 5) ----
struct rect { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
struct cell_ref { int layer = 0, col = 0, row = 0; unsigned code = 0, attr = 0; };
struct colour_filter { rect area; std::vector<int> indices; };
struct region {
	std::string id;
	int layer = 0, margin = 0;
	bool own_alpha = false, under = false;   // own_alpha: silueta = alfa del PNG; under: detras de los tiles de su capa
	// FINALES 0032: guardas y mascaras optativas de presentacion; no conservan estado entre cuadros.
	std::vector<std::array<int,4>> ram_states;
	std::vector<std::array<unsigned,3>> ram_values; // direccion FF8000..FFFFFF, bytes1/2, valor exacto
	std::array<unsigned,4> clock{};                 // v25t: cuenta atras de la ROM {dir unidades, primera unidad, dir pasos, pasos por unidad}
	std::vector<std::array<int,2>> clock_ranges;    // tramos [desde,hasta) del tiempo transcurrido; vacio = sin reloj
	unsigned erase_layers = 0, erase_obj_rows = 0;
	unsigned obj_rows = 0, obj_lo = 0, obj_hi = 65535;
	std::vector<std::vector<command>> obj_signatures;
	bool sway = false; int sway_x0 = 0, sway_x1 = 0, sway_y0 = 0, sway_y1 = 0;      // v27: "obj_sway" [x0,x1,y0,y1]: el objeto entero puede estar desplazado (sacudida, peso encima) y la region se mueve con el
	bool wrap = true;          // false: coordenada X de mundo sin mascara de periodo (textura mas ancha que el periodo)
	bool replace_layer = false; // la region sustituye a TODA su capa (se retira el plano nativo entero)
	bool clamp_y = false;      // filas fuera del lienzo repiten la primera/ultima (temblor de pantalla)
	// Hito 9, regiones de PANTALLA (seleccion de personaje, VS, mapa):
	int ram_context = 0, desaturate = 0; // V20: 1 postfight, 2 continue, 3 gameover; grayscale 0..255
	bool any_context = false;  // vale fuera del combate: solo la firma (celdas + paletas + capas) decide
	bool flip = false;         // el arte se pinta espejado en horizontal (retrato del lado P2 = espejo exacto del P1)
	bool clip = false;         // el arte solo se pinta dentro de world (ventana de un lienzo mayor)
	bool follow = false;       // la paleta efectiva puede ser la de referencia con otro nivel de brillo CPS1 (fundidos)
	std::vector<std::uint16_t> nibbles;      // follow: RGB de 12 bits de referencia, 16 por fila de paleta
	int cx0 = 0, cy0 = 0, cw = 0, ch = 0;   // lienzo del arte en px nativos de mundo
	rect world;
	std::vector<rect> exclude;
	std::vector<colour_filter> filters;
	std::vector<cell_ref> cells;
	std::vector<palette_ref> palettes;       // row = indice logico / 16 (pagina * 32 + fila)
	std::shared_ptr<texture> art;
	std::string scene;                       // nombre de la escena del paquete (enlaza con sus OBJ de escena)
	int group = -1;                          // v23d: grupo de variantes excluyentes (misma capa y mismo id hasta la '/'), indice de impl::groups
};
// ---- OBJ de escena ("sf2hd-prop-pack-v1"): sprites que no son de un luchador (cupula y deriva del caza, cajas,
// astillas). Un objeto son varios comandos OBJ de 16x16 con posiciones fijas respecto a un lienzo; cada comando
// reconocido propone un origen de lienzo y los que coinciden forman una INSTANCIA (puede haber varias a la vez
// y espejadas: el bit de volteo X del comando frente a reference_flip_x). per_command: cada comando es una instancia.
struct prop_member { unsigned code = 0; int dx = 0, dy = 0; };
struct prop {
	std::string id, scene;
	std::vector<std::array<int, 4>> ram_states; // v21: exact read-only screen guards
	int row = 0, width = 0, height = 0;      // fila de paleta OBJ y lienzo en px nativos
	int group_ox = 0, group_oy = 0; // v21: full-canvas offset of an exact FX group
	bool unordered_group = false, disjoint_interleave = false; int group_x0 = -1024, group_x1 = 1024;
	bool scale_group = false; int group_y0 = -1024, group_y1 = 1024; std::vector<std::vector<command>> group_sigs; std::set<unsigned> group_codes;
	bool ref_flip = false, per_command = false;
	int art_dx_hd = 0, art_dy_hd = 0;      // v23d: "art_offset" (px nativos) + "art_offset_hd" (px HD): el arte se dibuja desplazado frente a su OBJ (que sigue siendo el activador)
	int clip_layer = 0, clip_y = 0, clip_hd = 0;      // v29: "clip_below": [capa, fila de mundo, px HD]: la pieza queda DETRAS de esa linea de una capa de fondo (castillo de Ryu tras el muro)
	bool any_scene = false, any_row = false, ref_flip_y = false;      // hito 16: efectos de personaje (context any, fila any, volteo Y)
	std::uint32_t pens[16] = {};
	std::vector<prop_member> members;
	std::vector<unsigned> skip;              // codigos del objeto que no anclan y cuyo original no debe pintarse
	std::shared_ptr<texture> art;
	// v23d avion: "route" = remapeo dinamico de posicion (avion del mapa). Origen/destino = bytes de RAM (codigo de personaje);
	// points[c] = {x, y nativos, x, y nuevos} en px HD; pairs = destino nativo propio de una pareja {o, d, x, y}; el arte (sin espejo)
	// se pinta con su art_anchor en T(ancla nativa), T = semejanza origen/destino nativos -> nuevos; vale solo si el rumbo nuevo cae en
	// su sector (heading de headings). Sin estado: todo sale de la RAM y de la lista OBJ del cuadro.
	struct route_def { bool on = false; unsigned ram_o = 0, ram_d = 0; int headings = 16, heading = 0, ax = 0, ay = 0, hx = 0, hy = 0;
		bool has[16] = {}; int pts[16][4] = {}; std::vector<std::array<int, 4>> pairs; } route;
};
// Hito 13: sombra de contacto ("shadows" de un paquete de OBJ de escena): fila de paleta, colores y elipse.
struct shadow_def { std::string scene; int row = 10; std::uint32_t pens[16] = {}; int alpha = 50, scale_x = 80, scale_y = 70, edge = 0; std::uint32_t rgb = 0x18140f; };      // edge: hito 17
struct prop_instance { bool actor_interleave = false; const prop *p = nullptr; bool flip = false; int x0 = 0, y0 = 0, first = 0, last = 0, count = 0; bool valid = true; int level = 15; int row = -1; int group_w = 0, group_h = 0;
	const shadow_def *shadow = nullptr; double cx = 0, cy = 0, rx = 0, ry = 0; int box[8] = {}; };      // shadow: elipse en px HD en lugar de textura
// v23d avion: semejanza z (complejo) que lleva origen->destino nativos a origen->destino nuevos, y sector de rumbo del vuelo NUEVO.
// Falso si la RAM no da dos personajes con punto. Origen y destino nativos a menos de 1 px nativo: solo traslacion.
bool route_solve(const prop &p, const frame_source &src, double &zr, double &zi, double &onx, double &ony, double &ohx, double &ohy, int &heading) {
	auto const &r = p.route; if (!r.on || !src.ram8) return false;
	int o = src.ram8(src.user, r.ram_o), d = src.ram8(src.user, r.ram_d);
	if (o >= 16 || d >= 16 || !r.has[o] || !r.has[d]) return false;
	double dnx = r.pts[d][0], dny = r.pts[d][1];
	for (auto const &q : r.pairs) if (q[0] == o && q[1] == d) { dnx = q[2]; dny = q[3]; break; }
	onx = r.pts[o][0]; ony = r.pts[o][1]; ohx = r.pts[o][2]; ohy = r.pts[o][3];
	double ax = dnx - onx, ay = dny - ony, bx = r.pts[d][2] - ohx, by = r.pts[d][3] - ohy, n2 = ax * ax + ay * ay;
	if (n2 < 16.0) { zr = 1.0; zi = 0.0; } else { zr = (bx * ax + by * ay) / n2; zi = (by * ax - bx * ay) / n2; }
	if (bx * bx + by * by < 16.0) { bx = ax; by = ay; }
	double turn = std::atan2(by, bx) / (2.0 * 3.14159265358979323846); if (turn < 0) turn += 1.0;
	heading = int(std::floor(turn * r.headings + 0.5)) % r.headings;
	return true;
}

// art / cox, coy: textura que se pinta y origen de su LIENZO respecto al origen de la firma (px HD). Por defecto
// la de la pose; la guardia x2 y los ciclos por fase la sustituyen en este cuadro.
struct live { int pose = -1, reason = REASON_NO_CONTEXT, origin_x = 0, origin_y = 0, segments = 0; bool ready = false; std::vector<int> indices; const texture *art = nullptr; int cox = 0, coy = 0; int level = 15;
	int dist = 0; bool own = false; bool cut = false; std::shared_ptr<owner_map> tmp_owner; };      // v24k: tmp_owner = mapa de propiedad de ESTE cuadro (pose saliendo de la pantalla nativa; no se guarda)      // v23d fase 4: cut = firma casada con comandos fuera de pantalla omitidos      // level: brillo CPS1 de su paleta (fundidos). v23d: dist = distancia de la firma al ancla del jugador; own = espejo resuelto por el COLOR del jugador (el dibujo es seguro suyo)
// Poses reconocidas en las listas OBJ mas nuevas (se calculan como mucho una vez por cuadro y solo si hacen falta).
struct newer_cache { bool done[3] = { false, false, false }; int pose[3][2] = { { -1, -1 }, { -1, -1 }, { -1, -1 } }; };

int mod512(int v) { return (v % 512 + 512) % 512; }
int floor4(int v) { return v >= 0 ? v / 4 : -((3 - v) / 4); }
bool safe_path(std::string &path) {
	std::replace(path.begin(), path.end(), '\\', '/');
	if (path.empty() || path[0] == '/' || path.find(':') != std::string::npos) return false;
	std::size_t start = 0;
	while (start <= path.size()) {
		auto stop = path.find('/', start); auto piece = path.substr(start, stop == std::string::npos ? stop : stop - start);
		if (piece.empty() || piece == ".." || piece == ".") return false;
		if (stop == std::string::npos) break;
		start = stop + 1;
	}
	return true;
}
// v24 0036: ruta de una textura de paquete de actor, relativa a la carpeta del paquete. Admite UN ../ inicial (textura canonica de OTRO paquete,
// p. ej. ../ken-integrado-v23d/textures/x.png); el resultado queda normalizado (sin ..) para que una textura compartida sea UNA sola entrada.
bool resolve_texture_path(const std::string &directory, const std::string &file, std::string &out) {
	std::string rel = file, base = directory; std::replace(rel.begin(), rel.end(), '\\', '/');
	if (rel.compare(0, 3, "../") == 0) {
		rel.erase(0, 3);
		if (!base.empty() && base.back() == '/') base.pop_back();
		auto slash = base.find_last_of('/'); if (slash == std::string::npos) return false;      // sin carpeta superior: no se admite
		base.erase(slash + 1);
	}
	if (!safe_path(rel)) return false;
	out = base + rel; return true;
}
bool get_int(const json::value &v, const char *key, int &out) { auto f = v.get(key); if (!f || !f->is_int()) return false; out = int(f->as_int()); return true; }
bool get_pair(const json::value &v, const char *key, int &a, int &b) {
	auto f = v.get(key); if (!f || f->type != json::value::array_k || f->items.size() != 2 || !f->items[0].is_int() || !f->items[1].is_int()) return false;
	a = int(f->items[0].as_int()); b = int(f->items[1].as_int()); return true;
}
bool is_text(const json::value &v, const char *key, const char *expected) { auto f = v.get(key); return f && f->type == json::value::string_k && f->text == expected; }
bool get_pens(const json::value *pens, std::uint32_t *out) {
	if (!pens || pens->type != json::value::array_k || pens->items.size() != 16) return false;
	for (int i = 0; i < 16; ++i) { if (!pens->items[i].is_int()) return false; out[i] = std::uint32_t(pens->items[i].as_int()); }
	return true;
}
// FINALES 0032: solo RAM de este cuadro; los estados se OR-ean y los valores exactos se AND-ean.
// v25j (nota 24 de user): "HERE COMES A NEW CHALLENGER". Medido (retador-v1): al pulsar START el otro jugador, FF8004 pasa a 0x0C y
// con FF8008 = 0, 2 y 4 el juego deja CONGELADA la pantalla en la que estaba (pelea, retratos de derrota...): mismas celdas, paletas
// y OBJ, mas el rotulo. FF8008 = 6 es ya la seleccion. Ninguna puerta de fase conocia ese estado y todo caia al original.
// Aqui solo se abren las puertas de la fase anterior; lo que se pinta lo decide, como siempre, la firma del propio cuadro.
template <class R8> static bool challenger_freeze(R8 ram8) {
	auto r16 = [&ram8](std::uint32_t a) { return (int(ram8(a)) << 8) | int(ram8(a + 1)); };
	return r16(0xff8000) == 2 && r16(0xff8004) == 12 && r16(0xff8008) <= 4;
}
// v25x: APAGADO TRAS GAME OVER. Medido (gameover-v25x): al terminar GAME OVER o las iniciales (2 / 0x0A / 6) el juego vuelve a su estado
// inicial, FF8000/04/08/0C = 0 con FF82D6 = 1, y baja el brillo 15 -> 0 durante 58 cuadros SIN tocar la pantalla: mismas celdas, OBJ y
// colores. Ninguna puerta conocia ese estado y todo caia al original. El apagado cuenta como el estado del que viene, 2 / 0x0A / 6, y no
// como cualquier otro de GAME OVER (en 2 / 0x0A / 0 la rejilla de la cuenta aun es la encendida); que se pinta, y con que brillo, lo
// decide la firma del propio cuadro. El mismo estado sale al arrancar y al pulsar START en la portada: alli ninguna firma casa.
template <class R8> static bool gameover_fade(R8 ram8) {
	auto r16 = [&ram8](std::uint32_t a) { return (int(ram8(a)) << 8) | int(ram8(a + 1)); };
	return !r16(0xff8000) && !r16(0xff8004) && !r16(0xff8008) && !r16(0xff800c) && ram8(0xff82d6) != 0;
}
static bool gameover_last(const std::array<int,4> &st) { return st[0] == 2 && st[1] == 10 && (st[2] < 0 || st[2] == 6); }
bool screen_guard(const frame_source &src, const std::vector<std::array<int,4>> &states, const std::vector<std::array<unsigned,3>> &values) {
	if ((!states.empty() || !values.empty()) && !src.ram8) return false;
	bool on = states.empty();
	if (!on && challenger_freeze([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }))      // v25j: pantalla congelada de pelea o derrota
		for (auto const &st : states) on = on || (st[0] == 2 && (st[1] == 4 || st[1] == 8));
	if (!on && gameover_fade([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }))      // v25x
		for (auto const &st : states) on = on || gameover_last(st);
	for (auto const &st : states) { bool same = true; for (unsigned i=0; i<4; ++i) if (st[i]>=0) {
		unsigned a=0xff8000u+4*i; same = same && ((unsigned(src.ram8(src.user,a))<<8)|src.ram8(src.user,a+1)) == unsigned(st[i]); } on = on || same; }
	for (auto const &v : values) { unsigned got=src.ram8(src.user,v[0]); if (v[1]==2) got=(got<<8)|src.ram8(src.user,v[0]+1); on = on && got==v[2]; }
	return on;
}
// v25t: reloj de una cuenta atras de la propia ROM (solo RAM de este cuadro, sin estado: vale con rollback). La cuenta de "Continue" guarda
// en FF8645 el numero (9..0) y en FF8647 los pasos que le quedan (80..1). Los cuatro jefes tienen ahi un solo dibujo en la ROM y sus
// celdas no cambian: el tramo del reloj elige cual de sus dibujos HD toca.
bool clock_guard(const frame_source &src, const region &r) {
	if (r.clock_ranges.empty()) return true;
	if (!src.ram8) return false;
	int unit = int(src.ram8(src.user,r.clock[0])), left = int(src.ram8(src.user,r.clock[2]));
	if (unit > int(r.clock[1]) || left > int(r.clock[3])) return false;
	int t = (int(r.clock[1]) - unit) * int(r.clock[3]) + int(r.clock[3]) - left;
	for (auto const &g : r.clock_ranges) if (t >= g[0] && t < g[1]) return true;
	return false;
}
bool read_clock_guard(const json::value &entry, region &r) {
	auto c = entry.get("ram_clock"); if (!c) return true;
	auto units = c->get("units"), ticks = c->get("ticks"), ranges = c->get("ranges");
	for (auto p : {units, ticks}) if (!p || p->type != json::value::array_k || p->items.size() != 2 || !p->items[0].is_int() || !p->items[1].is_int()
		|| p->items[0].as_int() < 0xff8000 || p->items[0].as_int() > 0xffffff || p->items[1].as_int() < 1 || p->items[1].as_int() > 255) return false;
	if (!ranges || ranges->type != json::value::array_k || ranges->items.empty() || ranges->items.size() > 64) return false;
	r.clock = {{unsigned(units->items[0].as_int()), unsigned(units->items[1].as_int()), unsigned(ticks->items[0].as_int()), unsigned(ticks->items[1].as_int())}};
	for (auto const &g : ranges->items) { if (g.type != json::value::array_k || g.items.size() != 2 || !g.items[0].is_int() || !g.items[1].is_int()
		|| g.items[0].as_int() < 0 || g.items[1].as_int() <= g.items[0].as_int() || g.items[1].as_int() > 65536) return false;
		r.clock_ranges.push_back({{int(g.items[0].as_int()), int(g.items[1].as_int())}}); }
	return true;
}
bool read_screen_guard(const json::value &entry, region &r) {
	if (auto ss=entry.get("ram_states")) {
		if (ss->type!=json::value::array_k || ss->items.empty() || ss->items.size()>32) return false;
		for (auto const &st : ss->items) { if (st.type!=json::value::array_k || st.items.size()!=4) return false;
			std::array<int,4> v; for (unsigned i=0; i<4; ++i) { if (!st.items[i].is_int() || st.items[i].as_int() < -1 || st.items[i].as_int()>65535) return false; v[i]=int(st.items[i].as_int()); } r.ram_states.push_back(v); }
	}
	if (auto vs=entry.get("ram_values")) {
		if (vs->type!=json::value::array_k || vs->items.size()>16) return false;
		for (auto const &v : vs->items) { if (v.type!=json::value::array_k || v.items.size()!=3) return false;
			for (auto const &x : v.items) if (!x.is_int()) return false;
			auto a=v.items[0].as_int(), n=v.items[1].as_int(), z=v.items[2].as_int();
			if ((n!=1 && n!=2) || a<0xff8000 || a>0x1000000-n || z<0 || z>(n==1?255:65535)) return false;
			r.ram_values.push_back({{unsigned(a),unsigned(n),unsigned(z)}}); }
	}
	for (unsigned k=0;k<2;++k) if (auto vs=entry.get(k?"erase_obj_rows":"erase_layers")) {
		if (r.ram_states.empty() || vs->type!=json::value::array_k || vs->items.size()>(k?32u:3u)) return false;
		for (auto const &v : vs->items) { if (!v.is_int() || v.as_int()<(k?0:1) || v.as_int()>(k?31:3)) return false;
			(k?r.erase_obj_rows:r.erase_layers) |= 1u<<unsigned(v.as_int()); }
	}
	if (auto sigs=entry.get("obj_signatures")) {
		if (r.ram_states.empty() || sigs->type!=json::value::array_k || sigs->items.empty() || sigs->items.size()>256) return false;
		auto rows=entry.get("obj_rows"); int lo=0,hi=0;
		if (!rows || rows->type!=json::value::array_k || rows->items.empty() || rows->items.size()>32 || !get_pair(entry,"obj_code_range",lo,hi) || lo<0 || hi<lo || hi>65535) return false;
		r.obj_lo=unsigned(lo); r.obj_hi=unsigned(hi);
		for (auto const &v:rows->items) { if (!v.is_int() || v.as_int()<0 || v.as_int()>31) return false; r.obj_rows|=1u<<unsigned(v.as_int()); }
		for (auto const &sig:sigs->items) { if (sig.type!=json::value::array_k || sig.items.size()>256) return false; std::vector<command> cs;
			for (auto const &a:sig.items) { if (a.type!=json::value::array_k || a.items.size()!=4) return false;
				for (auto const &v:a.items) if (!v.is_int() || v.as_int()<0 || v.as_int()>65535) return false;
				int x=int(a.items[0].as_int()),y=int(a.items[1].as_int()),c=int(a.items[2].as_int()),at=int(a.items[3].as_int());
				if (x<0 || x>4095 || y<0 || y>4095 || c<lo || c>hi || at<0 || at>65535 || !(r.obj_rows&(1u<<(at&31)))) return false;
				command k; k.dx=x;k.dy=y;k.code=unsigned(c);k.attr=unsigned(at);cs.push_back(k); }
			r.obj_signatures.push_back(std::move(cs)); }
	} else if (entry.get("obj_rows") || entry.get("obj_code_range")) return false;
	if (auto s=entry.get("obj_sway")) { r.sway = s->type==json::value::array_k && s->items.size()==4 && !r.obj_signatures.empty(); if (!r.sway) return false;
		int *to[4]={&r.sway_x0,&r.sway_x1,&r.sway_y0,&r.sway_y1}; for (unsigned i=0;i<4;++i) { if (!s->items[i].is_int() || s->items[i].as_int()<-32 || s->items[i].as_int()>32) return false; *to[i]=int(s->items[i].as_int()); } }
	return true;
}
// Firma OBJ exacta de este cuadro, relativa al mundo de la region; una lista vacia reconoce paneles retirados.
// v27: con "obj_sway" basta con que la firma este entera, seguida y en su orden, con un mismo desplazamiento (ox, oy) dentro de sus limites; otras
// entradas de esas filas (trozos que saltan) no la estorban.
bool screen_objects(const frame_source &src,const region &r,int &ox,int &oy) {
	ox=oy=0; if (r.obj_signatures.empty()) return true;
	auto const &g=src.layers[r.layer]; if (!g.period || g.rowscroll) return false; std::vector<command> now;
	for (int i=0;i<src.obj_count;++i) { auto const &o=src.objs[i]; if (!(r.obj_rows&(1u<<(o.attr&31))) || o.code<r.obj_lo || o.code>r.obj_hi) continue;
		if (o.mapped!=int(o.code)) return false;
		int x=int(o.x&511),y=int(o.y&511);if(x>=0x1c0)x-=512;if(y>=0x100)y-=512;x-=64;y-=16;
		command k;k.dx=(x+g.scroll_x-r.world.x0)&(g.period-1);k.dy=(y+g.scroll_y-r.world.y0)&(g.period-1);k.code=o.code;k.attr=o.attr;now.push_back(k); }
	if (r.sway) { const int half=g.period/2; for (auto const &sig:r.obj_signatures) for (std::size_t s=0;!sig.empty() && s+sig.size()<=now.size();++s) {
		if (now[s].code!=sig[0].code) continue;
		int x=((now[s].dx-sig[0].dx+half)&(g.period-1))-half,y=((now[s].dy-sig[0].dy+half)&(g.period-1))-half; bool same=x>=r.sway_x0 && x<=r.sway_x1 && y>=r.sway_y0 && y<=r.sway_y1;
		for (std::size_t i=0;same && i<sig.size();++i) { auto const &a=sig[i];auto const &b=now[s+i];same=a.code==b.code && a.attr==b.attr && !((b.dx-a.dx-x)&(g.period-1)) && !((b.dy-a.dy-y)&(g.period-1)); }
		if (same) { ox=x;oy=y;return true; } }
		return false; }
	for (auto const &sig:r.obj_signatures) { if (sig.size()!=now.size()) continue; bool same=true;
		for (std::size_t i=0;same && i<sig.size();++i) { auto const &a=sig[i];auto const &b=now[i];same=a.dx==b.dx && a.dy==b.dy && a.code==b.code && a.attr==b.attr; }
		if (same) return true; }
	return false;
}
// Hito 12: la fila de paleta raw16 (16 palabras CPS1) es la de referencia pens (RGB888) con un nivel de brillo uniforme?
// Si la referencia esta a brillo completo (canales multiplos de 17) se compara el RGB de 12 bits y el nibble de brillo
// tiene que ser el mismo en todas las entradas no negras (y en todas las filas de la misma pieza: level acumula). Si no
// lo esta, o si eso no casa, se exige la igualdad exacta de color de siempre (nivel 15). level < 0 = aun sin fijar.
bool palette_at_level(const std::uint16_t *raw, const std::uint32_t *pens, int &level) {
	int mine = level; bool scaled = true;
	for (int pen = 0; pen < 16 && scaled; ++pen) {
		std::uint32_t ref = pens[pen] & 0xffffff; unsigned r = (ref >> 16) & 255, g = (ref >> 8) & 255, b = ref & 255;
		if (r % 17 || g % 17 || b % 17) { scaled = false; break; }
		unsigned nib = ((r / 17) << 8) | ((g / 17) << 4) | (b / 17);
		if ((raw[pen] & 0xfffu) != nib) { scaled = false; break; }
		if (!nib) continue;
		int l = int(raw[pen] >> 12); if (mine < 0) mine = l; else if (mine != l) scaled = false;
	}
	if (scaled) { if (mine >= 0) level = mine; return true; }
	for (int pen = 0; pen < 16; ++pen) if ((cps1_rgb888(raw[pen]) & 0xffffff) != (pens[pen] & 0xffffff)) return false;
	if (level >= 0 && level != 15) return false;
	level = 15; return true;
}
// Tabla de brillo CPS1 para un nivel (15 = identidad): canal * (15 + 2 * nivel) / 45.
struct dim_table { std::uint8_t v[256]; bool on = false;
	explicit dim_table(int level) { on = level >= 0 && level < 15; for (int i = 0; i < 256; ++i) v[i] = std::uint8_t(on ? i * (0x0f + 2 * level) / 0x2d : i); }
	std::uint32_t operator()(std::uint32_t c) const { return on ? (c & 0xff000000u) | (std::uint32_t(v[(c >> 16) & 255]) << 16) | (std::uint32_t(v[(c >> 8) & 255]) << 8) | v[c & 255] : c; } };
inline std::uint32_t blend(std::uint32_t src, std::uint32_t dst) {
	unsigned a = src >> 24; if (a == 255) return src; unsigned ia = 255 - a;
	unsigned r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * ia + 127) / 255, g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * ia + 127) / 255, b = ((src & 255) * a + (dst & 255) * ia + 127) / 255;
	return 0xff000000u | (r << 16) | (g << 8) | b;
}
// Presupuesto de arte decodificado EN MEMORIA A LA VEZ, pensado para un proceso de 32 bits.
// V20: maximum accounted pair 546 MiB, plus screen portraits; stay below 1 GiB process private in measured fights.
const std::uint64_t texture_budget = 832ull * 1024 * 1024; // v23b: 832 MiB (v21: 768 MiB; worst theoretical pair Zangief+Vega both colours on the Chun-Li stage = 771.8 MiB)
// Indices de filas de una textura ya en ARGB (datos inmutables del arte); igual venga del PNG o de un pak (v23c).
void finish_texture(texture &art);
// Decodifica y calcula los indices de filas de una textura (datos inmutables del arte). No toca estado compartido.
bool decode_texture(const host_api &host, const std::string &path, texture &art) {
	if (!host.load_rgba || !host.load_rgba(host.user, path.c_str(), art.argb, art.width, art.height) || art.width <= 0 || art.height <= 0
		|| art.argb.size() != std::size_t(art.width) * art.height) { art.argb.clear(); art.argb.shrink_to_fit(); art.width = art.height = 0; return false; }
	finish_texture(art);
	return true;
}
// v23c: la misma textura desde un .sf2hdpak (QOI sin perdida; DELTA = alterno sobre la normal ya decodificada). Mismos pixeles
// ARGB que el PNG (verificado al construir el pak: 0 pixeles distintos con la misma stb_image). No toca estado compartido.
bool decode_pak_texture(const sf2pak::archive &arc, int entry, const std::vector<std::uint32_t> *base, texture &art, bool check = false) {      // check (v25v): exige el CRC32 de los pixeles finales
	if (entry < 0 || std::size_t(entry) >= arc.count() || !arc.decode(std::size_t(entry), art.argb, base, check)) { art.argb.clear(); art.argb.shrink_to_fit(); art.width = art.height = 0; return false; }
	art.width = int(arc.at(std::size_t(entry)).w); art.height = int(arc.at(std::size_t(entry)).h);
	finish_texture(art);
	return true;
}
void finish_texture(texture &art) {
	for (auto &px : art.argb) if (!(px >> 24)) px = 0;
	art.row_kind.resize(std::size_t(art.height));
	for (int y = 0; y < art.height; ++y) { const std::uint32_t *row = &art.argb[std::size_t(y) * art.width]; bool any = false, all = true;
		for (int x = 0; x < art.width; ++x) { unsigned a = row[x] >> 24; any = any || a; all = all && a == 255; }
		art.row_kind[y] = std::uint8_t(all ? 1 : (any ? 2 : 0)); }
	if (art.width >= 512) {      // solo texturas de escena; en las de personaje no compensa
		art.row_runs.assign(std::size_t(art.height) + 1, 0);
		for (int y = 0; y < art.height; ++y) { const std::uint32_t *row = &art.argb[std::size_t(y) * art.width];
			art.row_runs[y] = std::uint32_t(art.runs.size());
			if (art.row_kind[y] == 2) for (int x = 0; x < art.width; ) { unsigned a = row[x] >> 24; if (!a) { ++x; continue; }
				bool opaque = a == 255; int start = x; while (x < art.width && (row[x] >> 24) && ((row[x] >> 24) == 255) == opaque) ++x;
				art.runs.push_back(texture_run{ start, x, opaque }); } }
		art.row_runs[art.height] = std::uint32_t(art.runs.size());
	}
}
}

// ---- v25v: COLOR ALTERNATIVO POR PROGRAMA. alterno(x,y) = suma de z=0..3 de peso_z(x,y) * TABLA_z[ normal(x,y) ]
//  peso = guia leida con filtro bilineal en ((x+.5)/4, (y+.5)/4) (texel g centrado en 4g; los 4 pesos de un texel suman 255);
//  TABLA_z = cubo 32x32x32 leido con filtro trilineal (fila 32*z+r, columna 32*g+b de una imagen de 1024x128). El alfa es el del normal.
//  Son cuatro lecturas de tabla y una de guia: lo mismo que haria un ps_3_0. Aqui, coma fija de 16 bits con SSE2, resultado +-1.
enum { TINT_R = 32, TINT_K = 4, TINT_STEP = 4 };
struct tint_axis { std::uint16_t f; std::uint8_t i; };
const tint_axis *tint_axes() { static tint_axis t[256]; static bool done = false;
	if (!done) { for (int c = 0; c < 256; ++c) { int q = (c * (TINT_R - 1) * 128 + 127) / 255, i = std::min(q >> 7, int(TINT_R) - 2); t[c].i = std::uint8_t(i); t[c].f = std::uint16_t(q - (i << 7)); } done = true; }
	return t; }
bool tint_fits(const texture &src, const texture &alt) {
	const int w = src.width, h = src.height, gw = alt.guide_w, gh = alt.guide_h; const std::vector<std::uint32_t> &lut = *alt.tint_lut;
	return !(src.argb.size() != std::size_t(w) * h || alt.guide.size() != std::size_t(gw) * gh || gw < (w + 3) / 4 + 1 || gh < (h + 3) / 4 + 1 || lut.size() != std::size_t(TINT_R) * TINT_R * TINT_R * TINT_K);
}
bool tint_texture(const texture &src, const texture &alt, texture &out) {
	const int w = src.width, h = src.height, gw = alt.guide_w; const std::vector<std::uint32_t> &lut = *alt.tint_lut; if (!tint_fits(src, alt)) return false;
	const tint_axis *ax = tint_axes(); out.argb.resize(src.argb.size());
	const __m128i zero = _mm_setzero_si128(), rnd = _mm_set1_epi16(32), k255 = _mm_set1_epi16(1028);
	for (int y = 0; y < h; ++y) {
		const std::uint32_t *s = &src.argb[std::size_t(y) * w]; std::uint32_t *d = &out.argb[std::size_t(y) * w];
		if (src.row_kind.size() == std::size_t(h) && !src.row_kind[std::size_t(y)]) { std::fill(d, d + w, 0u); continue; }
		const int gy = y >> 2, fy = 2 * (y & 3) + 1; const std::uint32_t *g0 = &alt.guide[std::size_t(gy) * gw], *g1 = g0 + gw;
		const __m128i vy = _mm_unpacklo_epi64(_mm_set1_epi16(short(8 - fy)), _mm_set1_epi16(short(fy)));
		for (int x = 0; x < w; ++x) { const std::uint32_t c = s[x]; if (!(c >> 24)) { d[x] = 0; continue; }
			// pesos de las 4 zonas (B,G,R,A de la guia), 0..16320
			std::uint16_t wz[8]; const int gx = x >> 2, fx = 2 * (x & 3) + 1;
			if (g0[gx] == g0[gx + 1] && g0[gx] == g1[gx] && g0[gx] == g1[gx + 1]) { const std::uint32_t q = g0[gx]; for (int z = 0; z < 4; ++z) wz[z] = std::uint16_t(((q >> (8 * z)) & 255) * 64); }
			else { __m128i a = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(g0 + gx)), zero), b = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(g1 + gx)), zero);
				__m128i l = _mm_unpacklo_epi64(a, b), r = _mm_unpackhi_epi64(a, b);      // columnas izquierda y derecha (arriba, abajo)
				__m128i m = _mm_mullo_epi16(_mm_add_epi16(_mm_mullo_epi16(l, _mm_set1_epi16(short(8 - fx))), _mm_mullo_epi16(r, _mm_set1_epi16(short(fx)))), vy);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(wz), _mm_add_epi16(m, _mm_unpackhi_epi64(m, m))); }
			const tint_axis R = ax[(c >> 16) & 255], G = ax[(c >> 8) & 255], B = ax[c & 255];
			const std::size_t at = std::size_t(R.i) * TINT_R * TINT_R + std::size_t(G.i) * TINT_R + B.i;
			const __m128i fb = _mm_unpacklo_epi64(_mm_set1_epi16(short(128 - B.f)), _mm_set1_epi16(short(B.f))), fg = _mm_set1_epi16(short(G.f << 7)), fr = _mm_set1_epi16(short(R.f << 7));
			__m128i acc = zero;
			for (int z = 0; z < TINT_K; ++z) { if (!wz[z]) continue; const std::uint32_t *t = &lut[std::size_t(z) * TINT_R * TINT_R * TINT_R + at];
				auto lb = [&](const std::uint32_t *p) { __m128i m = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p)), zero), fb);      // 0..32640
					return _mm_srli_epi16(_mm_add_epi16(m, _mm_unpackhi_epi64(m, m)), 3); };      // azul: 0..4080
				auto lerp = [](__m128i a, __m128i b, __m128i f) { return _mm_add_epi16(a, _mm_mulhi_epi16(_mm_slli_epi16(_mm_sub_epi16(b, a), 2), f)); };
				const __m128i v = lerp(lerp(lb(t), lb(t + TINT_R), fg), lerp(lb(t + TINT_R * TINT_R), lb(t + TINT_R * TINT_R + TINT_R), fg), fr);
				acc = _mm_add_epi16(acc, _mm_mulhi_epu16(_mm_slli_epi16(v, 3), _mm_set1_epi16(short(wz[z] * 2)))); }      // v*peso: suma 0..16256
			const __m128i o = _mm_mulhi_epu16(_mm_add_epi16(acc, rnd), k255);
			d[x] = (std::uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(o, o))) & 0xffffffu) | (c & 0xff000000u); }
	}
	return true;
}

struct compositor::impl {
	struct deferred_pack { std::string path; unsigned chars = 0; int stage = -1; bool always = false, loaded = false; };
	std::vector<deferred_pack> deferred;
	std::map<std::string, std::string> catalog_docs;
	std::map<std::string, std::pair<int, int>> catalog_sizes;
	std::vector<pose> poses;
	std::vector<region> regions;
	std::vector<prop> props;
	std::vector<shadow_def> shadows;
	std::vector<cycle_def> cycles;
	std::map<std::string, std::shared_ptr<texture>> files;
	std::vector<std::shared_ptr<texture>> all;        // todas las texturas listadas, en orden de aparicion
	std::map<std::string, bool> keys;
	std::uint64_t bytes = 0, peak = 0, listed = 0;    // residentes ahora / maximo / lo que ocuparia todo
	int textures = 0;
	mutable int owners = 0;
	bool force_owner = false;
	// ---- Carga por pelea (hito 8). Politica de presentacion: que arte esta decodificado. gate protege todo lo
	// que comparten compose() y el hilo de carga (ready, argb, contadores). compose() lo retiene mientras pinta;
	// el hilo solo lo toma para publicar o retirar una textura (unos punteros), nunca mientras decodifica.
	mutable std::mutex gate;
	std::condition_variable wake;
	std::vector<std::thread> workers;      // hito 12: hasta 3 hilos de carga
	unsigned gen = 0;                     // sube cada vez que hay trabajo nuevo (despierta a todos los hilos)
	host_api host;
	residency_mode mode = RESIDENCY_ALL;
	bool quit = false, dirty = false; int busy = 0, loading_count = 0;
	void poke() { dirty = true; ++gen; }
	std::vector<std::string> pack_names;
	std::vector<std::string> scene_names; std::vector<int> scene_stage;      // escena -> id de escenario (-1 = sin declarar)
	unsigned want_chars = 0, want_alt = 0, want_def = 0; int want_stage = -1;      // hito 16: want_def = personajes con color normal
	int want_stage2 = -1;      // FINALES-HD 0045: escenario de pelea dibujado en el prologo de un final (ademas de la escena narrativa 16)
	bool loading_alt = false;      // el paquete que se esta leyendo es de color alternativo
	unsigned use_alt = 0xffffu;      // v25d: personajes cuyo color EN USO es el alternativo (bandera de la RAM de un jugador humano); el alterno
	                                 // de los demas se carga despues, de respaldo, y el luchador no lo espera para pintarse en HD
	mutable unsigned scene_requests = 0;              // escenas pedidas por huella (su firma casa y no estan en memoria)
	int char_pending[16] = {}; std::vector<int> scene_pending;
	int current_pack = -1;
	std::string report;
	// ---- v23c: arte en .sf2hdpak (cache de lectura: un archivo por personaje/color y por escenario). Politica de PRESENTACION:
	// solo cambia de donde salen los bytes; la textura decodificada es identica a la del PNG. Un pak abierto a la vez (lectura
	// secuencial en disco duro y pico de 32 bits acotado al tamano de un pak); se suelta en cuanto no le queda nada pendiente.
	struct pak_file { std::string path; int base = -1; bool broken = false; std::shared_ptr<const sf2pak::archive> arc; std::shared_ptr<const sf2pak::archive> index; std::shared_ptr<const std::vector<std::uint32_t>> lut; };      // v25v: index = solo su indice (ver pak_base)
	bool pak_base(const std::string &path, const std::string &name, std::shared_ptr<const sf2pak::archive> &index, std::vector<std::uint32_t> &argb) const;
	std::vector<pak_file> paks; std::map<std::string, int> pak_of;      // textura -> pak (de paks.idx)
	std::uint64_t pak_catalog_size = 0; std::uint32_t pak_catalog_crc = 0;
	bool paks_listed = false, paks_on = false;       // paks_on: indice leido Y catalogo coincidente (si no, PNG sueltos)
	int open_pak = -1; bool pak_reading = false; std::vector<int> pak_pending;
	int paks_opened = 0, from_pak = 0, from_png = 0;
	int pak_for(const texture &t) const { return paks_on && !t.direct && t.pak >= 0 && t.pak < int(paks.size()) && t.pak < int(pak_pending.size()) && !paks[t.pak].broken ? t.pak : -1; }
	// ---- v23c: disparo temprano (ver compositor::update_residency). early = activo; sel_armed: en esta visita a la seleccion se vio
	// la cuenta de confirmacion de ese lado (FF866A / FF896A != 0); ready_frames: cuadros seguidos con la eleccion terminada.
	bool early = false; bool sel_armed[2] = { false, false }; int ready_frames = 0;
	// ---- v23d: escenas por mayoria de celdas (ver compose). majority_pct = umbral en % (0 = apagado, comportamiento v23c).
	// groups: variantes excluyentes de una region (misma capa, mismo id hasta la '/'), indices de regions en orden de carga.
	int majority_pct = 0, majority_single_pct = 85;
	std::map<std::pair<int, std::string>, int> group_index; std::vector<std::vector<int>> groups;
	// ---- v23d: espejo (mismo personaje en los dos lados). mirror_fix = false -> comportamiento v23c (ver match).
	bool mirror_fix = false;
	// ---- v23d: pantallas que reutilizan un escenario (ranking). false -> v23c.
	bool stage_screens = false;
	// ---- v23d fase 4: comandos de la firma fuera de 0..511 opcionales (borde de pantalla). false -> v23c.
	bool edge_optional = false;
	// ---- v24 LUZ: configuracion de iluminacion (inmutable; la escribe el anfitrion antes de jugar). nullptr = sin luz.
	std::shared_ptr<const light_config> light;
	std::vector<std::shared_ptr<const light_config>> lights;      // v24f: un paquete de luz por escenario
	std::map<std::string, std::shared_ptr<texture>> ovr_cache;     // v24f: sustituciones ya convertidas (se crean al primer uso)
	// v24p2: copia con los Niveles del fondo ya aplicados (luz encendida) de cada textura de escena pintada por el camino rapido: el
	// LUT por pixel anulaba el memcpy (+2 ms por cuadro en Honda/Dhalsim/Blanka). Clave: textura + sus pixeles + tabla; se suelta al
	// cambiar de tabla o si la original cambia. Mismo resultado: lv(texel) por canal, alfa intacto.
	struct lv_entry { const std::uint32_t *src = nullptr; std::size_t n = 0; std::shared_ptr<texture> tex; };
	std::map<const texture *, lv_entry> lv_cache; const std::uint8_t *lv_lut = nullptr;
	const void *fx_codes_cfg = nullptr;
	bool hd_actors = true, hd_stage = true;      // v24c: menu de opciones (preferencia local de presentacion)
	std::vector<unsigned char> fx_codes; std::size_t fx_codes_props = ~std::size_t(0);      // codigos OBJ de los efectos con luz (cache inmutable del paquete)

	int scene_index(const std::string &name, int stage);
	// v25g: firmas vencidas. pose_dead[i] = hay una pose POSTERIOR con la misma firma exacta que siempre la gana en match() (regla "manda el
	// cargado despues"); sig_groups: hash de la firma -> poses; pruned_upto = poses ya vistas. prune_due: hay paquetes nuevos sin revisar.
	std::vector<char> pose_dead; std::unordered_map<std::uint64_t, std::vector<int>> sig_groups; std::size_t pruned_upto = 0; bool prune_due = false, prune_on = true;
	int superseded_count = 0, dead_poses = 0; std::uint64_t superseded_bytes = 0; int delta_fallback = 0, revived = 0;      // revived: descartadas que otro paquete volvio a usar (se cargan entonces)
	// v25v (alt_por_programa): guias registradas (clave del alterno -> pak de guias, tamano, normal) y cache de dibujos ya tenidos. La cache es
	// funcion pura de (normal, guia, tablas): si una entrada falta o sobra solo cambia el tiempo, nunca la imagen (rollback).
	struct guide_ref { int pak = -1, w = 0, h = 0; std::string base; }; std::map<std::string, guide_ref> guide_of;
	struct tint_entry { const std::uint32_t *src = nullptr, *guide = nullptr; std::shared_ptr<texture> tex; std::uint64_t used = 0; };
	std::map<const texture *, tint_entry> tint_cache; std::uint64_t tint_clock = 0, tint_n = 0; double tint_ms = 0, tint_max = 0; enum { TINT_CACHE = 24 };
	bool tint_wait = false;      // FASE 5: este cuadro lo va a pintar la tarjeta: los alternos nuevos se quedan sin tenir (tint_fill si al final pinta el procesador)
	bool tint_fill(const texture &alt, texture &out);
	const texture *tinted(const texture *t, std::vector<std::shared_ptr<const texture>> *keep = nullptr);      // keep: lo conserva mientras viva la lista de ordenes
	// v25w FASE 2: lista de ordenes del cuadro. Miembro solo para no reservar memoria en cada cuadro: decide() la vacia siempre antes de llenarla.
	frame_cmds list;
	void paint(const frame_cmds &list, const paint_target &target);
	const texture &leveled(const texture &t, const std::uint8_t *lut);
	bool load_guide(std::unique_lock<std::mutex> &lock, std::shared_ptr<texture> keep);
	void prune();
	// ---- v25y FASE 3: almacen de texturas en la tarjeta (sf2hd_store.h). nullptr = apagado: solo queda la pregunta. Todo con gate tomado, menos
	// store_touch desde drop_override (hilo de video, el mismo que lo lee).
	struct store_state { std::vector<std::pair<std::string, std::shared_ptr<const normal_map>>> maps; std::size_t maps_fighters = 0; std::vector<store_ref> frame; std::vector<store_item> items, rest; std::size_t fighters = 0; unsigned epoch = 1, built = 0; std::uint32_t substs = 0; bool gaps = false; };
	std::unique_ptr<store_state> store;
	void store_touch() { if (store) ++store->epoch; }      // algo entro o salio de la RAM
	void store_in(texture &t) { if (store) { ++t.store_gen; ++store->epoch; } }      // sus pixeles acaban de entrar: otra generacion
	void store_subst(texture &t) { if (store) { std::uint32_t n = ++store->substs; t.store_no = std::uint16_t(n % 65535 + 1); t.store_gen = std::uint16_t(n / 65535 + 1); ++store->epoch; } }      // numero nuevo para cada sustitucion
	void store_note();
	void store_build();
	// ---- v25y FASE 4: pintor de la tarjeta (sf2hd_gpu_core.h). nullptr = no hay: solo queda la pregunta.
	struct gpu_state { gpu_painter painter; std::vector<gpu_cmd> cmds; std::vector<std::uint32_t> layers; };
	std::unique_ptr<gpu_state> gpu;
	bool gpu_build();
	bool gpu_light();      // FASE 5: aux y behind
	void gpu_filter();
	void gpu_layers(const cmd_pass &pass);
	// ---- v25v FASE 1: PANTALLAS A PETICION. Las pantallas que no salen durante una pelea dejan de estar siempre en memoria. Solo politica de
	// cache: que se dibuja lo sigue decidiendo la firma del cuadro. want_scr = grupos pedidos; post_def/post_alt = personajes con retratos de
	// Continue (color normal / alternativo). Se pide en el acto; se suelta tras SCR_HOLD cuadros seguidos sin hacer falta (rollback, saltos).
	enum { SCR_SHOW = 1, SCR_TITLE = 2, SCR_COUNT = 4, SCR_CREDITS = 8, SCR_POST = 16, SCR_HOLD = 60, SCR_SMALL = 128 * 1024 };
	bool screens_on = true, post_solo = false; mutable bool scr_ask = false; unsigned want_scr = SCR_TITLE, post_def = 0, post_alt = 0; int scr_idle[4] = {};
	int held_count = 0; std::uint64_t held_bytes = 0;
	bool holdable(const texture &t) const { return screens_on && (t.scr & (SCR_TITLE | SCR_COUNT)) && !(t.scr & SCR_SHOW) && !t.superseded && !t.held; }
	void tag_screen(texture &t, const std::string &scene, const std::vector<std::array<int, 4>> &states, bool region);
	void screens(const frame_source &src);
	bool screen_on(const texture &t) const { return !screens_on || !t.scr || (t.scr & (SCR_SHOW | want_scr)) || t.asked || (t.post_char >= 0 && (((t.post_alt ? post_alt : post_def) >> t.post_char) & 1)); }
	bool needed(const texture &t) const { if (t.lit_sub || t.superseded) return false; if (mode != RESIDENCY_ALL && t.always) return screen_on(t); return mode == RESIDENCY_ALL || (t.chars & (t.alt ? want_alt : want_def)) || (t.scene >= 0 && ((scene_stage[t.scene] >= 0 && (scene_stage[t.scene] == want_stage || scene_stage[t.scene] == want_stage2) && want_chars) || ((scene_requests >> t.scene) & 1))); }
	void recount();
	bool work_step(std::unique_lock<std::mutex> &lock);
	void settle(std::unique_lock<std::mutex> &lock);
	void worker_main();
	int newer_pose(const frame_source &src, newer_cache &cache, int k, int actor) const;
	void cycle(const frame_source &src, live actors[2], frame_result &result, newer_cache &cache) const;
	std::shared_ptr<texture> load_texture(const host_api &host, const std::string &path, unsigned chars = 0, int scene = -1);
	bool load_v1(const host_api &host, const json::value &doc, const std::string &directory);
	bool load_v2(const host_api &host, const json::value &doc, const std::string &directory);
	bool load_scene(const host_api &host, const json::value &doc, const std::string &directory);
	bool load_props(const host_api &host, const json::value &doc, const std::string &directory);
	void match_props(const frame_source &src, const std::vector<const region *> &active, const signed char *who, short *prop_of, std::vector<prop_instance> &out) const;
	void match_shadows(const frame_source &src, const std::vector<const region *> &active, const signed char *who, short *prop_of, std::vector<prop_instance> &out, std::uint32_t *plane) const;
	void match_credits(const frame_source &src, live actors[2]) const; // FINALES FASE2, sin tocar match de0029
	void match_narrative(const frame_source &src, live actors[2]) const; // FINALES-HD 0045: prologos de combate, sin tocar match
	void match(const frame_source &src, live actors[2]) const;
	bool build_owner(const frame_source &src, const pose &p, live &l, std::uint32_t *plane) const;
	void guard(const frame_source &src, live actors[2], frame_result &result, newer_cache &cache) const;
};

compositor::compositor() : m(new impl) {}
compositor::~compositor() {
	{ std::lock_guard<std::mutex> lock(m->gate); m->quit = true; }
	m->wake.notify_all();
	for (auto &w : m->workers) if (w.joinable()) w.join();
}
int compositor::cycle_count() const { return int(m->cycles.size()); }
const char *compositor::cycle_id(int index) const { return index >= 0 && index < int(m->cycles.size()) ? m->cycles[index].id.c_str() : ""; }
int compositor::pose_cycle(int index) const { return index >= 0 && index < int(m->poses.size()) ? m->poses[index].cycle : -1; }
int compositor::pose_cycle_drawing(int index) const { return index >= 0 && index < int(m->poses.size()) ? m->poses[index].cycle_drawing : -1; }
std::uint64_t compositor::resident_bytes() const { std::lock_guard<std::mutex> lock(m->gate); return m->bytes; }
std::uint64_t compositor::peak_resident_bytes() const { std::lock_guard<std::mutex> lock(m->gate); return m->peak; }
std::uint64_t compositor::listed_bytes() const { return m->listed; }
int compositor::resident_textures() const { std::lock_guard<std::mutex> lock(m->gate); return m->textures; }
bool compositor::residency_idle() const { std::lock_guard<std::mutex> lock(m->gate); return !m->dirty && !m->busy; }
unsigned compositor::light_want_chars() const { std::lock_guard<std::mutex> lock(m->gate); return m->mode == RESIDENCY_ALL ? 0xffffu : (m->want_def | m->want_alt); }
bool compositor::light_want_scene(const std::string &scene) const { std::lock_guard<std::mutex> lock(m->gate);
	if (m->mode == RESIDENCY_ALL) return true;
	for (std::size_t i = 0; i < m->scene_names.size(); ++i) if (m->scene_names[i] == scene) { int st = m->scene_stage[i]; return st >= 0 && (st == m->want_stage || st == m->want_stage2); }
	return false; }
void compositor::drop_override(const std::string &key) { m->ovr_cache.erase(key); m->store_touch(); }
// v24p: texturas de ESCENA cuya sustitucion de luz esta en memoria y se pinta (luz encendida): su original deja de hacer falta.
// Vacio = luz apagada: los originales vuelven a cargarse (mientras tanto, esa escena sale como sin HD). Solo politica de cache.
void compositor::set_light_substitutes(const std::set<std::string> &keys, const std::set<std::string> &have) {
	std::unique_lock<std::mutex> lock(m->gate); bool ch = false;
	for (auto &t : m->all) { if (t->scene < 0) continue; std::string k = (keys.empty() && have.empty()) ? std::string() : light_key(t->path);
		bool s = !keys.empty() && keys.count(k) > 0, h = s && have.count(k) > 0;
		if (h != t->lit_have) t->lit_have = h;
		if (s != t->lit_sub) { t->lit_sub = s; ch = true; } }
	if (!ch) return;
	for (auto &t : m->all) t->failed = t->broken;
	m->recount(); m->poke(); lock.unlock(); m->wake.notify_all(); }

int compositor::impl::scene_index(const std::string &name, int stage) {
	for (std::size_t i = 0; i < scene_names.size(); ++i) if (scene_names[i] == name) { if (stage >= 0) scene_stage[i] = stage; return int(i); }
	if (scene_names.size() >= 32) return -1;
	scene_names.push_back(name); scene_stage.push_back(stage); scene_pending.push_back(0);
	return int(scene_names.size()) - 1;
}

// Texturas que faltan por personaje y por escena. Un personaje o una escena solo se pinta en HD con TODO su
// arte en memoria (asi nunca se mezclan cuadros nuevos con originales mientras se carga).
void compositor::impl::recount() {
	std::fill(char_pending, char_pending + 16, 0); std::fill(scene_pending.begin(), scene_pending.end(), 0);
	pak_pending.assign(paks.size(), 0);      // v23c: lo pendiente de cada pak (incluido lo que se decodifica ahora)
	for (auto const &t : all) { if (t->ready || t->failed || !needed(*t)) continue;      // hito 15: solo lo que hace falta
		for (int c = 0; c < 16; ++c) if (((t->chars >> c) & 1) && (!t->alt || ((use_alt >> c) & 1))) ++char_pending[c];      // v25d
		if (t->scene >= 0) ++scene_pending[t->scene];
		int pk = pak_for(*t); if (pk >= 0) ++pak_pending[pk]; }
}

// v25v: textura NORMAL que sirve de base a un alterno DELTA y no esta en memoria (la sustituyo un paquete posterior, ningun paquete la
// registra, o su PNG suelto se edito y ya no es la del pak): se leen del pak normal solo su indice (una vez, unos 100 KB) y su bloque
// comprimido, se decodifica en un bufer temporal y se suelta en cuanto el alterno esta hecho. Asi ningun alterno necesita su PNG suelto.
// La base va TAL CUAL (sin poner a 0 los invisibles): asi el CRC32 final del alterno coincide en los 2.156 DELTA (65 bases traen color
// en pixeles invisibles). Sin cerrojo (E/S y decodificacion); falso si algo falla (entonces se intenta el PNG, como antes).
bool compositor::impl::pak_base(const std::string &path, const std::string &name, std::shared_ptr<const sf2pak::archive> &index, std::vector<std::uint32_t> &argb) const {
	if (!host.read_range) return false;
	std::vector<unsigned char> b;
	if (!index) { std::uint64_t total = 0; if (!host.read_range(host.user, path.c_str(), 0, 64, b)) return false;
		std::size_t n = sf2pak::archive::head_size(b, total); if (!n || !host.read_range(host.user, path.c_str(), 0, n, b)) return false;
		auto a = std::make_shared<sf2pak::archive>(); if (!a->adopt_index(std::move(b), total)) return false;
		index = a; b = std::vector<unsigned char>(); }
	int i = index->find(name); if (i < 0) return false;
	auto const &e = index->at(std::size_t(i)); if (e.flags & 2) return false;
	if (!host.read_range(host.user, path.c_str(), index->file_offset(std::size_t(i)), e.stored, b) || !index->decode_block(std::size_t(i), b.data(), argb)) { std::vector<std::uint32_t>().swap(argb); return false; }
	return true;
}

// v25v: guia de un alterno (y, la primera vez, las tablas de su personaje) desde su pak de guias, ya abierto. Si no se puede usar (falta la
// normal, otro tamano, bloque malo) el alterno vuelve a cargarse entero, como sin la opcion. Con gate tomado; lo suelta al decodificar.
bool compositor::impl::load_guide(std::unique_lock<std::mutex> &lock, std::shared_ptr<texture> keep) {
	auto b = files.find(keep->tint_name); std::shared_ptr<const sf2pak::archive> arc; std::shared_ptr<const std::vector<std::uint32_t>> lut;
	if (keep->pak >= 0 && keep->pak == open_pak) { arc = paks[open_pak].arc; lut = paks[open_pak].lut; }
	bool ok = arc && b != files.end() && !b->second->superseded && !b->second->broken && !b->second->alt && b->second->width == keep->width && b->second->height == keep->height;
	std::shared_ptr<texture> base = ok ? b->second : nullptr; std::vector<std::uint32_t> g; const int pk = keep->pak;
	if (ok) { keep->loading = true; ++loading_count; lock.unlock();
		int e = arc->find(keep->path); ok = e >= 0 && int(arc->at(std::size_t(e)).w) == keep->guide_w && int(arc->at(std::size_t(e)).h) == keep->guide_h && arc->decode(std::size_t(e), g);
		if (ok && !lut) { auto t = std::make_shared<std::vector<std::uint32_t>>(); int k = arc->find("tabla"); ok = k >= 0 && arc->decode(std::size_t(k), *t) && t->size() == std::size_t(TINT_R) * TINT_R * TINT_R * TINT_K; if (ok) lut = t; }
		arc.reset(); lock.lock(); keep->loading = false; --loading_count; }
	if (!ok) { keep->tint = false; keep->pak = keep->alt_pak; recount(); return true; }
	if (!paks[pk].lut) paks[pk].lut = lut; ++from_pak;
	if (needed(*keep) && !keep->ready) { keep->guide.swap(g); keep->tint_base = base; keep->tint_lut = paks[pk].lut; keep->ready = true; store_in(*keep); bytes += keep->size_bytes(); ++textures; peak = std::max(peak, bytes); }
	recount(); return true;
}
// v25v: el dibujo tenido (con gate tomado, desde compose). Mismos metadatos que el alterno (su ruta sigue siendo la clave de los mapas de luz).
bool compositor::impl::tint_fill(const texture &alt, texture &out) {
	auto t0 = std::chrono::steady_clock::now(); if (!tint_texture(*alt.tint_base, alt, out)) return false;
	double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++tint_n; tint_ms += ms; tint_max = std::max(tint_max, ms); return true;
}
const texture *compositor::impl::tinted(const texture *t, std::vector<std::shared_ptr<const texture>> *keep) {
	if (!t || t->guide.empty() || !t->tint_base || !t->tint_base->ready) return t;
	auto &e = tint_cache[t]; const texture &n = *t->tint_base;
	if (!e.tex || e.src != n.argb.data() || e.guide != t->guide.data()) {
		auto c = std::make_shared<texture>();
		if (tint_wait ? !tint_fits(n, *t) : !tint_fill(*t, *c)) { tint_cache.erase(t); return &n; }
		if (tint_wait) { c->tint_late = true; c->tint_base = t->tint_base; }
		c->row_kind = n.row_kind; c->runs = n.runs; c->row_runs = n.row_runs; c->width = t->width; c->height = t->height; c->path = t->path; c->cx = t->cx; c->cy = t->cy; c->full_w = t->full_w; c->full_h = t->full_h; c->alt = true; c->chars = t->chars; c->scene = t->scene; c->ready = true;
		e.tex = c; e.src = n.argb.data(); e.guide = t->guide.data(); }
	else if (!tint_wait && e.tex->argb.empty()) tint_fill(*t, *e.tex);
	e.used = ++tint_clock; const texture *r = e.tex.get(); if (keep) keep->push_back(e.tex);
	if (tint_cache.size() > TINT_CACHE) { auto old = tint_cache.begin(); for (auto i = tint_cache.begin(); i != tint_cache.end(); ++i) if (i->second.used < old->second.used) old = i; tint_cache.erase(old); }
	return r;
}

// v25v FASE 1: a que grupo de pantallas sirve una textura "siempre". Ante la duda, SCR_SHOW (siempre en memoria, como antes): marcador, avisos,
// seleccion, mapa, VS, retador y toda pieza de hasta SCR_SMALL bytes (asi lo que se pide son pocos archivos grandes: pocos saltos del disco).
// Portada, ranking e iniciales por su escena o sus ram_states; retratos de Continue por personaje (textures/[winner-]<personaje>[-...].png).
void compositor::impl::tag_screen(texture &t, const std::string &scene, const std::vector<std::array<int, 4>> &states, bool region) {
	static const char *const names[12] = { "ryu", "honda", "blanka", "guile", "ken", "chunli", "zangief", "dhalsim", "bison", "sagat", "balrog", "vega" };
	unsigned bits = 0;
	if (region && scene.compare(0, 9, "postfight") == 0) {
		std::string f = t.path.substr(t.path.find_last_of('/') + 1); if (f.compare(0, 7, "winner-") == 0) f.erase(0, 7);
		f = f.substr(0, f.find_first_of("-.")); bool alt = scene.find("-alt") != std::string::npos;
		for (int c = 0; c < 12; ++c) if (f == names[c] && (t.post_char < 0 || (t.post_char == c && t.post_alt == alt))) { t.post_char = (signed char)c; t.post_alt = alt; bits = SCR_POST; }
		if (!bits) bits = SCR_SHOW;
	} else if (scene.compare(0, 13, "opening-title") == 0) bits = SCR_TITLE;
	else if (states.empty()) bits = SCR_SHOW;
	else for (auto const &s : states)
		bits |= s[0] == 2 && s[1] == 6 && s[2] == 6 ? SCR_CREDITS : (s[0] == 2 && (s[1] == 8 || s[1] == 10) ? SCR_COUNT : (s[0] == 14 || s[0] == 16 || s[0] == 18 ? SCR_TITLE : SCR_SHOW));
	if (!(bits & SCR_CREDITS) && t.size_bytes() <= SCR_SMALL) bits |= SCR_SHOW;
	t.scr |= (unsigned char)bits; t.direct = screens_on && !(t.scr & (SCR_SHOW | SCR_TITLE));      // la portada entra al arrancar con su pak, como antes
}
// Que pantallas hacen falta, leido de la RAM del cuadro (estados medidos: _temp/retador-v1 y V25F-pierde; FF82D6 = portada / modo atraccion):
//  - retratos de Continue: de los dos de la pelea, desde el KO del PRIMER round (FF8004 = 4, FF8008 = 0C/0E/10): minimo un round entero de margen.
//    Los ids se toman ahi porque en 12 y en Continue el juego ya los ha cambiado. Se sueltan al salir de esas pantallas.
//  - cuenta atras de Continue y GAME OVER (FF8004 = 8 / 0A): con los retratos si juega un solo humano; si no, al entrar en FF8004 = 8.
//  - portada y ranking: siempre, menos con una partida en marcha (seleccion con algun humano, pelea, retador, final sin creditos). Vuelve al
//    perder (FF8004 = 8, unos 9 s antes de poder verse) o en los creditos.
//  - creditos: durante el final (FF8004 = 6).
void compositor::impl::screens(const frame_source &src) {
	if (!screens_on || mode == RESIDENCY_ALL) return;
	auto r8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }; auto r16 = [&r8](std::uint32_t a) { return (r8(a) << 8) | r8(a + 1); };
	const int g = r16(0xff8000), r = r16(0xff8004), md = r16(0xff8008); const bool h1 = r8(0xff864c) != 0, h2 = r8(0xff894c) != 0, game = g == 2 && !r8(0xff82d6);
	unsigned now = 0, def = post_def, alt = post_alt; bool solo = post_solo;
	if (!(game && ((r == 0 && (h1 || h2)) || r == 4 || r == 12 || (r == 6 && md < 6)))) now |= SCR_TITLE;
	if (game && (r == 8 || r == 10)) now |= SCR_COUNT;
	if (game && r == 6) now |= SCR_CREDITS;
	const bool over_fade = gameover_fade(r8);      // v25x: el apagado tras GAME OVER conserva lo que se ve (no pide nada: el arranque pasa por el mismo estado)
	if (over_fade) now |= want_scr & SCR_COUNT;
	if (game && r == 4 && (md == 12 || md == 14 || md == 16)) { int c1 = r8(0xff864f), c2 = r8(0xff894f);
		if (c1 < 12 && c2 < 12) { def = (1u << c1) | (1u << c2); alt = (r8(0xff8672) == 1 ? 1u << c1 : 0) | (r8(0xff8972) == 1 ? 1u << c2 : 0); solo = h1 != h2; } }
	std::unique_lock<std::mutex> lock(gate);
	bool freed = false;
	if (over_fade || (game && ((r == 4 && md >= 6) || r == 8 || r == 10 || (r == 12 && md <= 4)))) scr_idle[3] = 0;
	else if ((def | alt) && ++scr_idle[3] >= SCR_HOLD) { def = alt = 0; solo = false; freed = true; }
	if (solo) now |= SCR_COUNT;
	unsigned want = want_scr | now;
	for (int i = 0; i < 3; ++i) { unsigned b = unsigned(SCR_TITLE) << i; if ((now & b) || !(want & b)) scr_idle[i] = 0; else if (++scr_idle[i] >= SCR_HOLD) { want &= ~b; scr_idle[i] = 0; freed = true; } }
	post_solo = solo;
	if (want == want_scr && def == post_def && alt == post_alt) return;
	want_scr = want; post_def = def; post_alt = alt;
	for (auto &t : all) if (t->scr) { t->failed = t->broken; if (freed) t->asked = false; }
	recount(); poke();
	if (mode == RESIDENCY_FIGHT_SYNC) settle(lock);
	char line[200]; std::snprintf(line, sizeof(line), "sf2hd: pantallas (%x/%x/%x): portada %d, cuenta %d, creditos %d, retratos normal %03x alterno %03x", unsigned(g), unsigned(r), unsigned(md),
		(want & SCR_TITLE) != 0, (want & SCR_COUNT) != 0, (want & SCR_CREDITS) != 0, def, alt);
	lock.unlock(); wake.notify_all(); if (host.log) host.log(host.user, line);
}

// Un paso de mantenimiento: retira UNA textura que ya no hace falta o decodifica UNA que falta. Se llama con
// gate tomado; lo suelta mientras lee el disco y decodifica (compose() sigue pintando con lo que hay).
bool compositor::impl::work_step(std::unique_lock<std::mutex> &lock) {
	for (auto &t : all) if (t->ready && !needed(*t)) {
		texture old; old.argb.swap(t->argb); old.row_kind.swap(t->row_kind); old.runs.swap(t->runs); old.row_runs.swap(t->row_runs);
		if (t->tint) { old.guide.swap(t->guide); old.tint_base.swap(t->tint_base); old.tint_lut.swap(t->tint_lut); auto c = tint_cache.find(t.get()); if (c != tint_cache.end()) { old.tint_base = c->second.tex; tint_cache.erase(c); } }      // v25v
		if (t->scr) t->direct = true;      // v25v FASE 1: si vuelve a hacer falta se lee suelta, sin traer su pak entero (106 MB)
		t->ready = false; store_touch(); bytes -= t->size_bytes(); --textures; recount();
		lock.unlock(); old = texture(); lock.lock();
		return true;
	}
	// v23c: el pak abierto ya no tiene nada pendiente -> se sueltan sus bytes comprimidos (un hilo que aun decodifique guarda su copia).
	if (open_pak >= 0 && !pak_pending[open_pak]) {
		std::shared_ptr<const sf2pak::archive> old; old.swap(paks[open_pak].arc); if (paks[open_pak].base >= 0) paks[paks[open_pak].base].index.reset();
		// v25v FASE 1: antes de soltarlo se copian los bloques COMPRIMIDOS de la portada y de la cuenta de Continue (unos 23 MB; sin leer nada mas)
		std::vector<std::pair<std::shared_ptr<texture>, std::shared_ptr<const std::vector<unsigned char>>>> hold; std::vector<int> block;
		if (old) for (auto &t : all) if (t->pak == open_pak && holdable(*t)) { int i = old->find(t->path); if (i < 0) continue; auto const &e = old->at(std::size_t(i));
			if (e.codec == 2 && !(e.flags & 2) && int(e.w) == t->width && int(e.h) == t->height) { hold.emplace_back(t, nullptr); block.push_back(i); } }
		open_pak = -1;
		lock.unlock();
		for (std::size_t k = 0; k < hold.size(); ++k) { const unsigned char *b = old->block(std::size_t(block[k])); hold[k].second = std::make_shared<const std::vector<unsigned char>>(b, b + old->at(std::size_t(block[k])).stored); }
		old.reset(); lock.lock();
		for (auto &h : hold) if (!h.first->held) { h.first->held = h.second; ++held_count; held_bytes += h.second->size(); }
		return true;
	}
	// Hito 12: primero lo del escenario (es lo que mas se ve al empezar la pelea); nunca una que ya decodifica otro hilo.
	// v23c: solo se elige lo que se puede decodificar YA (PNG suelto o del pak abierto); lo de un pak sin abrir propone abrirlo
	// (tambien el escenario primero; un alterno, despues de su pak normal, que es la base de sus DELTA).
	std::shared_ptr<texture> pick; int open_next = -1; bool next_scene = false;
	// v25d: dos pasadas: primero lo que no es un alterno de respaldo (el color en uso de cada luchador); el alterno que no esta en uso, despues.
	// v25v FASE 1: lo guardado en RAM va delante de todo: solo hay que descomprimirlo, y asi nunca espera detras de una lectura del disco.
	for (auto &t : all) if (t->held && !t->ready && !t->failed && !t->loading && needed(*t)) { pick = t; break; }
	// v25v FASE 1: y una tercera para lo que se vera mas tarde (portada que vuelve, creditos): nunca se adelanta a la pantalla de ahora.
	for (int pass = 0; pass < 3 && !pick && open_next < 0; ++pass)
	for (auto &t : all) if (!t->ready && !t->failed && !t->loading && needed(*t)) {
		if ((t->direct && !t->asked && (t->scr & (SCR_TITLE | SCR_CREDITS)) ? 2 : (t->alt && !(t->chars & use_alt) ? 1 : 0)) != pass) continue;
		bool scene = t->scene >= 0 && !t->always; int pk = pak_for(*t);
		if (pk >= 0 && pk != open_pak) {
			int b = paks[pk].base; bool wait_base = b >= 0 && b < int(paks.size()) && !paks[b].broken && pak_pending[b] > 0;
			if (!wait_base && (open_next < 0 || (scene && !next_scene))) { open_next = pk; next_scene = scene; }
			continue;
		}
		if (scene) { pick = t; break; } if (!pick) pick = t;
	}
	// Un pak a la vez: lo lee UN hilo (una lectura secuencial) mientras los demas siguen con PNG sueltos; al publicarlo despierta a todos.
	if (open_next >= 0 && open_pak < 0 && !pak_reading) {
		pak_reading = true; std::string path = paks[open_next].path; std::string error;
		lock.unlock();
		std::shared_ptr<sf2pak::archive> arc(new sf2pak::archive()); bool ok = false;
		{ std::vector<unsigned char> blob; std::string text;
		  if (host.read_blob) ok = host.read_blob(host.user, path.c_str(), blob);
		  else if (host.read_file && host.read_file(host.user, path.c_str(), text)) { blob.assign(text.begin(), text.end()); std::string().swap(text); ok = true; }
		  if (!ok) error = "no se pudo leer"; else ok = arc->adopt(std::move(blob), &error); }
		lock.lock(); pak_reading = false;
		std::string line;
		if (ok) { paks[open_next].arc = arc; open_pak = open_next; ++paks_opened; }
		else { paks[open_next].broken = true; line = "sf2hd: AVISO pak " + path + " no valido (" + error + "): sus texturas se leen de los PNG sueltos"; }
		recount(); ++gen; wake.notify_all();
		if (!line.empty()) { lock.unlock(); if (host.log) host.log(host.user, line.c_str()); lock.lock(); }
		return true;
	}
	if (pick && pick->tint) return load_guide(lock, pick);      // v25v
	if (pick) {
		std::shared_ptr<texture> keep = pick; std::string path = keep->path; texture fresh;
		// v23c: del pak abierto si la tiene; un alterno DELTA parte de su textura normal: la que ya esta en memoria (se copia bajo el
		// cerrojo) o, v25v, leida aparte de su pak normal (pak_base) si no esta. Solo si no hay pak o algo falla se lee el PNG suelto.
		std::shared_ptr<const sf2pak::archive> arc, base_index; int entry = -1, base_pak = -1; std::vector<std::uint32_t> base; std::string base_name, base_path;
		if (pak_for(*keep) >= 0 && keep->pak == open_pak && paks[open_pak].arc) {
			arc = paks[open_pak].arc; entry = arc->find(path);
			if (entry >= 0 && (int(arc->at(std::size_t(entry)).w) != keep->width || int(arc->at(std::size_t(entry)).h) != keep->height)) entry = -1;
			if (entry >= 0 && (arc->at(std::size_t(entry)).flags & 2)) {
				int bp = paks[open_pak].base; auto b = files.find(arc->at(std::size_t(entry)).base);
				if (b != files.end() && b->second->ready && b->second->pak == bp && b->second->argb.size() == std::size_t(keep->width) * keep->height) base = b->second->argb;
				else if (bp >= 0) { base_pak = bp; base_name = arc->at(std::size_t(entry)).base; base_path = paks[bp].path; base_index = paks[bp].index; ++delta_fallback; }      // v25v: base leida del pak normal
				else entry = -1;
			}
		}
		// v25v FASE 1: pantalla que se pide a mitad de partida: su bloque guardado en RAM; si no lo hay, solo su bloque del pak (indice guardado,
		// unos 100 KB); si falla, su PNG.
		const std::shared_ptr<const std::vector<unsigned char>> held = keep->held;
		const int one = keep->direct && paks_on && keep->pak >= 0 && keep->pak < int(paks.size()) && !paks[keep->pak].broken ? keep->pak : -1;
		std::shared_ptr<const sf2pak::archive> one_index; std::string one_path; if (one >= 0) { one_path = paks[one].path; one_index = paks[one].index; }
		keep->loading = true; ++loading_count;
		lock.unlock();
		bool lone = false; if (held) { fresh.argb.resize(std::size_t(keep->width) * keep->height); lone = sf2pak::qoi_decode(held->data(), held->size(), fresh.argb.data(), std::uint32_t(keep->width), std::uint32_t(keep->height)); }
		if (!lone) lone = one >= 0 && pak_base(one_path, path, one_index, fresh.argb) && fresh.argb.size() == std::size_t(keep->width) * keep->height;
		if (lone) { fresh.width = keep->width; fresh.height = keep->height; finish_texture(fresh); }
		if (base_pak >= 0 && !pak_base(base_path, base_name, base_index, base)) entry = -1;      // v25v
		bool ok = lone || (entry >= 0 && decode_pak_texture(*arc, entry, base.empty() ? nullptr : &base, fresh, base_pak >= 0)), packed = ok;
		std::vector<std::uint32_t>().swap(base); arc.reset();
		if (!ok) ok = decode_texture(host, path, fresh);
		lock.lock();
		keep->loading = false; --loading_count;
		if (one >= 0 && one_index && !paks[one].index) paks[one].index = one_index;
		if (base_pak >= 0 && base_index && open_pak == keep->pak && !paks[base_pak].index) paks[base_pak].index = base_index;      // v25v: se guarda mientras el pak alterno siga abierto
		if (ok) { if (packed) ++from_pak; else ++from_png; }
		if (!ok || fresh.width != keep->width || fresh.height != keep->height) keep->failed = true;
		else if (needed(*keep) && !keep->ready) {
			if (bytes + keep->size_bytes() > texture_budget) keep->failed = true;      // se reintenta en la pelea siguiente
			else { keep->argb.swap(fresh.argb); keep->row_kind.swap(fresh.row_kind); keep->runs.swap(fresh.runs); keep->row_runs.swap(fresh.row_runs);
				keep->ready = true; store_in(*keep); bytes += keep->size_bytes(); ++textures; peak = std::max(peak, bytes); }
		}
		recount();
		return true;
	}
	return false;
}

// Trabaja hasta que no quede nada y deja escrito el recuento de memoria por paquete.
void compositor::impl::settle(std::unique_lock<std::mutex> &lock) {
	dirty = false; ++busy; bool worked = false;
	while (!quit && work_step(lock)) worked = true;
	--busy;
	if (!worked || busy > 0 || loading_count > 0) return;      // el informe lo escribe el ultimo hilo en terminar
	std::vector<std::uint64_t> per(pack_names.size(), 0); std::vector<int> count(pack_names.size(), 0); int failed = 0;
	for (auto const &t : all) { failed += t->failed; if (t->ready && t->pack >= 0) { per[t->pack] += t->size_bytes(); ++count[t->pack]; } }
	char num[256]; std::snprintf(num, sizeof(num), "%u.%u MB en %d texturas (pico %u.%u MB; todo lo listado %u.%u MB)", unsigned(bytes >> 20), unsigned(((bytes & 0xfffff) * 10) >> 20), textures,
		unsigned(peak >> 20), unsigned(((peak & 0xfffff) * 10) >> 20), unsigned(listed >> 20), unsigned(((listed & 0xfffff) * 10) >> 20));
	std::string line = std::string("sf2hd: arte en memoria ") + num + " | personajes";
	for (int c = 0; c < 16; ++c) if ((want_chars >> c) & 1) line += " " + std::to_string(c) + (((want_alt >> c) & 1) ? (((want_def >> c) & 1) ? "+a" : "a") : "");
	line += " escenario " + std::to_string(want_stage);
	for (std::size_t i = 0; i < per.size(); ++i) if (count[i]) { std::snprintf(num, sizeof(num), "%u.%u MB/%d", unsigned(per[i] >> 20), unsigned(((per[i] & 0xfffff) * 10) >> 20), count[i]); line += " | " + pack_names[i] + " " + num; }
	if (failed) line += " | SIN CARGAR " + std::to_string(failed);
	if (superseded_count) { std::snprintf(num, sizeof(num), " | v25g sustituidas sin cargar %d (%u.%u MB listados), firmas vencidas %d, alternos con la base leida aparte %d, recuperadas %d", superseded_count,
		unsigned(superseded_bytes >> 20), unsigned(((superseded_bytes & 0xfffff) * 10) >> 20), dead_poses, delta_fallback, revived); line += num; }
	if (held_count) { std::snprintf(num, sizeof(num), " | pantallas guardadas comprimidas %d (%u.%u MB)", held_count, unsigned(held_bytes >> 20), unsigned(((held_bytes & 0xfffff) * 10) >> 20)); line += num; }      // v25v FASE 1
	if (paks_on) line += " | paks leidos " + std::to_string(paks_opened) + ", texturas desde pak " + std::to_string(from_pak) + ", desde PNG " + std::to_string(from_png);      // v23c (acumulado)
	report = line;
	lock.unlock(); if (host.log) host.log(host.user, line.c_str()); lock.lock();
}

void compositor::impl::worker_main() {
	if (host.worker_begin) host.worker_begin(host.user);
	std::unique_lock<std::mutex> lock(gate);
	while (!quit) { unsigned seen = gen; settle(lock); wake.wait(lock, [this, seen] { return quit || gen != seen; }); }
}

void compositor::set_residency(const host_api &host, residency_mode mode) {
	std::unique_lock<std::mutex> lock(m->gate);
	if (!m->all.empty() || !m->workers.empty()) return;      // solo antes de cargar paquetes
	if (mode != RESIDENCY_ALL && !host.image_size) mode = RESIDENCY_ALL;
	m->host = host; m->mode = mode;
	// Hito 12: varios hilos de carga (decodificar PNG es el cuello). Deja al menos dos nucleos para la emulacion.
	if (mode == RESIDENCY_FIGHT) { unsigned cores = std::thread::hardware_concurrency(); unsigned n = cores > 4 ? 3 : (cores > 2 ? 2 : 1);
		for (unsigned i = 0; i < n; ++i) m->workers.emplace_back([this] { m->worker_main(); }); }
}

// v23c: demo / modo atraccion (CPU contra CPU). Medido con scripts de ATRACCION (4 demos): el juego usa FF8000=10, FF8004=2 y
// FF8008=0 en su seleccion automatica (FF8673 y FF8973 pasan a 1 al elegir cada lado), FF8008=2 en la pelea (FF800C=2 entrada,
// 4 inicio, 6 combate) y FF8000=12 / FF8004=2 / FF8008=0 en el fundido final. FF864C y FF894C valen 0 (ninguno es humano).
// Solo lectura de RAM; el combate normal (FF8000=2, FF8004=4) no cambia.
template <class R16> static bool attract_fight_phase(R16 ram16) {
	int g = ram16(0xff8000), r = ram16(0xff8004), mode = ram16(0xff8008), sub = ram16(0xff800c);
	return (g == 10 && r == 2 && mode == 2 && (sub == 4 || sub == 6)) || (g == 12 && r == 2 && mode == 0);
}
// v23c (R24): fundido a negro de fin de PELEA tras el bonus. Medido (FADE-D2, exe v23b): FF8008 = 0x12 con FF800C = 0, 2, 4
// mientras la escena de pelea sigue en pantalla bajando el brillo 15 -> 0; desde FF800C = 6 es la pantalla de la cita. En esos
// cuadros el juego YA ha escrito el rival y el escenario SIGUIENTES (FF894F, FF89BF), pero las anclas FF83C4/FF86C4 siguen.
// v23d (V23-R27): pantallas que DIBUJAN UN ESCENARIO fuera de la pelea. Medido sin entradas (atraccion; CORE-V23D runs S1 y
// evidence/finales-forzados-v1/ranking-v2): RANKING = FF8000 0x0E (tabla, 180 cuadros) y 0x10 (fundido de salida, 49) con FF8004 = 2;
// el juego pinta alli la capa 2 del escenario de Ryu (otras filas del mapa). FF8000 0x0E con FF8004 0 (arranque, 60 cuadros) es OTRA
// pantalla: fuera. Iniciales (FF8000 2 / FF8004 0x0A) = retrato gris + rejilla, sin escenario (ya cubierta por ram_context gameover).
// Solo abre el CONTEXTO de escena: lo que se pinta lo decide, como siempre, la firma de celdas + paletas de cada region.
template <class R16> static bool stage_screen(R16 ram16) { int g = ram16(0xff8000), r = ram16(0xff8004); return (g == 14 || g == 16) && r == 2; }
// FINALES-HD (0045): PROLOGOS DE COMBATE de los finales. Medido en ANALISIS-FINALES (capturas S13, FORZADAS POR RAM, sin valor de
// equivalencia) y FINALES-REUSO: con FF8000=2, FF8004=6 y FF8008=0 cuatro finales dibujan el escenario de una pelea con luchadores
// del catalogo (mismas firmas OBJ y celdas). Ganador FF864F -> {segundo personaje, escenario}: Blanka -> Chun-Li KO, mercado (5);
// Guile -> Guile y un segundo dibujo de Guile con la paleta ALTERNATIVA (medido con el exe: 20 comandos, firma y paleta exactas de
// sus paquetes alt), base aerea (3); Ken -> Honda KO, bano (1); Zangief -> Chun-Li KO, mercado (5). Solo lectura de RAM.
// Si el segundo es el mismo personaje, el actor 0 solo usa poses de color normal y el actor 1 solo de color alternativo.
struct prologue_cast { int second, stage; };
static prologue_cast prologue_of(int winner) {
	switch (winner) { case 2: return { 5, 5 }; case 3: return { 3, 3 }; case 4: return { 1, 1 }; case 6: return { 5, 5 }; default: return { -1, -1 }; }
}
// v25s: el fundido de salida del prologo (FF8008 = 2, FF800C = 0) sigue siendo prologo; antes se soltaban ahi el escenario y los luchadores HD.
template <class T> static bool prologue_phase(T mode, T sub) { return mode == 0 || (mode == 2 && sub == 0); }
template <class R8> static int prologue_winner(R8 ram8) {      // ganador si este cuadro es un prologo de combate; -1 si no
	if (((ram8(0xff8000) << 8) | ram8(0xff8001)) != 2 || ((ram8(0xff8004) << 8) | ram8(0xff8005)) != 6 || !prologue_phase((ram8(0xff8008) << 8) | ram8(0xff8009), (ram8(0xff800c) << 8) | ram8(0xff800d))) return -1;
	int w = ram8(0xff864f); return prologue_of(w).stage >= 0 ? w : -1;
}
// v25s: fundido a negro de la ULTIMA pelea ganada, antes de un final sin prologo. Medido (12 finales, v25r): FF8004 = 6 con FF8008 = 0
// (2 cuadros) y FF8008 = 2 / FF800C = 0 (58 cuadros), la pelea sigue en pantalla bajando el brillo; FF89BF ya vale 16. Con prologo, es prologo.
template <class R8> static bool fight_won_fade(R8 ram8) {
	auto r16 = [&ram8](std::uint32_t a) { return (int(ram8(a)) << 8) | int(ram8(a + 1)); };
	int mode = r16(0xff8008), w = ram8(0xff864f);
	return r16(0xff8000) == 2 && r16(0xff8004) == 6 && prologue_phase(mode, r16(0xff800c)) && w >= 0 && w < 12 && prologue_of(w).stage < 0;
}
template <class R16> static bool fight_end_fade(R16 ram16) {
	return ram16(0xff8000) == 2 && ram16(0xff8004) == 4 && ram16(0xff8008) == 18 && ram16(0xff800c) <= 4;
}
// v25f (nota 4 de user): fundido a negro de fin de pelea cuando PIERDE el jugador (gana la CPU). Medido (V25F-pierde-01/02, escenario
// de Balrog, exe v25e): tras KO y pose de victoria el juego pasa a la rutina de CONTINUAR, FF8004 = 8, con FF8008 = 0 (1 cuadro) y 2
// (~41 cuadros) mientras la escena de pelea sigue en pantalla bajando el brillo 15 -> 0; desde FF8008 = 4 son los retratos. Los ids
// FF864F/FF894F y el escenario no cambian. Sin esta fase, actores, escenario y marcador caian enteros al original durante el fundido.
template <class R16> static bool fight_lost_fade(R16 ram16) {
	return ram16(0xff8000) == 2 && ram16(0xff8004) == 8 && ram16(0xff8008) <= 2;
}

// Que pelea se va a jugar, leido de la RAM del cuadro: ids de personaje de los dos lados y escenario. Se fija
// desde la pantalla de VS (0xFF8000 = 2 y 0xFF8004 = 4: partida en curso, ya fuera de la seleccion, donde los ids
// siguen al cursor) y dura hasta la siguiente. Solo lectura; el resultado solo decide que arte esta en memoria.
void compositor::update_residency(const frame_source &src) {
	if (!src.ram8) return;
	if (m->prune_due) { std::lock_guard<std::mutex> g(m->gate); m->prune(); }      // v25g
	m->screens(src);      // v25v FASE 1
	// FINALES FASE2: contexto narrativo leido SOLO del cuadro actual. Creditos usa FF89D9,
	// contrastado60/60 con sus12paginas; FF864F conserva al ganador y NO identifica la demo.
	// Solo politica de cache: un actor normal y el arte de creditos, sin rival ni etapa de pelea.
	{
		auto rd = [&src](unsigned a) { return int(src.ram8(src.user,a)); };
		auto r16 = [&rd](unsigned a) { return (rd(a)<<8)|rd(a+1); };
		int mode=r16(0xff8008);
		if (r16(0xff8000)==2 && r16(0xff8004)==6 && (mode==0 || mode==2 || mode==4 || mode==6)) {
			int c=rd(mode==6?0xff89d9:0xff864f), stage=16; if(c<0 || c>=12) return; // FINALES F3: precarga narrativa tambien en fases0/2/4
			unsigned chars=1u<<c;
			// FINALES-HD 0045: en el prologo de combate (fase0) tambien el segundo luchador y el escenario de pelea que se dibuja.
			int stage2=-1; unsigned alt=0; const bool prologue=prologue_winner(rd)>=0; if(prologue && !m->want_chars) { auto pc=prologue_of(c); if(pc.stage>=0) { stage2=pc.stage; if(pc.second>=0) chars|=1u<<pc.second; if(pc.second==c) alt=1u<<c; } }
			// v27: creditos con todos en HD: a la vez que uno sale en pantalla se carga el siguiente (orden medido en FF89D9), para que ninguno empiece en original.
			if(mode==6 || mode==4) { static const int turn[12]={0,1,2,3,4,5,6,7,10,11,9,8}; int next=mode==4?0:-1; if(mode==6) for(int k=0;k+1<12;++k) if(turn[k]==c) next=turn[k+1]; if(next>=0) chars|=1u<<next; }
			// v25s: mientras se apaga la ultima pelea se conserva su arte (lo pedido antes) y a la vez se va cargando el del final.
			// v27: igual en el prologo: la pelea que se ve es la ULTIMA (en una partida, siempre M. Bison en su escenario), no la de prologue_of,
			// que se midio forzando el final desde la primera pelea; al soltarla ahi, escenario y derrotado salian en original unos 10 cuadros.
			unsigned def=chars; if(fight_won_fade(rd) || (prologue && m->want_chars)) { stage2=m->want_stage!=16?m->want_stage:m->want_stage2; alt=m->want_alt; def|=m->want_def; chars|=m->want_chars; }
			for(auto &d:m->deferred) if(!d.loaded && ((d.chars&chars) || (stage>=0 && d.stage==stage) || (stage2>=0 && d.stage==stage2))) { d.loaded=true;load_pack(m->host,d.path.c_str()); } if (m->prune_due) { std::lock_guard<std::mutex> g(m->gate); m->prune(); }      // v25g
			if(m->mode==RESIDENCY_ALL) return;
			std::unique_lock<std::mutex> lock(m->gate);
			if(chars!=m->want_chars || stage!=m->want_stage || stage2!=m->want_stage2 || alt!=m->want_alt || def!=m->want_def) {
				m->want_chars=chars;m->want_def=def;m->want_alt=alt;m->want_stage=stage;m->want_stage2=stage2;m->scene_requests=0;m->poke();
				for(auto &t:m->all)t->failed=t->broken;m->recount();
			}
			if(m->mode==RESIDENCY_FIGHT_SYNC){if(m->dirty)m->settle(lock);}
			else if(m->dirty){lock.unlock();m->wake.notify_all();}
			return;
		}
	}

	// v23c: DISPARO TEMPRANO (early_load=1). Tabla de estados medida con volcados de RAM por cuadro (CORE-CARGA\LEER.txt):
	//  - Seleccion (FF8000=0002, FF8004=0000) y seleccion del RETADOR (FF8004=000C): cada lado HUMANO (FF864C / FF894C != 0) vale en
	//    cuanto confirma: FF8673 / FF8973 = 1 y en ESTA visita se vio su cuenta de confirmacion FF866A / FF896A (2D..01). Asi no
	//    valen las banderas rancias de una visita anterior (quedan a 1 unos cuadros al volver a la seleccion).
	//  - El escenario FF89BF se escribe el cuadro siguiente a que el ULTIMO humano termina (FF864D / FF894D 0->1, cuenta a 0):
	//    se acepta tras 3 cuadros seguidos asi (antes vale el de la pelea anterior: 46 cuadros rancios en versus).
	//  - Partida (FF8004=0004): humanos por su id; con UN solo humano el rival de la CPU es el ESCENARIO (arcade: FF89BF pasa al
	//    del siguiente rival en el modo 12/2, antes que FF894F, que vale 0 hasta la pantalla de VS -> el Ryu transitorio).
	//    Escenarios 12-14 (bonus): sin rival.
	//  - Mientras falta algo (un humano sin confirmar o el escenario) la peticion es PARCIAL: se suma a lo que ya hay en memoria
	//    (no se suelta nada: revancha, continuar y retador conservan lo que se repite). Completa = exacta, como en la v23b.
	//  - Fuera de esos estados, o sin ningun humano (continuar, demo, cita), no cambia nada.
	// Es politica de cache: solo decide que arte se lee antes; no escribe nada emulado y no cambia ningun cuadro mostrado salvo
	// que el HD llega antes. Con rollback, como mucho se carga algo antes o despues.
	if (m->early) {
		auto rd = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
		int g = (rd(0xff8000) << 8) | rd(0xff8001), r = (rd(0xff8004) << 8) | rd(0xff8005);
		bool select = g == 2 && (r == 0 || r == 0x0c), match = g == 2 && r == 4;
		bool hum[2] = { rd(0xff864c) != 0, rd(0xff894c) != 0 };
		// integracion v23c con 0024 (demo) y 0025 (R24): la demo (CPU contra CPU) pide sus dos ids y su escenario como una partida;
		// durante el fundido de fin de pelea (0x12/0-4) no cambia nada (se ve aun la pelea; los ids de RAM ya son los siguientes).
		auto rd16 = [&rd](std::uint32_t a) { return (rd(a) << 8) | rd(a + 1); };
		if (fight_end_fade(rd16)) return;
		if (g == 10 && r == 2 && (rd16(0xff8008) == 2 || (rd16(0xff8008) == 0 && rd(0xff8673) == 1 && rd(0xff8973) == 1))) { match = true; hum[0] = hum[1] = true; }
		if (!select) m->sel_armed[0] = m->sel_armed[1] = false;
		if (!select || r != 0) m->ready_frames = 0;
		if ((!select && !match) || (!hum[0] && !hum[1])) return;
		int id[2] = { rd(0xff864f), rd(0xff894f) }; bool alt_flag[2] = { rd(0xff8672) == 1, rd(0xff8972) == 1 };
		unsigned chars = 0, alt = 0; int stage = -1; bool exact = true;
		auto add = [&](int side, int c) { if (c >= 0 && c < 12) { chars |= 1u << c; if (alt_flag[side]) alt |= 1u << c; } };
		if (select) {
			bool done = true;
			for (int s = 0; s < 2; ++s) { if (!hum[s]) continue;
				int conf = rd(s ? 0xff8973 : 0xff8673), count = rd(s ? 0xff896a : 0xff866a), fin = rd(s ? 0xff894d : 0xff864d);
				if (conf == 1 && count != 0) m->sel_armed[s] = true;
				bool known = conf == 1 && m->sel_armed[s];
				if (known) add(s, id[s]); else exact = false;
				if (!(known && count == 0 && fin == 1)) done = false; }
			m->ready_frames = r == 0 && done ? m->ready_frames + 1 : 0;
			if (m->ready_frames >= 3) stage = rd(0xff89bf); else exact = false;
		} else { stage = rd(0xff89bf); for (int s = 0; s < 2; ++s) if (hum[s]) add(s, id[s]);
			if (id[0] == id[1] && id[0] < 12) alt |= 1u << id[0]; }      // v29 espejo: uno de los dos va siempre de alterno, aunque las banderas esten a 0 (trials del modo entrenamiento)
		if (hum[0] != hum[1] && stage >= 0 && stage < 12) add(hum[0] ? 1 : 0, stage);      // rival de la CPU = escenario
		if (!chars && stage < 0) return;
		for (auto &d : m->deferred) if (!d.loaded && ((d.chars & chars) || (stage >= 0 && d.stage == stage))) { d.loaded = true; load_pack(m->host, d.path.c_str()); } if (m->prune_due) { std::lock_guard<std::mutex> g(m->gate); m->prune(); }      // v25g
		if (m->mode == RESIDENCY_ALL) return;
		std::unique_lock<std::mutex> lock(m->gate);
		unsigned def = chars;      // hito 16/19: el arte normal de cada personaje se carga siempre
		if (!exact) { chars |= m->want_chars; def |= m->want_def; alt |= m->want_alt; if (stage < 0) stage = m->want_stage; }
		if (chars != m->want_chars || stage != m->want_stage || alt != m->want_alt || def != m->want_def || m->want_stage2 >= 0) {
			m->want_chars = chars; m->want_stage = stage; m->want_alt = alt; m->want_def = def; m->want_stage2 = -1; m->scene_requests = 0; m->poke();      // 0045: fuera del prologo, sin escenario extra
			for (auto &t : m->all) t->failed = t->broken;      // lo que no cupo o fallo se reintenta en cada pelea nueva
			m->recount();
		}
		if (m->mode == RESIDENCY_FIGHT_SYNC) { if (m->dirty) m->settle(lock); }
		else if (m->dirty) { lock.unlock(); m->wake.notify_all(); }
		return;
	}
	// Register only the current fight's immutable metadata; PNG decoding remains on the art workers.
	if (!m->deferred.empty()) {
		auto rd = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
		bool confirmed = rd(0xff8000) == 0 && rd(0xff8001) == 2 && rd(0xff8004) == 0 &&
			(rd(0xff8005) == 4 || (rd(0xff8005) == 0 && rd(0xff8673) == 1 && rd(0xff8973) == 1));
		{ auto rd16a = [&rd](std::uint32_t a) { return (rd(a) << 8) | rd(a + 1); };
		  confirmed = confirmed || (rd16a(0xff8000) == 10 && rd16a(0xff8004) == 2 && (rd16a(0xff8008) == 2 || (rd16a(0xff8008) == 0 && rd(0xff8673) == 1 && rd(0xff8973) == 1))); }
		if (confirmed) { int c1 = rd(0xff864f), c2 = rd(0xff894f), stage = rd(0xff89bf);
			unsigned chars = (c1 < 16 ? 1u << c1 : 0) | (c2 < 16 ? 1u << c2 : 0);
			for (auto &d : m->deferred) if (!d.loaded && ((d.chars & chars) || d.stage == stage)) {
				d.loaded = true; load_pack(m->host, d.path.c_str());
			}
		}
		if (m->prune_due) { std::lock_guard<std::mutex> g(m->gate); m->prune(); }      // v25g
	}
	if (m->mode == RESIDENCY_ALL) return;
	auto ram8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	bool match_on = ram8(0xff8000) == 0 && ram8(0xff8001) == 2 && ram8(0xff8004) == 0 && ram8(0xff8005) == 4;
	// Hito 12: en la seleccion, en cuanto los DOS jugadores han confirmado (0xFF8673 / 0xFF8973 = 1, medido) los ids ya no
	// cambian: se empieza a cargar ahi, unos 4 s antes que en el VS. El escenario (0xFF89BF) se fija ~45 cuadros despues;
	// mientras tanto vale el de la pelea anterior y, al cambiar, se pide el nuevo (lo ya cargado que se repite no se toca).
	bool select_done = ram8(0xff8000) == 0 && ram8(0xff8001) == 2 && ram8(0xff8004) == 0 && ram8(0xff8005) == 0 && ram8(0xff8673) == 1 && ram8(0xff8973) == 1;
	match_on = match_on || select_done;
	{ int g = (ram8(0xff8000) << 8) | ram8(0xff8001), r = (ram8(0xff8004) << 8) | ram8(0xff8005), md = (ram8(0xff8008) << 8) | ram8(0xff8009);
	  match_on = match_on || (g == 10 && r == 2 && (md == 2 || (md == 0 && ram8(0xff8673) == 1 && ram8(0xff8973) == 1))); }      // v23c: demo
	// v23c (R24): durante el fundido de fin de pelea se conserva el arte de la pelea que se ve (los ids de RAM ya son los siguientes)
	{ auto r16 = [&ram8](std::uint32_t a) { return (ram8(a) << 8) | ram8(a + 1); }; if (fight_end_fade(r16)) match_on = false; }
	std::unique_lock<std::mutex> lock(m->gate);
	if (match_on) {
		int c1 = ram8(0xff864f), c2 = ram8(0xff894f), stage = ram8(0xff89bf);
		// hito 15: color alternativo de cada jugador (Start al elegir, o P2 en el espejo)
		unsigned alt = (c1 < 16 && ram8(0xff8672) == 1 ? 1u << c1 : 0) | (c2 < 16 && ram8(0xff8972) == 1 ? 1u << c2 : 0);
		if (c1 == c2 && c1 < 12) alt |= 1u << c1;      // v29 espejo: igual que arriba, en la carga temprana
		unsigned chars = (c1 < 16 ? 1u << c1 : 0) | (c2 < 16 ? 1u << c2 : 0);
		// v25d: color EN USO = alternativo solo si la bandera es de un jugador humano (la de la CPU queda a 1 sin llevarlo)
		unsigned use = (c1 < 16 && ram8(0xff8672) == 1 && ram8(0xff864c) == 1 ? 1u << c1 : 0) | (c2 < 16 && ram8(0xff8972) == 1 && ram8(0xff894c) == 1 ? 1u << c2 : 0);
		if (use != m->use_alt) { m->use_alt = use; m->recount(); m->poke(); }
		// hito 16: color normal de cada jugador (en el espejo P1 normal y P2 alternativo: los dos juegos)
		// hito 19: la bandera de la CPU queda a 1 sin llevar el alternativo -> el arte normal se carga siempre
		unsigned def = chars;
		if (chars != m->want_chars || stage != m->want_stage || alt != m->want_alt || def != m->want_def || m->want_stage2 >= 0) {
			m->want_chars = chars; m->want_stage = stage; m->want_alt = alt; m->want_def = def; m->want_stage2 = -1; m->scene_requests = 0; m->poke();      // 0045
			for (auto &t : m->all) t->failed = t->broken;      // lo que no cupo o fallo se reintenta en cada pelea nueva
			m->recount();
		}
	}
	if (m->mode == RESIDENCY_FIGHT_SYNC) { if (m->dirty) m->settle(lock); }
	else if (m->dirty) { lock.unlock(); m->wake.notify_all(); }
}
// v23c: paks.idx (lo escribe herramientas\build_paks.py): "SF2HDPAKIDX 1" / "catalog <bytes> <crc32 hex>" / "pak <archivo> <base|->"
// / "tex <n de pak> <clave>". Rutas de los paks relativas a la carpeta del indice. Solo se leen metadatos (unos 400 KB).
bool compositor::use_paks(const host_api &host, const char *index_path) {
	auto say = [&host](const std::string &text) { if (host.log) host.log(host.user, text.c_str()); };
	std::string text;
	if (!host.read_file || !host.read_file(host.user, index_path, text) || text.empty() || text.size() > 16u * 1024 * 1024) {
		say(std::string("sf2hd: paks: no hay indice ") + index_path + "; se usan los PNG sueltos"); return false; }
	std::string dir(index_path); auto slash = dir.find_last_of("/\\"); dir = slash == std::string::npos ? "" : dir.substr(0, slash + 1);
	std::vector<impl::pak_file> paks; std::vector<std::string> bases; std::map<std::string, int> of;
	std::uint64_t cat_size = 0; std::uint32_t cat_crc = 0; bool head = false, cat = false, ok = true;
	for (std::size_t pos = 0; ok && pos < text.size(); ) {
		std::size_t end = text.find('\n', pos); if (end == std::string::npos) end = text.size();
		std::string line = text.substr(pos, end - pos); pos = end + 1;
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		std::size_t s1 = line.find(' '); std::string tag = line.substr(0, s1), rest = s1 == std::string::npos ? "" : line.substr(s1 + 1);
		std::size_t s2 = rest.find(' '); std::string a = rest.substr(0, s2), z = s2 == std::string::npos ? "" : rest.substr(s2 + 1);
		auto plain = [](const std::string &f) { return !f.empty() && f.find('/') == std::string::npos && f.find('\\') == std::string::npos && f.find(':') == std::string::npos && f != "." && f != ".."; };
		if (!head) { ok = tag == "SF2HDPAKIDX" && rest == "1"; head = true; }
		else if (tag == "catalog") { char *e1 = nullptr, *e2 = nullptr; cat_size = std::strtoull(a.c_str(), &e1, 10); cat_crc = std::uint32_t(std::strtoul(z.c_str(), &e2, 16));
			ok = !a.empty() && !z.empty() && e1 && !*e1 && e2 && !*e2; cat = ok; }
		else if (tag == "pak") { ok = plain(a) && (z == "-" || plain(z)) && paks.size() < 256; if (ok) { impl::pak_file p; p.path = dir + a; paks.push_back(p); bases.push_back(z == "-" ? "" : dir + z); } }
		else if (tag == "tex") { char *e = nullptr; unsigned long n = std::strtoul(a.c_str(), &e, 10); std::string key = z;
			ok = !a.empty() && e && !*e && n < paks.size() && safe_path(key) && key == z && of.size() < 100000; if (ok) of[key] = int(n); }
		else ok = false;
	}
	for (std::size_t i = 0; ok && i < paks.size(); ++i) if (!bases[i].empty()) {
		for (std::size_t j = 0; j < paks.size(); ++j) if (paks[j].path == bases[i]) paks[i].base = int(j);
		if (paks[i].base < 0) ok = false; }
	if (!ok || !cat || paks.empty() || of.empty()) { say(std::string("sf2hd: AVISO paks: indice invalido ") + index_path + "; se usan los PNG sueltos"); return false; }
	std::lock_guard<std::mutex> lock(m->gate);
	if (!m->all.empty()) return false;      // solo antes de cargar paquetes
	m->paks.swap(paks); m->pak_of.swap(of); m->pak_catalog_size = cat_size; m->pak_catalog_crc = cat_crc; m->paks_listed = true; m->paks_on = false;
	return true;
}
// v25v: guias de color alternativo (alt_por_programa). list_path: un .sf2hdpak por linea, relativo a su carpeta. Cada entrada se llama como el
// PNG del alterno, su base es el PNG normal y sus pixeles son la guia; la entrada "tabla" son las 4 tablas. Llamar tras use_paks y antes de
// cargar paquetes. Devuelve cuantos alternos saldran por programa.
int compositor::use_guides(const host_api &host, const char *list_path) {
	std::string text; int n = 0; if (!host.read_file || !host.read_range || !host.read_file(host.user, list_path, text)) return 0;
	std::string dir(list_path); auto slash = dir.find_last_of("/\\"); dir = slash == std::string::npos ? "" : dir.substr(0, slash + 1);
	std::lock_guard<std::mutex> lock(m->gate); if (!m->all.empty() || !m->paks_listed) return 0;
	for (std::size_t pos = 0; pos < text.size(); ) { std::size_t end = text.find('\n', pos); if (end == std::string::npos) end = text.size(); std::string f = text.substr(pos, end - pos); pos = end + 1;
		while (!f.empty() && (f.back() == '\r' || f.back() == ' ')) f.pop_back();
		if (f.empty() || f.find_first_of("/\\:") != std::string::npos) continue;
		std::string path = dir + f; std::vector<unsigned char> b; std::uint64_t total = 0; if (!host.read_range(host.user, path.c_str(), 0, 64, b)) continue;
		std::size_t s = sf2pak::archive::head_size(b, total); sf2pak::archive a; if (!s || !host.read_range(host.user, path.c_str(), 0, s, b) || !a.adopt_index(std::move(b), total) || a.find("tabla") < 0) continue;
		impl::pak_file p; p.path = path; m->paks.push_back(p); int id = int(m->paks.size()) - 1;
		for (std::size_t i = 0; i < a.count(); ++i) { auto const &e = a.at(i); if (e.name == "tabla" || e.base.empty()) continue; impl::guide_ref g; g.pak = id; g.w = int(e.w); g.h = int(e.h); g.base = e.base; m->guide_of[e.name] = g; ++n; } }
	return n;
}
void compositor::set_early_load(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->early = on; }
void compositor::set_lazy_screens(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->screens_on = on; }      // v25v FASE 1
void compositor::set_prune(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->prune_on = on; }      // v25g
void compositor::set_edge_optional(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->edge_optional = on; }      // v23d fase 4
void compositor::set_stage_screens(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->stage_screens = on; }      // v23d
void compositor::set_light(std::shared_ptr<const light_config> config) { std::lock_guard<std::mutex> lock(m->gate); if (!m->light) m->light = config; if (config) m->lights.push_back(std::move(config)); }      // v24 LUZ / v24f: se acumulan      // v24 LUZ
void compositor::set_presentation(bool hd_actors, bool hd_stage) { m->hd_actors = hd_actors; m->hd_stage = hd_stage; }      // v24c
void compositor::set_mirror_fix(bool on) { std::lock_guard<std::mutex> lock(m->gate); m->mirror_fix = on; }      // v23d
void compositor::set_scene_majority(int percent, int single_percent) { std::lock_guard<std::mutex> lock(m->gate); m->majority_pct = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
	m->majority_single_pct = single_percent < 1 ? 1 : (single_percent > 100 ? 100 : single_percent); }      // v23d
void compositor::pak_stats(int &opened, int &from_pak, int &from_png) const { std::lock_guard<std::mutex> lock(m->gate); opened = m->paks_opened; from_pak = m->from_pak; from_png = m->from_png; }
int compositor::pose_count() const { return int(m->poses.size()); }
int compositor::usable_pose_count() const { int n = 0; for (auto const &p : m->poses) n += !p.error; return n; }
int compositor::texture_count() const { return m->textures; }
int compositor::owner_map_count() const { return m->owners; }
int compositor::scene_region_count() const { return int(m->regions.size()); }
int compositor::scene_prop_count() const { return int(m->props.size()); }
void compositor::debug_force_owner_maps(bool on) { m->force_owner = on; }
std::uint64_t compositor::texture_bytes() const { return m->bytes; }
const char *compositor::pose_key(int index) const { return index >= 0 && index < int(m->poses.size()) ? m->poses[index].key.c_str() : ""; }

// Registra una textura (una por archivo, compartida entre paquetes) y a quien sirve. Con carga completa se
// decodifica aqui mismo; con carga por pelea solo se lee su tamano y queda pendiente. Se llama con gate tomado.
std::shared_ptr<texture> compositor::impl::load_texture(const host_api &host, const std::string &path, unsigned chars, int scene) {
	auto found = files.find(path);
	if (found != files.end()) { found->second->chars |= chars; if (scene >= 0 && found->second->scene < 0) found->second->scene = scene; return found->second; }
	auto art = std::make_shared<texture>();
	art->path = path; art->chars = chars; art->scene = scene; art->pack = current_pack; art->alt = loading_alt;
	if (paks_on) { auto p = pak_of.find(path); if (p != pak_of.end()) art->pak = p->second; }      // v23c
	if (paks_on && art->alt && mode != RESIDENCY_ALL) { auto g = guide_of.find(path); if (g != guide_of.end()) { art->tint = true; art->alt_pak = art->pak; art->pak = g->second.pak; art->guide_w = g->second.w; art->guide_h = g->second.h; art->tint_name = g->second.base; } }      // v25v
	if (mode == RESIDENCY_ALL) {
		if (bytes < texture_budget && decode_texture(host, path, *art) && bytes + art->size_bytes() <= texture_budget) { art->ready = true; store_in(*art); bytes += art->size_bytes(); ++textures; peak = std::max(peak, bytes); }
		else { art->argb.clear(); art->argb.shrink_to_fit(); art->row_kind.clear(); art->runs.clear(); art->row_runs.clear(); art->width = art->height = 0; art->failed = art->broken = true; }
	} else { auto size = catalog_sizes.find(path);
		if (size != catalog_sizes.end()) { art->width = size->second.first; art->height = size->second.second; }
		else if (!host.image_size || !host.image_size(host.user, path.c_str(), art->width, art->height)) art->width = art->height = 0;
		if (art->width <= 0 || art->height <= 0) { art->width = art->height = 0; art->failed = art->broken = true; }
	}
	art->full_w = art->width; art->full_h = art->height;
	listed += art->size_bytes();
	files[path] = art; all.push_back(art); if (store && all.size() < 65536) art->store_no = std::uint16_t(all.size());      // v25y FASE 3
	return art;
}

// Binary catalog is generated and verified at packaging time; never rewritten by the emulator.
bool compositor::load_catalog(const host_api &host, const char *path, const std::string &pack_list) {
	std::string b; if (!host.read_file || !host.read_file(host.user, path, b) || b.size() > 128u * 1024 * 1024 || b.size() < 8 || b.compare(0, 8, std::string("SF2HD20\0", 8))) return false;
	// v23c: los paks solo valen si se construyeron con ESTE catalogo (tamano y CRC32 en paks.idx); si no, PNG sueltos.
	if (m->paks_listed && !m->paks_on) {
		std::lock_guard<std::mutex> lock(m->gate);
		std::uint32_t crc = sf2pak::crc32(reinterpret_cast<const unsigned char *>(b.data()), b.size());
		m->paks_on = b.size() == m->pak_catalog_size && crc == m->pak_catalog_crc;
		if (host.log) host.log(host.user, m->paks_on ? ("sf2hd: paks: " + std::to_string(m->paks.size()) + " archivos, " + std::to_string(m->pak_of.size()) + " texturas; catalogo coincidente (CRC " + std::to_string(crc) + ")").c_str()
			: "sf2hd: AVISO paks: el indice no corresponde a este catalogo (tamano o CRC distintos); se usan los PNG sueltos");
		if (!m->paks_on) { m->paks.clear(); m->pak_of.clear(); }
	}
	std::size_t at = 8; bool ok = true;
	auto u32 = [&]() { if (at + 4 > b.size()) { ok = false; return 0u; } unsigned v = 0; for (int i = 0; i < 4; ++i) v |= unsigned((unsigned char)b[at++]) << (8*i); return v; };
	auto str = [&]() { unsigned n = u32(); if (!ok || n > b.size() - at) { ok = false; return std::string(); } auto v = b.substr(at, n); at += n; return v; };
	if (str() != pack_list) return false;
	std::map<std::string, std::pair<int, int>> sizes;
	unsigned ni = u32(); if (ni > 100000) return false;
	for (unsigned i = 0; ok && i < ni; ++i) { auto p = str(); int w = int(u32()), h = int(u32()); if (!safe_path(p) || w <= 0 || h <= 0 || w > 8192 || h > 4096) return false; sizes[p] = {w,h}; }
	std::vector<impl::deferred_pack> defs; std::map<std::string, std::string> docs;
	unsigned np = u32(); if (np > 4096) return false;
	std::string listed;
	for (unsigned i = 0; ok && i < np; ++i) { impl::deferred_pack d; d.path = str(); d.chars = u32(); d.stage = int(u32()) - 1; d.always = u32() != 0;
		if (!safe_path(d.path) || d.stage < -1 || d.stage > 255) return false;
		docs[d.path] = str(); defs.push_back(d); if (!listed.empty()) listed += ";"; listed += d.path; }
	if (!ok || at != b.size() || listed != pack_list) return false;
	m->catalog_sizes.swap(sizes); m->catalog_docs.swap(docs); m->deferred.swap(defs);
	{ int total = 0, done = 0;      // v25e: avance real para la pantalla de carga (paquetes que se registran ahora)
	  for (auto const &d : m->deferred) if (m->mode == RESIDENCY_ALL || d.always || (!d.chars && d.stage < 0)) ++total;
	  if (host.progress) host.progress(host.user, 0, total);
	  for (auto &d : m->deferred) if (m->mode == RESIDENCY_ALL || d.always || (!d.chars && d.stage < 0)) { d.loaded = true; load_pack(host, d.path.c_str()); if (host.progress) host.progress(host.user, ++done, total); } }
	{ std::lock_guard<std::mutex> lock(m->gate); m->prune(); }      // v25g
	if (host.log) host.log(host.user, ("sf2hd: catalogo v20 listo; " + std::to_string(np) + " paquetes, " + std::to_string(ni) + " cabeceras PNG precalculadas; lectura perezosa por pelea").c_str());
	return true;
}

bool compositor::load_combat_pack(const host_api &host, const char *manifest_path) { return load_pack(host, manifest_path); }

bool compositor::load_pack(const host_api &host, const char *manifest_path) {
	auto say = [&host](const std::string &text) { if (host.log) host.log(host.user, text.c_str()); };
	std::string bytes;
	auto cached = m->catalog_docs.find(manifest_path);
	// v25g: cada indice se usa una sola vez: se mueve en vez de copiarse y deja de ocupar memoria (si se pidiera otra vez, se lee del disco)
	bool from_catalog = cached != m->catalog_docs.end(); if (from_catalog) { bytes.swap(cached->second); m->catalog_docs.erase(cached); }
	bool read = from_catalog ? true : (host.read_file && host.read_file(host.user, manifest_path, bytes));
	if (!host.load_rgba || !read || bytes.empty() || bytes.size() > 32u * 1024 * 1024) { say(std::string("sf2hd: no se pudo leer ") + manifest_path); return false; }
	json::value doc; int scale = 0;
	if (!json::parser::run(bytes, doc) || !is_text(doc, "game", "sf2ce") || !get_int(doc, "scale", scale) || scale != SCALE) { say(std::string("sf2hd: manifiesto invalido ") + manifest_path); return false; }
	std::string directory(manifest_path);
	auto slash = directory.find_last_of("/\\");
	directory = slash == std::string::npos ? "" : directory.substr(0, slash + 1);
	std::unique_lock<std::mutex> lock(m->gate);
	m->pack_names.push_back(manifest_path); m->current_pack = int(m->pack_names.size()) - 1;
	// Memoria de ESTE paquete (texturas que lista por primera vez): decodificada si se cargara entero
	auto pack_mb = [this]() { std::uint64_t b = 0; int n = 0; for (auto const &t : m->all) if (t->pack == m->current_pack) { b += t->size_bytes(); ++n; }
		char num[64]; std::snprintf(num, sizeof(num), "; %d texturas propias, %u.%u MB decodificados", n, unsigned(b >> 20), unsigned(((b & 0xfffff) * 10) >> 20)); return std::string(num); };
	if (is_text(doc, "format", "sf2hd-scene-pack-v2")) { bool loaded = m->load_scene(host, doc, directory); m->recount(); m->prune_due = true;      // v25g
		if (m->dirty && m->mode == RESIDENCY_FIGHT) { ++m->gen; m->wake.notify_all(); }
		std::string line = std::string("sf2hd: ") + manifest_path + ": " + std::to_string(m->regions.size()) + " regiones de escena en total" + pack_mb();
		lock.unlock(); say(line); return loaded; }
	if (is_text(doc, "format", "sf2hd-prop-pack-v1")) { m->loading_alt = is_text(doc, "color_variant", "alt"); bool loaded = m->load_props(host, doc, directory); m->loading_alt = false; m->recount(); m->prune_due = true;      // v25g
		if (m->dirty && m->mode == RESIDENCY_FIGHT) { ++m->gen; m->wake.notify_all(); }
		std::string line = std::string("sf2hd: ") + manifest_path + ": " + std::to_string(m->props.size()) + " OBJ de escena en total" + pack_mb();
		lock.unlock(); say(line); return loaded; }
	std::size_t before = m->poses.size(), cycles_before = m->cycles.size();
	m->loading_alt = is_text(doc, "color_variant", "alt");      // hito 15
	bool ok = is_text(doc, "format", "sf2hd-actor-pack-v2") ? m->load_v2(host, doc, directory) : m->load_v1(host, doc, directory);
	m->loading_alt = false;
	m->recount();
	int usable = 0; for (std::size_t i = before; i < m->poses.size(); ++i) usable += !m->poses[i].error;
	std::string line = std::string("sf2hd: ") + manifest_path + ": " + std::to_string(m->poses.size() - before) + " firmas, " + std::to_string(usable) + " utilizables, " + std::to_string(m->cycles.size() - cycles_before) + " ciclos" + pack_mb()
		+ "; en memoria ahora " + std::to_string(m->textures) + " texturas, " + std::to_string(m->bytes / 1024) + " KiB";
	bool any = m->poses.size() > before;
	m->prune_due = true;      // v25g
	lock.unlock(); say(line);
	return ok && any;
}

// v25g: DIBUJOS SUSTITUIDOS (politica de cache, no cambia ningun cuadro). En match() / match_credits() / match_narrative(), cuando dos
// poses casan EXACTAMENTE las mismas entradas OBJ manda la cargada despues ("misma firma en dos paquetes: manda el cargado despues").
// Una pose A queda vencida para siempre si hay una pose B POSTERIOR con la misma firma exacta (personaje, caja, paletas con su fila y
// sus 16 colores, comandos con dx/dy/codigo/mapeado/atributo/grupo, mismo color normal/alternativo) que vale para el actor de A (B sin
// lado o del mismo lado) y cuyo arte es valido: cada vez que A casa, B casa con las mismas entradas y la sustituye (las reglas de
// subconjunto, espejo y exclusion dependen solo de las entradas casadas, iguales para las dos). Una textura se necesita si la usa
// alguna pose NO vencida (su arte, sus intermedios de guardia, los cuadros de su ciclo y de sus ciclos alternativos), una region o un
// OBJ de escena; las demas (perdedoras de una sustitucion o que nada referencia) no se decodifican. Espejos y alias comparten la
// textura: sigue viva mientras la use una sola firma vigente. Se rehace tras cada tanda de paquetes nuevos. Se llama con gate tomado.
namespace {
std::uint64_t pose_signature_hash(const pose &p) {
	std::uint64_t h = 1469598103934665603ull; auto mix = [&h](std::uint64_t v) { h ^= v; h *= 1099511628211ull; };
	mix(unsigned(p.character)); mix(unsigned(p.width)); mix(unsigned(p.height)); mix(p.art && p.art->alt ? 1u : 0u); mix(p.palettes.size()); mix(p.commands.size());
	for (auto const &g : p.palettes) { mix(unsigned(g.row + 1)); for (int i = 0; i < 16; ++i) mix(g.pens[i]); }
	for (auto const &c : p.commands) { mix(unsigned(c.dx)); mix(unsigned(c.dy)); mix(c.code); mix(c.mapped); mix(c.attr); mix(c.group); }
	return h;
}
bool same_signature(const pose &a, const pose &b) {
	if (a.character != b.character || a.width != b.width || a.height != b.height || a.commands.size() != b.commands.size() || a.palettes.size() != b.palettes.size()) return false;
	if (!a.art || !b.art || a.art->alt != b.art->alt) return false;
	for (std::size_t i = 0; i < a.commands.size(); ++i) { auto const &x = a.commands[i], &y = b.commands[i];
		if (x.dx != y.dx || x.dy != y.dy || x.code != y.code || x.mapped != y.mapped || x.attr != y.attr || x.group != y.group) return false; }
	for (std::size_t g = 0; g < a.palettes.size(); ++g) if (a.palettes[g].row != b.palettes[g].row || !std::equal(a.palettes[g].pens, a.palettes[g].pens + 16, b.palettes[g].pens)) return false;
	return true;
}
}
void compositor::impl::prune() {
	prune_due = false; if (!prune_on) return;
	pose_dead.resize(poses.size(), 0);
	for (std::size_t j = pruned_upto; j < poses.size(); ++j) {      // poses nuevas: cada una puede vencer a las anteriores con su firma
		auto const &b = poses[j]; if (b.commands.empty()) continue;
		auto &grp = sig_groups[pose_signature_hash(b)];
		bool valid = !b.error && b.art && !b.art->broken;
		if (valid) for (int i : grp) { auto const &a = poses[std::size_t(i)];
			if (!pose_dead[std::size_t(i)] && (b.actor < 0 || b.actor == a.actor) && same_signature(a, b)) { pose_dead[std::size_t(i)] = 1; ++dead_poses; } }
		grp.push_back(int(j));
	}
	pruned_upto = poses.size();
	std::unordered_set<const texture *> live; live.reserve(all.size() * 2);
	for (std::size_t i = 0; i < poses.size(); ++i) { if (pose_dead[i]) continue; auto const &p = poses[i];
		if (p.art) live.insert(p.art.get());
		for (auto const &g : p.guard_next) live.insert(g.second.get());
		if (p.cycle >= 0 && std::size_t(p.cycle) < cycles.size()) for (auto const &f : cycles[std::size_t(p.cycle)].frames) live.insert(f.get());
		for (auto const &e : p.cycle_alts) if (e[0] >= 0 && std::size_t(e[0]) < cycles.size()) for (auto const &f : cycles[std::size_t(e[0])].frames) live.insert(f.get()); }
	for (auto const &r : regions) if (r.art) live.insert(r.art.get());
	for (auto const &p : props) if (p.art) live.insert(p.art.get());
	if (!guide_of.empty()) for (auto const &t : all) if (t->tint && live.count(t.get())) { auto b = files.find(t->tint_name); if (b != files.end()) live.insert(b->second.get()); }      // v25v: su normal tambien hace falta
	bool changed = false; superseded_count = 0; superseded_bytes = 0;
	for (auto &t : all) { bool s = !live.count(t.get());
		if (s) { ++superseded_count; superseded_bytes += t->size_bytes(); }
		if (s != t->superseded) { if (!s) ++revived; t->superseded = s; changed = true; } }
	if (changed) { recount(); poke(); wake.notify_all(); }
}
void compositor::superseded_keys(unsigned chars, std::set<std::string> &out) const {
	std::lock_guard<std::mutex> lock(m->gate);
	for (auto const &t : m->all) if (t->superseded && (t->chars & chars)) out.insert(light_key(t->path));
}
void compositor::memory(memory_report &r) const {
	r = memory_report();
	std::lock_guard<std::mutex> lock(m->gate);
	for (auto const &t : m->all) {
		if (t->superseded) { ++r.superseded; r.superseded_listed += t->size_bytes(); }
		if (!t->ready) continue;
		std::uint64_t b = std::uint64_t(t->argb.capacity() + t->guide.capacity()) * 4, o = t->row_kind.capacity() + t->runs.capacity() * sizeof(texture_run) + t->row_runs.capacity() * 4;
		r.overhead += o; ++r.textures;
		if (t->always) r.screens += b;
		else if (t->scene >= 0) r.scene += b;
		else if (t->chars) { int c = 0; while (c < 15 && !((t->chars >> c) & 1)) ++c; r.fighter[c][t->alt ? 1 : 0] += b; }
		else r.other += b;
	}
	for (auto const &kv : m->ovr_cache) if (kv.second) r.ovr += std::uint64_t(kv.second->argb.capacity()) * 4 + kv.second->row_kind.capacity() + kv.second->runs.capacity() * sizeof(texture_run) + kv.second->row_runs.capacity() * 4;
	for (auto const &kv : m->lv_cache) if (kv.second.tex) r.lv += std::uint64_t(kv.second.tex->argb.capacity()) * 4 + kv.second.tex->row_kind.capacity() + kv.second.tex->runs.capacity() * sizeof(texture_run) + kv.second.tex->row_runs.capacity() * 4;
	for (auto const &kv : m->tint_cache) if (kv.second.tex) r.tint += std::uint64_t(kv.second.tex->argb.capacity()) * 4;      // v25v
	for (auto const &p : m->paks) if (p.lut) r.tint += p.lut->capacity() * 4;
	r.tint_n = m->tint_n; r.tint_ms = m->tint_ms; r.tint_max = m->tint_max;
	for (auto const &kv : m->catalog_docs) r.catalog += kv.first.capacity() + kv.second.capacity() + 48;
	r.catalog += m->catalog_sizes.size() * 64;
	if (m->open_pak >= 0 && m->open_pak < int(m->paks.size()) && m->paks[std::size_t(m->open_pak)].arc) { auto const &a = *m->paks[std::size_t(m->open_pak)].arc;
		for (std::size_t i = 0; i < a.count(); ++i) r.pak_open += a.at(i).stored; }
	r.poses = int(m->poses.size()); r.dead_poses = m->dead_poses; r.delta_fallback = m->delta_fallback;
}

// Formato v1: packs/combat-demo-available-v1/combat-manifest.json (una fila de paleta por pose).
bool compositor::impl::load_v1(const host_api &host, const json::value &doc, const std::string &directory) {
	auto list = doc.get("poses");
	if (!list || list->type != json::value::array_k || list->items.size() > 4096) return false;
	for (auto const &entry : list->items) {
		pose p; std::string file; int x0 = 0, y0 = 0, row = 0, tx = 0, ty = 0, sw = 0, sh = 0; palette_ref pal;
		auto key = entry.get("pose_key"), name = entry.get("file"), ref = entry.get("reference");
		bool valid = key && key->type == json::value::string_k && !key->text.empty() && key->text.size() <= 128 && name && name->type == json::value::string_k
			&& get_int(entry, "character_id", p.character) && p.character >= 0 && p.character < 16 && get_int(entry, "palette_row", row) && row >= 0 && row < 32
			&& get_pair(entry, "native_size", p.width, p.height) && p.width > 0 && p.height > 0 && p.width <= 512 && p.height <= 512
			&& get_pens(entry.get("palette_pens"), pal.pens) && ref && ref->type == json::value::object_k && (is_text(entry, "side", "p1") || is_text(entry, "side", "p2"));
		if (!valid) continue;
		p.key = key->text; file = name->text; p.actor = is_text(entry, "side", "p2") ? 1 : 0; pal.row = row; p.palettes.push_back(pal);
		valid = safe_path(file) && !keys.count(p.key);
		auto box = ref->get("tile_bbox_screen"), objects = ref->get("objects");
		valid = valid && box && box->type == json::value::array_k && box->items.size() == 4 && objects && objects->type == json::value::array_k && !objects->items.empty() && objects->items.size() <= 250;
		if (valid) { for (auto const &v : box->items) valid = valid && v.is_int();
			if (valid) { x0 = int(box->items[0].as_int()); y0 = int(box->items[1].as_int()); valid = int(box->items[2].as_int()) - x0 == p.width && int(box->items[3].as_int()) - y0 == p.height; } }
		int previous = -1;
		if (valid) for (auto const &obj : objects->items) {
			int code = 0, mapped = 0, attr = 0, rawx = 0, rawy = 0, index = 0;
			valid = get_int(obj, "code", code) && get_int(obj, "mapped_code", mapped) && get_int(obj, "attr", attr) && get_int(obj, "raw_x", rawx) && get_int(obj, "raw_y", rawy) && get_int(obj, "index", index)
				&& code >= 0 && code <= 65535 && attr >= 0 && attr <= 65535 && mapped >= 0 && index > previous && (attr & 31) == row;
			if (!valid) break;
			previous = index;
			int nx = ((attr >> 8) & 15) + 1, ny = ((attr >> 12) & 15) + 1;
			command c; c.dx = mod512((rawx & 511) - 64 - x0); c.dy = mod512((rawy & 511) - 16 - y0); c.code = unsigned(code); c.mapped = unsigned(mapped); c.attr = unsigned(attr);
			valid = c.dx + nx * 16 <= p.width && c.dy + ny * 16 <= p.height;
			p.commands.push_back(c);
		}
		sw = p.width; sh = p.height;
		if (valid) if (auto tr = entry.get("artwork_transform")) {
			int tw = 0, th = 0; auto fl = tr->get("flip_horizontal");
			valid = get_pair(*tr, "source_canvas_native", sw, sh) && get_pair(*tr, "target_canvas_native", tw, th) && tw == p.width && th == p.height
				&& get_pair(*tr, "translation_native", tx, ty) && fl && fl->type == json::value::bool_k && sw > 0 && sh > 0 && sw <= 512 && sh <= 512;
			if (valid) p.flip = fl->boolean;
		}
		if (!valid) continue;
		keys[p.key] = true;
		p.ox = tx * SCALE; p.oy = ty * SCALE;
		p.art = load_texture(host, directory + file, 1u << p.character);
		p.error = p.art->width == sw * SCALE && p.art->height == sh * SCALE ? REASON_OK : REASON_ART_ERROR;
		p.ex0 = p.ox; p.ey0 = p.oy; p.ex1 = p.ox + p.art->full_w; p.ey1 = p.oy + p.art->full_h;
		poses.push_back(std::move(p));
	}
	return true;
}

// Formato v2 "sf2hd-actor-pack-v2": ver docs/FBNEO-PACK-V2.txt
bool compositor::impl::load_v2(const host_api &host, const json::value &doc, const std::string &directory) {
	auto list = doc.get("poses"), texs = doc.get("textures");
	if (!list || list->type != json::value::array_k || list->items.size() > 16384 || !texs || texs->type != json::value::array_k) return false;
	std::map<std::string, std::string> texture_files;
	struct crop_info { int cx = 0, cy = 0, w = 0, h = 0; };
	std::map<std::string, crop_info> crops;
	for (auto const &t : texs->items) { auto id = t.get("id"), file = t.get("file");
		if (!id || id->type != json::value::string_k || !file || file->type != json::value::string_k) continue;
		std::string path; if (!resolve_texture_path(directory, file->text, path)) continue;      // v24 0036: ruta completa, admite ../otro-paquete/
		texture_files[id->text] = path;
		// "crop": [x, y] + "canvas": [W, H]: el PNG es la caja de alfa de un lienzo W x H, con su esquina en (x, y)
		crop_info c; if (t.get("crop") && get_pair(t, "crop", c.cx, c.cy) && get_pair(t, "canvas", c.w, c.h) && c.cx >= 0 && c.cy >= 0 && c.w > 0 && c.h > 0 && c.w <= 4096 && c.h <= 4096) crops[id->text] = c; }
	// Textura por id, ya con su recorte. Un recorte que no cabe en su lienzo invalida la textura.
	auto get_texture = [&](const std::string &id, unsigned chars) {
		auto art = load_texture(host, texture_files[id], chars);      // v24 0036: texture_files ya lleva la carpeta
		auto c = crops.find(id);
		if (c != crops.end() && art->width > 0) {
			if (c->second.cx + art->width > c->second.w || c->second.cy + art->height > c->second.h) art->failed = art->broken = true;
			else { art->cx = c->second.cx; art->cy = c->second.cy; art->full_w = c->second.w; art->full_h = c->second.h; }
		}
		return art; };
	// "cycles": ciclos por fase de este paquete (docs/FBNEO-PACK-V2.txt seccion 8)
	std::map<std::string, int> cycle_of;
	if (auto cl = doc.get("cycles")) if (cl->type == json::value::array_k && cl->items.size() <= 64) for (auto const &entry : cl->items) {
		cycle_def c; int first = 0;
		auto id = entry.get("id"), durs = entry.get("durations"), draws = entry.get("drawings"), frames = entry.get("frames"), table = entry.get("tick_to_frame");
		bool valid = id && id->type == json::value::string_k && !id->text.empty() && !cycle_of.count(id->text)
			&& get_int(entry, "character_id", c.script.character) && c.script.character >= 0 && c.script.character < 16
			&& get_int(entry, "first_record", first) && first > 0 && first < 0x400000 && get_pair(entry, "canvas", c.cw, c.ch) && c.cw > 0 && c.ch > 0
			&& durs && durs->type == json::value::array_k && !durs->items.empty() && durs->items.size() <= 16
			&& draws && draws->type == json::value::array_k && draws->items.size() == durs->items.size()
			&& frames && frames->type == json::value::array_k && frames->items.size() <= 255
			&& table && table->type == json::value::array_k;
		if (!valid) continue;
		c.id = id->text; c.script.first = std::uint32_t(first); c.script.n = int(durs->items.size());
		for (int i = 0; i < c.script.n && valid; ++i) { auto const &d = durs->items[i]; auto const &g = draws->items[i];
			valid = d.is_int() && d.as_int() >= 1 && d.as_int() <= 64 && g.is_int() && g.as_int() >= 0 && g.as_int() < 16;
			if (valid) { c.script.dur[i] = std::uint8_t(d.as_int()); c.script.drawing[i] = std::uint8_t(g.as_int()); c.script.total += int(d.as_int()); } }
		// Sin cuadros (y sin tabla): ciclo "solo fase", para validar un guion antes de tener su arte.
		valid = valid && (c.frames.empty() && frames->items.empty() ? table->items.empty() : table->items.size() == std::size_t(c.script.total));
		if (valid) for (auto const &f : frames->items) { valid = valid && f.type == json::value::string_k && texture_files.count(f.text);
			if (!valid) break;
			auto art = get_texture(f.text, 1u << c.script.character);
			valid = art->width > 0 && !art->failed && art->full_w == c.cw && art->full_h == c.ch; c.frames.push_back(art); }
		if (valid) for (auto const &t : table->items) { valid = valid && t.is_int() && t.as_int() >= 0 && t.as_int() < std::int64_t(c.frames.size()); if (valid) c.table.push_back(std::uint8_t(t.as_int())); }
		if (!valid) continue;
		cycle_of[c.id] = int(cycles.size()); cycles.push_back(std::move(c));
	}
	for (auto const &entry : list->items) {
		pose p; int ox = 0, oy = 0;
		auto key = entry.get("key"), tex = entry.get("texture"), fl = entry.get("flip_horizontal"), pals = entry.get("palettes"), cmds = entry.get("commands");
		bool valid = key && key->type == json::value::string_k && !key->text.empty() && key->text.size() <= 128 && !keys.count(key->text)
			&& tex && tex->type == json::value::string_k && texture_files.count(tex->text) && fl && fl->type == json::value::bool_k
			&& get_int(entry, "character_id", p.character) && p.character >= 0 && p.character < 16
			&& get_pair(entry, "signature_size", p.width, p.height) && p.width > 0 && p.height > 0 && p.width <= 512 && p.height <= 512
			&& get_pair(entry, "origin_hd", ox, oy) && ox >= -2048 && ox <= 2048 && oy >= -2048 && oy <= 2048
			&& pals && pals->type == json::value::array_k && !pals->items.empty() && pals->items.size() <= 8
			&& cmds && cmds->type == json::value::array_k && !cmds->items.empty() && cmds->items.size() <= 250;
		if (!valid) continue;
		p.key = key->text; p.flip = fl->boolean; p.ox = ox; p.oy = oy;
		// 0038d: el constructor ya conserva esta ancla en el catalogo v20.
		// Es relativa al origen de la firma, no al PNG recortado. No toca el arte.
		if (auto ref = entry.get("reference")) { int ax=0,ay=0;
			if (get_pair(*ref,"anchor_native",ax,ay) && ay>=-512 && ay<=512) { p.anchor_y=ay;p.anchor_valid=true; }
		}
		// v24 0036: "flip": "h" | "v" | "hv" (opcional; ausente = comportamiento anterior). La textura es compartida (canonica) y se pinta volteada dentro de
		// su LIENZO; origin_hd es el origen del lienzo YA volteado. El volteo h se compone (XOR) con flip_horizontal. "alias_of" es solo trazabilidad.
		if (auto fa = entry.get("flip")) {
			if (fa->type != json::value::string_k || (fa->text != "h" && fa->text != "v" && fa->text != "hv")) continue;
			if (fa->text.find('h') != std::string::npos) p.flip = !p.flip;
			p.flip_v = fa->text.find('v') != std::string::npos;
		}
		p.actor = is_text(entry, "side", "p1") ? 0 : (is_text(entry, "side", "p2") ? 1 : -1);
		for (auto const &pal : pals->items) { palette_ref r;
			if (is_text(pal, "row", "any")) r.row = -1; else valid = valid && get_int(pal, "row", r.row) && r.row >= 0 && r.row < 32;
			valid = valid && get_pens(pal.get("pens"), r.pens); if (valid) p.palettes.push_back(r); }
		if (valid) for (auto const &c : cmds->items) {
			command cmd; int code = 0, mapped = 0, attr = 0;
			valid = get_int(c, "dx", cmd.dx) && get_int(c, "dy", cmd.dy) && get_int(c, "code", code) && get_int(c, "mapped", mapped) && get_int(c, "attr", attr)
				&& code >= 0 && code <= 65535 && attr >= 0 && attr <= 65535 && mapped >= 0 && cmd.dx >= 0 && cmd.dy >= 0;
			if (!valid) break;
			int nx = ((attr >> 8) & 15) + 1, ny = ((attr >> 12) & 15) + 1, group = 0;
			if (c.get("palette") && !get_int(c, "palette", group)) { valid = false; break; }
			valid = group >= 0 && group < int(p.palettes.size()) && (p.palettes[group].row < 0 || p.palettes[group].row == (attr & 31))
				&& cmd.dx + nx * 16 <= p.width && cmd.dy + ny * 16 <= p.height;
			cmd.group = unsigned(group);
			cmd.code = unsigned(code); cmd.mapped = unsigned(mapped); cmd.attr = unsigned(attr);
			p.commands.push_back(cmd);
		}
		if (!valid) continue;
		keys[p.key] = true;
		p.art = get_texture(tex->text, 1u << p.character);
		p.error = p.art->width > 0 ? REASON_OK : REASON_ART_ERROR;
		p.ex0 = p.ox; p.ey0 = p.oy; p.ex1 = p.ox + p.art->full_w; p.ey1 = p.oy + p.art->full_h;
		// "cycle": { "id": "<ciclo>", "drawing": <indice del dibujo en el ciclo>, "origin_hd": [x, y] }  (opcional)
		if (auto cyc = entry.get("cycle")) { auto id = cyc->get("id"); int drawing = 0, cx = 0, cy = 0;
			if (id && id->type == json::value::string_k && cycle_of.count(id->text) && get_int(*cyc, "drawing", drawing) && drawing >= 0 && drawing < 16
				&& get_pair(*cyc, "origin_hd", cx, cy) && cx >= -2048 && cx <= 2048 && cy >= -2048 && cy <= 2048 && cycles[cycle_of[id->text]].script.character == p.character) {
				auto const &c = cycles[cycle_of[id->text]];
				p.cycle = cycle_of[id->text]; p.cycle_drawing = drawing; p.cyc_ox = cx; p.cyc_oy = cy;
				p.ex0 = std::min(p.ex0, cx); p.ey0 = std::min(p.ey0, cy); p.ex1 = std::max(p.ex1, cx + c.cw); p.ey1 = std::max(p.ey1, cy + c.ch);
			} }
		// "guard": { "letter": "A", "inter": { "B": "<textura>", "D": "<textura>" } }  (opcional)
		if (auto guard = entry.get("guard")) { auto letter = guard->get("letter"), inter = guard->get("inter");
			if (letter && letter->type == json::value::string_k && letter->text.size() == 1 && letter->text[0] >= 'A' && letter->text[0] <= 'Z') {
				p.guard_letter = letter->text[0];
				if (inter && inter->type == json::value::object_k) for (auto const &next : inter->members) {
					if (next.first.size() != 1 || next.second.type != json::value::string_k || !texture_files.count(next.second.text)) continue;
					auto art = get_texture(next.second.text, 1u << p.character);
					if (!p.error && art->width > 0 && art->full_w == p.art->full_w && art->full_h == p.art->full_h) p.guard_next.emplace_back(next.first[0], art);
				}
			}
		}
		// Hito 19: la misma firma ya cargada en otro paquete con OTRO ciclo -> ciclos alternativos de esta pose
		if (p.cycle >= 0 && !p.error) for (auto const &q : poses) {
			if (q.character != p.character || q.cycle < 0 || q.flip != p.flip || q.flip_v != p.flip_v || q.width != p.width || q.height != p.height || q.commands.size() != p.commands.size() || q.palettes.size() != p.palettes.size()) continue;
			bool same = true;
			for (std::size_t i = 0; same && i < p.commands.size(); ++i) { auto const &x = p.commands[i], &y = q.commands[i];
				same = x.dx == y.dx && x.dy == y.dy && x.code == y.code && x.mapped == y.mapped && x.attr == y.attr && x.group == y.group; }
			for (std::size_t g = 0; same && g < p.palettes.size(); ++g) same = p.palettes[g].row == q.palettes[g].row && std::equal(p.palettes[g].pens, p.palettes[g].pens + 16, q.palettes[g].pens);
			if (!same) continue;
			std::vector<std::array<int, 4>> cand = q.cycle_alts; cand.push_back({ q.cycle, q.cycle_drawing, q.cyc_ox, q.cyc_oy });
			for (auto const &c : cand) { if (c[0] == p.cycle) continue;
				bool dup = false; for (auto const &e : p.cycle_alts) dup = dup || e[0] == c[0];
				if (dup) continue;
				p.cycle_alts.push_back(c); auto const &cc = cycles[c[0]];
				p.ex0 = std::min(p.ex0, c[2]); p.ey0 = std::min(p.ey0, c[3]); p.ex1 = std::max(p.ex1, c[2] + cc.cw); p.ey1 = std::max(p.ey1, c[3] + cc.ch); }
		}
		poses.push_back(std::move(p));
	}
	return true;
}

// Formato "sf2hd-scene-pack-v2": regiones ancladas a coordenadas de mundo de un tilemap.
bool compositor::impl::load_scene(const host_api &host, const json::value &doc, const std::string &directory) {
	auto list = doc.get("regions");
	if (!list || list->type != json::value::array_k || list->items.size() > 1024) return false;
	auto get_rect = [](const json::value *v, rect &r) {
		if (!v || v->type != json::value::array_k || v->items.size() != 4) return false;
		for (auto const &i : v->items) if (!i.is_int()) return false;
		r.x0 = int(v->items[0].as_int()); r.y0 = int(v->items[1].as_int()); r.x1 = int(v->items[2].as_int()); r.y1 = int(v->items[3].as_int());
		return r.x1 > r.x0 && r.y1 > r.y0 && r.x0 >= 0 && r.y0 >= 0 && r.x1 <= 4096 && r.y1 <= 4096;
	};
	std::size_t before = regions.size();
	std::string scene_name; if (auto sc = doc.get("scene")) if (sc->type == json::value::string_k) scene_name = sc->text;
	// "stage_id": valor de 0xFF89BF cuando se juega en este escenario; permite cargarlo ya en la pantalla de VS.
	// Sin el, la escena se carga cuando su huella aparece en pantalla (los primeros cuadros se ven originales).
	int stage = -1; if (doc.get("stage_id") && (!get_int(doc, "stage_id", stage) || stage < 0 || stage > 255)) stage = -1;
	int scene_slot = scene_index(scene_name, stage);
	// Hito 9: "context": "any" = regiones de pantalla (no exigen combate en curso); "always": true = su arte se
	// mantiene siempre en memoria (son pocas piezas y la pantalla de seleccion llega antes de saber quien pelea).
	bool any_context = is_text(doc, "context", "any"), always = false;
	if (auto al = doc.get("always")) always = al->type == json::value::bool_k && al->boolean;
	for (auto const &entry : list->items) {
		region r; r.scene = scene_name; r.any_context = any_context; auto id = entry.get("id"), file = entry.get("texture"), cells = entry.get("cells");
		bool valid = id && id->type == json::value::string_k && file && file->type == json::value::string_k && get_int(entry, "layer", r.layer) && r.layer >= 1 && r.layer <= 3
			&& get_rect(entry.get("world_rect"), r.world) && cells && cells->type == json::value::array_k && !cells->items.empty() && cells->items.size() <= 4096
			&& (is_text(entry, "alpha", "texture") || is_text(entry, "alpha", "native"));
		if (!valid || !read_screen_guard(entry,r) || !read_clock_guard(entry,r)) continue;
		r.id = id->text; r.own_alpha = is_text(entry, "alpha", "texture");
		r.ram_context = is_text(entry, "ram_context", "postfight") ? 1 : (is_text(entry, "ram_context", "continue") ? 2 : (is_text(entry, "ram_context", "gameover") ? 3 : 0));
		if (entry.get("desaturate")) valid = valid && get_int(entry, "desaturate", r.desaturate) && r.desaturate >= 0 && r.desaturate <= 255;

		if (entry.get("margin")) valid = get_int(entry, "margin", r.margin) && r.margin >= 0 && r.margin <= 64 && (r.own_alpha || !r.margin);
		if (auto u = entry.get("under_layer")) r.under = u->type == json::value::bool_k && u->boolean;
		if (auto u = entry.get("wrap_x")) r.wrap = !(u->type == json::value::bool_k && !u->boolean);
		if (auto u = entry.get("replace_layer")) r.replace_layer = u->type == json::value::bool_k && u->boolean;
		if (auto u = entry.get("clamp_y")) r.clamp_y = u->type == json::value::bool_k && u->boolean;
		if (auto u = entry.get("flip_x")) r.flip = u->type == json::value::bool_k && u->boolean;
		if (auto u = entry.get("clip")) r.clip = u->type == json::value::bool_k && u->boolean;
		if (auto u = entry.get("palette_follow")) r.follow = u->type == json::value::bool_k && u->boolean;
		r.cx0 = r.world.x0 - r.margin; r.cy0 = r.world.y0 - r.margin;
		bool free_canvas = entry.get("canvas_origin") != nullptr;
		if (free_canvas) valid = valid && r.own_alpha && get_pair(entry, "canvas_origin", r.cx0, r.cy0);
		if (auto ex = entry.get("exclude_rects")) { valid = valid && ex->type == json::value::array_k; if (valid) for (auto const &e : ex->items) { rect x; valid = valid && get_rect(&e, x); r.exclude.push_back(x); } }
		if (auto fl = entry.get("exclude_colours")) { valid = valid && fl->type == json::value::array_k; if (valid) for (auto const &f : fl->items) { colour_filter c; auto ix = f.get("palette_indices");
			valid = valid && get_rect(f.get("world_rect"), c.area) && ix && ix->type == json::value::array_k && ix->items.size() <= 256;
			if (valid) for (auto const &i : ix->items) { valid = valid && i.is_int() && i.as_int() >= 0 && i.as_int() < 0xc00; if (valid) c.indices.push_back(int(i.as_int())); }
			r.filters.push_back(c); } }
		if (valid) for (auto const &c : cells->items) { cell_ref k; int code = 0, attr = 0; k.layer = r.layer;
			if (c.get("layer")) valid = valid && get_int(c, "layer", k.layer) && k.layer >= 1 && k.layer <= 3;
			valid = valid && get_int(c, "col", k.col) && get_int(c, "row", k.row) && get_int(c, "code", code) && get_int(c, "attr", attr) && k.col >= 0 && k.col < 64 && k.row >= 0 && k.row < 64 && code >= 0 && code <= 65535 && attr >= 0 && attr <= 65535;
			k.code = unsigned(code); k.attr = unsigned(attr); r.cells.push_back(k); }
		if (auto pals = entry.get("palettes")) { valid = valid && pals->type == json::value::array_k && pals->items.size() <= 64;
			if (valid) for (auto const &pal : pals->items) { palette_ref p; valid = valid && get_int(pal, "row", p.row) && p.row >= 0 && p.row < 192 && get_pens(pal.get("pens"), p.pens); r.palettes.push_back(p); } }
		std::string path = file->text;
		if (!valid || !safe_path(path)) continue;
		// palette_follow exige una referencia a brillo completo (canales multiplos de 17): asi el RGB de 12 bits
		// de la palabra de paleta se recupera sin perdida. Si no lo es, la region queda en comparacion exacta.
		if (r.follow && r.palettes.empty()) r.follow = false;
		for (auto const &pal : r.palettes) for (int pen = 0; pen < 16 && r.follow; ++pen) { std::uint32_t c = pal.pens[pen];
			unsigned cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
			if (cr % 17 || cg % 17 || cb % 17) r.follow = false; else r.nibbles.push_back(std::uint16_t(((cr / 17) << 8) | ((cg / 17) << 4) | (cb / 17))); }
		if (!r.follow) r.nibbles.clear();
		r.art = load_texture(host, directory + path, 0, scene_slot);
		if (always) tag_screen(*r.art, scene_name, r.ram_states, true);      // v25v FASE 1
		if (always && !r.art->always) { r.art->always = true; if (!r.art->ready && !r.art->failed) dirty = true; }
		int w = (r.world.x1 - r.world.x0 + 2 * r.margin) * SCALE, h = (r.world.y1 - r.world.y0 + 2 * r.margin) * SCALE;
		if (r.art->width <= 0 || (r.art->width % SCALE) || (r.art->height % SCALE) || (!free_canvas && (r.art->width != w || r.art->height != h))) continue;
		r.cw = r.art->width / SCALE; r.ch = r.art->height / SCALE;
		{ auto key = std::make_pair(r.layer, r.id.substr(0, r.id.find('/'))); auto g = group_index.find(key);      // v23d: grupo de variantes
		  if (g == group_index.end()) { g = group_index.emplace(key, int(groups.size())).first; groups.emplace_back(); }
		  r.group = g->second; groups[std::size_t(r.group)].push_back(int(regions.size())); }
		regions.push_back(std::move(r));
	}
	return regions.size() > before;
}

// Formato "sf2hd-prop-pack-v1" (props.json junto al scene.json de la misma escena).
bool compositor::impl::load_props(const host_api &host, const json::value &doc, const std::string &directory) {
	auto list = doc.get("props"), sc = doc.get("scene");
	// hito 16: "context": "any" + "character": efectos de un personaje, sin escena, cargados con ese personaje
	bool any_ctx = is_text(doc, "context", "any"); int fx_char = -1;
	bool screen = any_ctx && !doc.get("character") && sc && sc->type == json::value::string_k;
	if (any_ctx && !screen && !(get_int(doc, "character", fx_char) && fx_char >= 0 && fx_char < 16)) return false;
	if (!list || list->type != json::value::array_k || list->items.size() > 256 || (!any_ctx && (!sc || sc->type != json::value::string_k))) return false;
	std::size_t before = props.size(), shadows_before = shadows.size();
	// Hito 13: "shadows": [ { "palette_row": 10, "pens": [16], "alpha_pct": 50, "scale_x_pct": 80, "scale_y_pct": 70, "rgb": [r, g, b] } ]
	if (auto sh = any_ctx ? nullptr : doc.get("shadows")) if (sh->type == json::value::array_k && sh->items.size() <= 8) for (auto const &e : sh->items) {
		shadow_def d; d.scene = sc->text; auto rgb = e.get("rgb");
		bool ok = get_int(e, "palette_row", d.row) && d.row >= 0 && d.row < 32 && get_pens(e.get("pens"), d.pens);
		if (ok && e.get("alpha_pct")) ok = get_int(e, "alpha_pct", d.alpha) && d.alpha > 0 && d.alpha <= 100;
		if (ok && e.get("scale_x_pct")) ok = get_int(e, "scale_x_pct", d.scale_x) && d.scale_x > 0 && d.scale_x <= 150;
		if (ok && e.get("scale_y_pct")) ok = get_int(e, "scale_y_pct", d.scale_y) && d.scale_y > 0 && d.scale_y <= 150;
		if (ok && e.get("edge_pct")) ok = get_int(e, "edge_pct", d.edge) && d.edge > 0 && d.edge <= 100;      // hito 17
		if (ok && rgb) { ok = rgb->type == json::value::array_k && rgb->items.size() == 3; for (int k = 0; ok && k < 3; ++k) ok = rgb->items[k].is_int() && rgb->items[k].as_int() >= 0 && rgb->items[k].as_int() < 256;
			if (ok) d.rgb = std::uint32_t((rgb->items[0].as_int() << 16) | (rgb->items[1].as_int() << 8) | rgb->items[2].as_int()); }
		if (ok) { scene_index(sc->text, -1); shadows.push_back(d); } }
	int scene_slot = any_ctx ? -1 : scene_index(sc->text, -1);
	for (auto const &entry : list->items) {
		prop p; if (!any_ctx || screen) p.scene = sc->text; p.any_scene = any_ctx && (!screen || (doc.get("standalone") && doc.get("standalone")->type == json::value::bool_k && doc.get("standalone")->boolean));
		p.any_row = is_text(entry, "palette_row", "any"); if (p.any_row) p.row = -1;
		auto rfy = entry.get("reference_flip_y"); p.ref_flip_y = rfy && rfy->type == json::value::bool_k && rfy->boolean;
		auto id = entry.get("id"), file = entry.get("texture"), members = entry.get("members"), skip = entry.get("skip_codes"), rf = entry.get("reference_flip_x"), pc = entry.get("per_command");
		bool valid = id && id->type == json::value::string_k && file && file->type == json::value::string_k && get_pair(entry, "canvas_native", p.width, p.height)
			&& p.width > 0 && p.height > 0 && p.width <= 512 && p.height <= 512 && (p.any_row || (get_int(entry, "palette_row", p.row) && p.row >= 0 && p.row < 32)) && get_pens(entry.get("pens"), p.pens)
			&& members && members->type == json::value::array_k && !members->items.empty() && members->items.size() <= 250;
		if (!valid) continue;
		if (auto states = entry.get("ram_states")) { valid = states->type == json::value::array_k && states->items.size() <= 32;
			if (valid) for (auto const &st : states->items) { std::array<int,4> values; valid = st.type == json::value::array_k && st.items.size() == 4;
				for (int i = 0; valid && i < 4; ++i) { valid = st.items[i].is_int() && st.items[i].as_int() >= -1 && st.items[i].as_int() <= 65535; if (valid) values[i] = int(st.items[i].as_int()); }
				if (!valid) break; p.ram_states.push_back(values); }
			if (!valid) continue; }
		p.id = id->text; p.ref_flip = rf && rf->type == json::value::bool_k && rf->boolean; p.per_command = pc && pc->type == json::value::bool_k && pc->boolean;
		for (auto const &mm : members->items) { prop_member k; int code = 0;
			valid = valid && get_int(mm, "code", code) && code >= 0 && code <= 65535 && get_pair(mm, "offset", k.dx, k.dy) && k.dx >= -512 && k.dx <= 512 && k.dy >= -512 && k.dy <= 512;
			for (auto const &seen : p.members) valid = valid && seen.code != unsigned(code);      // un codigo ancla una sola posicion
			k.code = unsigned(code); p.members.push_back(k); }
		if (skip && skip->type == json::value::array_k) for (auto const &c : skip->items) { valid = valid && c.is_int() && c.as_int() >= 0 && c.as_int() <= 65535; if (valid) p.skip.push_back(unsigned(c.as_int())); }
		std::string path = file->text;
		if (!valid || !safe_path(path)) continue;
		if (auto sg = entry.get("scale_group")) p.scale_group = sg->type == json::value::bool_k && sg->boolean && screen;
		bool group_match = entry.get("group_match") && entry.get("group_match")->type == json::value::bool_k && entry.get("group_match")->boolean && any_ctx;
		// v23d: desplazamiento de dibujo del arte HD (solo presentacion; el reconocimiento y la ocultacion del OBJ nativo no cambian)
		if (entry.get("art_offset")) { int ax = 0, ay = 0; valid = valid && get_pair(entry, "art_offset", ax, ay) && std::abs(ax) <= NATIVE_W && std::abs(ay) <= NATIVE_H; p.art_dx_hd += ax * SCALE; p.art_dy_hd += ay * SCALE; }
		if (entry.get("art_offset_hd")) { int ax = 0, ay = 0; valid = valid && get_pair(entry, "art_offset_hd", ax, ay) && std::abs(ax) <= HD_W && std::abs(ay) <= HD_H; p.art_dx_hd += ax; p.art_dy_hd += ay; }
		if (auto cb = entry.get("clip_below")) { bool ok = cb->type == json::value::array_k && cb->items.size() == 3; for (int k = 0; ok && k < 3; ++k) ok = cb->items[k].is_int() && cb->items[k].as_int() >= -64 && cb->items[k].as_int() < 2048;
			valid = valid && ok && cb->items[0].as_int() >= 1 && cb->items[0].as_int() <= 3; if (valid) { p.clip_layer = int(cb->items[0].as_int()); p.clip_y = int(cb->items[1].as_int()); p.clip_hd = int(cb->items[2].as_int()); } }
		if (!valid) continue;      // v23d: art_offset/art_offset_hd mal formado o fuera de rango -> la prop se descarta (aqui valid solo puede venir de esas dos lineas)
		// v23d avion: "route": { "ram": [o, d], "headings": N, "heading": k, "anchor_hd": [x, y], "art_anchor_hd": [x, y],
		//   "points": [[c, xn, yn, xh, yh], ...], "pairs": [[o, d, xn, yn], ...] }  (coordenadas en px HD de pantalla)
		if (auto ro = entry.get("route")) { auto &r = p.route; int a = 0, b = 0; auto pts = ro->get("points"), prs = ro->get("pairs");
			auto ok4 = [](const json::value &v, int lo, int hi, int *out, int n) { if (v.type != json::value::array_k || int(v.items.size()) != n) return false;
				for (int k = 0; k < n; ++k) { if (!v.items[k].is_int() || v.items[k].as_int() < lo || v.items[k].as_int() > hi) return false; out[k] = int(v.items[k].as_int()); } return true; };
			valid = ro->type == json::value::object_k && get_pair(*ro, "ram", a, b) && a >= 0xff8000 && a <= 0xffffff && b >= 0xff8000 && b <= 0xffffff
				&& get_int(*ro, "headings", r.headings) && r.headings >= 1 && r.headings <= 64 && get_int(*ro, "heading", r.heading) && r.heading >= 0 && r.heading < r.headings
				&& get_pair(*ro, "anchor_hd", r.ax, r.ay) && get_pair(*ro, "art_anchor_hd", r.hx, r.hy) && pts && pts->type == json::value::array_k && pts->items.size() <= 16;
			r.ram_o = unsigned(a); r.ram_d = unsigned(b);
			if (valid) for (auto const &v : pts->items) { int q[5]; valid = ok4(v, -4096, 4096, q, 5) && q[0] >= 0 && q[0] < 16; if (!valid) break; r.has[q[0]] = true; for (int k = 0; k < 4; ++k) r.pts[q[0]][k] = q[k + 1]; }
			if (valid && prs) { valid = prs->type == json::value::array_k && prs->items.size() <= 256;
				if (valid) for (auto const &v : prs->items) { int q[4]; valid = ok4(v, -4096, 4096, q, 4) && q[0] >= 0 && q[0] < 16 && q[1] >= 0 && q[1] < 16; if (!valid) break; r.pairs.push_back({ { q[0], q[1], q[2], q[3] } }); } }
			if (!valid) continue;
			r.on = true; }
		if (entry.get("group_origin_native")) valid = valid && get_pair(entry, "group_origin_native", p.group_ox, p.group_oy) && std::abs(p.group_ox) <= 512 && std::abs(p.group_oy) <= 512;
		p.unordered_group = entry.get("unordered_group") && entry.get("unordered_group")->type == json::value::bool_k && entry.get("unordered_group")->boolean;
		p.disjoint_interleave = entry.get("disjoint_interleave") && entry.get("disjoint_interleave")->type == json::value::bool_k && entry.get("disjoint_interleave")->boolean;
		if (entry.get("group_x")) valid = valid && get_pair(entry,"group_x",p.group_x0,p.group_x1) && p.group_x0 < p.group_x1;
		if (entry.get("group_y")) valid = valid && get_pair(entry,"group_y",p.group_y0,p.group_y1) && p.group_y0 < p.group_y1;
		if (p.scale_group || group_match) { auto groups = entry.get("group_signatures"); valid = valid && groups && groups->type == json::value::array_k && groups->items.size() <= 2048;
			if (valid) for (auto const &g : groups->items) { std::vector<command> commands;
				valid = g.type == json::value::array_k && !g.items.empty() && g.items.size() <= 250;
				for (auto const &v : g.items) { if (!valid || v.type != json::value::array_k || v.items.size() != 4) { valid = false; break; }
					for (auto const &n : v.items) valid = valid && n.is_int(); if (!valid) break;
					command c; c.dx = int(v.items[0].as_int()); c.dy = int(v.items[1].as_int()); c.code = unsigned(v.items[2].as_int()); c.attr = unsigned(v.items[3].as_int());
					valid = c.dx >= 0 && c.dx <= 512 && c.dy >= 0 && c.dy <= 512 && c.code <= 65535 && c.attr <= 65535; commands.push_back(c); }
				if (!valid) break; p.group_sigs.push_back(std::move(commands)); }
			if (!valid || p.group_sigs.empty()) continue;
			for (auto const &g : p.group_sigs) for (auto const &c : g) p.group_codes.insert(c.code);
			if (p.unordered_group) for (auto &g : p.group_sigs) std::sort(g.begin(),g.end(),[](const command &a,const command &b) { return std::array<int,4>{{a.dy,a.dx,int(a.code),int(a.attr)}} < std::array<int,4>{{b.dy,b.dx,int(b.code),int(b.attr)}}; });
		}
		p.art = load_texture(host, directory + path, any_ctx && !screen ? 1u << fx_char : 0, scene_slot);
		if (screen) tag_screen(*p.art, p.scene, p.ram_states, false);      // v25v FASE 1
		if (screen && !p.art->always) { p.art->always = true; if (!p.art->ready && !p.art->failed) dirty = true; }
		if (p.route.on ? (p.art->width <= 0 || p.art->height <= 0) : (p.art->width != p.width * SCALE || p.art->height != p.height * SCALE)) continue;      // v23d avion: lienzo libre
		props.push_back(std::move(p));
	}
	return props.size() > before || shadows.size() > shadows_before;
}

// Reconoce las instancias de OBJ de escena de este cuadro. Solo con su escena vigente (alguna region activa),
// paleta identica, comandos de 16x16 sin volteo Y y codigo sin remapear. Estricto: una instancia vale si estan
// TODOS sus comandos que caerian enteros dentro de la pantalla y ninguno repetido; sus entradas de lista deben
// ser contiguas salvo por otros OBJ de escena (asi se conserva el orden y la oclusion con los luchadores).
// prop_of[i] = indice de instancia duena de la entrada i, o -1. Sin estado: todo sale de la lista del cuadro.
void compositor::impl::match_props(const frame_source &src, const std::vector<const region *> &active, const signed char *who, short *prop_of, std::vector<prop_instance> &out) const {
	std::fill(prop_of, prop_of + 256, short(-1));
	if (props.empty() || !(src.palette_valid_pages & 1)) return;
	auto screen_x = [](unsigned raw) { int x = int(raw & 511); if (x >= 0x1c0) x -= 0x200; return x - 64; };
	auto screen_y = [](unsigned raw) { int y = int(raw & 511); if (y >= 0x100) y -= 0x200; return y - 16; };
	bool frozen = src.ram8 && challenger_freeze([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); });      // v25j
	bool over_fade = src.ram8 && gameover_fade([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); });      // v25x
	for (auto const &p : props) {
		bool on = p.any_scene; for (auto r : active) if (r->scene == p.scene && !p.any_scene) { on = true; break; }
		if (!p.ram_states.empty()) { bool state_ok = false;
			if (src.ram8) for (auto const &st : p.ram_states) { bool same = true; for (int i = 0; i < 4; ++i) if (st[i] >= 0) { unsigned a = 0xff8000u + 4u*i; same = same && ((int(src.ram8(src.user,a)) << 8) | src.ram8(src.user,a+1)) == st[i]; } state_ok = state_ok || same || (frozen && st[0] == 2 && (st[1] == 4 || st[1] == 8)) || (over_fade && gameover_last(st)); }
			on = on && state_ok; }
		// v25v FASE 1: pantalla a peticion que no esta: se reconoce igual y, si su objeto esta en el cuadro, se pide (una red de seguridad)
		const bool absent = !(p.art->usable() || p.art->lit_have); if (absent && !(p.art->scr && !p.art->failed && !p.art->asked && screens_on)) on = false;      // v24p
		if (on && p.route.on) { double zr, zi, onx, ony, ohx, ohy; int h = -1; on = route_solve(p, src, zr, zi, onx, ony, ohx, ohy, h) && h == p.route.heading; }      // v23d avion
		int level = -1; on = on && (p.any_row || palette_at_level(src.palette_raw + p.row * 16, p.pens, level)); if (level < 0) level = 15;
		if (!on) continue;
		if (!p.group_sigs.empty()) {
			// FX use the same exact palette in either player's OBJ row.
			for (int group_row = p.any_row ? 0 : p.row; group_row <= (p.any_row ? 31 : p.row); ++group_row) {
				int group_level = level;
				if (p.any_row && !palette_at_level(src.palette_raw + group_row * 16, p.pens, group_level)) continue;
				std::vector<int> indices; int x0 = 9999, y0 = 9999, x1 = -9999, y1 = -9999; bool valid = true;
				for (int i = 0; i < src.obj_count; ++i) { auto const &o = src.objs[i]; if (int(o.attr & 31) != group_row || screen_y(o.y)<p.group_y0 || screen_y(o.y)>=p.group_y1 || screen_x(o.x)<p.group_x0 || screen_x(o.x)>=p.group_x1) continue;
					if (p.disjoint_interleave && !p.group_codes.count(unsigned(o.code))) continue;      // v27: astillas de la misma paleta que cruzan la caja (creditos)
					if (who[i] >= 0 || prop_of[i] >= 0 || o.mapped != int(o.code)) { valid = false; break; }
					int x = screen_x(o.x), y = screen_y(o.y); x0 = std::min(x0,x); y0 = std::min(y0,y);
					x1 = std::max(x1,x+16*(1+int((o.attr>>8)&15))); y1 = std::max(y1,y+16*(1+int((o.attr>>12)&15))); indices.push_back(i); }
				if (p.unordered_group) std::sort(indices.begin(), indices.end(), [&](int a, int b) { auto const &u=src.objs[a]; auto const &v=src.objs[b]; return std::array<int,4>{{screen_y(u.y),screen_x(u.x),int(u.code),int(u.attr)}} < std::array<int,4>{{screen_y(v.y),screen_x(v.x),int(v.code),int(v.attr)}}; });
				bool exact = false;
				if (valid && x1>x0 && y1>y0 && x1-x0<=512 && y1-y0<=512) for (auto const &g : p.group_sigs) {
					if (g.size() != indices.size()) continue; bool same = true;
					for (size_t j = 0; same && j < g.size(); ++j) { auto const &o = src.objs[indices[j]]; auto const &c = g[j];
						same = screen_x(o.x)-x0 == c.dx && screen_y(o.y)-y0 == c.dy && o.code == c.code && !((o.attr ^ c.attr) & ~(p.any_row ? 31u : 0u)); }
					if (same) { exact = true; break; }
				}
				if (exact && absent) { p.art->asked = true; scr_ask = true; continue; }      // v25v FASE 1
				if (exact && out.size()<200) { prop_instance inst; inst.p = &p; inst.x0=x0+p.group_ox; inst.y0=y0+p.group_oy; if (p.scale_group) { inst.group_w=x1-x0; inst.group_h=y1-y0; } inst.row=group_row; inst.level=group_level<0?15:group_level;
					int index=int(out.size()); for (int i : indices) prop_of[i]=short(index); out.push_back(inst); }
			}
			continue;
		}
		// hito 16: fila "any": brillo de la paleta de cada fila (-2 = sin mirar, -1 = no casa)
		int row_level[32]; std::fill(row_level, row_level + 32, -2);
		auto row_ok = [&](int r) { if (!p.any_row) return r == p.row; if (row_level[r] == -2) { int lv = -1; row_level[r] = palette_at_level(src.palette_raw + r * 16, p.pens, lv) ? (lv < 0 ? 15 : lv) : -1; } return row_level[r] >= 0; };
		std::vector<prop_instance> found; std::vector<std::vector<int>> entries;      // por instancia: indices de lista
		for (int i = 0; i < src.obj_count; ++i) { auto const &o = src.objs[i];
			if (who[i] >= 0 || prop_of[i] >= 0 || (o.attr & 0x80) || ((o.attr & 0x40) != 0) != p.ref_flip_y || !row_ok(int(o.attr & 31)) || o.mapped != int(o.code)) continue;
			for (auto const &mm : p.members) { if (mm.code != o.code) continue;
				bool flip = (o.attr & 0x20) != 0; int sx = screen_x(o.x), sy = screen_y(o.y);
				int ow = (int((o.attr >> 8) & 15) + 1) * 16;      // hito 19: ancho real de la entrada (bloques)
				int x0 = flip == p.ref_flip ? sx - mm.dx : sx + ow + mm.dx - p.width, y0 = sy - mm.dy;
				std::size_t k = found.size();
				int row = int(o.attr & 31);
				if (!p.per_command) for (k = 0; k < found.size(); ++k) if (found[k].flip == flip && found[k].x0 == x0 && found[k].y0 == y0 && found[k].row == row) break;
				if (k == found.size()) { prop_instance inst; inst.p = &p; inst.flip = flip; inst.x0 = x0; inst.y0 = y0; inst.row = row; inst.level = p.any_row ? row_level[row] : level; found.push_back(inst); entries.emplace_back(); }
				entries[k].push_back(i); break; }
		}
		for (std::size_t k = 0; k < found.size() && out.size() < 200; ++k) {
			auto &inst = found[k]; bool ok = true;
			if (!p.per_command) for (auto const &mm : p.members) {
				int present = 0; for (int i : entries[k]) present += src.objs[i].code == mm.code;
				int mw = 16; for (int i : entries[k]) if (src.objs[i].code == mm.code) mw = (int((src.objs[i].attr >> 8) & 15) + 1) * 16;
				int ex = inst.flip == p.ref_flip ? inst.x0 + mm.dx : inst.x0 + p.width - mw - mm.dx, ey = inst.y0 + mm.dy;
				bool inside = ex >= 0 && ey >= 0 && ex + 16 <= NATIVE_W && ey + 16 <= NATIVE_H;
				if (present > 1 || (inside && present != 1)) { ok = false; break; }
			}
			if (!ok) continue;
			if (absent) { p.art->asked = true; scr_ask = true; continue; }      // v25v FASE 1
			int index = int(out.size());
			for (int i : entries[k]) prop_of[i] = short(index);
			// comandos del objeto que no anclan (codigo repetido): dentro del lienzo, misma fila y volteo
			for (int i = 0; i < src.obj_count && !p.skip.empty(); ++i) { auto const &o = src.objs[i];
				if (who[i] >= 0 || prop_of[i] >= 0 || (o.attr & 0x80) || ((o.attr & 0x40) != 0) != p.ref_flip_y || int(o.attr & 31) != inst.row || ((o.attr & 0x20) != 0) != inst.flip) continue;
				int sx = screen_x(o.x), sy = screen_y(o.y);
				if (std::find(p.skip.begin(), p.skip.end(), unsigned(o.code)) != p.skip.end() && sx >= inst.x0 && sy >= inst.y0 && sx + 16 <= inst.x0 + p.width && sy + 16 <= inst.y0 + p.height) prop_of[i] = short(index); }
			out.push_back(inst);
		}
	}
	// Contiguidad: entre la primera y la ultima entrada de una instancia solo puede haber OBJ de escena.
	for (auto &inst : out) { inst.first = 256; inst.last = -1; }
	for (int i = 0; i < src.obj_count; ++i) if (prop_of[i] >= 0) { auto &inst = out[prop_of[i]]; inst.first = std::min(inst.first, i); inst.last = std::max(inst.last, i); ++inst.count; }
	for (bool changed = true; changed; ) { changed = false;
		for (std::size_t k = 0; k < out.size(); ++k) { auto &inst = out[k]; if (!inst.valid) continue;
			for (int i = inst.first; i <= inst.last && inst.valid; ++i) if (prop_of[i] < 0) {
				// v24l: entradas de un LUCHADOR reconocido intercaladas (el Psycho Crusher: cuerpo + cabeza/brazo F036-F039 con
				// los comandos mezclados) no anulan la pieza: se pinta encima del luchador, en el lugar de su primera entrada.
				if (who[i] >= 0) { inst.actor_interleave = true; continue; }
				bool disjoint = false;
				if (inst.p && inst.p->disjoint_interleave) { auto const &o=src.objs[i]; int x=screen_x(o.x),y=screen_y(o.y), w=16*(1+int((o.attr>>8)&15)),h=16*(1+int((o.attr>>12)&15));
					disjoint = x+w<=inst.x0 || x>=inst.x0+inst.p->width || y+h<=inst.y0 || y>=inst.y0+inst.p->height; }
				if (!disjoint) inst.valid = false;
			}
			if (!inst.valid) { changed = true; for (int i = inst.first; i <= inst.last; ++i) if (prop_of[i] == short(k)) prop_of[i] = -1; } } }
}

// Hito 13: sombras de contacto. Tramos de entradas SEGUIDAS de la fila de paleta de la sombra, en la misma Y, que no
// son de un luchador ni de otro OBJ de escena, con la paleta de la sombra (a cualquier brillo uniforme) y su escena
// vigente. Caja = pixeles opacos de ese tramo en el plano nativo (si el tramo se sale de la pantalla, la caja de sus
// comandos). Elipse centrada en la caja, radios = mitad de la caja por la escala del paquete.
void compositor::impl::match_shadows(const frame_source &src, const std::vector<const region *> &active, const signed char *who, short *prop_of, std::vector<prop_instance> &out, std::uint32_t *plane) const {
	if (shadows.empty() || active.empty() || !(src.palette_valid_pages & 1) || !src.render_plane_rect) return;
	auto screen_x = [](unsigned raw) { int x = int(raw & 511); if (x >= 0x1c0) x -= 0x200; return x - 64; };
	auto screen_y = [](unsigned raw) { int y = int(raw & 511); if (y >= 0x100) y -= 0x200; return y - 16; };
	for (auto const &d : shadows) {
		bool on = false; for (auto r : active) if (r->scene == d.scene) { on = true; break; }
		int level = -1; on = on && palette_at_level(src.palette_raw + d.row * 16, d.pens, level); if (level < 0) level = 15;
		if (!on) continue;
		auto free_entry = [&](int i) { return i < src.obj_count && who[i] < 0 && prop_of[i] < 0 && int(src.objs[i].attr & 31) == d.row && src.objs[i].mapped >= 0; };
		for (int i = 0; i < src.obj_count && out.size() < 200; ) {
			if (!free_entry(i)) { ++i; continue; }
			int j = i; unsigned rawy = src.objs[i].y & 511;
			// misma linea y CONTINUANDO la tira (las dos sombras de una pelea van seguidas en la lista y pueden tocarse:
			// hito 17, una sombra por luchador = piezas seguidas en un mismo sentido; otro x o cambio de sentido corta)
			int dir = 0;
			while (free_entry(j + 1) && (src.objs[j + 1].y & 511) == rawy) {
				int px = screen_x(src.objs[j].x), pw = (int((src.objs[j].attr >> 8) & 15) + 1) * 16;
				int x = screen_x(src.objs[j + 1].x), w = (int((src.objs[j + 1].attr >> 8) & 15) + 1) * 16;
				int step = x == px + pw ? 1 : (x + w == px ? -1 : 0);
				if (!step || (dir && step != dir)) break;
				dir = step; ++j; }
			int cx0 = 1 << 20, cy0 = 1 << 20, cx1 = -(1 << 20), cy1 = -(1 << 20);
			for (int k = i; k <= j; ++k) { auto const &o = src.objs[k]; int x = screen_x(o.x), y = screen_y(o.y);
				cx0 = std::min(cx0, x); cy0 = std::min(cy0, y); cx1 = std::max(cx1, x + (int((o.attr >> 8) & 15) + 1) * 16); cy1 = std::max(cy1, y + (int((o.attr >> 12) & 15) + 1) * 16); }
			int rx0 = std::max(cx0, 0), ry0 = std::max(cy0, 0), rx1 = std::min(cx1, int(NATIVE_W)), ry1 = std::min(cy1, int(NATIVE_H));
			double bx0 = cx0, by0 = cy0, bx1 = cx1, by1 = cy1; bool seen = false;
			if (rx0 < rx1 && ry0 < ry1 && src.render_plane_rect(src.user, PLANE_OBJ_RANGE, i, j, plane, rx0, ry0, rx1, ry1)) {
				int ox0 = rx1, oy0 = ry1, ox1 = rx0, oy1 = ry0;
				for (int y = ry0; y < ry1; ++y) for (int x = rx0; x < rx1; ++x) if (plane[std::size_t(y) * NATIVE_W + x] >> 24) { ox0 = std::min(ox0, x); oy0 = std::min(oy0, y); ox1 = std::max(ox1, x + 1); oy1 = std::max(oy1, y + 1); }
				if (ox0 < ox1) { seen = true; by0 = oy0; by1 = oy1;
					if (cx0 >= 0 && cx1 <= NATIVE_W) { bx0 = ox0; bx1 = ox1; } }      // dentro de la pantalla: la caja opaca; si no, la de los comandos
			}
			if (seen) { prop_instance inst; inst.shadow = &d; inst.level = level; inst.first = i; inst.last = j; inst.count = j - i + 1;
				inst.cx = (bx0 + bx1) * 0.5 * SCALE; inst.cy = (by0 + by1) * 0.5 * SCALE;
				inst.box[0] = int(bx0); inst.box[1] = int(by0); inst.box[2] = int(bx1); inst.box[3] = int(by1); inst.box[4] = cx0; inst.box[5] = cy0; inst.box[6] = cx1; inst.box[7] = cy1;
				inst.rx = std::max(2.0, (bx1 - bx0) * 0.5 * SCALE * d.scale_x / 100.0); inst.ry = std::max(2.0, (by1 - by0) * 0.5 * SCALE * d.scale_y / 100.0);
				int index = int(out.size()); for (int k = i; k <= j; ++k) prop_of[k] = short(index); out.push_back(inst); }
			i = j + 1;
		}
	}
}

// Reconocimiento estricto por contenido: comandos OBJ (codigo, atributos, codigo mapeado),
// posiciones relativas mod 512, orden relativo en la lista y paletas RGB888 efectivas.
// Ambiguedad o cualquier diferencia -> no se sustituye.
void compositor::impl::match(const frame_source &src, live actors[2]) const {
	auto ram8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	auto ram16 = [&ram8](std::uint32_t a) { return (ram8(a) << 8) | ram8(a + 1); };
	int mode = ram16(0xff8008), sub = ram16(0xff800c);
	// hito 19: + 0x0C, 0x0E y 0x10 con cualquier submodo (KO, fin de asalto y su fundido a negro)
	// v23c (R24): + 0x12 con submodo 0..4 = fundido a negro de fin de PELEA tras el conteo de bonus (medido: FADE-D2, cuadros
	// 4782-4824; la escena de pelea sigue en pantalla y baja el brillo 15 -> 0). Desde 0x12/6 es la pantalla de la cita: fuera.
	bool phase = (mode == 8 && sub == 4) || (mode == 10 && sub == 0) || mode == 12 || mode == 14 || mode == 16 || (mode == 18 && sub <= 4);
	bool context = ram16(0xff8000) == 2 && ram16(0xff8004) == 4 && phase && (ram8(0xff864c) || ram8(0xff894c));
	context = context || challenger_freeze(ram8);      // v25j: pelea congelada bajo "HERE COMES A NEW CHALLENGER"
	context = context || fight_lost_fade(ram16);      // v25f: fundido al perder (FF864C/FF894C del que pierde ya valen 0; la demo nunca usa FF8004 = 8)
	context = context || fight_won_fade(ram8);      // v25s: fundido de la ultima pelea ganada
	context = context || attract_fight_phase(ram16);      // v23c: demo (CPU contra CPU, FF864C = FF894C = 0)
	unsigned bits = 0; for (int layer : src.layer_order) if (layer >= 0 && layer < 4) bits |= 1u << layer;
	bool layout = bits == 15;
	// hito 16: espejo (mismo personaje en los dos lados): ancla fisica de cada jugador en pantalla para separar sus dibujos
	bool mirror = ram8(0xff864f) == ram8(0xff894f);
	// v23c (R24): en el fundido de fin de pelea FF864F/FF894F ya son los de la pelea siguiente: se prueban las poses de los
	// personajes con su arte entero en memoria y cada actor se queda con la firma mas cercana a su ancla (regla del espejo).
	bool end_fade = fight_end_fade(ram16) || fight_won_fade(ram8) /* v25s: aqui FF894F tampoco es ya el derrotado */; mirror = mirror || end_fade;
	// v23d (V23-R31, INTERMITENTES): ESPEJO. Con el mismo personaje en los dos lados los dos actores reconocen los dos dibujos y
	// la regla del ancla (centro de la caja de la firma) no los separa cuando las cajas se solapan (cuerpo a cuerpo, llaves: los
	// dos dibujos ocupan la misma caja espejada): los dos actores se quedaban con el MISMO dibujo, el segundo se descartaba y el
	// dibujo del otro jugador salia nativo (o, con un solape parcial, los dos "ambiguos" y nativos).
	// Cada actor busca como en la v23c. Si los dos reclaman entradas OBJ comunes (el mismo dibujo o trozos solapados), se queda
	// el dibujo el actor DUENO por COLOR: en el espejo el juego viste a un jugador con el color normal y al otro con el alternativo
	// (FF8672 / FF8972, los mismos indicadores con los que se carga su arte) y la pose reconocida es de un paquete normal o
	// "color_variant": "alt". Si el color no decide (mismos indicadores), el mas cercano a su ancla (empate: P1). El otro vuelve a
	// buscar EXCLUYENDO esas entradas y encuentra su propio dibujo si tiene arte. (El color NO restringe la busqueda: una pose cuyas
	// filas de paleta son iguales en los dos trajes casa tambien trozos del otro jugador; restringir rompia la regla de subconjunto.)
	// live.own = la pose del actor es del color de su jugador (con indicadores distintos): guard/cycle usan entonces solo su fase.
	// Solo lectura de RAM y de la lista OBJ del cuadro; sin estado entre cuadros. mirror_fix = false -> v23c.
	bool fix = mirror_fix && mirror && !end_fade;
	int alt_flag[2] = { ram8(0xff8672) == 1 ? 1 : 0, ram8(0xff8972) == 1 ? 1 : 0 };
	bool colour_split = fix && alt_flag[0] != alt_flag[1];
	int counts[2] = { 0, 0 }, misses[2] = { 0, 0 };
	// Busca la pose del actor (regla de la v23c). exclude: entradas de la lista que ya son del otro actor (ninguna firma que las use cuenta).
	std::vector<std::pair<unsigned, int>> by_code;      // v23d fase 4: entradas de la lista por codigo (semillas k > 0)
	if (edge_optional) { by_code.reserve(std::size_t(src.obj_count)); for (int i = 0; i < src.obj_count; ++i) by_code.push_back(std::make_pair(unsigned(src.objs[i].code), i)); std::sort(by_code.begin(), by_code.end()); }
	auto scan = [&](int actor, const std::vector<int> *exclude) {
		live &l = actors[actor];
		std::uint32_t base = actor ? 0xff894c : 0xff864c;
		int character = ram8(base + 3), &count = counts[actor], &palette_miss = misses[actor], best = 0; count = palette_miss = 0;
		int anchor_x = ram16(actor ? 0xff86c4 : 0xff83c4) - ram16(0xff8bc4);
		for (std::size_t slot = 0; slot < poses.size(); ++slot) {
			auto const &p = poses[slot];
			if (p.commands.empty() || (p.actor >= 0 && p.actor != actor)) continue;
			if (end_fade ? (p.error || !p.art->usable() || char_pending[p.character] > 0) : p.character != character) continue;
			// v23d (fase 4, AEREO-VEGA): BORDE DE PANTALLA. El juego no emite las teselas OBJ cuya X (sin dar la vuelta) caeria fuera de
			// 0..511 (pantalla < -64 o >= 448): un dibujo cortado por el borde llega con menos comandos que su firma y no casaba (nativo).
			// Con edge_optional, los comandos de la firma que caen fuera de 0..511 respecto al origen propuesto son OPCIONALES (no se buscan
			// ni se reclaman) y, si el comando 0 cae fuera, se siembra desde el primer comando que cae dentro. Hacen falta al menos 2
			// comandos casados y todos los que caen dentro. Sin cortes, la busqueda y el origen son exactamente los de la v23c.
			int seeds = edge_optional ? int(p.commands.size()) : 1;
			for (int sk = 0; sk < seeds; ++sk) {
			auto const &seed = p.commands[std::size_t(sk)];
			std::size_t lo = 0, hi = std::size_t(src.obj_count);      // semilla 0: toda la lista (v23c); k > 0: solo las entradas con su codigo
			if (sk > 0) { lo = std::size_t(std::lower_bound(by_code.begin(), by_code.end(), std::make_pair(unsigned(seed.code), -1)) - by_code.begin());
				hi = lo; while (hi < by_code.size() && by_code[hi].first == unsigned(seed.code)) ++hi; }
			for (std::size_t it = lo; it < hi; ++it) {
				int index = sk > 0 ? by_code[it].second : int(it);
				auto const &o = src.objs[index];
				if (o.code != seed.code || ((o.attr ^ seed.attr) & ~31u) || o.mapped != int(seed.mapped)) continue;
				int ux = int(o.x & 511) - seed.dx;      // origen X sin dar la vuelta (la tesela semilla si se emitio: 0..511)
				if (sk > 0) {      // semilla k > 0 solo si los comandos 0..k-1 caen todos fuera (cada origen se prueba una vez)
					bool earlier_out = true;
					for (int j = 0; j < sk && earlier_out; ++j) { int tx = ux + p.commands[std::size_t(j)].dx; earlier_out = tx < 0 || tx > 511; }
					if (!earlier_out) continue;
				}
				int bound[8]; for (std::size_t g = 0; g < p.palettes.size() && g < 8; ++g) bound[g] = p.palettes[g].row;
				int ax = mod512((o.x & 511) - seed.dx), ay = mod512((o.y & 511) - seed.dy);
				std::vector<int> matched; bool exact = true, cut = sk > 0;
				for (auto const &cmd : p.commands) {
					if (edge_optional) { int tx = ux + cmd.dx; if (tx < 0 || tx > 511) { cut = true; continue; } }      // no emitido por el juego
					int found = -1, found_count = 0;
					for (int i = 0; i < src.obj_count; ++i) { auto const &c = src.objs[i];
						if ((c.x & 511) == unsigned(mod512(ax + cmd.dx)) && (c.y & 511) == unsigned(mod512(ay + cmd.dy)) && c.code == cmd.code && !((c.attr ^ cmd.attr) & ~31u)
							&& (bound[cmd.group] < 0 || bound[cmd.group] == int(c.attr & 31)) && c.mapped == int(cmd.mapped)) { found = i; ++found_count; } }
					if (found_count != 1 || (!matched.empty() && found <= matched.back())) { exact = false; break; }
					bound[cmd.group] = int(src.objs[found].attr & 31);
					matched.push_back(found);
				}
				if (!exact || (cut && matched.size() < 2)) continue;
				if (exclude && std::find_first_of(matched.begin(), matched.end(), exclude->begin(), exclude->end()) != matched.end()) continue;      // v23d: entradas del otro actor
				// Las paletas forman parte de la firma: una pose con las mismas piezas y otros colores
				// (otro traje, parpadeo de golpe) no es esta pose.
				// Hito 12: tambien con la paleta fundida (mismo RGB, brillo uniforme): el arte se pinta con ese brillo.
				bool colours = (src.palette_valid_pages & 1) != 0; int level = -1;
				for (std::size_t g = 0; g < p.palettes.size() && colours; ++g) { if (bound[g] < 0) continue;      // grupo sin comandos
					colours = palette_at_level(src.palette_raw + bound[g] * 16, p.palettes[g].pens, level); }
				if (!colours) { ++palette_miss; continue; }
				// Una firma que es subconjunto estricto de otra que tambien casa (mismo dibujo con piezas
				// de mas) no es ambigua: gana la mas completa.
				// La misma firma (mismos OBJ) en dos paquetes: manda el cargado despues. Asi un paquete
				// nuevo sustituye el arte de uno anterior sin tener que editarlo.
				if (count == 1 && matched == l.indices) count = 0;
				if (count == 1 && matched.size() != l.indices.size()) {
					bool current_big = l.indices.size() > matched.size();
					auto const &big = current_big ? l.indices : matched; auto const &small = current_big ? matched : l.indices;
					if (std::includes(big.begin(), big.end(), small.begin(), small.end())) { if (current_big) continue; count = 0; }
				}
				// hito 16: en el espejo, otra firma SIN entradas en comun es el dibujo del otro jugador: gana la mas cercana
				// al ancla de este jugador (distancia desde el centro de la caja de la firma, en pixeles nativos).
				int dist = std::abs((cut ? ux - 64 : ((ax >= 0x1c0 ? ax - 0x200 : ax) - 64)) + p.width / 2 - anchor_x);
				if (count == 1 && mirror && std::find_first_of(matched.begin(), matched.end(), l.indices.begin(), l.indices.end()) == matched.end()) {
					if (dist >= best) continue;
					count = 0;
				}
				++count; best = dist; l.pose = int(slot); l.indices = std::move(matched); l.level = level < 0 ? 15 : level; l.dist = dist;
				// Origen de la firma en pantalla; mismas reglas de 9 bits con signo que el hardware.
				if (ax >= 0x1c0) ax -= 0x200;
				if (ay >= 0x100) ay -= 0x200;
				l.origin_x = (cut ? ux : ax) - 64; l.origin_y = ay - 16;      // v23d: cortado por el borde -> origen sin dar la vuelta
				l.cut = cut;
			}
			}
		}
	};
	auto finish = [&](int actor) {
		live &l = actors[actor]; int count = counts[actor];
		if (count > 1) { l.reason = REASON_AMBIGUOUS; l.pose = -1; l.indices.clear(); return; }
		if (count == 0) { if (misses[actor]) l.reason = REASON_PALETTE; return; }
		l.reason = poses[l.pose].error; if (!l.reason && !poses[l.pose].art->usable()) l.reason = REASON_ART_ERROR;
		l.ready = !l.reason; l.art = poses[l.pose].art.get(); l.cox = poses[l.pose].ox; l.coy = poses[l.pose].oy;
	};
	auto colour_of = [&](const live &l) { return l.pose >= 0 && poses[std::size_t(l.pose)].art ? int(poses[std::size_t(l.pose)].art->alt) : -1; };
	bool scanned[2] = { false, false };
	for (int actor = 0; actor < 2; ++actor) {
		live &l = actors[actor]; l = live(); l.reason = context ? (layout ? REASON_NO_MATCH : REASON_LAYOUT) : REASON_NO_CONTEXT;
		std::uint32_t base = actor ? 0xff894c : 0xff864c;
		// v21: FF864C/FF894C marks human control; the CPU still draws a full actor.
		if (!context || !layout) continue;
		int character = ram8(base + 3);
		// Carga por pelea: mientras falte alguna textura de este personaje se ve entero en original.
		if (!end_fade && character >= 0 && character < 16 && char_pending[character] > 0) { l.reason = REASON_ART_PENDING; continue; }
		scanned[actor] = true;
		scan(actor, nullptr);
		finish(actor);
	}
	// v23d: conflicto en el espejo -> se queda el dibujo su dueno por color (o el mas cercano a su ancla); el otro busca sin esas entradas.
	if (fix && scanned[0] && scanned[1] && !actors[0].indices.empty() && !actors[1].indices.empty()
		&& std::find_first_of(actors[0].indices.begin(), actors[0].indices.end(), actors[1].indices.begin(), actors[1].indices.end()) != actors[0].indices.end()) {
		bool own0 = colour_split && colour_of(actors[0]) == alt_flag[0], own1 = colour_split && colour_of(actors[1]) == alt_flag[1];
		int keep = own0 != own1 ? (own0 ? 0 : 1) : (actors[1].dist < actors[0].dist ? 1 : 0), other = 1 - keep;
		std::vector<int> taken = actors[keep].indices;
		actors[other] = live(); actors[other].reason = REASON_NO_MATCH;
		scan(other, &taken);
		finish(other);
	}
	if (colour_split) for (int a = 0; a < 2; ++a) actors[a].own = actors[a].ready && colour_of(actors[a]) == alt_flag[a];
	// Mismo personaje en los dos lados: las firmas no dicen de quien es un sprite, asi que los dos
	// actores pueden reconocer el MISMO dibujo en pantalla (el otro lleva otro traje sin arte).
	// No es ambiguo: es un solo dibujo y se pinta una vez. (Pendiente: cuando haya arte para los dos
	// trajes hara falta asociar cada sprite a su jugador por posicion.)
	if (actors[0].pose >= 0 && actors[0].pose == actors[1].pose && actors[0].indices == actors[1].indices) { bool keep = actors[0].ready; actors[1] = live(); actors[1].reason = REASON_NO_MATCH; actors[0].ready = keep; }
	for (int a : actors[0].indices) for (int b : actors[1].indices) if (a == b) { actors[0].ready = actors[1].ready = false; actors[0].reason = actors[1].reason = REASON_AMBIGUOUS; }
}

// Calcula el mapa de propiedad de una pose pidiendo al emulador cada comando OBJ por separado.
// Solo se puede hacer con la firma entera dentro de la pantalla (los planos estan recortados).
bool compositor::impl::build_owner(const frame_source &src, const pose &p, live &l, std::uint32_t *plane) const {
	if (p.commands.size() > 250 || l.indices.size() != p.commands.size()) return false;
	// v24k: con la firma entera en pantalla el mapa sale de los pixeles reales y se guarda en la pose (es funcion solo de la
	// pose). Si el dibujo se sale de la pantalla nativa (p. ej. el Psycho Crusher pegado al borde), los pixeles de fuera se
	// reparten por la caja de cada comando y el mapa vale SOLO para este cuadro (l.tmp_owner): nada depende de la historia.
	bool inside = l.origin_x >= 0 && l.origin_y >= 0 && l.origin_x + p.width <= NATIVE_W && l.origin_y + p.height <= NATIVE_H;
	std::vector<std::uint8_t> sig(std::size_t(p.width) * p.height, 255);
	for (std::size_t k = 0; k < p.commands.size(); ++k) {
		if (!src.render_plane(src.user, PLANE_OBJ_RANGE, l.indices[k], l.indices[k], plane)) return false;
		auto const &c = p.commands[k]; int bw = (int((c.attr >> 8) & 15) + 1) * 16, bh = (int((c.attr >> 12) & 15) + 1) * 16;
		for (int y = 0; y < p.height; ++y) for (int x = 0; x < p.width; ++x) {
			auto &cell = sig[std::size_t(y) * p.width + x]; if (cell != 255) continue;
			int sx = l.origin_x + x, sy = l.origin_y + y;
			if (sx >= 0 && sy >= 0 && sx < NATIVE_W && sy < NATIVE_H) { if (plane[std::size_t(sy) * NATIVE_W + sx] >> 24) cell = std::uint8_t(k); }
			else if (x >= c.dx && x < c.dx + bw && y >= c.dy && y < c.dy + bh) cell = std::uint8_t(k);
		}
	}
	if (!inside) l.tmp_owner = std::make_shared<owner_map>();
	owner_map &o = inside ? p.owner : *l.tmp_owner;
	o.gx0 = floor4(p.ex0); o.gy0 = floor4(p.ey0);
	o.gw = floor4(p.ex1 - 1) - o.gx0 + 1; o.gh = floor4(p.ey1 - 1) - o.gy0 + 1;
	o.label.assign(std::size_t(o.gw) * o.gh, 255);
	// Propagacion desde los pixeles opacos originales (multi-origen, 4 vecinos).
	std::vector<int> queue; queue.reserve(o.label.size());
	for (int y = 0; y < o.gh; ++y) for (int x = 0; x < o.gw; ++x) {
		int sx = x + o.gx0, sy = y + o.gy0;
		if (sx >= 0 && sy >= 0 && sx < p.width && sy < p.height && sig[std::size_t(sy) * p.width + sx] != 255) { o.label[std::size_t(y) * o.gw + x] = sig[std::size_t(sy) * p.width + sx]; queue.push_back(y * o.gw + x); }
	}
	if (queue.empty()) return false;
	for (std::size_t head = 0; head < queue.size(); ++head) {
		int cell = queue[head], x = cell % o.gw, y = cell / o.gw; std::uint8_t value = o.label[cell];
		const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
		for (int n = 0; n < 4; ++n) if (nx[n] >= 0 && ny[n] >= 0 && nx[n] < o.gw && ny[n] < o.gh) { auto &t = o.label[std::size_t(ny[n]) * o.gw + nx[n]]; if (t == 255) { t = value; queue.push_back(ny[n] * o.gw + nx[n]); } }
	}
	o.ready = true; ++owners;
	return true;
}

// Fase de la guardia de los actores reconocidos: funcion pura del cuadro (sf2hd_guard.h). Con fase valida y en
// la segunda mitad de la pose (tick >= N/2) se pinta el intermedio x2 hacia la pose siguiente; ante cualquier
// duda, la pose base. Nada se guarda para el cuadro siguiente.
// Pose reconocida para un actor en la lista OBJ que se mostrara k cuadros despues (mismas firmas): indice de
// pose, -1 si no hay ninguna, -2 si el adaptador no entrega esa lista. Se calcula una vez por cuadro y lista.
int compositor::impl::newer_pose(const frame_source &src, newer_cache &cache, int k, int actor) const {
	if (k < 1 || k > 3 || !src.newer_objs[k - 1]) return -2;
	if (!cache.done[k - 1]) { frame_source other = src; other.objs = src.newer_objs[k - 1]; other.obj_count = src.newer_obj_count[k - 1];
		live tmp[2]; if (other.obj_count >= 0 && other.obj_count <= 256) match(other, tmp);
		for (int a = 0; a < 2; ++a) cache.pose[k - 1][a] = (tmp[a].ready && tmp[a].pose >= 0) ? tmp[a].pose : -1;
		cache.done[k - 1] = true; }
	return cache.pose[k - 1][actor];
}

// Ciclos por fase (hito 8): si el dibujo original reconocido pertenece a un ciclo del paquete (guardia de pie,
// caminar adelante, caminar atras) y la RAM de ESTE cuadro dice en que tick del ciclo esta lo mostrado, se pinta
// el cuadro HD de ese tick (tabla tick -> cuadro, N cuadros arbitrario) en el ancla del dibujo original de este
// cuadro. Sin fase valida (cambio de pose, golpe, salto, entrada o salida del ciclo, ralentizacion al cruzar el
// inicio) se queda el arte normal de la pose, en este mismo cuadro. Funcion pura del cuadro: nada se arrastra.
void compositor::impl::cycle(const frame_source &src, live actors[2], frame_result &result, newer_cache &cache) const {
	if(src.ram8 && src.ram8(src.user,0xff8000)==0 && src.ram8(src.user,0xff8001)==2 && src.ram8(src.user,0xff8004)==0 && src.ram8(src.user,0xff8005)==6) return; // FINALES FASE2: sin ticks de combate en narrativa
	if (src.guard_lag_frames < 0 || cycles.empty()) return;
	auto rd = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	if (fight_end_fade([&rd](std::uint32_t a) { return (rd(a) << 8) | rd(a + 1); })) return;      // v23c: sin fase en el fundido de fin de pelea
	bool same_character = rd(0xff864f) == rd(0xff894f) && rd(0xff864c) && rd(0xff894c) && !(actors[0].own && actors[1].own);      // v23d: espejo resuelto por color -> cada dibujo es de su jugador
	for (int a = 0; a < 2; ++a) {
		if (actors[a].pose < 0 || !actors[a].ready || actors[a].level != 15) continue;      // hito 12: sin fase durante un fundido
		auto const &p = poses[actors[a].pose];
		if (p.cycle < 0) continue;
		auto const &c = cycles[p.cycle];
		result.cycle_index[a] = p.cycle;
		// hito 19: el dibujo de la pose en el ciclo pedido (el suyo o uno de sus alternativos)
		auto drawing_in = [&](int index, int target) { if (poses[index].cycle == target) return poses[index].cycle_drawing;
			for (auto const &e : poses[index].cycle_alts) if (e[0] == target) return e[1]; return int(CYCLE_NO_DRAWING); };
		int target = p.cycle;
		auto newer = [&, a](int k) { int index = newer_pose(src, cache, k, a); if (index == -2) return int(CYCLE_UNKNOWN); return index >= 0 ? drawing_in(index, target) : int(CYCLE_NO_DRAWING); };
		cycle_phase_result phase = cycle_phase(rd, a == 1, src.guard_lag_frames, c.script, p.cycle_drawing, newer);
		// Mismo personaje en los dos lados: la firma no dice de quien es el dibujo (el otro jugador lleva otro traje,
		// sin arte). Vale la fase del jugador que la tenga coherente con el dibujo mostrado; si la tienen los dos y no
		// coinciden, sin fase. Como toda fase aceptada exige que su registro sea el del dibujo mostrado, un error solo
		// podria elegir otro tick DENTRO del intervalo de ese mismo dibujo original.
		if (same_character) { cycle_phase_result other = cycle_phase(rd, a == 0, src.guard_lag_frames, c.script, p.cycle_drawing, newer);
			if (!phase.valid) phase = other; else if (other.valid && other.pos != phase.pos) phase.valid = false; }
		// hito 19: sin fase en su ciclo -> los ciclos alternativos del mismo dibujo (otro sentido de caminar, etc.)
		int use = p.cycle, uox = p.cyc_ox, uoy = p.cyc_oy;
		if (!phase.valid) for (auto const &e : p.cycle_alts) {
			target = e[0]; auto const &c2 = cycles[e[0]];
			cycle_phase_result ph = cycle_phase(rd, a == 1, src.guard_lag_frames, c2.script, e[1], newer);
			if (same_character) { cycle_phase_result other = cycle_phase(rd, a == 0, src.guard_lag_frames, c2.script, e[1], newer);
				if (!ph.valid) ph = other; else if (other.valid && other.pos != ph.pos) ph.valid = false; }
			if (ph.valid) { phase = ph; use = e[0]; uox = e[2]; uoy = e[3]; result.cycle_index[a] = use; break; }
		}
		if (!phase.valid) continue;
		result.cycle_tick[a] = phase.pos;
		auto const &cu = cycles[use];
		if (cu.table.empty()) continue;      // ciclo solo fase
		const texture *art = cu.frames[cu.table[phase.pos]].get();
		if (!art->usable()) continue;
		result.cycle_frame[a] = cu.table[phase.pos];
		actors[a].art = art; actors[a].cox = uox; actors[a].coy = uoy;
	}
}

void compositor::impl::guard(const frame_source &src, live actors[2], frame_result &result, newer_cache &cache) const {
	if(src.ram8 && src.ram8(src.user,0xff8000)==0 && src.ram8(src.user,0xff8001)==2 && src.ram8(src.user,0xff8004)==0 && src.ram8(src.user,0xff8005)==6) return; // FINALES FASE2: sin ticks de combate en narrativa
	if (src.guard_lag_frames < 0) return;
	auto rd = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	if (fight_end_fade([&rd](std::uint32_t a) { return (rd(a) << 8) | rd(a + 1); })) return;      // v23c: sin fase en el fundido de fin de pelea
	bool same_character = rd(0xff864f) == rd(0xff894f) && rd(0xff864c) && rd(0xff894c) && !(actors[0].own && actors[1].own);      // v23d: espejo resuelto por color -> cada dibujo es de su jugador
	// Letra de guardia de cada actor en una lista OBJ mas nueva (mismas firmas); solo se calcula si hace falta.
	auto newer_for = [&](int actor) { return [&, actor](int k) -> char {
		int index = newer_pose(src, cache, k, actor);
		return index == -2 ? char(GUARD_UNKNOWN) : (index >= 0 ? poses[index].guard_letter : char(GUARD_NO_POSE)); }; };
	for (int a = 0; a < 2; ++a) {
		if (actors[a].pose < 0) continue;
		auto const &p = poses[actors[a].pose];
		result.guard_letter[a] = p.guard_letter;
		if (!actors[a].ready || !p.guard_letter || actors[a].level != 15) continue;      // hito 12: sin fase durante un fundido
		auto newer = newer_for(a);
		if (src.guard_debug) for (int k = 1; k <= 3; ++k) result.guard_newer[a][k - 1] = newer(k);
		guard_phase_result phase = guard_phase(rd, a == 1, src.guard_lag_frames, p.guard_letter, newer);
		// Mismo personaje en los dos lados: las firmas no dicen de quien es el dibujo reconocido. Solo se
		// acepta la fase si los dos jugadores dan exactamente la misma.
		if (same_character) { guard_phase_result other = guard_phase(rd, a == 0, src.guard_lag_frames, p.guard_letter, newer);
			if (!other.valid || other.record != phase.record || other.tick != phase.tick) phase.valid = false; }
		if (!phase.valid) continue;
		result.guard_record[a] = phase.record; result.guard_tick[a] = phase.tick;
		if (phase.tick * 2 < phase.ticks) continue;
		for (auto const &next : p.guard_next) if (next.first == phase.next_pose && next.second->usable()) { actors[a].art = next.second.get(); result.guard_intermediate[a] = true; break; }
	}
}

// v24p2: perfil por secciones del compositor (solo diagnostico; lo lee el adaptador si SF2HD_PERF_CORE esta definido)
double sf2hd_core_prof[8] = {};
// v24w: sombra de los pies en UN SOLO BLOB (prototipo aprobado). Pies = racimos de columnas que apoyan; elipse por pie centrada algo bajo
// su planta y, entre pies consecutivos, la banda que interpola centro y alto; mas oscuro pegado a cada planta (desde 1 px bajo ella, sin
// oscurecer el borde semitransparente del pie). Fuera de la funcion grande del compositor (noinline) para no estorbar su optimizacion.
// Devuelve el bufer de oscuridad (ya dividido por cAlpha) del rectangulo [bx0,bx1) x [by0,by1); fbot: plantas por columna (-1 = no apoya).
// v25i: dibujo del luchador para comprobar si una columna del contorno inferior lleva pierna encima (h filas opacas seguidas)
struct sole_art { const std::uint32_t *px; int w, h, fby; bool flip, flip_v;
	bool solid(int c, int v, int n) const { int r = v - fby - 1; if (r - n + 1 < 0 || r >= h) return false; int cx = flip ? w - 1 - c : c;
		for (int k = 0; k < n; ++k) { int y = r - k; if ((px[std::size_t(flip_v ? h - 1 - y : y) * w + cx] >> 24) < 128) return false; } return true; } };
static __declspec(noinline) bool shadow_blob(std::vector<int> &fbot, const std::vector<float> &fw, int W, int fbx, int scale, int hdw, int hdh, float cAlpha,
	const float *gk, std::vector<float> &buf, int &bx0, int &by0, int &bx1, int &by1, const sole_art &ar) {
	struct foot_t { float cx, yc, rx, w; }; std::vector<foot_t> fts; struct run_t { int c, e, s; float w; }; std::vector<run_t> runs;
	for (int c = 0; c < W; ) { if (fbot[std::size_t(c)] < 0) { ++c; continue; } int e = c, s0 = fbot[std::size_t(c)];
		while (e + 1 < W && fbot[std::size_t(e + 1)] >= 0 && std::abs(fbot[std::size_t(e + 1)] - fbot[std::size_t(e)]) < 10) { ++e; s0 = std::max(s0, fbot[std::size_t(e)]); }
		runs.push_back({ c, e, s0, 1.0f }); c = e + 1; }
	// arco entre piernas (entrepierna, taparrabos): racimo claramente mas alto que un racimo-pie a cada lado -> ni pie ni contacto
	for (std::size_t k = 0; k < runs.size(); ++k) { bool l = false, r = false;
		for (std::size_t j = 0; j < runs.size(); ++j) if (runs[j].e - runs[j].c >= 3 && runs[j].s >= runs[k].s + 6 * scale) { if (j < k) l = true; else r = true; }
		if (l && r) { for (int c = runs[k].c; c <= runs[k].e; ++c) fbot[std::size_t(c)] = -1; runs[k].e = runs[k].c - 1; } }
	// v25i: solo es pie lo que apoya. Hasta 4 px nativos sobre la planta mas baja, siempre. Mas arriba (pie al fondo en perspectiva) hace falta una
	// planta ancha con pierna encima (columna opaca de 14 px nativos: descarta puntas de falda, dedos y estelas dibujadas sueltas); por encima de 7 px
	// nativos la pierna debe medir 18 (descarta las manos que cuelgan de Blanka al andar y la estela dibujada de Chun-Li en los colores alternativos); de 10 a 12 px (14 si es ancha)
	// nativos se desvanece (pie que se levanta al andar) y por encima no cuenta (faldas, manos, piernas en alto). El trozo pegado a un pie va con el.
	int smax = -1; for (auto const &rn : runs) if (rn.e - rn.c >= 3) smax = std::max(smax, rn.s);
	for (auto &rn : runs) { if (rn.e < rn.c) { rn.w = 0; continue; } const int dh = smax - rn.s; const bool wide = rn.e - rn.c >= 16 * scale; rn.w = std::min(1.0f, std::max(0.0f, float((wide ? 14 : 12) * scale - dh) / float((wide ? 4 : 2) * scale)));
		if (dh <= 4 * scale || rn.w <= 0) continue;
		bool foot = false; const int leg = dh > 7 * scale ? 18 : 14; if (rn.e - rn.c >= 7 * scale) for (int c = rn.c; c <= rn.e && !foot; ++c) foot = ar.solid(c, fbot[std::size_t(c)], leg * scale);
		if (!foot) rn.w = -rn.w; }      // negativo: solo vale si esta pegado a un pie
	for (int pass = 0; pass < 2; ++pass) for (std::size_t q = 0; q < runs.size(); ++q) { std::size_t k = pass ? runs.size() - 1 - q : q; if (runs[k].w >= 0 || runs[k].e < runs[k].c) continue;
		if ((k && runs[k - 1].w > 0 && runs[k].c - runs[k - 1].e <= 2) || (k + 1 < runs.size() && runs[k + 1].w > 0 && runs[k + 1].c - runs[k].e <= 2)) runs[k].w = -runs[k].w; }
	for (auto &rn : runs) if (rn.w <= 0) { for (int c = rn.c; c <= rn.e; ++c) fbot[std::size_t(c)] = -1; rn.e = rn.c - 1; }
	for (auto const &rn : runs) if (rn.e - rn.c >= 3) fts.push_back({ float(fbx + (rn.c + rn.e) * 0.5), float(rn.s + 4), float((rn.e - rn.c) * 0.5 + 14), rn.w });
	const float ry = 11.0f; static float ew[15]; static bool ewt = false; if (!ewt) { for (int k = 1; k < 15; ++k) ew[k] = (k < 2 ? 0.5f : 1.0f) * std::exp(-(k - 2) / 4.5f); ewt = true; }
	if (fts.empty()) return false;
	bx0 = 1 << 20; bx1 = -(1 << 20); by0 = 1 << 20; by1 = -(1 << 20);
	for (auto const &a : fts) { bx0 = std::min(bx0, int(a.cx - a.rx) - 1); bx1 = std::max(bx1, int(a.cx + a.rx) + 2); by0 = std::min(by0, int(a.yc - ry) - 1); by1 = std::max(by1, int(a.yc + ry) + 2); }
	bx0 = std::max(bx0, 0); bx1 = std::min(bx1, hdw); by0 = std::max(by0, 0); by1 = std::min(by1, hdh);
	int bw = bx1 - bx0, bh = by1 - by0;
	if (bw <= 0 || bh <= 0) return false;
	buf.assign(std::size_t(bw) * bh, 0.0f); std::vector<float> cont(std::size_t(bw) * bh, 0.0f);
	for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) { float px = float(bx0 + x) + 0.5f, py = float(by0 + y) + 0.5f, f = 0.0f, bl = 0.0f; auto soft = [](float v) { v = v <= 0 ? 0.0f : std::min(1.0f, v / 0.6f); return v * v * (3.0f - 2.0f * v); };
		for (std::size_t k = 0; k < fts.size(); ++k) { auto const &a = fts[k]; float dx = (px - a.cx) / a.rx, dy = (py - a.yc) / ry; f = 1.0f - dx * dx - dy * dy; if (f > 0) bl = std::max(bl, a.w * soft(f));
			for (std::size_t j = k + 1; j < fts.size(); ++j) { auto const &b = fts[j]; if (px > a.cx && px < b.cx) { float t = (px - a.cx) / (b.cx - a.cx), yc = a.yc + (b.yc - a.yc) * t;
				float d2 = (py - yc) / ry; f = 1.0f - d2 * d2; if (f > 0) bl = std::max(bl, std::min(a.w, b.w) * soft(f)); }
				if (b.w >= a.w) break; } }
		buf[std::size_t(y) * bw + x] = bl; }
	for (int c = 0; c < W; ++c) { int v = fbot[std::size_t(c)]; if (v < 0) continue;
		for (int k = 1; k < 15; ++k) { int y = v + k - by0; if (y < 0 || y >= bh) continue; float w = ew[k] * fw[std::size_t(c)]; float *row = &cont[std::size_t(y) * bw];
			for (int i = 0; i < 17; ++i) { int x = fbx + c - 8 + i - bx0; if (x < 0 || x >= bw) continue; float d = w * gk[i]; if (d > row[x]) row[x] = d; } } }
	for (std::size_t q = 0; q < buf.size(); ++q) buf[q] = std::min(0.8f, 0.45f * buf[q] + 0.5f * cont[q] * std::min(1.0f, 1.5f * buf[q])) / std::max(cAlpha, 0.05f);
	return true; }

static double prof_now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct prof_scope { int k; double t0; prof_scope(int kk) : k(kk), t0(prof_now()) {} ~prof_scope() { sf2hd_core_prof[k] += prof_now() - t0; } };

}
#include "sf2hd_paint_cpu.h"
#include "sf2hd_gpu_core.h"      // v25y FASE 4
namespace sf2hd {

namespace {
// v25w FASE 2: rectangulos de una orden por filas de arriba abajo; las filas iguales y seguidas (misma columna, mismo ancho y origen contiguo) se unen.
struct rect_rows { std::vector<cmd_rect> &out; std::vector<std::uint32_t> above, now; std::size_t at = 0;
	explicit rect_rows(std::vector<cmd_rect> &o) : out(o) {}
	void next() { above.swap(now); now.clear(); at = 0; }
	void add(int dx, int dy, int w, int h, int sx, int sy) {
		while (at < above.size() && out[above[at]].dx < dx) ++at;
		if (at < above.size()) { auto &r = out[above[at]]; if (r.dx == dx && r.dw == w && r.dy + r.dh == dy && r.sx == sx && r.sy + r.sh == sy) { r.dh = r.sh = std::int16_t(r.dh + h); now.push_back(above[at++]); return; } }
		now.push_back(std::uint32_t(out.size())); out.push_back({ std::int16_t(dx), std::int16_t(dy), std::int16_t(w), std::int16_t(h), std::int16_t(sx), std::int16_t(sy), std::int16_t(w), std::int16_t(h) }); } };
inline std::uint8_t cmd_level(int level) { return std::uint8_t(level >= 0 && level < 15 ? level : 15); }
}
// v25w FASE 2: DECIDIR. Llena la lista de ordenes de este cuadro (sf2hd_cmd.h) sin tocar ningun lienzo. Con el cerrojo del arte tomado.
bool compositor::decide(const frame_source &src, frame_result &result, frame_cmds &out) const {
	live actors[2];
	if(src.ram8(src.user,0xff8000)==0 && src.ram8(src.user,0xff8001)==2 && src.ram8(src.user,0xff8004)==0 && src.ram8(src.user,0xff8005)==6 && src.ram8(src.user,0xff8008)==0 && src.ram8(src.user,0xff8009)==6)
		m->match_credits(src,actors); // FINALES FASE2: lectura real, sin simular RAM de pelea
	else if (prologue_winner([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }) >= 0)
		m->match_narrative(src, actors); // FINALES-HD 0045: prologo de combate de un final (FF8000=2/FF8004=6/FF8008=0)
	else m->match(src, actors);
	// v24c: menu de opciones (solo presentacion). Personajes ORIGINALES: ningun actor se sustituye (se pintan sus OBJ nativos).
	if (!m->hd_actors) for (int a = 0; a < 2; ++a) actors[a].ready = false;
	std::vector<std::uint32_t> plane(std::size_t(NATIVE_W) * NATIVE_H);

	// Dueno de cada entrada de la lista: actor y numero de comando, o nada (OBJ ajeno).
	signed char who[256]; unsigned char cmd[256];
	auto assign = [&]() { std::fill(who, who + 256, (signed char)-1);
		for (int a = 0; a < 2; ++a) if (actors[a].ready) for (std::size_t k = 0; k < actors[a].indices.size(); ++k) { who[actors[a].indices[k]] = (signed char)a; cmd[actors[a].indices[k]] = (unsigned char)k; } };
	assign();
	// Una pose cuyos comandos estan separados por OBJ ajenos necesita su mapa de propiedad para
	// repartir el arte entre los tramos y conservar la oclusion original.
	for (int a = 0; a < 2; ++a) if (actors[a].ready) {
		live &l = actors[a]; l.segments = 1;
		for (std::size_t k = 1; k < l.indices.size(); ++k) if (l.indices[k] != l.indices[k - 1] + 1) ++l.segments;
		auto const &p = m->poses[l.pose];
		if (m->force_owner && l.indices.size() > 1) l.segments = int(l.indices.size());
		if (l.segments > 1 && l.cut) { l.ready = false; l.reason = REASON_INTERLEAVED; }      // v23d fase 4: el mapa de propiedad necesita todos los comandos
		else if (l.segments > 1 && !p.owner.ready && !m->build_owner(src, p, l, plane.data())) { l.ready = false; l.reason = REASON_INTERLEAVED; }
	}
	assign();
	for (int a = 0; a < 2; ++a) { result.actor_pose[a] = actors[a].pose; result.actor_reason[a] = actors[a].reason; result.actor_segments[a] = actors[a].ready ? actors[a].segments : 0;
		if (actors[a].pose>=0) { auto const &p=m->poses[actors[a].pose];
			result.actor_anchor_valid[a]=p.anchor_valid;
			result.actor_anchor_y[a]=actors[a].origin_y+p.anchor_y;
		}
		result.actor_origin[a][0] = actors[a].origin_x; result.actor_origin[a][1] = actors[a].origin_y; result.actor_cut[a] = actors[a].ready && actors[a].cut; }

	newer_cache newer;
	m->guard(src, actors, result, newer);
	m->cycle(src, actors, result, newer);

	// ---- Escena: que regiones estan vigentes en este cuadro (firma de celdas + paletas) ----
	std::vector<const region *> active; std::deque<region> moved;      // moved (v27): copias desplazadas de este cuadro (obj_sway)
	std::vector<int> active_level;      // nivel de brillo CPS1 (0..15) con el que se pinta cada region vigente; 15 = tal cual
	bool scene_context = false, screen_context = false;
	if (!m->regions.empty() && src.tilemap_cell) {
		auto ram8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
		auto ram16 = [&ram8](std::uint32_t a) { return (ram8(a) << 8) | ram8(a + 1); };
		int mode = ram16(0xff8008), sub = ram16(0xff800c); unsigned bits = 0;
		for (int layer : src.layer_order) if (layer >= 0 && layer < 4) bits |= 1u << layer;
		screen_context = bits == 15;      // regiones de pantalla: las cuatro capas presentes; lo demas lo decide la firma
		scene_context = bits == 15 && ram16(0xff8000) == 2 && ram16(0xff8004) == 4 && ((mode == 8 && sub == 4) || (mode == 10 && sub == 0) || mode == 12 || mode == 14 || mode == 16 || (mode == 18 && sub <= 4));      // hito 19: fundidos de fin de asalto; v23c: + fin de pelea (0x12/0-4)
		scene_context = scene_context || (bits == 15 && attract_fight_phase(ram16));      // v23c: demo
		scene_context = scene_context || (bits == 15 && challenger_freeze(ram8));      // v25j: retador
		scene_context = scene_context || (bits == 15 && fight_lost_fade(ram16));      // v25f: fundido de fin de pelea al perder (FF8004 = 8)
		scene_context = scene_context || (bits == 15 && m->stage_screens && stage_screen(ram16));      // v23d: ranking (escenario de Ryu)
		scene_context = scene_context || (bits == 15 && fight_won_fade(ram8));      // v25s: fundido de la ultima pelea ganada
		scene_context = scene_context || (bits == 15 && prologue_winner(ram8) >= 0);      // FINALES-HD 0045: escenario de pelea en el prologo de un final
	}
	auto rd16 = [&src](unsigned a) { return (int(src.ram8(src.user,a)) << 8) | src.ram8(src.user,a+1); };
	int screen_g = rd16(0xff8000), screen_r = rd16(0xff8004), screen_mode = rd16(0xff8008);
	bool frozen = challenger_freeze([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); });      // v25j: retador
	bool over_fade = gameover_fade([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); });      // v25x
	bool post_context = frozen || over_fade || (screen_g == 2 && ((screen_r == 4 && screen_mode == 18) || screen_r == 8 || screen_r == 10));
	if (scene_context || screen_context || post_context) for (auto const &r : m->regions) {
		bool context = r.any_context ? screen_context : scene_context;
		if (r.ram_context == 1) context = frozen || (screen_g == 2 && ((screen_r == 4 && screen_mode == 18) || (screen_r == 8 && screen_mode >= 4 && screen_mode <= 10)));
		if (r.ram_context == 2) context = screen_g == 2 && screen_r == 8 && screen_mode >= 12;
		if (r.ram_context == 3) context = over_fade || (screen_g == 2 && screen_r == 10);
		if (!r.ram_states.empty()) context = screen_guard(src,r.ram_states,r.ram_values);
		else if (!r.ram_values.empty()) context = context && screen_guard(src,r.ram_states,r.ram_values);
		if (context && !r.clock_ranges.empty()) context = clock_guard(src,r);      // v25t: animacion de los jefes en la cuenta de Continue
		if (!context || !src.layers[r.layer].enabled || !src.layers[r.layer].period) continue;
		int ox = 0, oy = 0; bool ok = screen_objects(src,r,ox,oy); int level = 15;
		// Las variantes de una misma region (mismo id hasta la '/') son excluyentes: gana la primera que
		// casa. Regiones distintas pueden solaparse; se pintan en el orden del paquete.
		std::string group = r.id.substr(0, r.id.find('/'));
		for (auto other : active) if (other->layer == r.layer && other->id.substr(0, other->id.find('/')) == group) ok = false;
		for (std::size_t i = 0; ok && i < r.cells.size(); ++i) { std::uint16_t code = 0, attr = 0;
			ok = src.tilemap_cell(src.user, r.cells[i].layer, r.cells[i].col, r.cells[i].row, code, attr) && code == r.cells[i].code && attr == r.cells[i].attr; }
		// palette_follow: el juego funde estas pantallas bajando el nibble de brillo de TODAS las entradas a la vez.
		// Se acepta la paleta de referencia con cualquier nivel de brillo, siempre que sea el mismo en todas las
		// entradas de todas las filas de la region y el RGB de 12 bits sea identico; el arte se pinta con ese nivel
		// (misma formula entera que el hardware). Cualquier otra diferencia (parpadeo, otra paleta) -> original.
		// Hito 12: TODAS las regiones siguen el fundido (antes solo las de palette_follow): ver palette_at_level.
		level = -1;
		for (std::size_t g = 0; ok && g < r.palettes.size(); ++g) { int page = r.palettes[g].row / 32;
			ok = ((src.palette_valid_pages >> page) & 1) && palette_at_level(src.palette_raw + r.palettes[g].row * 16, r.palettes[g].pens, level); }
		if (level < 0) level = 15;
		// Carga por pelea: la firma casa pero el arte de la escena no esta (entero) en memoria -> se pide y,
		// mientras llega, esa region se ve original.
		if (ok && r.art->scene >= 0 && (!(r.art->ready || r.art->lit_have) || m->scene_pending[r.art->scene] > 0)) {
			if (r.art->scr) { if (!r.art->ready && !r.art->failed && !r.art->asked) { r.art->asked = true; m->scr_ask = true; } }      // v25v FASE 1: se pide solo esa textura
			else if (!r.art->failed && !((m->scene_requests >> r.art->scene) & 1)) { m->scene_requests |= 1u << r.art->scene; m->poke(); m->wake.notify_all(); }
			ok = false; }
		if (ok && !(r.art->ready || r.art->lit_have)) ok = false;
		if (ok && (ox || oy)) { moved.push_back(r); auto &q = moved.back(); q.world.x0 += ox; q.world.x1 += ox; q.world.y0 += oy; q.world.y1 += oy; q.cx0 += ox; q.cy0 += oy; }      // v27
		if (ok) { active.push_back(ox || oy ? &moved.back() : &r); active_level.push_back(level); }
	}
	// v23d: ESCENAS POR MAYORIA DE CELDAS. El juego no reescribe todas las teselas de una animacion de fondo en el mismo cuadro
	// (medido por ESCENARIOS en Chun-Li: lavandera 1->0 con 2 teselas nuevas y 5 viejas durante 1 cuadro); en ese cuadro intermedio
	// ninguna variante casa entera y la region desaparecia (se veia el original). Tambien un estado de animacion SIN variante en el
	// paquete (radio de Guile, V23-R25: 2 de sus 22 celdas cambian en la mitad de los cuadros) dejaba la region en original.
	// Si un grupo (regiones de ESCENARIO: sin context any ni ram_context) no tiene ninguna exacta en este cuadro, se pinta la
	// variante que casa en la mayoria de sus celdas: con 2 o mas variantes >= majority_pct % (60) y cada celda que no casa debe
	// ser la de otra variante del grupo en esa celda (si no, es un estado sin arte: Honda, figura de la pared, 3a pose con 15/21
	// celdas por las 12 anclas del sol comunes -> se queda en original como en la v23c); con UNA sola variante (no hay con que
	// comparar) >= majority_single_pct % (85). Solo en el contexto de escenario (pelea/demo/fundidos): ahi el mapa del escenario
	// solo cambia por sus animaciones; otro escenario casa ~0 %.
	// v26a: TESELA A MEDIO ESCRIBIR. El 68000 escribe cada tesela en dos palabras (codigo y luego atributo) y el cuadro puede cortar entre
	// las dos: codigo del dibujo nuevo con el atributo del viejo (medido en Chun-Li: carniceros, celda 33,56, 1 cuadro). No es la tesela de
	// ninguna variante y el grupo entero desaparecia ese cuadro. Se admite UNA por variante, y solo si su codigo y su atributo son, cada
	// uno, los de alguna variante del grupo en esa misma celda. No cuenta como celda casada.
	// Paletas, arte en memoria y carga de la escena: las mismas reglas que la exacta.
	// Mejor proporcion de celdas casadas; empate -> mas celdas casadas; empate -> la primera del paquete (determinista).
	// Si alguna variante casa entera pero no se puede pintar (paleta, arte), el grupo queda como en la v23c. Funcion pura del
	// cuadro: no recuerda el estado anterior (rollback). majority_pct = 0 -> exactamente el comportamiento v23c.
	if (m->majority_pct > 0 && scene_context && moved.empty() && src.tilemap_cell && !m->groups.empty()) {
		std::vector<char> won(m->groups.size(), 0);
		for (auto a : active) if (a->group >= 0) won[std::size_t(a->group)] = 1;
		std::vector<std::pair<int, int>> extra;      // {indice de region, nivel de brillo}
		for (std::size_t g = 0; g < m->groups.size(); ++g) {
			auto const &members = m->groups[g];
			if (won[g]) continue;
			int best = -1, best_hits = 0, best_cells = 1, best_level = 15; bool exact_seen = false;
			bool single = members.size() < 2; int pct = single ? std::max(m->majority_pct, m->majority_single_pct) : m->majority_pct;
			for (int index : members) { auto const &r = m->regions[std::size_t(index)];
				if (r.any_context || r.ram_context || !src.layers[r.layer].enabled || !src.layers[r.layer].period || r.cells.empty()) continue;
				int cells = int(r.cells.size()), need = (cells * pct + 99) / 100, hits = 0, misses = 0; bool ok = true, half = false;
				for (int i = 0; ok && i < cells; ++i) { auto const &c = r.cells[std::size_t(i)]; std::uint16_t code = 0, attr = 0;
					if (!src.tilemap_cell(src.user, c.layer, c.col, c.row, code, attr)) { ok = false; break; }
					if (code == c.code && attr == c.attr) { ++hits; continue; }
					if (++misses > cells - need) { ok = false; break; }      // ya no puede llegar al umbral
					if (single) continue;
					// Con varias variantes, la tesela que no casa debe ser la de OTRA variante del grupo en esa misma celda (mezcla de
					// estados de la animacion). Una tesela desconocida (tercer estado sin arte, otra cosa) descarta la variante: las
					// celdas comunes a todas (anclas del escenario) no bastan para pintar un estado que no esta.
					bool other = false, code_in = code == c.code, attr_in = attr == c.attr;
					for (int j : members) { if (j == index) continue; auto const &oc = m->regions[std::size_t(j)].cells; const cell_ref *x = nullptr;
						if (std::size_t(i) < oc.size() && oc[std::size_t(i)].layer == c.layer && oc[std::size_t(i)].col == c.col && oc[std::size_t(i)].row == c.row) x = &oc[std::size_t(i)];      // misma lista de posiciones
						else for (auto const &o : oc) if (o.layer == c.layer && o.col == c.col && o.row == c.row) { x = &o; break; }
						if (!x) continue;
						if (x->code == code && x->attr == attr) { other = true; break; }
						code_in = code_in || x->code == code; attr_in = attr_in || x->attr == attr; }
					if (!other && !half && code_in && attr_in) half = other = true;      // v26a: tesela a medio escribir
					ok = other; }
				if (!ok) continue;
				if (hits == cells) { exact_seen = true; continue; }      // exacta que no se pudo pintar: el grupo queda como en la v23c
				if (hits < need) continue;
				int level = -1;
				for (std::size_t q = 0; ok && q < r.palettes.size(); ++q) { int page = r.palettes[q].row / 32;
					ok = ((src.palette_valid_pages >> page) & 1) && palette_at_level(src.palette_raw + r.palettes[q].row * 16, r.palettes[q].pens, level); }
				if (!ok || !(r.art->ready || r.art->lit_have) || (r.art->scene >= 0 && m->scene_pending[std::size_t(r.art->scene)] > 0)) continue;
				std::int64_t mine = std::int64_t(hits) * best_cells, theirs = std::int64_t(best_hits) * cells;
				if (best < 0 || mine > theirs || (mine == theirs && hits > best_hits)) { best = index; best_hits = hits; best_cells = cells; best_level = level < 0 ? 15 : level; }
			}
			if (best >= 0 && !exact_seen) extra.push_back(std::make_pair(best, best_level));
		}
		if (!extra.empty()) {      // se pintan en el orden del paquete, como las exactas
			for (std::size_t k = 0; k < active.size(); ++k) extra.push_back(std::make_pair(int(active[k] - &m->regions[0]), active_level[k]));
			result.scene_majority = int(extra.size() - active.size());
			std::sort(extra.begin(), extra.end());
			active.clear(); active_level.clear();
			for (auto const &e : extra) { active.push_back(&m->regions[std::size_t(e.first)]); active_level.push_back(e.second); }
		}
	}
	result.scene_regions = int(active.size());
	for (auto r : active) if (r->ram_context) { result.screen_contexts |= 1u << (r->ram_context-1); result.screen_gray = std::max(result.screen_gray,r->desaturate); }
	// OBJ de escena de las escenas vigentes (despues de los actores: nunca les quitan una entrada)
	short prop_of[256]; std::vector<prop_instance> instances;
	m->match_props(src, active, who, prop_of, instances);
	if (m->scr_ask) { m->scr_ask = false; m->recount(); m->poke(); m->wake.notify_all(); }      // v25v FASE 1
	m->match_shadows(src, active, who, prop_of, instances, plane.data());
	// v27 globo: el mapa de la seleccion lo sustituye la escena del globo (sf2hd_globo_draw.h). Se retira su region, sus banderas, marcos y avioncito; lo demas queda con alfa.
	const region *mapa = nullptr;
	if (src.view_plane == 3) for (std::size_t k = 0; k < active.size(); ++k) if (active[k]->id == "map" && active[k]->any_context) { mapa = active[k]; result.map_out = true; result.map_level = active_level[k]; }
	auto map_prop = [&](const prop_instance &inst) { if (!mapa || inst.shadow || !inst.p || inst.p->scene != mapa->scene) return false;
		for (const char *id : { "map-flag", "map-bracket", "map-plane", "map-x-" }) if (inst.p->id.compare(0, std::strlen(id), id) == 0) return true; return false; };
	// v24c: menu de opciones. Personajes ORIGINALES: los efectos de personaje (Hadouken...) se pintan nativos (sus luces se
	// siguen calculando con la instancia reconocida). Fondos ORIGINALES: las regiones del escenario de pelea, sus OBJ de fondo
	// (cajas, cupula, deriva) y las sombras HD se pintan nativos; el HUD HD (textos y marcador del escenario) se conserva.
	auto stage_region = [](const region &r) { return !r.any_context && !r.ram_context && r.ram_states.empty(); };
	std::vector<char> prop_native(instances.size(), 0);
	if (!m->hd_actors || !m->hd_stage) for (std::size_t k = 0; k < instances.size(); ++k) { auto const &inst = instances[k];
		bool fx = inst.p && inst.p->any_scene && inst.p->art && inst.p->art->chars;
		bool hud = false;
		if (inst.p && inst.first >= 0 && inst.first < src.obj_count) { auto const &o = src.objs[inst.first]; int y = int(o.y & 511); if (y >= 256) y -= 512; y -= 16; int row = o.attr & 31;
			hud = row >= 12 && row <= 15 && (y < 56 || y >= 208 || o.code >= 0x8000); }
		bool background = inst.shadow || (inst.p && !inst.p->any_scene && !hud);
		if ((!m->hd_actors && fx) || (!m->hd_stage && background)) prop_native[k] = 1; }
	for (int i = 0; i < src.obj_count; ++i) if (prop_of[i] >= 0 && prop_native[std::size_t(prop_of[i])]) prop_of[i] = -1;
	for (auto const &inst : instances) result.scene_props += inst.valid;
	for (auto const &inst : instances) if (inst.shadow && inst.valid && result.shadows < 4) { int k = result.shadows++;      // hito 17: informe
		for (int q = 0; q < 8; ++q) result.shadow_box[k][q] = inst.box[q];
		result.shadow_entries[k] = inst.count; result.shadow_code[k] = src.objs[inst.first].code; result.shadow_attr[k] = src.objs[inst.first].attr; }
	// ---- v24 LUZ: escena iluminada vigente en este cuadro? (paquete de luz cargado + cielo y Scroll2 de su escena reconocidos).
	// Entonces la GPU pinta las capas 1 y 2 y la valla; aqui se compone lo demas con alfa y se describe el cuadro (lit_packet).
	const light_config *lc = nullptr;
	bool lit = !m->lights.empty() && src.lit_aux && src.lit_packet && src.view_plane != 2 && !src.view_native && scene_context && m->hd_stage
		&& prologue_winner([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }) != 4;      // v25s: el prologo de Ken recorta el bano con franjas negras; la luz (rayos, agua, reflejos) las pintaba      // v24c: la luz necesita fondos HD
	const region *lit_s1 = nullptr, *lit_s2 = nullptr, *lit_fence = nullptr; int lit_level = 15;
	if (lit) {      // v24f: el paquete de luz cuya escena esta vigente (Scroll2 reconocido; y Scroll1 si la GPU lo pinta)
		lit = false;
		for (auto const &cfg : m->lights) { if (!cfg || !cfg->on) continue;
			const region *s1 = nullptr, *s2 = nullptr, *fe = nullptr; int lv = 15;
			for (std::size_t k = 0; k < active.size(); ++k) { auto r = active[k]; if (r->scene != cfg->scene) continue;
				if (r->layer == 2 && !s2) { s2 = r; lv = active_level[k]; }
				if (r->layer == 1 && !s1) s1 = r;
				if (r->layer == 3 && !fe) for (auto const &h : cfg->hide_regions) if (r->id.compare(0, h.size(), h) == 0) fe = r; }
			if (s2 && (s1 || !(cfg->gpu_layers & 2u))) { lc = cfg.get(); lit = true; lit_s1 = s1; lit_s2 = s2; lit_fence = fe; lit_level = lv; break; }
		}
	}
	if (src.lit_packet) *src.lit_packet = light_packet();
	bool aux = lit;      // esta pasada escribe material y normales
	// v24q: reflejo planar: color del escenario debajo de lo que no es escenario (se guarda la primera vez que algo lo tapa)
	out.behind = lit && lc && lc->refl.on && src.lit_behind;
	auto lit_hidden_region = [&](const region &r) { if (!lit || r.scene != lc->scene) return false; if ((lc->gpu_layers >> r.layer) & 1u) return true;
		for (auto const &h : lc->hide_regions) if (r.id.compare(0, h.size(), h) == 0) return true; return false; };
	auto lit_hidden_prop = [&](const prop &p) { if (!lit || p.scene != lc->scene) return false; for (auto const &h : lc->hide_props) if (p.id == h) return true; return false; };
	// v24f: sustitucion de textura con la luz encendida (escenario de noche, fuego violeta): mismo tamano y metadatos.
	auto ovr = [&](const texture *t) -> const texture * {
		if (!lit || !lc || !t || lc->overrides.empty()) return t;
		auto it = lc->overrides.find(light_key(t->path)); if (it == lc->overrides.end()) return t;
		auto &slot = m->ovr_cache[it->first];
		if (!slot) { auto const &o = *it->second; if (o.w != t->width || o.h != t->height || o.px.size() != std::size_t(o.w) * o.h) return t;
			slot = std::make_shared<texture>(); slot->argb.swap(o.px); slot->width = o.w; slot->height = o.h; slot->path = t->path;
			slot->cx = t->cx; slot->cy = t->cy; slot->full_w = t->full_w; slot->full_h = t->full_h; finish_texture(*slot); slot->ready = true; m->store_subst(*slot); }
		return (slot->width == t->width && slot->height == t->height) ? slot.get() : t; };
	// v24x: sustitucion de una REGION de escenario mas alta que su original (mismo ancho, alto + k filas nativas): se dibuja anclada abajo,
	// con el lienzo extendido k filas hacia arriba (bailaoras de Vega: un dibujo por combinacion que incluye la fila de las manos).
	// ext = k (0 si es del mismo tamano). Solo regiones; poses y props siguen exigiendo el mismo tamano (ovr).
	auto ovr_region = [&](const texture *t, int &ext) -> const texture * {
		ext = 0; if (!lit || !lc || !t || lc->overrides.empty()) return t;
		auto it = lc->overrides.find(light_key(t->path)); if (it == lc->overrides.end()) return t;
		auto &slot = m->ovr_cache[it->first];
		if (!slot) { auto const &o = *it->second; bool tall = o.w == t->width && o.h > t->height && (o.h - t->height) % SCALE == 0;
			if ((o.w != t->width || o.h != t->height) && !tall) return t; if (o.px.size() != std::size_t(o.w) * o.h) return t;
			slot = std::make_shared<texture>(); slot->argb.swap(o.px); slot->width = o.w; slot->height = o.h; slot->path = t->path;
			slot->cx = t->cx; slot->cy = t->cy; slot->full_w = t->full_w; slot->full_h = t->full_h; finish_texture(*slot); slot->ready = true; m->store_subst(*slot); }
		if (slot->width != t->width || slot->height < t->height || (slot->height - t->height) % SCALE) return t;
		ext = (slot->height - t->height) / SCALE; return slot.get(); };
	// v24u: atacante de un efecto = el personaje del jugador MAS LEJANO al efecto (la victima es el mas cercano). Sin estado: RAM.
	auto attacker_of = [&](const prop_instance &inst) -> int {
		if (!src.ram8) return -1; auto r8 = [&](std::uint32_t a) { return int(src.ram8(src.user, a)); };
		auto r16s = [&](std::uint32_t a) { return int(std::int16_t((r8(a) << 8) | r8(a + 1))); };
		int cam = r16s(0xff8bc4); double ix = inst.cx > 0 ? inst.cx / SCALE : double(inst.x0 + 16);
		double d1 = std::fabs(double(r16s(0xff83c4) - cam) - ix), d2 = std::fabs(double(r16s(0xff86c4) - cam) - ix);
		return r8(d1 <= d2 ? 0xff894fu : 0xff864fu); };
	auto variant_of = [&](const prop_instance &inst) -> const light_config::fx_variant * {
		const light_config *vc = lit ? lc : nullptr;      // v28b: el estallido ROJO vale tambien sin luz (creditos, luz apagada); la tabla es la misma en todos los paquetes
		if (!lit && !m->lights.empty()) vc = m->lights.front().get();
		if (!vc || vc->variants.empty() || !inst.p || !inst.p->art) return nullptr;
		auto it = vc->variants.find(light_key(inst.p->art->path)); if (it == vc->variants.end()) return nullptr;
		const fx::nota *nt = src.ram8 ? fx::nota_en([&](std::uint32_t a) { return int(src.ram8(src.user, a)); }, src.proy_notas, inst.cx > 0 ? inst.cx / SCALE : double(inst.x0 + 16), inst.flip) : nullptr;      // v30h: en un choque el atacante no es el mas lejano
		int who = nt ? nt->ch : attacker_of(inst);
		for (auto const &v : it->second) {
			if (!v.rojo) { if (lit && who == v.attacker) return &v; continue; }
			if (who < 0) continue; auto r8 = [&](std::uint32_t a) { return int(src.ram8(src.user, a)); };      // Hadouken rojo
			if (fx::creditos_ryu(r8) || (nt ? nt->rojo : fx::impacto_rojo(r8, (inst.cx > 0 ? inst.cx / SCALE : double(inst.x0 + 16)), src.proy_azules, src.proy_viejas))) return &v; }
		return nullptr; };
	auto var_tex = [&](const prop_instance &inst, const texture *t) -> const texture * {
		auto v = variant_of(inst); if (!v || !v->tex || !t) return t;
		auto &slot = m->ovr_cache[v->key];
		if (!slot) { auto const &o = *v->tex; if (o.w != t->width || o.h != t->height || o.px.size() != std::size_t(o.w) * o.h) return t;
			slot = std::make_shared<texture>(); slot->argb = o.px; slot->width = o.w; slot->height = o.h; slot->path = v->key;
			slot->cx = t->cx; slot->cy = t->cy; slot->full_w = t->full_w; slot->full_h = t->full_h; finish_texture(*slot); slot->ready = true; m->store_subst(*slot); }
		return (slot->width == t->width && slot->height == t->height) ? slot.get() : t; };
	auto lit_normals = [&](const texture *t) -> const normal_map * { if (!lc || !t) return nullptr; auto it = lc->normals.find(light_key(t->path)); return it == lc->normals.end() ? nullptr : it->second.get(); };
	// v24p2: escenarios del sombreador generico (gpu_layers 0) sin poderes en el cuadro: la GPU no usa las normales de las capas del
	// escenario (solo las ilumina un poder), asi que su aux lleva solo el material (relleno rapido). Misma imagen; -6 ms en el mercado.
	bool stage_flat = false;      // se decide tras describir el cuadro (luces de poderes)
	out.skip_unlit = lit && lc && lc->fighters_only;      // v24i (ver frame_cmds)
	// v24m: Niveles del fondo y del publico (luz encendida): se aplican al texel ANTES de mezclarlo, antes de los luchadores
	const std::uint8_t *bglut = (lit && lc && lc->niveles) ? lc->niveles_lut : nullptr; out.levels = bglut;
	// Posicion de mundo de un pixel de pantalla en una capa: scroll efectivo y rowscroll por linea
	// de ESTE cuadro, con precision de 1 px nativo. raw_x no aplica la mascara de periodo.
	// 0038: HUD SF2CE = OBJ de interfaz en filas 12..15, fuera del campo.
	// Scroll1 TAMBIEN contiene mundo (p. ej. cielo de Ryu): todas las capas tile quedan en el mundo.
	// Los luchadores reconocidos siempre pertenecen al mundo, incluso al saltar sobre el HUD.
	auto hud_obj = [&](int i) {
		if (who[i] >= 0) return false;
		auto const &o = src.objs[i]; int y = int(o.y & 511); if (y >= 256) y -= 512; y -= 16;
		int row = o.attr & 31;
		// 0038c: glifos de interfaz SF2CE 0x8000..FFFF también en el centro:
		// ROUND/FIGHT/YOU WIN y TIME/VITAL/BONUS. Los FX 0x0xxx (p.ej.
		// Tiger/impactos con fila 15) siguen siendo mundo. Evita partir el HUD.
		if (row == 0 && y < 56 && ((o.code >= 0x8118 && o.code <= 0x8126) || (o.code >= 0x8138 && o.code <= 0x813e))) return true;      // v29: rotulos de esquina (GAME OVER, INSERT COIN, PUSH START); en 16:9 se iban con el escenario, fuera de la pantalla
		return row >= 12 && row <= 15 && (y < 56 || y >= 208 || o.code >= 0x8000);
	};
	int view = src.view_plane == 3 ? 0 : src.view_plane;      // 0 completa, 1 mundo, 2 marcador
	auto keep_obj = [&](int i) { return !view || hud_obj(i) == (view == 2); };
	const texture *actor_art[2] = { actors[0].art, actors[1].art };      // v25w: la del paquete (la que tendra la tarjeta)
	for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art) actors[a].art = m->tinted(actors[a].art, &out.keep);      // v25v
	// 0038c: cajas del arte del cuadro actual, sin historial ni escrituras RAM.
	for (int a=0; a<2; ++a) if (actors[a].ready && actors[a].art) {
		auto const &l=actors[a]; auto const &p=m->poses[l.pose]; auto const &art=*l.art;
		int x=l.origin_x*SCALE+l.cox+(p.flip ? art.full_w-art.cx-art.width : art.cx);
		int y=l.origin_y*SCALE+l.coy+(p.flip_v ? art.full_h-art.cy-art.height : art.cy);
		result.actor_box_hd[a][0]=x; result.actor_box_hd[a][1]=y;
		result.actor_box_hd[a][2]=x+art.width; result.actor_box_hd[a][3]=y+art.height;
	}
	// ---- v25w FASE 2: ayudas para llenar la lista ----
	auto open_cmd = [&out](cmd_kind kind, cmd_owner owner) -> draw_cmd & { out.cmds.emplace_back(); auto &c = out.cmds.back(); c.kind = kind; c.owner = owner; c.first = std::uint32_t(out.rects.size()); return c; };
	auto close_cmd = [&out](int w, int h) { auto &c = out.cmds.back(); c.rects = std::uint32_t(out.rects.size()) - c.first;      // w x h: marco en el que se espeja
		if (!c.rects) { out.cmds.pop_back(); return; }
		if (c.flip_x || c.flip_y) for (std::size_t k = c.first; k < out.rects.size(); ++k) { auto &r = out.rects[k]; if (c.flip_x) r.sx = std::int16_t(w - r.sx - r.sw); if (c.flip_y) r.sy = std::int16_t(h - r.sy - r.sh); } };
	// PARCHE: lo que queda en plane dentro de [x0,x1) x [y0,y1), recortado a su caja con pixeles.
	auto native_patch = [&](int x0, int y0, int x1, int y1, bool scenery, unsigned nmat = MAT_UNLIT) { prof_scope ps_(5);
		int bx0 = x1, bx1 = x0, by0 = y1, by1 = y0;
		for (int y = y0; y < y1; ++y) { const std::uint32_t *row = &plane[std::size_t(y) * NATIVE_W]; int a = x0, b = x1;
			while (a < b && !(row[a] >> 24)) ++a; if (a == b) continue; while (!(row[b - 1] >> 24)) --b;
			bx0 = std::min(bx0, a); bx1 = std::max(bx1, b); by0 = std::min(by0, y); by1 = y + 1; }
		if (bx0 >= bx1) return;
		auto &c = open_cmd(CMD_NATIVE, scenery ? OWN_SCENE : OWN_PROP); c.scenery = scenery; c.mat = std::uint8_t(nmat); c.x = bx0; c.y = by0; c.w = bx1 - bx0; c.h = by1 - by0; c.data = std::uint32_t(out.pixels.size());
		for (int y = by0; y < by1; ++y) { const std::uint32_t *row = &plane[std::size_t(y) * NATIVE_W]; out.pixels.insert(out.pixels.end(), row + bx0, row + bx1); } };
	auto open_pass = [&](bool hud, bool material) -> cmd_pass & { auto &p = out.pass[out.passes++]; p.first = std::uint32_t(out.cmds.size()); p.hud = hud; p.aux = material; p.alpha = hud || lit || src.view_plane == 2 || mapa;
		p.clear = p.alpha ? 0u : src.backdrop_argb | 0xff000000u; p.touch = (hud || src.view_plane == 2) && src.view_hud_rows; return p; };
	// Planos nativos separados con EXACTAMENTE la misma clasificacion mundo/HUD.
	// Solo se solicitan durante HD<->ORIGINAL mientras el zoom vuelve suavemente a 1.
	if (src.view_native && src.view_plane) {
		auto &pass = open_pass(false, false); pass.touch = false;
		auto add=[&](int kind,int a,int b) {
			if(!src.render_plane(src.user,kind,a,b,plane.data())) return false;
			native_patch(0,0,NATIVE_W,NATIVE_H,true); return true;
		};
		for(int n=0;n<4;++n) {
			int layer=src.layer_order[n]; if(layer<0) continue;
			if(layer>0) { if(src.view_plane!=2 && !add(PLANE_TILE,layer,0)) return false; continue; }
			for(int i=src.obj_count-1;i>=0;) {
				if(!keep_obj(i)) {--i;continue;} int j=i; while(j>0 && keep_obj(j-1)) --j;
				if(!add(PLANE_OBJ_RANGE,j,i)) return false; i=j-1;
			}
			if(n>0 && src.layer_order[n-1]>0 && src.view_plane!=2 && !add(PLANE_TILE_HIGH,src.layer_order[n-1],0)) return false;
		}
		pass.count=std::uint32_t(out.cmds.size())-pass.first; return true;
	}
	auto raw_x = [&src](int layer, int sx, int sy) { auto const &g = src.layers[layer];
		int rows = g.rowscroll ? int(g.rowscroll[(g.rowscroll_start + sy) & 1023]) : 0; return sx + g.scroll_x + rows; };
	auto world_y = [&src](int layer, int sy) { auto const &g = src.layers[layer]; return (sy + g.scroll_y) & (g.period - 1); };
	// v24n: zona de sombra del piso. Region de la mascara (activa en este cuadro) y muestreo: media en +-half px nativos de x y
	// +-1 px de la fila, en el marco de la textura de la region (scroll y rowscroll REALES de este cuadro).
	const region *zona_r = nullptr;
	if (lit && lc && lc->zona.on) for (auto r : active) if (r->id == lc->zona.region && r->scene == lc->scene) { zona_r = r; break; }
	auto zona_sample = [&](double sx, int sy, int half) -> float {
		if (!zona_r || sy < 0 || sy >= NATIVE_H) return 0.0f;
		auto const &z = lc->zona; int period = src.layers[zona_r->layer].period; if (!period) return 0.0f;
		int ty = (world_y(zona_r->layer, sy) - zona_r->cy0) & (period - 1);
		if (zona_r->clamp_y) { if (ty >= period / 2) ty = 0; else if (ty >= zona_r->ch) ty = zona_r->ch - 1; }
		int isx = int(std::floor(sx)); double u0 = (raw_x(zona_r->layer, isx, sy) - zona_r->cx0 + (sx - isx)) * SCALE;
		int v = ty * SCALE + SCALE / 2; double sum = 0; int n = 0;
		for (int dv = -SCALE; dv <= SCALE; dv += 2) { int vv = v + dv; if (vv < 0 || vv >= z.h) continue;
			for (int du = -half * SCALE; du <= half * SCALE; du += 2) { int uu = int(u0) + du; uu = uu < 0 ? 0 : (uu >= z.w ? z.w - 1 : uu); sum += z.mask[std::size_t(vv) * z.w + uu]; ++n; } }
		return n ? float(sum / n / 255.0) : 0.0f; };
	// ---- v24 LUZ: descripcion del cuadro para la GPU (todo del cuadro actual) ----
	if (lit) {
		auto &pk = *src.lit_packet; pk.valid = true; pk.level = lit_level;
		auto signed_wrap = [](int v, int period) { v &= period - 1; return v >= period / 2 ? v - period : v; };
		pk.pack = lc->pack;
		if (lit_s1) { pk.s1x = raw_x(1, 0, 0) - lit_s1->cx0; pk.s1y = signed_wrap(world_y(1, 0) - lit_s1->cy0, src.layers[1].period); }
		pk.s2y = signed_wrap(world_y(2, 0) - lit_s2->cy0, src.layers[2].period);
		int fx0 = lit_fence ? lit_fence->cx0 : lc->fence_x, fy0 = lit_fence ? lit_fence->cy0 : lc->fence_y;
		if (src.layers[3].period) { pk.s3x = signed_wrap(raw_x(3, 0, 0) - fx0, src.layers[3].period); pk.s3y = signed_wrap(world_y(3, 0) - fy0, src.layers[3].period); }
		for (int y = 0; y < NATIVE_H; ++y) pk.s2_row[y] = float(raw_x(2, 0, y) - lit_s2->cx0);
		// v24q: reflejo planar: donde cae la textura de la region del piso en cada fila (igual que locate_row/locate al pintarla)
		if (lc->refl.on) { const region *rr = nullptr; for (auto r : active) if (r->id == lc->refl.region && r->scene == lc->scene) { rr = r; break; }
			if (rr && src.layers[rr->layer].period) { int period = src.layers[rr->layer].period; pk.refl_ok = true; pk.refl_period = period; pk.refl_wrap = rr->wrap ? 1 : 0; pk.refl_ys = HD_H;
				for (int y = 0; y < NATIVE_H; ++y) { int ty = (world_y(rr->layer, y) - rr->cy0) & (period - 1); bool in = true;
					if (rr->clamp_y) { if (ty >= period / 2) ty = 0; else if (ty >= rr->ch) ty = rr->ch - 1; } else in = ty < rr->ch;
					int x = raw_x(rr->layer, 0, y) - rr->cx0; if (rr->wrap) x &= period - 1;
					pk.refl_rows[y][0] = float(x); pk.refl_rows[y][1] = float(ty); pk.refl_rows[y][2] = in ? 1.0f : 0.0f;
					if (in && pk.refl_ys == HD_H && ty * SCALE + SCALE - 1 >= lc->refl.floor_v) pk.refl_ys = y * SCALE + std::max(0, lc->refl.floor_v - ty * SCALE); } } }
		for (auto const &inst : instances) if (inst.valid && inst.p && !inst.shadow && lit_hidden_prop(*inst.p)) { int k = inst.p->id == lc->hide_props.front() ? 0 : 1; pk.hidden_x[k] = inst.x0; }      // diagnostico
		for (auto const &inst : instances) if (inst.valid && inst.shadow) pk.ground_y = std::max(pk.ground_y, float(inst.cy));      // v24f: suelo para el reflejo
		// v24h: eje del reflejo de cada luchador = su linea de plantas (la misma que la sombra de contacto), si esta en el suelo
		for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art && actors[a].pose >= 0) {
			auto const &fart = *actors[a].art; auto const &fp = m->poses[actors[a].pose]; int const *b = result.actor_box_hd[a];
			int sole = -1, r0 = fart.height * 55 / 100;
			for (int r = fart.height - 1; r >= r0 && sole < 0; --r) { int sy = fp.flip_v ? fart.height - 1 - r : r; const std::uint32_t *row = fart.mask() + std::size_t(sy) * fart.width;
				for (int c = 0; c < fart.width; ++c) if ((row[c] >> 24) >= 128) { sole = r; break; } }
			if (sole < 0) continue;
			double ys = b[1] + sole + 1.0; pk.sole_y[a] = float(ys);
			const prop_instance *sh = nullptr; double best = 1e9;
			for (auto const &inst : instances) if (inst.valid && inst.shadow && b[2] > inst.cx - inst.rx && b[0] < inst.cx + inst.rx) { double dc = std::fabs(0.5 * (b[0] + b[2]) - inst.cx); if (dc < best) { best = dc; sh = &inst; } }
			pk.grounded[a] = sh ? float(std::min(1.0, std::max(0.0, 1.0 - std::max(0.0, (sh->cy - 0.5 * sh->ry) - ys) / 36.0))) : 0.0f;
		}
		for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art) { pk.actor_on[a] = true; for (int q = 0; q < 4; ++q) pk.actor_box[a][q] = result.actor_box_hd[a][q]; }
		// v24n: zona de sombra en los pies: x = centro de su sombra de contacto (sigue a los pies tambien en el aire), o de su caja
		pk.shade_s[0] = pk.shade_s[1] = 0.0f;
		if (zona_r) for (int a = 0; a < 2; ++a) if (pk.actor_on[a]) { int const *b = pk.actor_box[a]; double fx = 0.5 * (b[0] + b[2]), best = 1e9;
			for (auto const &inst : instances) if (inst.valid && inst.shadow && b[2] > inst.cx - inst.rx && b[0] < inst.cx + inst.rx) { double dc = std::fabs(0.5 * (b[0] + b[2]) - inst.cx); if (dc < best) { best = dc; fx = inst.cx; } }
			pk.shade_s[a] = zona_sample(fx / SCALE, lc->zona.row, lc->zona.half);
			float sl = zona_sample(fx / SCALE - lc->zona.lado_px, lc->zona.row, lc->zona.half), sr = zona_sample(fx / SCALE + lc->zona.lado_px, lc->zona.row, lc->zona.half);
			pk.shade_side[a] = (std::fabs(sl - sr) < lc->zona.lado_umbral || sr < sl) ? 1.0f : -1.0f; }
		// Luces del Hadouken: el sprite HD de efecto que se pinta en este cuadro ES la fuente (plantilla precalculada por textura).
		// Si el efecto no esta en la lista mostrada (parpadeo 2/2 del proyectil), se toma de la lista OBJ mas nueva que lo tenga
		// (la que el hardware mostrara 1 o 2 cuadros despues; dato del cuadro actual, como la fase de guardia).
		pk.fx_box[0] = HD_W; pk.fx_box[1] = HD_H; pk.fx_box[2] = 0; pk.fx_box[3] = 0;
		float best_boost = 0, wsum = 0, wx = 0;
		// v24l: proj_only = solo proyectiles (lista mas nueva cuando en el cuadro ya hay otro efecto, p. ej. la chispa de golpe);
		// *proj cuenta los proyectiles encontrados.
		// v24t: parpadeo sin estado: funcion pura de la textura, su posicion en pantalla (la que dicta la ROM) y el indice de la luz
		auto flick = [](float amount, const std::string &key, int x, int y, int j) {
			if (amount <= 0) return 1.0f;
			std::uint32_t h = 2166136261u; for (char c : key) { h ^= std::uint8_t(c); h *= 16777619u; }
			h ^= std::uint32_t(x) * 73856093u; h ^= std::uint32_t(y) * 19349663u; h ^= std::uint32_t(j + 1) * 83492791u;
			h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
			return 1.0f + amount * (float(h & 0xffff) / 65535.0f - 0.5f); };
		auto add_fx = [&](const std::vector<prop_instance> &list, bool drawn, bool proj_only, int *proj) {
			int found = 0;
			for (auto const &inst : list) {
				if (!inst.valid || !inst.p || inst.shadow || !inst.p->art) continue;
				auto it = lc->fx.find(light_key(inst.p->art->path)); if (it == lc->fx.end()) continue;
				if (auto v = variant_of(inst)) { auto iv = lc->fx.find(v->key); if (iv != lc->fx.end()) it = iv; }      // v24u: luz de la variante (dorada)
				if (proj_only && !it->second.projectile) continue;
				if (proj && it->second.projectile) ++*proj;
				auto const &tp = it->second; auto const &art = *inst.p->art; bool mirror = inst.flip != inst.p->ref_flip;
				int ox = inst.x0 * SCALE + (mirror ? -inst.p->art_dx_hd : inst.p->art_dx_hd), oy = inst.y0 * SCALE + inst.p->art_dy_hd;
				if (tp.kind == 1 && (ox + art.width <= 0 || ox >= HD_W)) continue;      // v24f: copia envuelta del torpedo fuera de pantalla
				++found;
				if (drawn) { pk.fx_box[0] = std::min(pk.fx_box[0], ox); pk.fx_box[1] = std::min(pk.fx_box[1], oy); pk.fx_box[2] = std::max(pk.fx_box[2], ox + art.width); pk.fx_box[3] = std::max(pk.fx_box[3], oy + art.height); }
				float lx0 = 1e9f, lx1 = -1e9f;
				for (auto const &t : tp.lights) { float lx = float(ox) + (mirror ? float(art.width) - t.x : t.x); lx0 = std::min(lx0, lx); lx1 = std::max(lx1, lx); }
				float boost = tp.kind == 1 ? 1.0f : 2.6f;      // v24f: Psycho Crusher sin refuerzo
				if (tp.kind == 1) { int c = -1; for (int q = 0; q < 16; ++q) if (art.chars == (1u << q)) c = q;      // quien lo lanza no se ilumina con su luz
					for (int a = 0; a < 2; ++a) if (actors[a].pose >= 0 && m->poses[actors[a].pose].character == c) pk.emitter = a; }
				if (tp.projectile) {
					int thrower = -1; for (int c = 0; c < 16; ++c) if (art.chars == (1u << c)) thrower = c;
					// rival = el luchador que no es del personaje que lanza; en un espejo, el mas lejano al proyectil
					int opp = -1; float gap = 0, cx = 0.5f * (lx0 + lx1), far_best = -1;
					bool other_seen = false;
					for (int a = 0; a < 2; ++a) if (pk.actor_on[a] && (actors[a].pose >= 0 ? m->poses[actors[a].pose].character : -1) != thrower) other_seen = true;
					for (int a = 0; a < 2; ++a) if (pk.actor_on[a]) {
						int ch = actors[a].pose >= 0 ? m->poses[actors[a].pose].character : -1;
						if (other_seen && ch == thrower) continue;
						float bx0 = float(pk.actor_box[a][0]), bx1 = float(pk.actor_box[a][2]);
						float far_ = std::fabs(0.5f * (bx0 + bx1) - cx);
						if (far_ > far_best) { far_best = far_; opp = a; gap = std::max(0.0f, std::max(bx0 - lx1, lx0 - bx1)); }
					}
					boost = 1.0f;
					if (opp >= 0) { float u = std::min(1.0f, std::max(0.0f, 1.0f - gap / 4.0f / 67.5f)); boost = 1.0f + 1.3f * u * u * (3.0f - 2.0f * u); }
				}
				best_boost = std::max(best_boost, boost);
				int j = 0;
				for (auto const &t : tp.lights) { if (pk.nlights >= 16) break;
					auto &l = pk.lights[pk.nlights++];
					l.x = float(ox) + (mirror ? float(art.width) - t.x : t.x); l.y = float(oy) + t.y; l.i = lc->hado_i * boost * t.rel; l.rel = t.rel; l.kind = tp.kind; l.r = tp.glow[0]; l.g = tp.glow[1]; l.b = tp.glow[2];
					if (tp.flicker > 0) l.i *= flick(tp.flicker, it->first, inst.x0, inst.y0, j);      // v24t
					++j; wsum += l.i; wx += l.x * l.i; }
			}
			return found;
		};
		if (m->fx_codes_props != m->props.size() || m->fx_codes_cfg != lc) { m->fx_codes_cfg = lc;      // codigos de los OBJ de efectos con plantilla de luz (se calcula una vez)
			m->fx_codes.assign(65536, 0); m->fx_codes_props = m->props.size();
			for (auto const &p : m->props) if (p.art && lc->fx.count(light_key(p.art->path))) for (auto const &mm : p.members) m->fx_codes[mm.code & 0xffff] = 1; }
		auto has_fx = [&](const obj_entry *list, int count) { for (int i = 0; i < count; ++i) if (m->fx_codes[list[i].code & 0xffff]) return true; return false; };
		// v24l: si en el cuadro hay efectos pero ningun proyectil (chispa de golpe durante el parpadeo de un Hadouken), el
		// proyectil se sigue buscando en las listas mas nuevas; sin ningun efecto, igual que antes (cualquier efecto).
		int proj_drawn = 0; int drawn_fx = add_fx(instances, true, false, &proj_drawn);
		if (!proj_drawn && src.newer_objs[0]) {
			signed char none[256]; std::fill(none, none + 256, (signed char)-1); short newer_of[256]; bool got = false;
			for (int k = 0; k < 2 && !got; ++k) { if (!src.newer_objs[k] || src.newer_obj_count[k] <= 0 || src.newer_obj_count[k] > 256) continue;
				if (!has_fx(src.newer_objs[k], src.newer_obj_count[k])) continue;
				frame_source ahead = src; ahead.objs = src.newer_objs[k]; ahead.obj_count = src.newer_obj_count[k];
				std::vector<prop_instance> more; m->match_props(ahead, active, none, newer_of, more);
				if (add_fx(more, false, drawn_fx > 0, nullptr)) { pk.fx_from_newer = true; got = true; } }
		}
		// v25l: rayos celestes del Blanka alterno (ini blanka_rayos_alt=1). El color en uso sale de la RAM del cuadro: FF8672/FF8972 con jugador humano (FF864C/FF894C)
		auto rayos_celestes = [&](int a) { const std::uint32_t d = a ? 0x300u : 0u; return lc->particulas.rayos_alt == 1 && src.ram8 && src.ram8(src.user, 0xff864fu + d) == 2 && src.ram8(src.user, 0xff8672u + d) == 1 && (src.ram8(src.user, 0xff864cu + d) == 1 || (src.ram8(src.user, 0xff894fu - d) == 2 && src.ram8(src.user, 0xff8972u - d) == 0)); };      // v25p: la maquina solo lleva el alterno en el espejo (en las demas peleas su bandera puede quedar a 1 sin llevarlo)
		// v24t: arte de LUCHADOR emisivo (cuerpo electrico de Blanka): la plantilla va con la textura del dibujo que se ve en este cuadro
		for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art && actors[a].pose >= 0) {
			auto it = lc->fx.find(light_key(actors[a].art->path)); if (it == lc->fx.end() || !it->second.actor) continue;
			auto const &tp = it->second; auto const &art = *actors[a].art; bool fl = m->poses[actors[a].pose].flip; int const *b = result.actor_box_hd[a];
			int j = 0;
			for (auto const &t : tp.lights) { if (pk.nlights >= 16) break;
				auto &l = pk.lights[pk.nlights++];
				l.x = float(b[0]) + (fl ? float(art.width) - t.x : t.x); l.y = float(b[1]) + t.y; l.i = lc->hado_i * t.rel * flick(tp.flicker, it->first, b[0], b[1], j);
				l.rel = t.rel; l.kind = 0; l.owner = a; l.r = tp.glow[0]; l.g = tp.glow[1]; l.b = tp.glow[2]; if (rayos_celestes(a)) { l.r = 0.45f; l.g = 0.80f; l.b = 1.0f; } ++j; wsum += l.i; wx += l.x * l.i; }
			pk.emitter = a; best_boost = std::max(best_boost, 1.0f);
		}
		// v24t: dibujos NATIVOS emisivos (sin arte HD): caja de los OBJ del cuadro con esos codigos -> una luz en su centro
		for (auto const &ne : lc->native_fx) {
			int n = 0, x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
			for (int i = 0; i < src.obj_count; ++i) { auto const &o = src.objs[i]; if (o.mapped < 0) continue;
				if (ne.row >= 0 && int(o.attr & 31) != ne.row) continue;
				if (ne.codes.empty() ? o.code >= 0x8000 : !std::binary_search(ne.codes.begin(), ne.codes.end(), std::uint16_t(o.code))) continue;
				int x = int(o.x & 511), y = int(o.y & 511); if (x >= 0x1c0) x -= 0x200; if (y >= 0x100) y -= 0x200; x -= 64; y -= 16;
				int bw = 16 * (((o.attr >> 8) & 15) + 1), bh = 16 * (((o.attr >> 12) & 15) + 1);
				x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + bw); y1 = std::max(y1, y + bh); ++n; }
			if (n < ne.min_count || pk.nlights >= 16) continue;
			auto &l = pk.lights[pk.nlights++];
			l.x = 0.5f * float(x0 + x1) * SCALE; l.y = 0.5f * float(y0 + y1) * SCALE;
			l.i = lc->hado_i * ne.rel * flick(ne.flicker, "nativo", x0, y0, 0); l.rel = ne.rel; l.kind = 0; l.r = ne.glow[0]; l.g = ne.glow[1]; l.b = ne.glow[2];
			if (ne.palette && ne.row >= 0 && src.palette_raw) { int best = -1; float bl = -1, cr = 1, cg = 1, cb = 1;
				for (int pen = 1; pen < 15; ++pen) { unsigned w = src.palette_raw[ne.row * 16 + pen]; float br = (0x0f + float((w >> 12) & 15) * 2.0f) / 45.0f;
					float r = float((w >> 8) & 15) * br, g = float((w >> 4) & 15) * br, b = float(w & 15) * br, mx0 = std::max(r, std::max(g, b)), mn0 = std::min(r, std::min(g, b));
					float lu = (0.3f * r + 0.59f * g + 0.11f * b) * (0.25f + (mx0 > 0 ? (mx0 - mn0) / mx0 : 0.0f));      // luminoso y saturado
					if (lu > bl) { bl = lu; best = pen; cr = r; cg = g; cb = b; } }
				float mx = std::max(cr, std::max(cg, cb)); if (best >= 0 && mx > 0) { l.r = cr / mx; l.g = cg / mx; l.b = cb / mx; } }
			wsum += l.i; wx += l.x * l.i; best_boost = std::max(best_boost, 1.0f);
		}
		// v24v: PARTICULAS DE IMPACTO (sf2hd_fx.h). Funcion pura de la RAM del cuadro, de la linea del suelo y de la camara presentada:
		// nada se guarda entre cuadros (rollback). Linea del suelo y camara salen de los registros REALES del Scroll2 de este cuadro:
		// suelo = fila nativa 198,5 con el scroll vertical en 784 (medido en todos los escenarios: centro de las sombras de contacto) y
		// camara = desplazamiento de la fila de los pies (la que el juego mueve 1:1 con los luchadores). Solo en pelea.
		if (lc->particulas.on && src.ram8 && src.layers[2].period) {
			auto r8 = [&](std::uint32_t a) { return int(src.ram8(src.user, a)); };
			auto r16 = [&](std::uint32_t a) { return (r8(a) << 8) | r8(a + 1); };
			int g0 = r16(0xff8000), g4 = r16(0xff8004), mode = r16(0xff8008), sub = r16(0xff800c);
			bool fight = (g0 == 2 && g4 == 4 && ((mode == 8 && sub == 4) || (mode == 10 && sub == 0) || mode == 12 || mode == 14 || mode == 16)) || attract_fight_phase(r16) || challenger_freeze(r8);
			if (fight) {
				auto t0 = std::chrono::high_resolution_clock::now();
				int period = src.layers[2].period, dy = ((784 - src.layers[2].scroll_y) % 1024 + 1024 + 512) % 1024 - 512;
				double G = SCALE * (198.5 + dy); int row = std::min(NATIVE_H - 1, std::max(0, int(G / SCALE + 1.5)));
				int camram = std::int16_t(r16(0xff8bc4)), rel = ((raw_x(2, 0, row) - camram) % period + period + period / 2) % period - period / 2;
				double cam = camram + rel;
				fx::params fp; fp.lag = src.guard_lag_frames > 0 ? src.guard_lag_frames : 3; fp.azules = src.proy_azules; fp.viejas = src.proy_viejas; fp.ap = src.proy_notas; auto const &pc = lc->particulas;
				fp.hadouken = pc.hadouken; fp.sonic = pc.sonic; fp.tiger = pc.tiger; fp.yoga = pc.yoga; fp.blanka = pc.blanka; fp.psycho = pc.psycho; fp.estelas = pc.estelas; fp.elec = pc.elec;      // v25h
				for (int a = 0; a < 2; ++a) fp.celeste[a] = rayos_celestes(a);      // v25l
				for (int a = 0; a < 2; ++a) {      // v25k: cuerpo electrico a la vista (textura emisiva de luchador) o su silueta negra (paleta plana: sin pose)
					if (actors[a].ready && actors[a].art) { auto it = lc->fx.find(light_key(actors[a].art->path)); fp.elec_dib[a] = it != lc->fx.end() && it->second.actor; }
					else fp.elec_dib[a] = true; }
				for (auto const &inst : instances) if (inst.valid && inst.shadow && pk.fx_nsh < 2) { fp.shx[pk.fx_nsh] = inst.cx; pk.fx_shx[pk.fx_nsh++] = float(inst.cx); } fp.nsh = pk.fx_nsh;
				fx::events(r8, G, cam, fp, pk.fx);
				pk.fx_gain = pc.ganancia; pk.fx_refl = pc.reflejo; pk.fx_dip = pc.bajada;
				for (int q = 0; q < pk.fx.nlights && pk.nlights < 16 && pc.luz > 0; ++q) { auto const &fl = pk.fx.lights[q]; auto &l = pk.lights[pk.nlights++];      // luz tenue de cada evento
					if (!pc.relieve) ++pk.fx_nl;
					l.x = fl.x; l.y = fl.y; l.i = fl.i * pc.luz; l.rel = 0.0f; l.kind = 0; l.r = fl.r; l.g = fl.g; l.b = fl.b;
					float mx = std::max(l.r, std::max(l.g, l.b)); if (mx > 0) { l.r /= mx; l.g /= mx; l.b /= mx; }
					wsum += l.i; wx += l.x * l.i; best_boost = std::max(best_boost, 1.0f); }
				pk.fx_G = float(G); pk.fx_cam = float(cam); pk.fx_row = row; pk.fx_camram = camram;      // diagnostico (SF2HD_FX_LOG)
				pk.fx_px[0] = std::int16_t(r16(0xff83c4)); pk.fx_px[1] = std::int16_t(r16(0xff86c4));
				pk.fx_us = int(std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - t0).count());
			}
		}
		if (pk.nlights) { pk.boost = best_boost; pk.pool_x = wsum > 0 ? wx / wsum : 0; }
		// v24f: bajada de exposicion del ataque = funcion del DIBUJO que se ve en este cuadro (cuerpo o torpedo), sin temporizador
		if (!lc->dip.empty()) {
			for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art) { auto it = lc->dip.find(light_key(actors[a].art->path)); if (it != lc->dip.end()) pk.dip = std::max(pk.dip, it->second); }
			for (auto const &inst : instances) if (inst.valid && inst.p && !inst.shadow && inst.p->art) { auto it = lc->dip.find(light_key(inst.p->art->path)); if (it != lc->dip.end()) pk.dip = std::max(pk.dip, it->second); }
		}
	}
	stage_flat = lit && lc && lc->gpu_layers == 0 && src.lit_packet->nlights - src.lit_packet->fx_nl == 0;      // v24p2: sin poderes en este cuadro (v24v: la luz tenue de las particulas no cuenta)
	if (!m->hd_stage) {      // v24c: fondos ORIGINALES: las regiones del escenario de pelea no se pintan (ni retiran el plano nativo)
		std::vector<const region *> keep; std::vector<int> keep_level;
		for (std::size_t k = 0; k < active.size(); ++k) if (!stage_region(*active[k])) { keep.push_back(active[k]); keep_level.push_back(active_level[k]); }
		active.swap(keep); active_level.swap(keep_level);
	}
	auto excluded = [](const region &r, int wx, int wy) { for (auto const &e : r.exclude) if (wx >= e.x0 && wx < e.x1 && wy >= e.y0 && wy < e.y1) return true; return false; };
	// FINALES 0032: la mascara sigue el mundo/scroll de la region reconocida. Solo se retira el original
	// con el arte listo y su firma/paleta/estado vigentes. Los actores reconocidos conservan sus OBJ.
	auto screen_covers = [&](const region &r, int sx, int sy) {
		int period=src.layers[r.layer].period; if (!period) return false;
		int wx=raw_x(r.layer,sx,sy)&(period-1), wy=world_y(r.layer,sy);
		return ((wx-r.world.x0)&(period-1)) < r.world.x1-r.world.x0 && ((wy-r.world.y0)&(period-1)) < r.world.y1-r.world.y0 && !excluded(r,wx,wy);
	};
	auto screen_erase = [&](int layer) { for (auto r : active) if (r->erase_layers & (1u<<layer))
		for (int y=0;y<NATIVE_H;++y) for (int x=0;x<NATIVE_W;++x) if (screen_covers(*r,x,y)) plane[std::size_t(y)*NATIVE_W+x]=0; };
	bool screen_hidden[256] = {};
	for (auto r : active) if (r->erase_obj_rows) for (int i=0;i<src.obj_count;++i) {
		auto const &o=src.objs[i]; if (who[i]>=0 || prop_of[i]>=0 || !(r->erase_obj_rows & (1u<<(o.attr&31))) || (!r->obj_signatures.empty() && (!(r->obj_rows&(1u<<(o.attr&31))) || o.code<r->obj_lo || o.code>r->obj_hi))) continue;
		int x=int(o.x&511), y=int(o.y&511); if(x>=0x1c0)x-=512; if(y>=0x100)y-=512; x-=64; y-=16;
		int x0=std::max(0,x),y0=std::max(0,y),x1=std::min(int(NATIVE_W),x+16*(1+int((o.attr>>8)&15))),y1=std::min(int(NATIVE_H),y+16*(1+int((o.attr>>12)&15)));
		if (x0<x1 && y0<y1 && screen_covers(*r,x0,y0) && screen_covers(*r,x1-1,y0) && screen_covers(*r,x0,y1-1) && screen_covers(*r,x1-1,y1-1)) screen_hidden[i]=true;
	}
	for (int i = 0; i < src.obj_count && i < 256; ++i) if (who[i] < 0 && prop_of[i] < 0 && !screen_hidden[i] && keep_obj(i) && result.native_n < 128) result.native_idx[result.native_n++] = short(i);      // v24l
	// Columna y fila del lienzo de la region para un pixel de pantalla, o false si cae fuera.
	auto locate_row = [&](const region &r, int sy, int &ty) {
		int period = src.layers[r.layer].period;
		ty = (world_y(r.layer, sy) - r.cy0) & (period - 1);
		if (r.clamp_y) { if (ty >= period / 2) ty = 0; else if (ty >= r.ch) ty = r.ch - 1; return true; }
		return ty < r.ch;
	};
	auto locate = [&](const region &r, int sx, int sy, int &tx) {
		int period = src.layers[r.layer].period;
		int x = raw_x(r.layer, sx, sy) - r.cx0;
		tx = r.wrap ? (x & (period - 1)) : x;
		return tx >= 0 && tx < r.cw;
	};
	// Pide las regiones de una capa. stage 0: antes del plano (regiones "under"); 1: sobre el plano
	// normal; 2: sobre el plano de prioridad (tiles por encima de los OBJ).
	const bool prologue = prologue_winner([&src](std::uint32_t a) { return int(src.ram8(src.user, a)); }) >= 0;      // v27
	auto scene_layer = [&](int layer, int stage) { prof_scope ps_(2);
		for (std::size_t slot = 0; slot < active.size(); ++slot) { auto r = active[slot];
			if (r->layer != layer || (stage == 0) != r->under) continue;
			if (lit_hidden_region(*r) || r == mapa) continue;      // v24 LUZ: la pinta la GPU (su rectangulo nativo se retira igual)
			unsigned rmat = (lit && r->scene == lc->scene && !lc->fighters_only) ? MAT_PROP : MAT_UNLIT; const normal_map *rnm = (aux && !stage_flat) ? lit_normals(r->art.get()) : nullptr;
			if (lit && r->scene == lc->scene) for (auto const &rm : lc->region_mats) if (r->id.compare(0, rm.first.size(), rm.first) == 0) rmat = unsigned(rm.second);
			int ext = 0; const texture *art_of = r->art.get(); auto const &art0 = *ovr_region(art_of, ext); int period = src.layers[layer].period;
			if (art0.argb.empty()) continue;      // v24p: original soltado (luz encendida) y sin sustitucion en este cuadro
			region rx_; if (ext) { rx_ = *r; rx_.cy0 -= ext; rx_.ch += ext; r = &rx_; rnm = nullptr; }      // v24x: lienzo extendido arriba (sin mapa: no casa)
			// Brillo CPS1 de este cuadro para la region (fundidos): canal * (15 + 2 * nivel) / 45, como el hardware.
			const int level = active_level[slot]; const bool special = r->flip || r->clip || level != 15 || r->desaturate != 0;
			std::vector<std::uint32_t> banned;
			for (auto const &f : r->filters) for (int index : f.indices) if (src.plane_color) banned.push_back(src.plane_color(src.user, index) & 0xffffff);
			const bool masked = (!r->own_alpha && !r->under) || stage == 2, holes = !r->exclude.empty();
			const bool bands = stage == 2 && prologue;      // v27: en el prologo de un final las teselas negras de encima son las franjas: se dejan negras
			auto &c = open_cmd(CMD_IMAGE, OWN_SCENE); c.scenery = true; c.tex = &art0; c.stored = art_of; c.how = &art0 == art_of ? IMG_STORED : IMG_SUBST; c.mat = std::uint8_t(rmat); c.normals = rnm;
			c.levels = bglut && r->scene == lc->scene;      // v24m
			if (masked || holes || special) { c.flip_x = r->flip; c.opaque = !r->own_alpha; c.uv_div = true; c.partial = masked || holes; c.desat = std::uint8_t(r->desaturate); c.level = std::uint8_t(level); }
			rect_rows rows(out.rects);
			for (int sy = 0; sy < NATIVE_H; ++sy) { int ty = 0; if (!locate_row(*r, sy, ty)) continue;
				rows.next(); const int line = raw_x(layer, 0, sy) - r->cx0;      // el scroll (y el rowscroll) es constante en la linea
				if (!masked && !holes && !r->clip) {
					// En una linea la columna del lienzo avanza 1 a 1 con la pantalla: uno o dos tramos contiguos (dos si la capa da la vuelta).
					int first = line, spans[2][2], count = 0;      // {sx inicial, tx inicial}
					if (r->wrap) { first &= period - 1; spans[count][0] = 0; spans[count++][1] = first;
						if (period - first < NATIVE_W) { spans[count][0] = period - first; spans[count++][1] = 0; } }
					else { spans[count][0] = first < 0 ? -first : 0; spans[count++][1] = first < 0 ? 0 : first; }
					for (int k = 0; k < count; ++k) { int sx0 = spans[k][0], tx0 = spans[k][1], limit = (k + 1 < count) ? spans[k + 1][0] : NATIVE_W, length = std::min(limit - sx0, r->cw - tx0);
						if (length > 0) rows.add(sx0 * SCALE, sy * SCALE, length * SCALE, SCALE, tx0 * SCALE, ty * SCALE); }
					continue;
				}
				const std::uint32_t *cover = &plane[std::size_t(sy) * NATIVE_W]; const int wy = (ty + r->cy0) & (period - 1); const bool in_y = ((wy - r->world.y0) & (period - 1)) < r->world.y1 - r->world.y0;
				if (!in_y && !r->replace_layer && (r->clip || masked)) continue;
				int from = -1, tx_from = 0, tx_last = 0;      // tramo abierto
				auto flush = [&](int sx) { if (from >= 0) rows.add(from * SCALE, sy * SCALE, (sx - from) * SCALE, SCALE, tx_from * SCALE, ty * SCALE); from = -1; };
				for (int sx = 0; sx < NATIVE_W; ++sx) {
					if (masked && (!(cover[sx] >> 24) || (bands && !(cover[sx] & 0xffffff)))) { flush(sx); continue; }      // silueta original: sin cobertura no hay nada que pintar
					int tx = r->wrap ? ((line + sx) & (period - 1)) : line + sx; if (tx < 0 || tx >= r->cw) { flush(sx); continue; }
					int wx = (tx + r->cx0) & (period - 1);
					bool inside = r->replace_layer || (in_y && ((wx - r->world.x0) & (period - 1)) < r->world.x1 - r->world.x0);
					if ((inside && holes && excluded(*r, wx, wy)) || (!inside && (r->clip || masked))) { flush(sx); continue; }
					if (masked && !banned.empty()) { bool keep = false;
						for (std::size_t f = 0, base = 0; f < r->filters.size() && !keep; base += r->filters[f].indices.size(), ++f) { auto const &area = r->filters[f].area;
							if (wx >= area.x0 && wx < area.x1 && wy >= area.y0 && wy < area.y1) for (std::size_t k = 0; k < r->filters[f].indices.size() && base + k < banned.size(); ++k) if (banned[base + k] == (cover[sx] & 0xffffff)) keep = true; }
						if (keep) { flush(sx); continue; } }
					if (from >= 0 && tx != tx_last + 1) flush(sx);
					if (from < 0) { from = sx; tx_from = tx; }
					tx_last = tx;
				}
				flush(NATIVE_W);
			}
			close_cmd(r->cw * SCALE, 0);
		}
	};
	// Las regiones con alfa propio retiran del plano nativo su rectangulo original (o la capa
	// entera), para que el original no asome por debajo de los bordes suaves del arte.
	auto scene_erase = [&](int layer) {
		for (auto r : active) {
			if (r->layer != layer || !r->own_alpha || r->under) continue;
			if (r->replace_layer) { std::fill(plane.begin(), plane.end(), 0u); continue; }
			int period = src.layers[layer].period, w = r->world.x1 - r->world.x0, h = r->world.y1 - r->world.y0;
			for (int sy = 0; sy < NATIVE_H; ++sy) { int ty = (world_y(layer, sy) - r->world.y0) & (period - 1);
				if (r->clamp_y) { if (ty >= period / 2) ty = 0; else if (ty >= h) ty = h - 1; } else if (ty >= h) continue;
				int line = raw_x(layer, 0, sy) - r->world.x0; bool holes = !r->exclude.empty(); std::uint32_t *row = &plane[std::size_t(sy) * NATIVE_W];
				for (int sx = 0; sx < NATIVE_W; ++sx) { int tx = (line + sx) & (period - 1); if (tx >= w) continue;
					if (!holes || !excluded(*r, tx + r->world.x0, ty + r->world.y0)) row[sx] = 0; } }
		}
	};
	if (!actors[0].ready && !actors[1].ready && active.empty() && !result.scene_props) return false;

	// Una capa sustituida entera no necesita su plano nativo: se retiraba completo antes de usarlo.
	auto replaced = [&](int layer) { for (auto r : active) if (r->layer == layer && r->own_alpha && !r->under && r->replace_layer) return true; return false; };
	// Tramo de OBJ nativos a..b: solo su rectangulo envolvente (cada comando ocupa x..x+16*nx, y..y+16*ny con
	// las reglas de 9 bits con signo del hardware). Sin render_plane_rect se usa el plano completo.
	// v26c: lo nativo del mundo (luchadores en pixel, efectos sin arte) lleva MAT_FX: con MAT_UNLIT el piso mojado lo trataba como piso y tapaba las piernas. El marcador sigue sin material.
	auto sin_esquinas = [&]() { if (mapa) for (int y = 128; y < NATIVE_H; ++y) for (int x = 0; x < NATIVE_W; ++x) if (x < 96 || x >= 288) { auto &p = plane[std::size_t(y) * NATIVE_W + x]; if (!(p & 0xffff00u)) p = 0; } };      // v27 globo: las esquinas azules que el juego pone sobre las fotos
	auto native_objs = [&](int a, int b) { const unsigned nmat = aux && !hud_obj(b) ? MAT_FX : MAT_UNLIT;
		// v24q: OBJ nativos (sin HD) no son escenario para el reflejo
		if (!src.render_plane_rect) { ++result.planes_rendered; if (!src.render_plane(src.user, PLANE_OBJ_RANGE, a, b, plane.data())) return false; native_patch(0, 0, NATIVE_W, NATIVE_H, false, nmat); return true; }
		int x0 = NATIVE_W, y0 = NATIVE_H, x1 = 0, y1 = 0;
		for (int i = a; i <= b; ++i) { auto const &o = src.objs[i];
			int x = int(o.x & 511), y = int(o.y & 511); if (x >= 0x1c0) x -= 0x200; if (y >= 0x100) y -= 0x200; x -= 64; y -= 16;
			x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + (int((o.attr >> 8) & 15) + 1) * 16); y1 = std::max(y1, y + (int((o.attr >> 12) & 15) + 1) * 16); }
		x0 = std::max(x0, 0); y0 = std::max(y0, 0); x1 = std::min(x1, int(NATIVE_W)); y1 = std::min(y1, int(NATIVE_H));
		if (x0 >= x1 || y0 >= y1) return true;      // todo el tramo cae fuera de la pantalla
		++result.planes_rendered; if (!src.render_plane_rect(src.user, PLANE_OBJ_RANGE, a, b, plane.data(), x0, y0, x1, y1)) return false;
		sin_esquinas(); native_patch(x0, y0, x1, y1, false, nmat); return true; };
	auto native = [&](int kind, int a, int b) {
		if (kind == PLANE_TILE && replaced(a)) { std::fill(plane.begin(), plane.end(), 0u); scene_layer(a, 0); scene_layer(a, 1); return true; }
		++result.planes_rendered; { prof_scope pn_(7); if (!src.render_plane(src.user, kind, a, b, plane.data())) return false; }
		if (kind == PLANE_TILE) { scene_layer(a, 0); scene_erase(a); }
		if (kind == PLANE_TILE || kind == PLANE_TILE_HIGH) screen_erase(a);
		if (mapa) { const std::uint32_t blue = plane[std::size_t(90) * NATIVE_W + 36]; if (blue >> 24) for (auto &p : plane) if (p == blue) p = 0; }      // v27 globo: azul liso alrededor del mapa
		native_patch(0, 0, NATIVE_W, NATIVE_H, true);
		if (kind == PLANE_TILE) scene_layer(a, 1); else if (kind == PLANE_TILE_HIGH) scene_layer(a, 2);
		return true; };
	// Pide la parte del arte cuyos duenos son los comandos first..last (todo si whole).
	auto draw_pose = [&](const live &l, bool whole, int first, int last) { prof_scope ps_(3);
		auto const &p = m->poses[l.pose]; auto const &art = *ovr(l.art); auto const &o = l.tmp_owner ? *l.tmp_owner : p.owner; const int a = &l == &actors[1] ? 1 : 0;
		// Esquina de los pixeles guardados (caja de alfa recortada) respecto al origen de la firma, en px HD
		int rx = l.cox + (p.flip ? art.full_w - art.cx - art.width : art.cx), ry = l.coy + (p.flip_v ? art.full_h - art.cy - art.height : art.cy);      // v24 0036
		int ox = l.origin_x * SCALE + rx, oy = l.origin_y * SCALE + ry;
		int y0 = std::max(0, -oy), y1 = std::min(art.height, HD_H - oy), x0 = std::max(0, -ox), x1 = std::min(art.width, HD_W - ox);
		// v24 LUZ: material del luchador y su mapa de normales (por ruta de la textura que se pinta; plano si no hay)
		const normal_map *lnm = aux ? lit_normals(l.art) : nullptr;
		if (aux && lnm && src.lit_packet) ++src.lit_packet->fighters_with_maps;
		if (x0 >= x1 || y0 >= y1) return;
		auto &c = open_cmd(CMD_IMAGE, OWN_FIGHTER); c.tex = &art; c.stored = actor_art[a]; c.how = &art != l.art ? IMG_SUBST : l.art != actor_art[a] ? IMG_TINT : IMG_STORED;
		c.flip_x = p.flip; c.flip_y = p.flip_v;      // v25f: alias con volteo vertical sin invertir ny (la figura recibe la luz de arriba como el dibujo canonico). LEER-RESULTADO-V25F-VOLTEOS.txt
		c.level = cmd_level(l.level); c.mat = std::uint8_t(MAT_FIGHTER0 + a); c.normals = lnm; c.partial = !whole;
		rect_rows rows(out.rects);
		if (whole) { rows.next(); rows.add(ox + x0, oy + y0, x1 - x0, y1 - y0, x0, y0); }
		else { const int base = rx - o.gx0 * 4;      // mapa de propiedad: una etiqueta por pixel nativo de pantalla
			for (int y = y0; y < y1; ) { const int cell = floor4(ry + y), ye = std::min(y1, cell * 4 + 4 - ry); const std::uint8_t *labels = &o.label[std::size_t(cell - o.gy0) * o.gw]; rows.next();
				for (int x = x0; x < x1; ) { const int col = (base + x) >> 2; int xe = std::min(x1, col * 4 + 4 - base);
					if (labels[col] < first || labels[col] > last) { x = xe; continue; }
					for (int q = col + 1; xe < x1 && labels[q] >= first && labels[q] <= last; ++q) xe = std::min(x1, q * 4 + 4 - base);
					rows.add(ox + x, oy + y, xe - x, ye - y, x, y); x = xe; }
				y = ye; } }
		close_cmd(art.width, art.height);
	};
	auto draw_prop = [&](const prop_instance &inst) { prof_scope ps_(4);
		if (map_prop(inst)) return;      // v27 globo
		if (!inst.shadow && inst.p && lit_hidden_prop(*inst.p)) return;      // v24 LUZ: cupula y deriva van en el avion de la GPU
		// v24 LUZ: material del objeto (efecto emisivo, objeto del escenario iluminado, o sin luz: HUD, sombras, textos)
		unsigned pmat = MAT_UNLIT; const normal_map *pnm = nullptr;
		if (aux && !inst.shadow && inst.p && inst.p->art) {
			auto fit = lc->fx.find(light_key(inst.p->art->path));
			if (fit != lc->fx.end()) { pmat = unsigned(fit->second.mat); if (pmat != MAT_FX) pnm = lit_normals(inst.p->art.get()); }
			else if (inst.p->scene == lc->scene && !lc->fighters_only && !(inst.first >= 0 && inst.first < src.obj_count && inst.first < 256 && hud_obj(inst.first))) { pmat = MAT_PROP;      // v29: el marcador (ROUND, FIGHT, reloj, puntaje) no recibe la luz del escenario en 4:3 (en Guile salia oscuro)
				 pnm = stage_flat ? nullptr : lit_normals(inst.p->art.get());
				for (auto const &rm : lc->region_mats) if (inst.p->id.compare(0, rm.first.size(), rm.first) == 0) pmat = unsigned(rm.second); }      // v24w: tambien los OBJ de escena (castillo y pajaros de Ryu sin luz): tambien los OBJ de escena (castillo y pajaros de Ryu sin luz)
		}
		if (aux && lc && lc->hud_mat && !inst.shadow && inst.p && inst.count > 0 && inst.first >= 0 && inst.first < src.obj_count && inst.first < 256 && hud_obj(inst.first)) pmat = MAT_HUD;      // v24y: HUD con material propio (rayos)
		if (inst.shadow) {      // hito 13: elipse suave (alfa decreciente hacia el borde), con el brillo del cuadro
			dim_table dim(inst.level); std::uint32_t col = dim(0xff000000u | inst.shadow->rgb); double amax = inst.shadow->alpha / 100.0;
			// v24k: el paquete de luz del escenario puede pedir sombras mas fuertes (piso de chapa naranja de la fundicion)
			bool sp = lit && lc && lc->shadow_alpha > 0; if (sp) amax = lc->shadow_alpha;
			const double sry = (lit && lc && lc->shadow_ry_hd > 0) ? double(lc->shadow_ry_hd) : inst.ry;
			const float cAlpha = (lit && lc && lc->contact_alpha > 0) ? lc->contact_alpha : 0.85f, cDecay = (lit && lc && lc->contact_h_hd > 0) ? lc->contact_h_hd / 3.5f : 3.0f;
			// v24g: apoyo de los pies. La elipse sale de la sombra nativa (su centro queda a la altura del tobillo del arte HD) y el
			// piso bajo la planta quedaba claro: el luchador parecia flotar. Con el luchador de esta sombra (caja HD del cuadro
			// actual = posicion y ancla de la RAM) se toma la linea de las plantas del dibujo; en el suelo (k = 1) la elipse baja a
			// esa linea y se pinta una sombra de contacto oscura y estrecha bajo cada planta. En el aire k -> 0: como antes.
			double cy = inst.cy; float contact_k = 0; int fa = -1, fbx = 0, fby = 0; std::vector<int> fbot; std::vector<float> fw;
			{ double best = 1e9;
				for (int a = 0; a < 2; ++a) if (actors[a].ready && actors[a].art && actors[a].pose >= 0) {
					int const *b = result.actor_box_hd[a]; if (b[2] <= inst.cx - inst.rx || b[0] >= inst.cx + inst.rx) continue;
					double dc = std::fabs(0.5 * (b[0] + b[2]) - inst.cx); if (dc < best) { best = dc; fa = a; } } }
			if (fa >= 0) {
				auto const &fart = *actors[fa].art; auto const &fp = m->poses[actors[fa].pose];
				fbx = result.actor_box_hd[fa][0]; fby = result.actor_box_hd[fa][1];
				int sole = -1, r0 = fart.height * 55 / 100; fbot.assign(std::size_t(fart.width), -1);
				for (int r = fart.height - 1; r >= r0; --r) { int sy = fp.flip_v ? fart.height - 1 - r : r;      // por filas (cache), de abajo arriba
					const std::uint32_t *row = fart.mask() + std::size_t(sy) * fart.width;
					for (int c = 0; c < fart.width; ++c) if (fbot[std::size_t(c)] < 0 && (row[fp.flip ? fart.width - 1 - c : c] >> 24) >= 128) { fbot[std::size_t(c)] = r; sole = std::max(sole, r); } }
				if (sole >= 0) {
					double ys = fby + sole + 1.0;                                   // linea de apoyo en pantalla (px HD)
					contact_k = float(std::min(1.0, std::max(0.0, 1.0 - std::max(0.0, (inst.cy - 0.5 * sry) - ys) / 36.0)));
					if (contact_k > 0 && ys - 0.35 * sry > cy) cy += contact_k * (ys - 0.35 * sry - cy);
					// v24k: contacto por el contorno inferior REAL de cada pie (columna a columna, a su altura): banda de 12 px nativos sobre
					// la linea mas baja; la intensidad baja con la altura del contorno sobre el suelo (lo que no apoya casi no da sombra)
					// v24u: CADA PIE apoya en su propia planta. Racimos de columnas contiguas cuyo contorno queda a menos de 30 px nativos
					// de la planta mas baja (pie apoyado mas al fondo o levantado en la guardia, p. ej. Blanka) = un pie; su banda nace en
					// la planta de ESE pie. Mas arriba (en el aire) o con el luchador lejos del suelo (contact_k bajo): como antes.
					const int tol = 12 * SCALE, depth = 30 * SCALE; fw.assign(fbot.size(), 0.0f);
					std::vector<int> csole(fbot.size(), -1); const int W0 = int(fbot.size()), win = 10 * SCALE;
					if (contact_k >= 0.75f) for (int c = 0; c < W0; ++c) {      // planta LOCAL: la fila mas baja a +-10 px nativos
						int cs = -1; for (int k = std::max(0, c - win); k <= std::min(W0 - 1, c + win); ++k) cs = std::max(cs, fbot[std::size_t(k)]);
						if (cs >= sole - depth) csole[std::size_t(c)] = cs; }
					for (std::size_t c = 0; c < fbot.size(); ++c) { int &v = fbot[c]; if (v < 0) continue; int ref = csole[c] >= 0 ? csole[c] : sole;
						if (v < ref - tol) { v = -1; continue; }
						float t = float(ref - v) / float(tol); fw[c] = (1.0f - t) * (1.0f - t) * (ref == sole ? 1.0f : 0.9f); v = fby + v + 1; }
				} else fa = -1;
			}
			int y0 = std::max(0, int(cy - sry)), y1 = std::min(int(HD_H), int(cy + sry) + 1), x0 = std::max(0, int(inst.cx - inst.rx)), x1 = std::min(int(HD_W), int(inst.cx + inst.rx) + 1);
			// PARCHE: un color liso con el alfa de una mascara (0 = nada)
			auto shade = [&](int x, int y, int w, int h) -> std::uint8_t * { auto &c = open_cmd(CMD_SHADE, OWN_PROP); c.x = x; c.y = y; c.w = w; c.h = h; c.mat = MAT_UNLIT; c.rgb = col & 0xffffffu; c.data = std::uint32_t(out.alpha.size());
				out.alpha.resize(out.alpha.size() + std::size_t(w) * h); return &out.alpha[c.data]; };
			if (fa >= 0 && contact_k > 0) {      // sombra de contacto: banda estrecha bajo cada columna que apoya, suavizada en x
				// (se reparte cada columna con tablas fijas en un bufer pequeno; sin exp por pixel)
				static float gk[17]; static bool tabs = false; float vt[14];
				for (int i = 0; i < 14; ++i) { double t = (i - 4) + 0.5; vt[i] = float(t < -3 ? 0 : (t <= 0 ? (t + 3) / 3 : std::exp(-t / cDecay))); }
				if (!tabs) { for (int i = 0; i < 17; ++i) gk[i] = float(std::exp(-double((i - 8) * (i - 8)) / 32.0));
					tabs = true; }
				int W = int(fbot.size());
				int ymin = 1 << 20, ymax = -1; for (int v : fbot) if (v >= 0) { ymin = std::min(ymin, v); ymax = std::max(ymax, v); }
				if (ymax >= 0) {
					// v24w: UN SOLO BLOB (prototipo aprobado). Pies = racimos de columnas que apoyan; elipse por pie centrada algo bajo su
					// planta y, entre pies consecutivos, la banda que interpola centro y alto (envolvente sin cintura); mas oscuro pegado a
					// cada planta (empieza 1 px bajo ella para no oscurecer el borde semitransparente del pie) y caida suave hacia fuera.
					std::vector<float> buf; int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
					if (shadow_blob(fbot, fw, W, fbx, SCALE, int(HD_W), int(HD_H), cAlpha, gk, buf, bx0, by0, bx1, by1,
						sole_art{ actors[fa].art->mask(), actors[fa].art->width, actors[fa].art->height, fby, m->poses[actors[fa].pose].flip, m->poses[actors[fa].pose].flip_v })) { int bw = bx1 - bx0;
					std::uint8_t *to = shade(bx0, by0, bw, by1 - by0);
					for (std::size_t q = 0; q < buf.size(); ++q) if (buf[q] > 0) to[q] = std::uint8_t(unsigned(std::min(1.0f, cAlpha * contact_k * buf[q]) * 255.0f + 0.5f));
					}
				}
			}
			if (x0 >= x1 || y0 >= y1) return;
			std::uint8_t *to = shade(x0, y0, x1 - x0, y1 - y0);
			for (int y = y0; y < y1; ++y, to += x1 - x0) { double dy = (y + 0.5 - cy) / sry;
				for (int x = x0; x < x1; ++x) { double dx = (x + 0.5 - inst.cx) / inst.rx, d = 1.0 - dx * dx - dy * dy; if (d <= 0) continue;
					double k = std::pow(d, 1.6);
					if (inst.shadow->edge) { double t = std::min(1.0, (1.0 - std::sqrt(dx * dx + dy * dy)) * 100.0 / inst.shadow->edge); k = t * t * (3.0 - 2.0 * t); }      // hito 17: borde suave
					to[x - x0] = std::uint8_t(unsigned(amax * k * 255.0 + 0.5)); } }
			return;
		}
		const texture *stored = inst.p->art.get(), *own = m->tinted(stored, &out.keep); auto const &art = *var_tex(inst, ovr(own)); bool mirror = inst.flip != inst.p->ref_flip;      // v24u: variante por atacante
		if (art.argb.empty() && !art.tint_late) return;      // v24p: original soltado (luz encendida) y sin sustitucion en este cuadro
		int ox = inst.x0 * SCALE + (mirror ? -inst.p->art_dx_hd : inst.p->art_dx_hd), oy = inst.y0 * SCALE + inst.p->art_dy_hd;      // v23d: art_offset (espejado con la instancia); el recorte de abajo lo mantiene en pantalla
		if (inst.p->route.on) {      // v23d avion: ancla nativa (espejada con la instancia) -> T -> ancla del arte; el arte nunca se espeja
			auto const &r = inst.p->route; double zr, zi, onx, ony, ohx, ohy; int h;
			if (!route_solve(*inst.p, src, zr, zi, onx, ony, ohx, ohy, h)) return;
			double px = inst.x0 * SCALE + (mirror ? inst.p->width * SCALE - r.ax : r.ax) - onx, py = inst.y0 * SCALE + r.ay - ony;
			ox = int(std::lround(ohx + zr * px - zi * py)) - r.hx; oy = int(std::lround(ohy + zi * px + zr * py)) - r.hy; mirror = false; }
		const cmd_source how = &art != own ? IMG_SUBST : own != stored ? IMG_TINT : IMG_STORED;
		if (inst.group_w>0 && inst.group_h>0) {      // grupo que el juego dibuja a otro tamano: unico caso con escala
			auto &c = open_cmd(CMD_IMAGE, OWN_PROP); c.tex = &art; c.stored = stored; c.how = how; c.scaled = true; c.level = cmd_level(inst.level); c.mat = std::uint8_t(pmat); c.scenery = pmat == MAT_PROP;
			rect_rows rows(out.rects); rows.next(); rows.add(ox, oy, inst.group_w * SCALE, inst.group_h * SCALE, 0, 0); out.rects.back().sw = std::int16_t(art.width); out.rects.back().sh = std::int16_t(art.height); close_cmd(art.width, art.height);
			return;
		}

		int y0 = std::max(0, -oy), y1 = std::min(art.height, HD_H - oy), x0 = std::max(0, -ox), x1 = std::min(art.width, HD_W - ox);
		if (inst.p->clip_layer && src.layers[inst.p->clip_layer].period) { int per = src.layers[inst.p->clip_layer].period, row = (inst.p->clip_y - src.layers[inst.p->clip_layer].scroll_y) & (per - 1); if (row >= per / 2) row -= per;
			y1 = std::min(y1, row * SCALE + inst.p->clip_hd - oy); }      // v29
		if (x0 >= x1 || y0 >= y1) return;
		// v24m: objetos del escenario (no HUD/textos, que usan filas 12-15, ni efectos con luz) tambien llevan los Niveles del fondo
		const bool plv = bglut && inst.p->scene == lc->scene && !inst.p->any_scene && inst.row >= 0 && inst.row < 12 && pmat != MAT_FX && !lc->fx.count(light_key(inst.p->art->path));
		// v24n: OBJ del piso (ciclistas, piedras) en la zona de sombra: color x (1 - obj*s), s en su punto de apoyo
		float zk = 1.0f;
		if (zona_r && inst.p->scene == lc->scene) for (auto const &zo : lc->zona.objs) if (inst.p->id.compare(0, zo.prefix.size(), zo.prefix) == 0) {
			int row = zo.row >= 0 ? zo.row : inst.y0 + inst.p->height / 2;
			zk = 1.0f - lc->zona.obj * zona_sample(inst.x0 + 0.5 * inst.p->width, row, zo.half); break; }
		auto &c = open_cmd(CMD_IMAGE, OWN_PROP); c.tex = &art; c.stored = stored; c.how = how; c.flip_x = mirror; c.level = cmd_level(inst.level); c.levels = plv; c.zone = std::uint16_t(std::min(256u, std::uint32_t(zk * 256.0f + 0.5f)));
		c.mat = std::uint8_t(pmat); c.normals = pnm; c.scenery = pmat == MAT_PROP;      // v24q: efectos, textos y HUD tapan al escenario (los OBJ del escenario no)
		rect_rows rows(out.rects); rows.next(); rows.add(ox + x0, oy + y0, x1 - x0, y1 - y0, x0, y0); close_cmd(art.width, art.height);
	};
	auto raster = [&](cmd_pass &pass) { prof_scope ps_(6);
	for (int n = 0; n < 4; ++n) {
		int layer = src.layer_order[n];
		if (layer < 0) continue;
		if (layer > 0) { if (lit && ((lc->gpu_layers >> layer) & 1u)) continue;      // v24 LUZ: cielo, nubes, piso y avion los pinta la GPU
			if (view != 2 && !native(PLANE_TILE, layer, 0)) return false; continue; }
		int i = src.obj_count - 1;      // el hardware dibuja del ultimo al primero
		std::vector<char> prop_done(instances.size(), 0);
		while (i >= 0) {
			if (screen_hidden[i] || !keep_obj(i)) { --i; continue; }
			// OBJ de escena: el arte se pinta entero al llegar a su primera entrada en el orden del hardware
			if (prop_of[i] >= 0) { int k = prop_of[i]; if (!prop_done[k] && (!instances[k].actor_interleave || i == instances[k].first)) { prop_done[k] = 1; draw_prop(instances[k]); } --i; continue; }
			int a = who[i], j = i;
			if (a < 0) { while (j >= 0 && who[j] < 0 && prop_of[j] < 0 && !screen_hidden[j] && keep_obj(j) && (!aux || hud_obj(j) == hud_obj(i))) --j; if (!native_objs(j + 1, i)) return false; i = j; continue; }
			while (!m->force_owner && j - 1 >= 0 && who[j - 1] == a && cmd[j - 1] + 1 == cmd[j]) --j;      // tramo propio contiguo
			draw_pose(actors[a], actors[a].segments == 1, cmd[j], cmd[i]);
			i = j - 1;
		}
		// Pixeles de la capa inmediatamente inferior con prioridad sobre los OBJ.
		if (n > 0 && src.layer_order[n - 1] > 0 && view != 2 && !(lit && ((lc->gpu_layers >> src.layer_order[n - 1]) & 1u)) && !native(PLANE_TILE_HIGH, src.layer_order[n - 1], 0)) return false;
	}
		pass.count = std::uint32_t(out.cmds.size()) - pass.first; return true;
	};
	if (!raster(open_pass(false, aux))) return false;
	if (src.view_plane == 1 && src.view_hud) { view = 2; aux = false; if (!raster(open_pass(true, false))) return false; }      // v24 LUZ: el HUD aparte no lleva material
	return true;
}

// v25w FASE 2: compose = DECIDIR (lista de ordenes) + PINTAR (sf2hd_paint_cpu.h).
bool compositor::compose(const frame_source &src, std::uint32_t *hd, frame_result &result) const {
	prof_scope prof_all(0);
	result = frame_result();
	if (!src.objs || !src.palette_raw || !src.ram8 || !src.render_plane || (m->poses.empty() && m->regions.empty() && m->props.empty()) || src.obj_count > 256) return false;
	// El arte en memoria no cambia mientras se compone este cuadro (el hilo de carga espera a que termine): vale para la lista y para el pintor.
	double prof_lk = prof_now(); std::unique_lock<std::mutex> residency(m->gate); sf2hd_core_prof[1] += prof_now() - prof_lk;      // v24p2: espera del cerrojo
	m->list.reset(); m->tint_wait = src.gpu == GPU_SHOW && m->gpu;
	result.presented = decide(src, result, m->list); m->tint_wait = false;
	// v25y FASE 4: la tarjeta pinta el cuadro entero o nada; si no puede, lo pinta el procesador
	gpu_why why = GPU_NOT_READY; gpu_list card = {}; double ms[2] = {}; const bool ask = result.presented && src.gpu != GPU_OFF && m->gpu;
	if (ask) { const double t0 = prof_now(); bool named = m->gpu_build(); if (m->gpu->painter.step < 6) m->gpu_filter(); named = m->gpu_light() && named; card.behind = m->list.behind;
		card.cmds = m->gpu->cmds.data(); card.rects = m->list.rects.data(); card.pixels = m->list.pixels.data(); card.alpha = m->list.alpha.data(); card.levels = m->list.levels; card.passes = m->list.passes; for (int n = 0; n < 2; ++n) card.pass[n] = m->list.pass[n];
		why = named ? m->gpu->painter.paint(m->gpu->painter.user, card) : GPU_NO_NUMBER; result.on_gpu = why == GPU_DONE && src.gpu == GPU_SHOW; ms[1] = prof_now() - t0; }
	if (result.presented && !result.on_gpu) for (auto const &c : m->list.cmds) if (c.kind == CMD_IMAGE && c.tex && c.tex->tint_late && c.tex->argb.empty() && c.stored) m->tint_fill(*c.stored, const_cast<texture &>(*c.tex));      // FASE 5: al final pinta el procesador
	if (result.presented && !result.on_gpu) { prof_scope ps_(6); const double t0 = prof_now(); m->paint(m->list, { hd, src.lit_aux, src.lit_behind, src.view_hud, src.view_hud_rows }); ms[0] = prof_now() - t0; }
	if (ask && src.gpu == GPU_CHECK && m->gpu->painter.check) for (int n = 0; n < card.passes; ++n) { if (why == GPU_DONE) m->gpu_layers(card.pass[n]);
		gpu_check c = { &card, n, why, card.pass[n].hud ? src.view_hud : hd, m->gpu->layers.data(), ms[0], ms[1], card.pass[n].aux ? src.lit_aux : nullptr, card.behind && n + 1 == card.passes ? src.lit_behind : nullptr }; m->gpu->painter.check(m->gpu->painter.user, c); }
	if (m->store && result.presented) m->store_note();      // v25y FASE 3
	m->list.keep.clear(); return result.presented;
}

// v25y FASE 3: almacen de texturas en la tarjeta (sf2hd_store.h). Se apunta que dibujos nombra la lista del cuadro (varias composiciones por
// cuadro se suman) y, cuando el hilo de video lo pide, que hay en RAM. Nada de esto se lee al decidir ni al pintar.
void compositor::set_gpu_painter(const gpu_painter *p) { std::lock_guard<std::mutex> lock(m->gate); m->gpu.reset(); if (p && p->paint && m->store) { m->gpu.reset(new impl::gpu_state()); m->gpu->painter = *p; } }      // v25y FASE 4
void compositor::store_enable(bool on) { std::lock_guard<std::mutex> lock(m->gate); if (!on) m->store.reset(); else if (!m->store && m->all.empty()) m->store.reset(new impl::store_state()); }
void compositor::impl::store_note() {
	auto &s = *store; if (s.frame.size() > 4096) { s.frame.clear(); s.gaps = false; }      // nadie lo recoge (se compone sin pintar): no crece
	auto add = [&s](std::uint32_t part, std::uint32_t no, std::uint32_t gen) { if (!no) { s.gaps = true; return; } store_ref r = { part | no, gen }; s.frame.push_back(r); };
	for (auto const &c : list.cmds) { if (c.kind != CMD_IMAGE || !c.tex) continue;
		if (c.normals && c.normals->w > 0) add(STORE_MAP, c.normals->store_no, 1);      // FASE 5
		if (c.how == IMG_SUBST) add(STORE_SUBST, c.tex->store_no, c.tex->store_gen);
		else if (c.how == IMG_TINT && c.stored && c.stored->tint_base) { add(STORE_GUIDE, c.stored->store_no, c.stored->store_gen); add(STORE_ART, c.stored->tint_base->store_no, c.stored->tint_base->store_gen); add(STORE_TABLE, std::uint32_t(c.stored->pak + 1), 1); }
		else add(STORE_ART, c.tex->store_no, c.tex->store_gen); }
}
void compositor::impl::store_build() {
	auto &s = *store; s.items.clear(); s.rest.clear(); std::vector<char> tables(paks.size() + 1, 0);
	auto item = [](std::uint32_t id, std::uint32_t gen, int w, int h, const std::vector<std::uint32_t> &px, const std::string &name, std::vector<store_item> &to) {
		if (w > 0 && h > 0 && px.size() == std::size_t(w) * h) { store_item i = { id, gen, w, h, px.data(), name.c_str() }; to.push_back(i); } };
	for (auto const &t : all) { if (!t->ready || !t->store_no) continue;
		auto &to = t->scene < 0 && !t->always && (t->chars & want_chars) ? s.items : s.rest;      // los luchadores de la pelea, delante
		if (!t->argb.empty()) item(STORE_ART | t->store_no, t->store_gen, t->width, t->height, t->argb, t->path, to);
		if (!t->guide.empty()) { item(STORE_GUIDE | t->store_no, t->store_gen, t->guide_w, t->guide_h, t->guide, t->path, to);
			if (t->tint_lut && t->pak >= 0 && t->pak < int(paks.size()) && !tables[t->pak]) { tables[t->pak] = 1; item(STORE_TABLE | std::uint32_t(t->pak + 1), 1, TINT_R * TINT_R, TINT_R * TINT_K, *t->tint_lut, paks[t->pak].path, to); } } }
	s.fighters = s.items.size();
	auto maps = [&](std::size_t from, std::size_t to) { for (std::size_t i = from; i < to && i < s.maps.size(); ++i) { const normal_map &nm = *s.maps[i].second; item(STORE_MAP | nm.store_no, 1, nm.w, nm.h, nm.px, s.maps[i].first, s.items); } };      // FASE 5
	maps(0, s.maps_fighters); s.items.insert(s.items.end(), s.rest.begin(), s.rest.end());
	for (auto const &kv : ovr_cache) if (kv.second && kv.second->ready) item(STORE_SUBST | kv.second->store_no, kv.second->store_gen, kv.second->width, kv.second->height, kv.second->argb, kv.first, s.items);
	maps(s.maps_fighters, s.maps.size()); s.built = s.epoch;
}
// v25y FASE 5: un mapa por objeto (varios dibujos comparten el suyo). El numero lo recibe al verlo por primera vez y no se repite nunca: una carga nueva es un objeto nuevo.
void compositor::store_maps(std::vector<std::pair<std::string, std::shared_ptr<const normal_map>>> maps, std::size_t fighters) {
	std::lock_guard<std::mutex> lock(m->gate); if (!m->store) return; auto &s = *m->store; static std::uint32_t next = 0;
	std::set<const normal_map *> seen; std::size_t to = 0, own = 0;
	for (std::size_t i = 0; i < maps.size(); ++i) { const normal_map *nm = maps[i].second.get(); if (!nm || nm->w <= 0 || !seen.insert(nm).second) continue; if (!nm->store_no) nm->store_no = ++next & ~std::uint32_t(STORE_PARTS); if (i < fighters) ++own; if (to != i) maps[to] = std::move(maps[i]); ++to; }
	maps.resize(to); s.maps.swap(maps); s.maps_fighters = own; ++s.epoch;
}
void compositor::store_access(store_fn fn, void *user) {
	std::lock_guard<std::mutex> lock(m->gate); if (!m->store) return;
	auto &s = *m->store; if (s.built != s.epoch) m->store_build();
	store_view v = { s.frame.data(), s.frame.size(), s.gaps, s.items.data(), s.items.size(), s.fighters, s.epoch }; fn(user, v);
	s.frame.clear(); s.gaps = false;
}

int compositor::verify_decomposition(const frame_source &src) const {
	if (!src.native_argb || !src.render_plane) return -1;
	std::vector<std::uint32_t> plane(std::size_t(NATIVE_W) * NATIVE_H), out(std::size_t(NATIVE_W) * NATIVE_H, src.backdrop_argb | 0xff000000u);
	auto native = [&](int kind, int a, int b) { if (!src.render_plane(src.user, kind, a, b, plane.data())) return false;
		for (std::size_t i = 0; i < out.size(); ++i) if (plane[i] >> 24) out[i] = plane[i]; return true; };
	for (int n = 0; n < 4; ++n) {
		int layer = src.layer_order[n];
		if (layer < 0) continue;
		if (layer > 0) { if (!native(PLANE_TILE, layer, 0)) return -1; continue; }
		// Se parte en dos tramos a proposito para ejercitar el mismo camino que compose().
		int half = src.obj_count / 2;
		if (src.obj_count > 0 && (!native(PLANE_OBJ_RANGE, half, src.obj_count - 1) || (half > 0 && !native(PLANE_OBJ_RANGE, 0, half - 1)))) return -1;
		if (n > 0 && src.layer_order[n - 1] > 0 && !native(PLANE_TILE_HIGH, src.layer_order[n - 1], 0)) return -1;
	}
	int different = 0;
	for (std::size_t i = 0; i < out.size(); ++i) different += (out[i] & 0xffffff) != (src.native_argb[i] & 0xffffff);
	return different;
}

// FINALES FASE2: reconoce la demostracion de creditos por FF89D9 y su OBJ/paleta reales.
void compositor::impl::match_credits(const frame_source &src, live actors[2]) const {
	auto ram8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	auto ram16 = [&ram8](std::uint32_t a) { return (ram8(a) << 8) | ram8(a + 1); };
	bool context=ram16(0xff8000)==2 && ram16(0xff8004)==6 && ram16(0xff8008)==6;
	unsigned bits=0;for(int layer:src.layer_order)if(layer>=0 && layer<4)bits|=1u<<layer;
	bool layout=bits==15,mirror=false,end_fade=false;
	actors[1]=live();actors[1].reason=REASON_NO_CONTEXT;
	for (int actor = 0; actor < 1; ++actor) {
		live &l = actors[actor]; l = live(); l.reason = context ? (layout ? REASON_NO_MATCH : REASON_LAYOUT) : REASON_NO_CONTEXT;
		std::uint32_t base = actor ? 0xff894c : 0xff864c;
		// v21: FF864C/FF894C marks human control; the CPU still draws a full actor.
		if (!context || !layout) continue;
		int character = ram8(0xff89d9), count = 0, palette_miss = 0, best = 0;
		int anchor_x = 0; // FF83C4 vale0 en creditos; no hay segundo actor ni regla de espejo.
		// Carga por pelea: mientras falte alguna textura de este personaje se ve entero en original.
		if (!end_fade && character >= 0 && character < 16 && char_pending[character] > 0) { l.reason = REASON_ART_PENDING; continue; }
		for (std::size_t slot = 0; slot < poses.size(); ++slot) {
			auto const &p = poses[slot];
			if (p.commands.empty() || (p.actor >= 0 && p.actor != actor)) continue;
			if (end_fade ? (p.error || !p.art->usable() || char_pending[p.character] > 0) : p.character != character) continue;
			auto const &seed = p.commands[0];
			for (int index = 0; index < src.obj_count; ++index) {
				auto const &o = src.objs[index];
				if (o.code != seed.code || ((o.attr ^ seed.attr) & ~31u) || o.mapped != int(seed.mapped)) continue;
				int bound[8]; for (std::size_t g = 0; g < p.palettes.size() && g < 8; ++g) bound[g] = p.palettes[g].row;
				int ax = mod512((o.x & 511) - seed.dx), ay = mod512((o.y & 511) - seed.dy);
				std::vector<int> matched; bool exact = true;
				for (auto const &cmd : p.commands) {
					int found = -1, found_count = 0;
					for (int i = 0; i < src.obj_count; ++i) { auto const &c = src.objs[i];
						if ((c.x & 511) == unsigned(mod512(ax + cmd.dx)) && (c.y & 511) == unsigned(mod512(ay + cmd.dy)) && c.code == cmd.code && !((c.attr ^ cmd.attr) & ~31u)
							&& (bound[cmd.group] < 0 || bound[cmd.group] == int(c.attr & 31)) && c.mapped == int(cmd.mapped)) { found = i; ++found_count; } }
					if (found_count != 1 || (!matched.empty() && found <= matched.back())) { exact = false; break; }
					bound[cmd.group] = int(src.objs[found].attr & 31);
					matched.push_back(found);
				}
				if (!exact) continue;
				// Las paletas forman parte de la firma: una pose con las mismas piezas y otros colores
				// (otro traje, parpadeo de golpe) no es esta pose.
				// Hito 12: tambien con la paleta fundida (mismo RGB, brillo uniforme): el arte se pinta con ese brillo.
				bool colours = (src.palette_valid_pages & 1) != 0; int level = -1;
				for (std::size_t g = 0; g < p.palettes.size() && colours; ++g) { if (bound[g] < 0) continue;      // grupo sin comandos
					colours = palette_at_level(src.palette_raw + bound[g] * 16, p.palettes[g].pens, level); }
				if (!colours) { ++palette_miss; continue; }
				// Una firma que es subconjunto estricto de otra que tambien casa (mismo dibujo con piezas
				// de mas) no es ambigua: gana la mas completa.
				// La misma firma (mismos OBJ) en dos paquetes: manda el cargado despues. Asi un paquete
				// nuevo sustituye el arte de uno anterior sin tener que editarlo.
				if (count == 1 && matched == l.indices) count = 0;
				if (count == 1 && matched.size() != l.indices.size()) {
					bool current_big = l.indices.size() > matched.size();
					auto const &big = current_big ? l.indices : matched; auto const &small = current_big ? matched : l.indices;
					if (std::includes(big.begin(), big.end(), small.begin(), small.end())) { if (current_big) continue; count = 0; }
				}
				// hito 16: en el espejo, otra firma SIN entradas en comun es el dibujo del otro jugador: gana la mas cercana
				// al ancla de este jugador (distancia desde el centro de la caja de la firma, en pixeles nativos).
				int dist = std::abs(((ax >= 0x1c0 ? ax - 0x200 : ax) - 64) + p.width / 2 - anchor_x);
				if (count == 1 && mirror && std::find_first_of(matched.begin(), matched.end(), l.indices.begin(), l.indices.end()) == matched.end()) {
					if (dist >= best) continue;
					count = 0;
				}
				++count; best = dist; l.pose = int(slot); l.indices = std::move(matched); l.level = level < 0 ? 15 : level;
				// Origen de la firma en pantalla; mismas reglas de 9 bits con signo que el hardware.
				if (ax >= 0x1c0) ax -= 0x200;
				if (ay >= 0x100) ay -= 0x200;
				l.origin_x = ax - 64; l.origin_y = ay - 16;
			}
		}
		if (count > 1) { l.reason = REASON_AMBIGUOUS; l.pose = -1; l.indices.clear(); continue; }
		if (count == 0) { if (palette_miss) l.reason = REASON_PALETTE; continue; }
		l.reason = poses[l.pose].error; if (!l.reason && !poses[l.pose].art->usable()) l.reason = REASON_ART_ERROR;
		l.ready = !l.reason; l.art = poses[l.pose].art.get(); l.cox = poses[l.pose].ox; l.coy = poses[l.pose].oy;
	}
}

// FINALES-HD 0045: luchadores del catalogo en el PROLOGO de combate de un final (ver prologue_of). Mismo reconocimiento estricto
// que match_credits/match (comandos OBJ en posicion relativa mod 512, orden de la lista, paletas RGB con fundido uniforme), pero el
// personaje de cada actor no sale de FF864F/FF894F (en el final FF894F no es el luchador que se ve): actor 0 = ganador, actor 1 = el
// segundo personaje medido. Sin espejo (personajes distintos) ni semillas de borde (un dibujo cortado queda original). Lado de la
// pose: primero el del actor y, si no queda una sola firma, el otro. Una entrada OBJ reclamada por los dos actores deja los dos en
// original. Sin estado entre cuadros.
void compositor::impl::match_narrative(const frame_source &src, live actors[2]) const {
	auto ram8 = [&src](std::uint32_t a) { return int(src.ram8(src.user, a)); };
	int winner = prologue_winner(ram8); prologue_cast pc = prologue_of(winner);
	unsigned bits = 0; for (int layer : src.layer_order) if (layer >= 0 && layer < 4) bits |= 1u << layer;
	bool layout = bits == 15;
	int cast[2] = { winner, pc.second }; const bool alt0 = ram8(0xff8672) == 1;
	for (int actor = 0; actor < 2; ++actor) {
		live &l = actors[actor]; l = live(); l.reason = layout ? REASON_NO_MATCH : REASON_LAYOUT;
		int character = cast[actor];
		if (winner < 0 || character < 0 || character >= 16) { l.reason = REASON_NO_CONTEXT; continue; }
		if (!layout) continue;
		if (actor == 0 && char_pending[character] > 0) { l.reason = REASON_ART_PENDING; continue; }
		// Lado de la pose: primero el del actor (ganador = poses p1, segundo = p2); si no queda UNA firma, el otro lado.
		auto scan = [&](live &l, int side, int &count, int &palette_miss) {
		count = 0; palette_miss = 0;
		for (std::size_t slot = 0; slot < poses.size(); ++slot) {
			auto const &p = poses[slot];
			if (p.commands.empty() || (p.actor >= 0 && p.actor != side)) continue;
			// v27: el segundo es el derrotado de la ultima pelea (FF894F ya no lo dice): cualquier otro luchador con su arte entero en memoria
			if (actor == 0 ? p.character != winner : (p.character == winner && pc.second != winner) || p.error || !p.art->usable() || char_pending[p.character] > 0) continue;
			if (pc.second == winner && p.character == winner && p.art && bool(p.art->alt) != ((actor == 1) != alt0)) continue;      // mismo personaje: 0 su color (FF8672), 1 el otro
			auto const &seed = p.commands[0];
			for (int index = 0; index < src.obj_count; ++index) {
				auto const &o = src.objs[index];
				if (o.code != seed.code || ((o.attr ^ seed.attr) & ~31u) || o.mapped != int(seed.mapped)) continue;
				int bound[8]; for (std::size_t g = 0; g < p.palettes.size() && g < 8; ++g) bound[g] = p.palettes[g].row;
				int ax = mod512((o.x & 511) - seed.dx), ay = mod512((o.y & 511) - seed.dy);
				std::vector<int> matched; bool exact = true;
				for (auto const &cmd : p.commands) {
					int found = -1, found_count = 0;
					for (int i = 0; i < src.obj_count; ++i) { auto const &c = src.objs[i];
						if ((c.x & 511) == unsigned(mod512(ax + cmd.dx)) && (c.y & 511) == unsigned(mod512(ay + cmd.dy)) && c.code == cmd.code && !((c.attr ^ cmd.attr) & ~31u)
							&& (bound[cmd.group] < 0 || bound[cmd.group] == int(c.attr & 31)) && c.mapped == int(cmd.mapped)) { found = i; ++found_count; } }
					if (found_count != 1 || (!matched.empty() && found <= matched.back())) { exact = false; break; }
					bound[cmd.group] = int(src.objs[found].attr & 31);
					matched.push_back(found);
				}
				if (!exact) continue;
				bool colours = (src.palette_valid_pages & 1) != 0; int level = -1;
				for (std::size_t g = 0; g < p.palettes.size() && colours; ++g) { if (bound[g] < 0) continue;
					colours = palette_at_level(src.palette_raw + bound[g] * 16, p.palettes[g].pens, level); }
				if (!colours) { ++palette_miss; continue; }
				if (count == 1 && matched == l.indices) count = 0;      // misma firma en dos paquetes: manda el cargado despues
				if (count == 1 && matched.size() != l.indices.size()) {      // subconjunto estricto: gana la firma mas completa
					bool current_big = l.indices.size() > matched.size();
					auto const &big = current_big ? l.indices : matched; auto const &small = current_big ? matched : l.indices;
					if (std::includes(big.begin(), big.end(), small.begin(), small.end())) { if (current_big) continue; count = 0; }
				}
				++count; l.pose = int(slot); l.indices = std::move(matched); l.level = level < 0 ? 15 : level;
				if (ax >= 0x1c0) ax -= 0x200;
				if (ay >= 0x100) ay -= 0x200;
				l.origin_x = ax - 64; l.origin_y = ay - 16;
			}
		}
		};
		int count = 0, palette_miss = 0, count2 = 0, miss2 = 0;
		live first = l; scan(first, actor, count, palette_miss);
		if (count == 1) l = first;
		else { live second = l; scan(second, 1 - actor, count2, miss2);
			if (count2 == 1) { l = second; count = 1; }
			else { l = first; count = std::max(count, count2); palette_miss += miss2; } }
		if (count > 1) { l.reason = REASON_AMBIGUOUS; l.pose = -1; l.indices.clear(); continue; }
		if (count == 0) { if (palette_miss) l.reason = REASON_PALETTE; continue; }
		l.reason = poses[l.pose].error; if (!l.reason && !poses[l.pose].art->usable()) l.reason = REASON_ART_ERROR;
		l.ready = !l.reason; l.art = poses[l.pose].art.get(); l.cox = poses[l.pose].ox; l.coy = poses[l.pose].oy;
	}
	for (int a : actors[0].indices) for (int b : actors[1].indices) if (a == b) { actors[0].ready = actors[1].ready = false; actors[0].reason = actors[1].reason = REASON_AMBIGUOUS; }
}


}
