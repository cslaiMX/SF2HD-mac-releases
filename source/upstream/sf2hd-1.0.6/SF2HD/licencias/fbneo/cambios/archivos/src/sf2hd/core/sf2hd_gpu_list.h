// SF2HD v25y FASE 4: LA LISTA DE ORDENES COMO LA VE LA TARJETA.
// Es la misma frame_cmds del cuadro (sf2hd_cmd.h) con los dibujos nombrados por numero + generacion del almacen (sf2hd_store.h): el pintor de la
// tarjeta (../sf2hd_paint_gpu.h) nunca ve un puntero a un dibujo. rects, pixels, alpha y levels son los de la lista y valen SOLO durante la llamada.
//  - El pintor de la tarjeta corre dentro de compose(), con la lista ya decidida, y pinta el cuadro ENTERO o nada: cualquier cosa que no sea GPU_DONE
//    significa que lo pinta el procesador, como siempre.
//  - Los campos vienen ya reducidos a lo que de verdad hace el pintor del procesador con cada orden (el camino rapido del escenario solo mira levels).
#pragma once
#include "sf2hd_cmd.h"
#include "sf2hd_store.h"

namespace sf2hd {

enum gpu_mode : std::uint8_t {
	GPU_OFF = 0,          // solo el procesador
	GPU_SHOW,             // pinta la tarjeta y el procesador descansa; si la tarjeta no puede con el cuadro entero, pinta el procesador
	GPU_CHECK             // pruebas: pintan los dos, se comparan y se ve lo del procesador
};
enum gpu_why : std::uint8_t {
	GPU_DONE = 0,         // cuadro entero pintado en la tarjeta
	GPU_NOT_READY,        // el pintor no esta listo (arranque, cambio de modo)
	GPU_NO_NUMBER,        // un dibujo sin numero de almacen
	GPU_MISSING,          // un dibujo (o su guia, su normal o sus tablas) todavia no esta en la tarjeta
	GPU_STEP,             // orden no admitida (solo con SF2HD_GPU_PASO)
	GPU_NO_ROOM,          // los parches del cuadro no caben
	GPU_ERROR,            // fallo de la tarjeta: el pintor se apaga hasta cerrar el juego
	GPU_WHYS
};

struct gpu_cmd {
	cmd_kind kind; cmd_source how; std::uint8_t step;      // step: paso de la fase 4 que la introdujo (1..6)
	bool flip_x, flip_y, opaque, scaled, levels;
	std::uint8_t desat, level; std::uint16_t zone;
	store_ref tex, base, table;                // tex: el dibujo. IMG_TINT: tex = guia del alternativo, base = su dibujo normal, table = tablas de color
	std::uint32_t first, rects;                // CMD_IMAGE
	int x, y, w, h; std::uint32_t data, rgb;   // CMD_NATIVE (px nativos) y CMD_SHADE (px HD)
	// FASE 5, luz encendida: lo que la orden escribe en aux (material, normal y profundidad) y si guarda en behind lo que tapa
	bool aux, keep, soft, div, s3; std::uint8_t mat; // soft: orden con pixeles semitransparentes que se mezcla en el sombreador, exacto: el escenario en un cuadro con behind y todo en un lienzo transparente que lee la luz; div: columna del mapa = floor(tx * nw / tw) en vez del paso 16.16; s3: azul del mapa < 64 = material MAT_S3
	store_ref map; int tw, th;                 // mapa de relieve (id 0 = plano) y tamano del dibujo, que es la referencia de sus coordenadas
};
struct gpu_list {
	const gpu_cmd *cmds; const cmd_rect *rects; const std::uint32_t *pixels; const std::uint8_t *alpha; const std::uint8_t *levels;
	cmd_pass pass[2]; int passes;
	bool behind;                               // FASE 5: hay que guardar el escenario que se tapa (reflejo planar)
};
// Mapa de capas de un lienzo (pruebas), un valor por pixel HD.
enum gpu_layer : std::uint32_t { LAYER_COUNT = 0x0f, LAYER_TINT = 0x10, LAYER_ANY = 0x20, LAYER_CMD = 8 };      // semitransparentes desde la ultima opaca (tope 15); toca un alternativo; pintado; << 8 = ultima orden
struct gpu_check { const gpu_list *list; int pass; gpu_why why; const std::uint32_t *cpu, *layers; double cpu_ms, gpu_ms; const std::uint32_t *aux, *behind; };      // aux y behind: solo en el lienzo que los cierra; nullptr = no tocan
struct gpu_painter {
	void *user = nullptr;
	gpu_why (*paint)(void *user, const gpu_list &list) = nullptr;
	void (*check)(void *user, const gpu_check &c) = nullptr;      // solo con GPU_CHECK, una vez por lienzo
	int step = 6;                              // pruebas (SF2HD_GPU_PASO): por encima de este paso las ordenes se quitan para los dos pintores
};

}
