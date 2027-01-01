// SF2HD v24 LUZ (prueba): contrato entre el nucleo (CPU), el adaptador y el blitter (GPU) para la iluminacion dinamica.
// SOLO PRESENTACION Y SIN ESTADO: todo lo que aqui se rellena sale del cuadro que se esta dibujando (lista OBJ latched,
// registros de scroll efectivos, RAM de solo lectura, listas OBJ mas nuevas ya existentes). Nada se recuerda entre cuadros.
// Arquitectura: docs en v24-luz\LEER-RESULTADO.txt.
//  - El nucleo compone en CPU lo que no es escenario de fondo (luchadores, efectos, publico, cajas, HUD) sobre un lienzo
//    TRANSPARENTE con alfa premultiplicado, y escribe en un segundo bufer (aux) por pixel HD: material (A), normal X/Y (R,G)
//    y profundidad (B). Las capas 1 y 2 del escenario (cielo, nubes, piso, avion) y la valla NO las pinta: las pinta la GPU.
//  - Rellena light_packet: scroll efectivo, desplazamiento por fila del Scroll2, luces del Hadouken, cajas de los luchadores.
//  - El blitter D3D9 dibuja con un sombreador el escenario por capas iluminado, compone encima el lienzo de la CPU
//    iluminandolo segun el material y aplica destellos, sol y tonemap.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "sf2hd_fx.h"      // v24v: particulas de impacto sin estado

namespace sf2hd {

enum : std::uint8_t { MAT_NONE = 0, MAT_UNLIT = 1, MAT_FIGHTER0 = 2, MAT_FIGHTER1 = 3, MAT_PROP = 4, MAT_FX = 5,
	MAT_S1 = 6, MAT_S3 = 7, MAT_BFX = 8, MAT_HUD = 9 };      // v24y: MAT_HUD = OBJ del HUD (hud_obj) en paquetes con "rayos"      // v24f (Bison): estatuas, campana/columnas, efectos de Bison con emision parcial

// Mapa de normales + profundidad de una textura del paquete (cualquier resolucion; se muestrea proporcional a la textura).
// Pixel ARGB: R = nx, G = ny (OpenGL, +Y arriba, 128 = 0), B = nz (sin usar), A = profundidad 0..255.
struct normal_map { int w = 0, h = 0; std::vector<std::uint32_t> px; mutable signed char s3 = -1; mutable std::uint32_t store_no = 0; };      // v24w: s3 = tiene pixeles con azul < 64 (objeto vertical en el piso); -1 = sin mirar

// Luz puntual de una textura de efecto: centroide de emision en px HD de la textura (sin espejar) e intensidad relativa a la
// emision del proyectil A (light2.fx_lights de la prueba aprobada).
struct fx_light_template { float x = 0, y = 0, rel = 0; };
struct fx_template { bool projectile = false; std::vector<fx_light_template> lights; float glow[3] = { 0.05f, 0.47f, 1.0f };
	int mat = MAT_FX; int kind = 0;
	// v24t: emisivos. parpadeo 0..1 = variacion de la intensidad por cuadro, funcion pura del dibujo y su posicion en pantalla
	// (que dicta la ROM); actor = la plantilla es del arte de un LUCHADOR (cuerpo electrico de Blanka), no de un OBJ de efecto.
	float flicker = 0; bool actor = false; };
// v24t: emisor de un dibujo NATIVO sin arte HD (victima electrocutada): OBJ con alguno de esos codigos -> una luz en el centro de
// su caja (px nativos de pantalla), con su color. Sin estado: solo la lista OBJ del cuadro.
struct native_emitter { std::vector<std::uint16_t> codes; int row = -1; float glow[3] = { 1, 1, 1 }; float rel = 1; float flicker = 0; int min_count = 1;
	bool palette = false; };      // palette: color = el pen mas luminoso de esa fila de paleta en ESTE cuadro (fuego naranja / chispazo amarillo)      // v24f: material con el que se pinta y tipo de luz (0 Hadouken azul, 1 Psycho Crusher violeta)
// v24f: textura que sustituye a otra del paquete con la luz encendida (mismo tamano): escenario de noche, fuego violeta.
struct override_tex { int w = 0, h = 0; mutable std::vector<std::uint32_t> px; };

struct light_config {
	bool hud_mat = false;            // v24y: los OBJ del HUD van con material propio (MAT_HUD) para que los rayos no los toquen
	bool fighters_only = false;      // v24i: paquete generico (solo luchadores): el escenario no necesita aux
	float shadow_alpha = 0, shadow_ry_hd = 0, contact_alpha = 0, contact_h_hd = 0;
	bool niveles = false; std::uint8_t niveles_lut[256] = {};      // v24m: Niveles del fondo y el publico (solo con la luz encendida)
	// v24n: zona de sombra del piso (mascara en el marco de la textura de una region, 0 = sol, 255 = sombra). Por luchador y cuadro,
	// sin estado: s = media de la mascara en sus pies; sol x (1 - sol*s), borde x (1 - borde*s); OBJ del piso x (1 - obj*s).
	struct zona_obj { std::string prefix; int row = -1, half = 4; };
	struct zona_sombra { bool on = false; std::vector<std::uint8_t> mask; int w = 0, h = 0; std::string region = "s2-world";
		int row = 200, half = 12; float sol = 0.60f, borde = 0.85f, obj = 0.55f; std::vector<zona_obj> objs;
		// v24n (modelo v2): en sombra plena (s = 1): ambiente x amb; superior x (1 - sup_k) y tenida x sup; + cielo; + rebote lateral
		// desde el lado al sol (lado = el de menor s a +-lado_px de los pies; +1 si difieren menos de lado_umbral)
		float amb[3] = { 1, 1, 1 }, sup[3] = { 1, 1, 1 }, sup_k = 0;
		float cielo_dir[3] = { 0, 0.92f, 0.40f }, cielo_col[3] = { 0.45f, 0.62f, 1.0f }, cielo_i = 0, cielo_wrap = 0.6f;
		float reb_dy = -0.15f, reb_dz = 0.25f, reb_col[3] = { 1, 0.74f, 0.47f }, reb_i = 0, reb_borde = 0; int lado_px = 48; float lado_umbral = 0.05f;
		float filo_col[3] = { 1.0f, 0.50f, 0.14f }, filo_ancho = 3.2f, filo_i = 0;      // v24n: filo de luz (como el borde de Guile v24d) hacia el lado al sol, x s
	};
	zona_sombra zona;      // v24k: sombras del escenario (0 = las de siempre)
	// v24q: reflejo planar del piso mojado (luz.json "reflejo_planar"). La CPU describe por fila nativa donde cae la textura de la
	// region del piso (scroll y rowscroll REALES del cuadro) y guarda el color del escenario que tapan luchadores, efectos, sombras y
	// textos (lit_behind): con eso la GPU refleja el escenario aparte y cada luchador desde su linea de plantas. Sin estado.
	struct refl_planar { bool on = false; std::string region = "s2-world"; int floor_v = 0; };
	refl_planar refl;
	bool on = false;
	std::string scene;                                   // escena del paquete de escenario cuyas capas pinta la GPU
	std::vector<std::string> hide_regions;               // prefijos de id de regiones que pinta la GPU (valla)
	std::vector<std::string> hide_props;                 // ids de OBJ de escena que pinta la GPU (cupula y deriva)
	std::map<std::string, std::shared_ptr<normal_map>> normals;   // ruta de textura normalizada -> mapa
	std::map<std::string, fx_template> fx;               // ruta de textura normalizada -> luces del efecto
	float hado_i = 7.0f;                                  // intensidad base del Hadouken
	int fence_x = 270, fence_y = 1872;                    // origen (px nativos de mundo del Scroll3) de la textura de la valla
	// v24f: varios paquetes de luz (uno por escenario)
	int pack = 0;                                         // indice del paquete (el blitter elige sus texturas y sombreador)
	unsigned gpu_layers = 6;                              // bit n = la capa n la pinta la GPU (Guile: 1 y 2; Bison: 2)
	std::map<std::string, int> region_mats;               // prefijo de id de region -> material (por defecto MAT_PROP)
	std::map<std::string, std::shared_ptr<override_tex>> overrides;   // ruta normalizada -> textura de noche / fuego violeta
	std::vector<native_emitter> native_fx;                 // v24t: emisores de dibujos nativos
	// v24u: variante de un efecto segun el ATACANTE (el que no es la victima mas cercana al efecto; personajes de la RAM): el
	// impacto del Sonic Boom reutiliza el del Hadouken (mismos OBJ y paleta 14) -> arte dorado y su luz si el atacante es Guile.
	// Hadouken ROJO (rojo = true): el estallido sale de la ranura de un Hadouken rojo de Ryu o Ken (fx::impacto_rojo).
	struct fx_variant { int attacker = -1; std::string key; std::shared_ptr<override_tex> tex; bool rojo = false; };
	std::map<std::string, std::vector<fx_variant>> variants;      // ruta normalizada del efecto -> variantes (vale la primera que se cumple)
	std::map<std::string, float> dip;                     // ruta del dibujo -> bajada de exposicion durante el ataque (0..1)
	// v24v: particulas de impacto (tabla comun de emisivos, bloque "particulas"). Sin estado: sf2hd_fx.h. on = false -> nada nuevo.
	struct particulas_cfg { bool on = false, hadouken = true, sonic = true, tiger = true, yoga = true, blanka = true, psycho = true;
		float luz = 1.0f, ganancia = 1.0f, reflejo = 0.8f, bajada = 1.0f;
		// relieve = false: la luz tenue de las particulas NO obliga a componer las normales de las capas del escenario (las ilumina
		// con normal de frente, como el prototipo): sin coste de CPU. true = con relieve (unos +2,5 ms de compositor mientras dura).
		bool relieve = false;
		float estelas = 0.0f; int elec = 0; int rayos_alt = 0; };      // v25h: fuerza de las estelas de movimiento (ini estelas, 100 = 1) y halo de la electricidad (ini blanka_electricidad)
	particulas_cfg particulas;
};

// Normaliza una ruta de textura para buscarla en los indices (barras '/', minusculas, sin "./").
inline std::string light_key(const std::string &path) {
	std::string k; k.reserve(path.size());
	for (char c : path) k.push_back(c == '\\' ? '/' : (c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c));
	while (k.compare(0, 2, "./") == 0) k.erase(0, 2);
	return k;
}

struct light_point { float x = 0, y = 0, i = 0, rel = 0; int kind = 0; int owner = -1;      // v24t: owner = luchador cuyo arte emite (no se ilumina a si mismo)
	 float r = 0.05f, g = 0.47f, b = 1.0f; };   // v24i: color de la luz (glow_color de la plantilla)   // px HD de pantalla, intensidad final, emision relativa al proyectil A
struct light_packet {
	bool valid = false;
	int level = 15;                                       // brillo CPS1 de la escena (fundidos)
	// Desplazamientos (px nativos) de pantalla a textura: x_tex = x_pantalla + off, y_tex = y_pantalla + off.
	int s1x = 0, s1y = 0;                                 // cielo (lienzo de la region del Scroll1)
	int s2y = 0;                                          // Scroll2 vertical (piso, nubes, avion)
	int s3x = 0, s3y = 0;                                 // valla (Scroll3)
	float s2_row[224] = {};                               // por fila nativa de pantalla: x de textura del Scroll2 = x pantalla + s2_row
	float sole_y[2] = { 0, 0 }; float grounded[2] = { 0, 0 };      // v24h: linea de plantas del dibujo HD (px HD, una fila por debajo de la
	                                                                // ultima opaca) y apoyo 0..1 (1 = en el suelo), igual que la sombra de contacto
	float ground_y = 0;     // v24f: suelo en pantalla (px HD) = centro de la sombra de los luchadores; 0 = sin sombra
	int pack = -1; float dip = 0; int emitter = -1;       // v24f: paquete, bajada de exposicion del ataque, actor que emite (no se ilumina con su luz)
	float boost = 0, pool_x = 0;                          // refuerzo de las luces del Hadouken (0 = sin luces) y x HD del charco
	int nlights = 0; light_point lights[16];
	int fx_box[4] = { 0, 0, 0, 0 };                       // caja HD de los efectos pintados (para el resplandor), x1<=x0 = ninguna
	bool fx_from_newer = false;                           // las luces salen de una lista OBJ mas nueva (cuadro de parpadeo)
	bool actor_on[2] = { false, false }; int actor_box[2][4] = {};   // caja HD del arte de cada luchador
	int fighters_with_maps = 0;                           // diagnostico: luchadores pintados con mapa de normales propio
	int hidden_x[2] = { -9999, -9999 };
	float shade_s[2] = { 0, 0 };                          // v24n: zona de sombra en los pies de cada luchador (0 sol .. 1 sombra)
	// v24q: reflejo planar. Por fila nativa de pantalla: x de textura (px nativos, ya con la mascara del periodo si la region da la
	// vuelta) en x = 0, fila de textura (px nativos) y 1 si la fila cae en la textura; refl_ys = primera fila HD del piso.
	bool refl_ok = false; float refl_rows[224][3] = {}; int refl_ys = 0, refl_period = 0, refl_wrap = 0;
	// v24v: particulas de impacto del cuadro (primitivas para la GPU; sus luces ya van en lights) y datos de diagnostico
	fx::frame fx; float fx_gain = 1, fx_refl = 0, fx_dip = 1; int fx_nl = 0;      // fx_nl = luces de particulas que no piden relieve
	float fx_G = 0, fx_cam = 0; int fx_us = 0, fx_row = 0, fx_camram = 0, fx_px[2] = { 0, 0 }, fx_nsh = 0; float fx_shx[2] = { 0, 0 };
	float shade_side[2] = { 1, 1 };                       // v24n: lado de la calle al sol (+1 derecha, -1 izquierda) para el rebote                  // diagnostico: x nativa del OBJ original de las piezas ocultas (deriva, cupula)
};

}
