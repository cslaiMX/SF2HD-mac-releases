// ---- SF2HD: MODO ENTRENAMIENTO (Â«Training mode by UlgrotÂ»). Se incluye una sola vez, desde burner/win32/run.cpp, tras
// sf2hd_versus.h (usa su lectura de los controles). El entrenamiento en si son los guiones de Lua de Ulgrot (sf2hd\training); aqui solo esta
// lo que necesita del motor: la tarjeta de presentacion al entrar y el cierre del modo si alguna vez apareciera una partida en red.
#include "sf2hd_lua_ui.h"
static struct { int state, frames, prev, release; Sf2hdTrainingUi ui; } Tr = { 0, 0, 0, 0, { 0, 0, -1, -1 } };		// state: 0 sin empezar, 1 en marcha, 2 apagado
// Salir. Los guiones de Ulgrot cierran con EXIT en su menu; al VER un trial (abierto desde la lista) su COIN esta desactivado a proposito y no
// habia salida. ESC sale: a la primera al ver, y a la segunda (en 3 s) al practicar o grabar. Con mando, al ver: COIN mantenido 1 s.
static void TrSalir() { if (!kNetGame) PostMessage(hScrnWnd, WM_CLOSE, 0, 0); }
int Sf2hdTrainingKey(int vk, int repeated)		// 1 = tecla atendida
{
	if (vk != VK_ESCAPE || Tr.state != 1 || !Sf2hdTrainingOn()) return 0;
	const unsigned now = GetTickCount(); if (repeated) return 1;
	if (Tr.ui.modo == 2 || (Tr.ui.esc && now - Tr.ui.esc < 3000)) TrSalir(); else Tr.ui.esc = now ? now : 1;
	return 1;
}
Sf2hdTrainingUi* Sf2hdTrainingGetUi() { return Tr.state == 1 ? &Tr.ui : NULL; }
// Una vez por cuadro emulado, con las entradas ya leidas y antes de que las vean los guiones y el juego.
static void Sf2hdTrainingTick()
{
	if (!Sf2hdTrainingAsked() || Tr.state == 2 || !bDrvOkay) return;
	if (!Sf2hdTrainingOn()) {		// red, repeticion u otro juego: el modo muere hasta cerrar, con sus guiones
		Tr.state = 2; Tr.ui.card = 0; FBA_LuaStop(); VsLog("sf2hd entrenamiento: apagado (red=%d, repeticion=%d)", kNetGame, nReplayStatus); return;
	}
	VsMapInputs();
	if (Tr.state == 0) { Tr.state = 1; Tr.ui.card = 1; Tr.release = 1; const char* v = getenv("SF2HD_TRAINING_VER"); Tr.ui.modo = v && !strcmp(v, "1") ? 2 : 0; VsLog("sf2hd entrenamiento: Training mode by Ulgrot"); }
	static const char* prueba = getenv("SF2HD_TRAINING_PRUEBA"); static int pr[3] = { 0, 4, 6 }; static bool leido = false; static int tic = 0; ++tic;		// solo pruebas: «cuadro:boton:duracion»
	if (!leido) { leido = true; if (prueba) sscanf(prueba, "%d:%d:%d", &pr[0], &pr[1], &pr[2]); } if (prueba && tic >= pr[0] && tic < pr[0] + pr[2]) VsPress(0, pr[1]);
	if (Tr.ui.card || Tr.release) {
	int pad = VsPad(); for (int p = 0; p < 2; p++) if (Vs.in[p][11] && *Vs.in[p][11]) pad |= 64;
	// Ni el juego ni los guiones ven lo que se pulsa durante la tarjeta. Al irse, cada control que seguia pulsado calla hasta que se suelta EL
	// (no hasta que se suelten todos: una palanca con deriva o un boton atascado dejaban el modo sin controles).
	static unsigned held[2];
	for (int p = 0; p < 2; p++) for (int k = 0; k < 12; k++) if (Vs.in[p][k]) {
		const unsigned bit = 1u << k; if (!*Vs.in[p][k]) held[p] &= ~bit; else if (Tr.ui.card) held[p] |= bit;
		if (held[p] & bit) *Vs.in[p][k] = 0;
	}
	if (Tr.ui.card) {
		const float s = Tr.ui.now - Tr.ui.tIn; const bool hit = (pad & ~Tr.prev) != 0; Tr.prev = pad;
		if (Tr.ui.tIn < 0) { if (++Tr.frames > 900) Tr.ui.card = 0; }		// nadie la dibuja (otra salida de video)
		else if (Tr.ui.tOut < 0) { if (s >= 3.25f || (hit && s > .25f)) Tr.ui.tOut = Tr.ui.now; }
		else if (Tr.ui.now - Tr.ui.tOut >= .55f) Tr.ui.card = 0;
		Tr.release = 1;
	} else if (!held[0] && !held[1]) Tr.release = 0;
	}
	// al ver un trial: COIN mantenido 1 s = salir
	if (Tr.ui.modo == 2 && !Tr.ui.card) { const bool coin = Vs.in[0][11] && *Vs.in[0][11]; if (!coin) Tr.ui.hold = 0; else if (++Tr.ui.hold == 60) TrSalir(); }
}
