// SF2HD portable presentation core - API v1 (hito 1).
// Independiente del emulador: no conoce MAME, FBNeo, D3D ni el sistema de archivos.
// Solo presentacion: lee el cuadro actual y produce una imagen 1536x896. No escribe
// nada en el estado emulado y NO guarda estado entre cuadros (compatible con rollback).
// Documento de diseno: docs/FBNEO-NUCLEO-PORTABLE.txt
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <set>
#include "sf2hd_light.h"      // v24 LUZ
#include "sf2hd_store.h"      // v25y FASE 3
#include "sf2hd_gpu_list.h"      // v25y FASE 4

namespace sf2hd {

enum : int { NATIVE_W = 384, NATIVE_H = 224, SCALE = 4, HD_W = NATIVE_W * SCALE, HD_H = NATIVE_H * SCALE };

// Color CPS1 crudo (palabra de la RAM de paleta) -> RGB888. Formula comun de MAME y FBNeo.
// El nucleo compara paletas SIEMPRE en este espacio, nunca en el formato de pantalla del emulador.
inline std::uint32_t cps1_rgb888(std::uint16_t raw) {
	int bright = 0x0f + ((raw >> 12) << 1);
	int r = ((raw >> 8) & 15) * 0x11 * bright / 0x2d, g = ((raw >> 4) & 15) * 0x11 * bright / 0x2d, b = (raw & 15) * 0x11 * bright / 0x2d;
	return 0xff000000u | (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | std::uint32_t(b);
}

// Un OBJ tal como el hardware lo va a dibujar en este cuadro (lista latched), palabras crudas.
// La lista va en orden de tabla: el indice 0 es el de mayor prioridad; el hardware dibuja del
// ultimo al primero. El nucleo solo usa orden RELATIVO, nunca el indice absoluto (FBNeo compacta
// la lista y MAME no).
struct obj_entry {
	std::uint16_t x, y, code, attr;
	std::int32_t mapped;            // codigo tras el mapeador de bancos del juego; <0 = no se dibuja
};

// Planos nativos que el nucleo pide al emulador (384x224, ARGB8888, alfa 0 = no cubierto).
// El emulador los pinta con SU propio rasterizador, asi lo no sustituido es identico al original.
enum plane_kind : int {
	PLANE_TILE = 1,        // a = capa scroll 1..3, pasada normal
	PLANE_TILE_HIGH = 2,   // a = capa scroll 1..3, solo los pixeles con prioridad sobre los OBJ
	PLANE_OBJ_RANGE = 3    // a..b = indices de lista (inclusive), dibujados en orden de hardware
};

// Geometria efectiva de un tilemap en este cuadro (registros latched en el vblank).
// Hito 1 no la consume; forma parte del contrato para las regiones de escena (hito 2).
struct layer_geometry {
	bool enabled = false;
	int scroll_x = 0, scroll_y = 0;          // ya con los offsets de pantalla del emulador aplicados
	const std::uint16_t *rowscroll = nullptr; // solo scroll2, 1024 palabras en orden nativo del anfitrion; nullptr = sin rowscroll
	int rowscroll_start = 0;                  // desplazamiento de linea: fila = rowscroll[(rowscroll_start + y_pantalla) & 1023]
	int period = 0;                          // 512 / 1024 / 2048 px de mundo
};

// Entrada de un cuadro. Todo es de solo lectura y solo vale durante la llamada a compose().
struct frame_source {
	// 0038: salida auxiliar SOLO presentacion: 0 completa, 1 mundo, 2 HUD premultiplicado.
	// No cambia firmas, RAM, guardias ni savestates. Solo se usa en combate 16:9.
	// 3 = pantalla de seleccion sin el mapa (v27 globo): lienzo transparente premultiplicado con la barra, las fotos y los textos. Solo si el mapa HD esta vigente (result.map_out); si no, vale como 0.
	int view_plane = 0;
	// 0038f: salida HUD opcional junto al mundo; comparte firmas/residencia del MISMO cuadro.
	std::uint32_t* view_hud = nullptr;
    // 0038f: mascara conservadora de filas tocadas del buffer HUD reutilizable.
    // Opcional: buffer inicial cero; entrada=filas sucias previas, salida=actuales.
    // Solo metadata de almacenamiento del anfitrion, nunca estado emulado.
    unsigned char* view_hud_rows = nullptr;
	bool view_native = false; // 0038c: mismos planos sin sustituciones; solo durante el fundido.
	void *user = nullptr;
	const obj_entry *objs = nullptr;
	int obj_count = 0;
	const std::uint16_t *palette_raw = nullptr;   // 0xC00 palabras, indice logico pagina*0x200 + fila*16 + pen
	std::uint32_t palette_valid_pages = 0;        // bit n = pagina n vigente en este cuadro
	int layer_order[4] = { -1, -1, -1, -1 };      // de abajo hacia arriba; 0 = OBJ, 1..3 = scroll, -1 = omitida
	std::uint32_t backdrop_argb = 0xff000000u;
	layer_geometry layers[4];                     // [1..3]
	const std::uint32_t *native_argb = nullptr;   // framebuffer original del cuadro (para autoverificacion)
	std::uint8_t (*ram8)(void *user, std::uint32_t address) = nullptr;   // RAM principal 68k, solo lectura
	unsigned proy_azules = 0, proy_viejas = 0;   // v30: apuntes del anfitrion sobre las 8 ranuras de proyectil (ver hadouken_rojo en sf2hd_fx.h); solo color del estallido
	const fx::notas *proy_notas = nullptr;   // v30h: apuntes de estallido (proyectiles bloqueados o que chocan)
	bool (*render_plane)(void *user, int kind, int a, int b, std::uint32_t *argb_384x224) = nullptr;
	// Opcional (rendimiento): igual que render_plane pero solo se garantiza el contenido del rectangulo
	// [x0,x1) x [y0,y1) de la pantalla; el resto del bufer queda sin definir. El nucleo lo usa para los tramos
	// de OBJ, cuyo rectangulo envolvente calcula de la lista (x, y, tamano de cada comando).
	bool (*render_plane_rect)(void *user, int kind, int a, int b, std::uint32_t *argb_384x224, int x0, int y0, int x1, int y1) = nullptr;
	// Fase de la guardia (hito 5). El nucleo la deriva del cuadro con la funcion pura de sf2hd_guard.h
	// (RAM del cuadro + letra del dibujo de guardia reconocido en la lista OBJ mostrada); no recuerda nada.
	// El adaptador solo aporta el DESFASE propio de su emulador: cuantos cuadros va la lista OBJ mostrada
	// por detras de la RAM que entrega ram8 (medido: FBNeo 3, MAME 2; docs/FBNEO-NUCLEO-PORTABLE.txt seccion 11).
	// -1 = sin fase (siempre pose base).
	int guard_lag_frames = -1;
	// Listas OBJ mas nuevas que la mostrada, en el mismo formato que objs: newer_objs[k-1] es la que se mostrara
	// k cuadros despues (k = 1..guard_lag_frames-1). Solo se usan para confirmar que el ciclo de guardia dio la
	// vuelta (y no que se acaba de entrar en guardia). nullptr = no disponible (ese caso queda sin fase).
	const obj_entry *newer_objs[3] = { nullptr, nullptr, nullptr };
	int newer_obj_count[3] = { 0, 0, 0 };
	bool guard_debug = false;                     // diagnostico: rellena frame_result.guard_newer siempre
	// Celda de tilemap (codigo y atributos crudos) para las firmas de escena. false = no disponible.
	bool (*tilemap_cell)(void *user, int layer, int col, int row, std::uint16_t &code, std::uint16_t &attr) = nullptr;
	// Color con el que el emulador pinta una entrada de paleta logica en sus planos (para filtros).
	std::uint32_t (*plane_color)(void *user, int palette_index) = nullptr;
	// v24 LUZ (sf2hd_light.h): si el paquete de luz esta cargado y su escena esta vigente, el nucleo deja las capas 1-2 y la
	// valla a la GPU, compone lo demas con alfa premultiplicado y rellena lit_aux (material/normal/profundidad por pixel HD)
	// y lit_packet. nullptr = comportamiento anterior. Solo presentacion, sin estado.
	std::uint32_t *lit_aux = nullptr;
	light_packet *lit_packet = nullptr;
	// v24q: color del escenario debajo de lo que no es escenario (luchadores, efectos, sombras, textos), para el reflejo planar.
	// 0 = no tapado en este cuadro. Lo usa solo el paquete de luz con "reflejo_planar"; nullptr = no se escribe.
	std::uint32_t *lit_behind = nullptr;
	gpu_mode gpu = GPU_OFF;      // v25y FASE 4: quien pinta este cuadro (sf2hd_gpu_list.h). Con GPU_SHOW y result.on_gpu los lienzos de aqui no se tocan
};

// Servicios del anfitrion usados SOLO en la carga (antes de jugar; cero E/S durante la partida).
struct host_api {
	void *user = nullptr;
	bool (*read_file)(void *user, const char *path, std::string &bytes) = nullptr;
	bool (*load_rgba)(void *user, const char *path, std::vector<std::uint32_t> &argb, int &width, int &height) = nullptr;
	// Tamano de una imagen sin decodificarla (cabecera). Opcional: sin el, la carga por pelea no esta disponible
	// y todo el arte se decodifica al cargar el paquete (comportamiento de los hitos 1-7).
	bool (*image_size)(void *user, const char *path, int &width, int &height) = nullptr;
	// Opcional: se llama una vez desde el hilo de carga al arrancar (p. ej. para bajarle la prioridad).
	void (*worker_begin)(void *user) = nullptr;
	void (*log)(void *user, const char *text) = nullptr;
	// v23c (opcional): lee un archivo entero en bytes (los .sf2hdpak; una sola lectura secuencial). Sin el se usa read_file
	// y una copia. Puede llamarse desde los hilos de carga.
	bool (*read_blob)(void *user, const char *path, std::vector<unsigned char> &bytes) = nullptr;
	// v25v (opcional): lee solo size bytes desde offset (un trozo de un .sf2hdpak). Puede llamarse desde los hilos de carga.
	bool (*read_range)(void *user, const char *path, std::uint64_t offset, std::size_t size, std::vector<unsigned char> &bytes) = nullptr;
	// v25e (opcional, solo presentacion): avance de la carga del catalogo (paquetes registrados / total) para la pantalla de carga.
	void (*progress)(void *user, int done, int total) = nullptr;
};

// Motivos por los que un actor no se sustituye (0 = sustituido). Compatibles con los del compositor MAME.
enum reason : int {
	REASON_OK = 0, REASON_ART_ERROR = 1, REASON_NO_MATCH = 5, REASON_PALETTE = 6, REASON_NO_CONTEXT = 7,
	REASON_AMBIGUOUS = 8, REASON_LAYOUT = 10, REASON_INTERLEAVED = 13,
	REASON_ART_PENDING = 14      // firma reconocida, pero su textura aun no esta en memoria (carga por pelea)
};

// Como se mantiene el arte en memoria (hito 8). Es politica de PRESENTACION: decide que texturas estan
// decodificadas, nunca que se emula. Con el arte pendiente se pinta el original.
enum residency_mode : int {
	RESIDENCY_ALL = 0,         // todo lo listado, al cargar los paquetes (hitos 1-7)
	RESIDENCY_FIGHT = 1,       // solo los dos personajes y el escenario de la pelea, en un hilo aparte
	RESIDENCY_FIGHT_SYNC = 2   // igual, pero decodificando dentro de update_residency (pruebas deterministas)
};

struct frame_result {
	unsigned screen_contexts = 0; // V20 diagnostic bits: postfight, continue, gameover
	bool map_out = false; int map_level = 15;      // v27 globo: el cuadro salio sin mapa (view_plane 3), y nivel de brillo CPS1 (0..15) que lleva el mapa
	int screen_gray = 0;
	int scene_regions = 0;              // regiones de escena sustituidas en este cuadro
	int scene_props = 0;                // OBJ de escena (instancias) sustituidos en este cuadro
	int native_n = 0; short native_idx[128] = {};      // v24l (diagnostico): entradas OBJ visibles que se pintan en nativo (sin actor ni objeto HD)
	bool actor_cut[2] = { false, false };   // v23d fase 4: el actor casa una firma cortada por el borde (comandos fuera de pantalla omitidos)
	int scene_majority = 0;             // v23d: de scene_regions, las pintadas por mayoria de celdas (cuadro intermedio de una animacion)
	int actor_segments[2] = { 0, 0 };   // tramos de OBJ propios separados por OBJ ajenos (1 = contiguo)
	bool on_gpu = false;           // v25y FASE 4: el cuadro esta pintado en la tarjeta y NO en hd
	bool presented = false;        // true = hd contiene el cuadro completo; false = usar el original
	int actor_pose[2] = { -1, -1 };
	int actor_reason[2] = { REASON_NO_CONTEXT, REASON_NO_CONTEXT };
	int planes_rendered = 0;
	// Guardia: registro del guion y tick devueltos por la fase (-1 = sin fase) y si se pinto el intermedio.
	int guard_record[2] = { -1, -1 }, guard_tick[2] = { -1, -1 };
	char guard_letter[2] = { 0, 0 };       // letra del dibujo de guardia reconocido (0 = no es guardia)
	bool guard_intermediate[2] = { false, false };
	char guard_newer[2][3] = { { '?', '?', '?' }, { '?', '?', '?' } };   // solo con guard_debug
	// Ciclos por fase (hito 8): ciclo del dibujo reconocido (-1 = ninguno), tick del ciclo mostrado (-1 = sin
	// fase: se pinta el arte normal de la pose) y cuadro HD elegido por la tabla tick -> cuadro (-1 = ninguno).
	int cycle_index[2] = { -1, -1 }, cycle_tick[2] = { -1, -1 }, cycle_frame[2] = { -1, -1 };
	// Hito 17 (solo informes): origen de la firma de cada actor en px nativos, y sombras pintadas: caja opaca original
	// [x0, y0, x1, y1], caja de sus comandos [x0, y0, x1, y1], entradas, codigo y atributo de la primera.
	int actor_anchor_y[2] = {}; bool actor_anchor_valid[2] = {}; // 0038d: ancla fisica OBJ latched, px nativos
	int actor_box_hd[2][4] = {}; // diagnostico: caja alfa del arte, px HD, antes del recorte
	int actor_origin[2][2] = { { 0, 0 }, { 0, 0 } };
	int shadows = 0; int shadow_box[4][8] = {}; int shadow_entries[4] = {}; unsigned shadow_code[4] = {}, shadow_attr[4] = {};
};

// ---- Regiones de escena (contrato de diseno; implementacion en hito 2) ----------------------
// Como se obtiene el alfa de una region HD de escenario:
//   SCENE_ALPHA_NATIVE_PEN15_NEAREST4X : silueta = pixeles no transparentes del tile original
//       ampliados x4 (unico modo del compositor MAME actual, "native_pen15_nearest4x").
//   SCENE_ALPHA_TEXTURE                : silueta = canal alfa PROPIO del PNG; la region puede
//       pintar fuera de la silueta original (bordes suaves). Lo necesita el escenario nuevo de Guile.
enum scene_alpha_mode : int { SCENE_ALPHA_NATIVE_PEN15_NEAREST4X = 0, SCENE_ALPHA_TEXTURE = 1 };
struct scene_region {
	int layer = 0;                       // 1..3
	int world_x = 0, world_y = 0;        // origen en pixeles de mundo del tilemap (nativos)
	int width = 0, height = 0;           // tamano nativo del area original que sustituye
	int margin = 0;                      // px nativos que el arte puede sobresalir (solo SCENE_ALPHA_TEXTURE)
	scene_alpha_mode alpha = SCENE_ALPHA_NATIVE_PEN15_NEAREST4X;
	std::string file;                    // PNG (width+2*margin)*4 x (height+2*margin)*4
	std::vector<std::uint32_t> cell_signature;   // tiles+paleta esperados; si no coinciden -> original
};

class compositor {
public:
	compositor();
	~compositor();
	// Carga un paquete de combate (formato packs/combat-demo-available-v1/combat-manifest.json).
	bool load_combat_pack(const host_api &host, const char *manifest_path);
	// Carga un paquete en cualquiera de los formatos admitidos (v1 de combate o "sf2hd-actor-pack-v2").
	// Se puede llamar varias veces: las firmas se acumulan. Formato v2: docs/FBNEO-PACK-V2.txt
	bool load_pack(const host_api &host, const char *manifest_path);
	// V20 packaged immutable catalog: dimensions and manifests in one sequential read.
	bool load_catalog(const host_api &host, const char *path, const std::string &pack_list);
	// Compone el cuadro. hd = 1536x896 ARGB8888. Devuelve result.presented; si es false el
	// contenido de hd no debe mostrarse (el emulador ensena su cuadro original).
	bool compose(const frame_source &source, std::uint32_t *hd, frame_result &result) const;
	// ---- Carga por pelea (hito 8) ----
	// Debe fijarse ANTES de cargar paquetes. Con RESIDENCY_FIGHT* los paquetes solo registran firmas y tamanos;
	// las texturas se decodifican cuando update_residency ve en la RAM que personajes y que escenario se van a
	// jugar (pantalla de VS) y se liberan las de la pelea anterior.
	void set_residency(const host_api &host, residency_mode mode);
	// v23c: arte empaquetado (.sf2hdpak, formato CARGA-B). Antes de load_catalog. index_path = paks.idx (lista de paks y
	// textura -> pak, con el tamano y el CRC del catalogo con el que se construyeron). Si el indice falta, no corresponde
	// al catalogo o un pak no valida, esa textura se lee del PNG suelto como siempre. Solo cambia de donde salen los pixeles.
	bool use_paks(const host_api &host, const char *index_path);
	int use_guides(const host_api &host, const char *list_path);      // v25v: alternos por programa (guia + tablas); ver el .cpp
	// v23c: disparo temprano de la carga por pelea (cada jugador humano al confirmar; el rival de la CPU por el escenario;
	// sin ids transitorios). false = disparo de la v23b (los dos confirmados o FF8005 = 4). Fijarlo antes de jugar.
	void set_early_load(bool on);
	// v23d: escenas por mayoria de celdas. percent = umbral (1..100) de celdas que deben casar para pintar la mejor variante de un
	// grupo de escenario cuando ninguna casa entera (cuadro intermedio de una animacion o estado sin variante en el paquete).
	// 0 = apagado (comportamiento v23c). Politica de presentacion, sin estado entre cuadros. Fijarlo antes de jugar.
	void set_scene_majority(int percent, int single_percent = 85);      // single_percent: grupos de UNA sola variante
	// v23d: espejo (mismo personaje en los dos lados): si los dos actores reclaman las mismas entradas OBJ, se las queda el dueno por
	// color (FF8672 / FF8972 frente al paquete normal/alternativo de la pose) o el mas cercano a su ancla, y el otro busca sin ellas.
	// false = comportamiento v23c.
	void set_mirror_fix(bool on);
	// v23d: contexto de escena tambien en pantallas que dibujan un escenario (ranking: FF8000 0x0E/0x10, FF8004 2). false = v23c.
	void set_stage_screens(bool on);
	// v23d fase 4: los comandos de una firma cuya X de OBJ caeria fuera de 0..511 (el juego no los emite: borde de pantalla) son
	// opcionales; una firma cortada por el borde casa con la completa sin alias. false = comportamiento v23c.
	void set_edge_optional(bool on);
	// v24 LUZ: configuracion de iluminacion (inmutable tras cargarla). nullptr = sin luz (comportamiento v23J).
	void set_light(std::shared_ptr<const light_config> config);
	// v24c: menu de opciones (solo presentacion, se puede cambiar entre cuadros): personajes HD u originales, fondos HD u originales.
	void set_presentation(bool hd_actors, bool hd_stage);
	// Diagnostico: paks abiertos, texturas decodificadas desde pak y desde PNG suelto (carga por pelea).
	void pak_stats(int &opened, int &from_pak, int &from_png) const;
	// Una vez por cuadro dibujado, antes de compose(). Solo lee RAM. No toca nada emulado.
	void update_residency(const frame_source &source);
	std::uint64_t resident_bytes() const;            // arte decodificado en memoria ahora
	std::uint64_t peak_resident_bytes() const;
	std::uint64_t listed_bytes() const;              // lo que ocuparia todo lo listado (carga completa)
	int resident_textures() const;
	bool residency_idle() const;                     // nada pendiente de cargar o liberar
	// v24p: carga por pelea de los datos de luz (politica de cache del adaptador; no cambia nada emulado)
	unsigned light_want_chars() const;               // personajes de la pelea vigente (normal y alterno); todos con carga completa
	bool light_want_scene(const std::string &scene) const;      // la escena es la del escenario de la pelea vigente
	void drop_override(const std::string &key);      // suelta la sustitucion ya convertida de esa textura (el adaptador libera la suya)
	void set_light_substitutes(const std::set<std::string> &keys, const std::set<std::string> &have);      // v24p: escena sustituida con la luz encendida (su original no se carga) / su sustitucion ya en memoria
	// v25g: dibujos sustituidos (texturas que ningun dibujo vigente usa; no se cargan). Claves light_key de las de esos personajes: sus
	// mapas de luz tampoco hacen falta. Solo politica de cache.
	void superseded_keys(unsigned chars, std::set<std::string> &out) const;
	void set_lazy_screens(bool on);      // v25v: false = todas las pantallas siempre en memoria (como la v25u). Antes de cargar paquetes.
	// v25y FASE 3: almacen de texturas en la tarjeta (sf2hd_store.h). Apagado de fabrica: no reserva memoria ni hace nada. Encenderlo antes de cargar
	// paquetes. store_access llama a fn UNA vez con el arte quieto (cerrojo tomado) y olvida lo anotado de los cuadros anteriores.
	void store_enable(bool on);
	void store_access(store_fn fn, void *user);
	// v25y FASE 5: los mapas de relieve que hay en memoria (nombre para el diagnostico, mapa): primero los de los luchadores (los n primeros), luego los del escenario
	void store_maps(std::vector<std::pair<std::string, std::shared_ptr<const normal_map>>> maps, std::size_t fighters);
	void set_gpu_painter(const gpu_painter *p);      // v25y FASE 4: el pintor de la tarjeta (nullptr = ninguno). Exige el almacen encendido
	void set_prune(bool on);      // false = como la v25f (se cargan tambien los dibujos sustituidos). Antes de cargar paquetes.
	// v25g: memoria del arte por categoria (diagnostico, SF2HD_MEM_REPORT). Bytes reservados de los pixeles; overhead = indices de filas.
	struct memory_report { std::uint64_t fighter[16][2] = {}; std::uint64_t scene = 0, screens = 0, other = 0, overhead = 0, ovr = 0, lv = 0, catalog = 0, pak_open = 0, superseded_listed = 0;
		int textures = 0, superseded = 0, poses = 0, dead_poses = 0, delta_fallback = 0;
		std::uint64_t tint = 0, tint_n = 0; double tint_ms = 0, tint_max = 0; };      // v25v: dibujos tenidos en cache + tablas; cuantos se tineron y cuanto tardo
	void memory(memory_report &out) const;
	int cycle_count() const;
	const char *cycle_id(int cycle) const;
	int pose_cycle(int pose) const;                  // ciclo al que pertenece la pose (-1) y su dibujo
	int pose_cycle_drawing(int pose) const;
	int owner_map_count() const;
	int scene_region_count() const;
	int scene_prop_count() const;
	// Diagnostico: reparte SIEMPRE el arte por comando OBJ con el mapa de propiedad (como si cada
	// comando estuviera separado por OBJ ajenos). La imagen debe salir identica a la normal.
	void debug_force_owner_maps(bool on);
	// Comprueba que la descomposicion en planos reproduce el framebuffer original del cuadro.
	// Devuelve el numero de pixeles distintos (0 = identico), o -1 si no se pudo comprobar.
	int verify_decomposition(const frame_source &source) const;
	int pose_count() const;
	int usable_pose_count() const;
	int texture_count() const;
	std::uint64_t texture_bytes() const;
	const char *pose_key(int pose) const;
private:
	struct impl;
	// v25w FASE 2: compose() = decide() (llena la lista de ordenes de sf2hd_cmd.h, sin tocar lienzos) + impl::paint() (la ejecuta).
	bool decide(const frame_source &source, frame_result &result, struct frame_cmds &out) const;
	std::unique_ptr<impl> m;
};

}
