// SF2HD portable core - fase de un CICLO de animacion (guardia de pie, caminar adelante, caminar atras...)
// derivada SOLO del cuadro actual (sf2ce World 920513). Es la funcion de la guardia (sf2hd_guard.h) con la tabla
// del guion como DATO del paquete en vez de una tabla fija: mismo metodo, misma validacion por dibujo mostrado.
// Funcion pura, sin memoria entre llamadas: compatible con rollback y con cargar un estado. Solo lee RAM.
// Guiones y pruebas: research/walk-phase-ram-v1.json; formula: docs/GUARDIA-FASE-DESDE-RAM.txt seccion 4.
#pragma once
#include <cstdint>
#include "sf2hd_guard.h"

namespace sf2hd {

// Guion ROM de un ciclo: registros de 24 bytes consecutivos desde first; dur[i] ticks cada uno; drawing[i] = indice
// del dibujo ORIGINAL de ese registro dentro del ciclo (dos registros pueden compartir dibujo: guardia A D A B C B).
struct cycle_script { std::uint32_t first = 0; int character = -1, n = 0, total = 0; std::uint8_t dur[16] = {}, drawing[16] = {}; };

struct cycle_phase_result {
	bool valid = false;        // false -> no se sabe en que tick del ciclo esta lo mostrado
	int record = 0, tick = 0;  // registro del guion mostrado y tick dentro de el
	int pos = 0;               // tick del CICLO mostrado, 0..total-1 (posicion 0 = primer tick del registro 0)
};
enum : int { CYCLE_NO_DRAWING = -1, CYCLE_UNKNOWN = -2 };

// rd(direccion) -> byte de la RAM 68000 del cuadro actual. lag = cuadros que la lista OBJ mostrada va por detras
// de esa RAM (FBNeo 3, MAME 2). drawn = indice del dibujo de este ciclo que ese jugador muestra en la lista
// dibujada (CYCLE_NO_DRAWING si no es de este ciclo). newer(k), k = 1..lag-1 -> lo mismo para la lista que se
// mostrara k cuadros despues (CYCLE_UNKNOWN si no se dispone): solo se consulta al cruzar el inicio del ciclo.
template <class Rd, class Newer> cycle_phase_result cycle_phase(Rd rd, bool p2, int lag, const cycle_script &g, int drawn, Newer newer) {
	cycle_phase_result none;
	std::uint32_t b = p2 ? 0xFF86BE : 0xFF83BE;
	if (lag < 0 || lag > 4 || g.n < 1 || g.n > 16 || g.total < 1 || rd(b) != 1 || rd(b + 0x291) != g.character) return none;
	if (rd(b + 2) != 2 || rd(b + 3) != 0 || (rd(b + 4) != 2 && rd(b + 4) != 0) || rd(b + 5) != 0) return none;
	std::uint32_t ptr = (std::uint32_t(rd(b + 0x1A)) << 24) | (std::uint32_t(rd(b + 0x1B)) << 16) | (std::uint32_t(rd(b + 0x1C)) << 8) | std::uint32_t(rd(b + 0x1D));
	std::uint32_t off = ptr - g.first;                        // sin signo: un puntero menor da un numero enorme
	if (off % 24 != 0 || off / 24 >= std::uint32_t(g.n)) return none;
	int j = int(off / 24), t = (rd(b + 0x18) << 8) | rd(b + 0x19);
	if (t < 1 || t > g.dur[j]) return none;
	int back = guard_ticks_in_last_frames(rd, lag);
	if (back < 0) return none;
	int pos = 0;
	for (int i = 0; i < j; ++i) pos += g.dur[i];
	pos += g.dur[j] - t;
	auto record_at = [&g](int p, int *tick) { int i = 0; while (p >= g.dur[i]) p -= g.dur[i++]; *tick = p; return i; };
	int k = 0;
	int dpos = ((pos - back) % g.total + g.total) % g.total;
	// Al retroceder se cruza el inicio del ciclo: "dio la vuelta" o "acaba de entrar en el ciclo". La RAM no lo
	// distingue. Se acepta solo si TODAS las listas intermedias muestran el dibujo de un ciclo continuo.
	if (pos < back) {
		if (back != lag) return none;
		for (int n = 1; n < lag; ++n) if (newer(n) != int(g.drawing[record_at((dpos + n) % g.total, &k)])) return none;
	}
	int r = record_at(dpos, &k);
	if (drawn != CYCLE_UNKNOWN && int(g.drawing[r]) != drawn) return none;      // incluye CYCLE_NO_DRAWING
	cycle_phase_result out; out.valid = true; out.record = r; out.tick = k; out.pos = dpos;
	return out;
}

}
