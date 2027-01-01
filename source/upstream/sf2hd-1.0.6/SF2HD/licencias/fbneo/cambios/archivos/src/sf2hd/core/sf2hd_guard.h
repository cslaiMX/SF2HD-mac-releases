// SF2HD portable core - fase de la guardia de pie derivada SOLO del cuadro actual (sf2ce World 920513).
// Funcion pura, sin memoria entre llamadas: compatible con rollback y con cargar un estado.
// Port literal de scripts/guard_ram_phase.py; explicacion, tablas y validacion en
// docs/GUARDIA-FASE-DESDE-RAM.txt y research/guard-phase-ram-v1.json. Solo lee RAM.
#pragma once
#include <cstdint>

namespace sf2hd {

struct guard_table { std::uint8_t id; std::uint32_t first; std::uint8_t n; std::uint8_t dur[6]; char pose[6]; };
inline const guard_table *guard_table_for(int character) {
	static const guard_table tables[] = {
		{ 0, 0x04DC08, 6, { 4, 4, 4, 4, 4, 4 }, { 'A', 'D', 'A', 'B', 'C', 'B' } },   // Ryu
		{ 4, 0x0678B0, 6, { 4, 4, 4, 4, 4, 4 }, { 'A', 'D', 'A', 'B', 'C', 'B' } },   // Ken
		{ 3, 0x060EFC, 5, { 4, 4, 4, 4, 4, 0 }, { 'A', 'B', 'C', 'D', 'E', 0 } },     // Guile
		{ 2, 0x059F2A, 4, { 8, 8, 8, 8, 0, 0 }, { 'A', 'B', 'C', 'B', 0, 0 } },       // Blanka
	};
	for (auto const &t : tables) if (t.id == character) return &t;
	return nullptr;
}

struct guard_phase_result {
	bool valid = false;                 // false -> mostrar la pose base
	std::uint8_t record = 0, next_record = 0;
	char pose = 0, next_pose = 0;
	std::uint8_t tick = 0, ticks = 0;   // tick 0..ticks-1 dentro de la pose mostrada
};
enum : char { GUARD_NO_POSE = 0, GUARD_UNKNOWN = '?' };

// Ticks de juego ejecutados en los ultimos lag cuadros (incluido el actual); -1 = no se sabe.
template <class Rd> int guard_ticks_in_last_frames(Rd rd, int lag) {
	if (rd(0xFF82DE) == 0) return -1;                         // cuadro perdido
	int slow = rd(0xFF82E2);
	if (slow == 0) return lag;                                // velocidad normal
	int period = rd(0xFF8300), div = rd(0xFF82FF);
	int init = period == 2 ? 0x3C : period == 3 ? 0xB4 : -1;
	if (init < 0 || div < 1 || div > period) return -1;
	int n = 0;
	for (int j = 0; j < lag; ++j) {
		if (slow > init) { n += lag - j; break; }             // ese cuadro es anterior a la ralentizacion
		if (div == period) ++n;                               // cuadro con tick
		div = div < period ? div + 1 : 1;                     // divisor del cuadro anterior
		++slow;
	}
	return n;
}

// rd(direccion) -> byte de la RAM 68000 del cuadro actual. lag = cuadros que la lista OBJ mostrada va por
// detras de esa RAM (propio de cada emulador; hay que medirlo: MAME 2, FBNeo 3). drawn_pose = letra del dibujo
// de guardia de ese jugador reconocido en la lista mostrada (GUARD_NO_POSE si no hay).
// newer(k), k = 1..lag-1 -> letra del dibujo de guardia de ese jugador en la lista OBJ que se mostrara k cuadros
// despues (las listas intermedias entre lo mostrado y la RAM), GUARD_NO_POSE o GUARD_UNKNOWN si no se dispone.
// Solo se consulta cuando al retroceder se cruza el inicio del ciclo (generaliza el front_pose de la referencia:
// con lag 2, newer(1) es exactamente front_pose).
template <class Rd, class Newer> guard_phase_result guard_phase(Rd rd, bool p2, int lag, char drawn_pose, Newer newer) {
	guard_phase_result none;
	std::uint32_t b = p2 ? 0xFF86BE : 0xFF83BE;
	if (lag < 0 || lag > 4 || rd(b) != 1) return none;
	const guard_table *g = guard_table_for(rd(b + 0x291));
	if (!g) return none;
	if (rd(b + 2) != 2 || rd(b + 3) != 0 || (rd(b + 4) != 2 && rd(b + 4) != 0) || rd(b + 5) != 0) return none;
	std::uint32_t ptr = (std::uint32_t(rd(b + 0x1A)) << 24) | (std::uint32_t(rd(b + 0x1B)) << 16) | (std::uint32_t(rd(b + 0x1C)) << 8) | std::uint32_t(rd(b + 0x1D));
	std::uint32_t off = ptr - g->first;                       // sin signo: un puntero menor da un numero enorme
	if (off % 24 != 0 || off / 24 >= g->n) return none;
	int j = int(off / 24), t = (rd(b + 0x18) << 8) | rd(b + 0x19);
	if (t < 1 || t > g->dur[j]) return none;
	int back = guard_ticks_in_last_frames(rd, lag);
	if (back < 0) return none;
	int total = 0, pos = 0;
	for (int i = 0; i < g->n; ++i) { if (i == j) pos = total + (g->dur[j] - t); total += g->dur[i]; }
	auto record_at = [g](int p, int *tick) { int i = 0; while (p >= g->dur[i]) p -= g->dur[i++]; *tick = p; return i; };
	int k = 0;
	int dpos = ((pos - back) % total + total) % total;
	// Al retroceder se cruza el inicio del ciclo: "dio la vuelta" o "acaba de entrar / se reinicio" (inicio de
	// ronda). La RAM no lo distingue. Se acepta solo si TODAS las listas intermedias muestran el dibujo que
	// corresponde a un ciclo continuo; en ralentizacion (ticks != cuadros) o sin esas listas: sin fase.
	if (pos >= 1 && pos < back) {
		if (back != lag) return none;
		for (int n = 1; n < lag; ++n) if (newer(n) != g->pose[record_at((dpos + n) % total, &k)]) return none;
	}
	int r = record_at(dpos, &k);
	if (drawn_pose != GUARD_UNKNOWN && g->pose[r] != drawn_pose) return none;   // incluye drawn_pose == GUARD_NO_POSE
	int nr = (r + 1) % g->n;
	guard_phase_result out; out.valid = true; out.record = std::uint8_t(r); out.next_record = std::uint8_t(nr);
	out.pose = g->pose[r]; out.next_pose = g->pose[nr]; out.tick = std::uint8_t(k); out.ticks = g->dur[r];
	return out;
}

}
