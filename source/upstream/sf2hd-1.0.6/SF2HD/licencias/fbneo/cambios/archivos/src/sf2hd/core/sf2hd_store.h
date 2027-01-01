// SF2HD v25y FASE 3: ALMACEN DE TEXTURAS EN LA TARJETA, lado del nucleo. Solo tipos: el nucleo dice QUE dibujos hay en RAM y cuales usa el
// cuadro; quien los sube es el blitter (../sf2hd_store_gpu.h). Todavia no se dibuja con ellos: nada de esto cambia la imagen.
//  - Un dibujo se nombra por un NUMERO ESTABLE (lo pone el nucleo al registrarlo) y una GENERACION (sube cada vez que sus pixeles vuelven a
//    entrar en memoria). Nunca por su puntero: el arte se suelta y se vuelve a pedir, y una direccion reutilizada daria el dibujo de otro.
//  - Alternativo por programa = guia + tablas de su personaje + dibujo normal (tres piezas), nunca el dibujo ya tenido.
//  - Solo lee el arte. No toca la RAM del juego ni depende de ella: con rollback, a lo sumo se sube antes o despues un dibujo.
#pragma once
#include <cstddef>
#include <cstdint>

namespace sf2hd {

// Los 4 bits altos del numero dicen que pieza es.
enum store_part : std::uint32_t {
	STORE_ART = 0x10000000u,        // dibujo de un paquete (ARGB, w x h)
	STORE_GUIDE = 0x20000000u,      // guia de un alternativo: pesos de 4 zonas, 1 texel por 4x4 px
	STORE_TABLE = 0x30000000u,      // tablas de color de un alternativo: 32x32x32x4 como imagen de 1024 x 128
	STORE_SUBST = 0x40000000u,      // sustitucion de la luz o variante de un efecto
	STORE_MAP = 0x50000000u,        // FASE 5: mapa de relieve (normales y profundidad). Cada carga es un objeto nuevo con numero nuevo: generacion siempre 1
	STORE_PARTS = 0xf0000000u
};
struct store_ref { std::uint32_t id, gen; };
struct store_item { std::uint32_t id, gen; int w, h; const std::uint32_t *px; const char *name; };      // px y name valen solo durante la llamada
struct store_view {
	const store_ref *frame; std::size_t frame_n;      // lo que usan las imagenes de los cuadros compuestos desde la llamada anterior
	bool frame_gaps;                                  // alguna imagen no se puede nombrar: ese cuadro no puede salir de la tarjeta
	const store_item *items; std::size_t items_n;     // todo lo que hay en RAM: primero los luchadores de la pelea, luego el resto
	std::size_t fighters_n;
	unsigned epoch;                                   // cambia cuando cambia items (algo entro o salio)
};
typedef void (*store_fn)(void *user, const store_view &view);

}
