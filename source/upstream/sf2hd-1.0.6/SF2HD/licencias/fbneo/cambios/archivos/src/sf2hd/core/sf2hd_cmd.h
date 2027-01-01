// SF2HD v25w FASE 2: LISTA DE ORDENES DE DIBUJO DE UN CUADRO.
// compose() se parte en DECIDIR (que se dibuja, donde, con que brillo, en que orden) y PINTAR (ejecutar la lista). La lista la llena
// compositor::decide y hoy la ejecuta el pintor del procesador (sf2hd_paint_cpu.h); un pintor de la tarjeta leera esta misma lista.
//  - SIN ESTADO: la lista es funcion pura del cuadro (RAM, lista OBJ latched, registros de scroll, paletas y arte en memoria). Entre cuadros
//    solo se reutiliza la CAPACIDAD de los vectores, nunca su contenido (rollback).
//  - Se pinta en orden: lo posterior tapa a lo anterior. Dentro de una orden, sus rectangulos no se pisan entre si.
//  - Todo va en pixeles HD enteros (lienzo 1536x896) y sin filtro. Los punteros valen mientras el que compone tenga tomado el cerrojo del arte.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sf2hd {

struct texture;           // dibujo en memoria (definicion en sf2hd_core.cpp)
struct normal_map;        // sf2hd_light.h

enum cmd_kind : std::uint8_t {
	CMD_IMAGE = 0,        // rectangulos de un dibujo HD
	CMD_NATIVE,           // PARCHE: pixeles originales 384x224 que nadie sustituye; cada uno se pinta 4x4
	CMD_SHADE,            // PARCHE: un color liso con el alfa de una mascara (elipse y contacto de las sombras)
	CMD_KINDS
};
enum cmd_owner : std::uint8_t { OWN_SCENE = 0, OWN_FIGHTER, OWN_PROP };       // quien la pide (escenario o pantalla, luchador, objeto o texto)
// De donde salen los pixeles de una CMD_IMAGE. tex = lo que se ve; stored = la textura del paquete a la que responde.
enum cmd_source : std::uint8_t {
	IMG_STORED = 0,       // tex == stored
	IMG_TINT,             // color alternativo por programa: stored = alterno (guia + tablas sobre su normal, tint_base); tex = ya tenido en el procesador
	IMG_SUBST             // sustitucion de la luz (escenario de noche) o variante de un efecto segun el atacante; mismo ancla que stored
};

// Rectangulo destino (pantalla) y origen (texel). Origen SIEMPRE en el marco de la textura; el espejo lo dice la orden y se aplica dentro del
// rectangulo. Destino y origen miden lo mismo salvo en las ordenes scaled. Los de tamaño igual ya vienen recortados a la pantalla.
struct cmd_rect { std::int16_t dx, dy, dw, dh, sx, sy, sw, sh; };

struct draw_cmd {
	cmd_kind kind = CMD_IMAGE;
	cmd_owner owner = OWN_SCENE;
	cmd_source how = IMG_STORED;
	bool scenery = false;         // es escenario: no se guarda en "behind" lo que tapa. false = si algo la tiene debajo, se guarda (reflejo planar)
	// ---- CMD_IMAGE ----
	bool flip_x = false, flip_y = false;
	bool opaque = false;          // silueta original: el alfa del dibujo solo dice si hay pixel (se escribe opaco)
	bool scaled = false;          // origen y destino miden distinto (group_w/group_h): texel = floor(i * sw / dw)
	bool partial = false;         // sus rectangulos salen de una silueta (plano original, recorte, mapa de propiedad), no de una caja
	// Color, en este orden: gris (desat 0..255), brillo CPS1 (level 0..15, 15 = tal cual), Niveles del fondo (levels) y zona de sombra (zone/256).
	// Los tres ultimos actuan por canal y por separado: juntos son UNA tabla de 256.
	std::uint8_t desat = 0, level = 15; bool levels = false; std::uint16_t zone = 256;
	// Luz (solo si la pasada lleva aux): material y mapa de normales/profundidad (nullptr = plano).
	std::uint8_t mat = 0;
	bool uv_div = false;          // columna del mapa = floor(x * nw / w) en vez del paso 16.16 de siempre (regiones recortadas o con fundido)
	const normal_map *normals = nullptr;
	const texture *tex = nullptr, *stored = nullptr;
	std::uint32_t first = 0, rects = 0;      // tramo de frame_cmds::rects
	// ---- parches ---- caja (NATIVE: px nativos; SHADE: px HD) y comienzo de sus datos en frame_cmds::pixels (NATIVE) o ::alpha (SHADE), por filas de w
	int x = 0, y = 0, w = 0, h = 0; std::uint32_t data = 0, rgb = 0;
};

// Una pasada = un lienzo. 0: el cuadro (o el mundo en 16:9). 1: el marcador aparte del 16:9.
struct cmd_pass {
	std::uint32_t first = 0, count = 0;      // tramo de frame_cmds::cmds
	std::uint32_t clear = 0;                 // color con el que empieza el lienzo
	bool alpha = false;                      // el lienzo lleva alfa premultiplicado (luz encendida, o marcador)
	bool aux = false;                        // escribe material y normales
	bool hud = false;                        // va al lienzo del marcador (limpieza por filas)
	bool touch = false;                      // anota las filas pintadas
};

struct frame_cmds {
	std::vector<draw_cmd> cmds; std::vector<cmd_rect> rects;
	std::vector<std::uint32_t> pixels;       // CMD_NATIVE
	std::vector<std::uint8_t> alpha;         // CMD_SHADE
	cmd_pass pass[2]; int passes = 0;
	const std::uint8_t *levels = nullptr;    // tabla de 256 de los Niveles del fondo (nullptr = sin niveles)
	bool behind = false;                     // guarda en el lienzo behind el escenario que se tapa (reflejo planar)
	bool skip_unlit = false;                 // paquete de luz generico: lo que no es luchador ni efecto solo escribe aux despues del primero que si lo es
	std::vector<std::shared_ptr<const texture>> keep;      // dibujos tenidos que usa la lista: la cache puede soltarlos en este mismo cuadro
	void reset() { cmds.clear(); rects.clear(); pixels.clear(); alpha.clear(); keep.clear(); passes = 0; pass[0] = pass[1] = cmd_pass(); levels = nullptr; behind = skip_unlit = false; }
};

// Lienzos del pintor del procesador.
struct paint_target { std::uint32_t *hd = nullptr, *aux = nullptr, *behind = nullptr, *hud = nullptr; unsigned char *rows = nullptr; };

}
