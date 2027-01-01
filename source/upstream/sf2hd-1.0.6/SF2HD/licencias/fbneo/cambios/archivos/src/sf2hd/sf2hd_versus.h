// ---- SF2HD: VERSUS LOCAL (dos jugadores en este PC, pedido de user, nota 52). Se incluye una sola vez, desde burner/win32/run.cpp.
// AISLAMIENTO. Este modo ESCRIBE la RAM del juego, asi que solo existe si se cumplen TODAS (Sf2hdVersusOn):
//   - la linea de comandos lleva -versus-local (solo la pone SF2HD.exe en VERSUS LOCAL) Y el entorno lleva SF2HD_VERSUS=1 (SF2HD.exe la
//     quita de todo lo demas que abre); Fightcade no pone ninguna de las dos;
//   - la linea de comandos no lleva "quark:" (partidas, espectador y repeticiones de Fightcade);
//   - kNetGame es 0, no se graba ni reproduce una repeticion y el juego es sf2ce. Si alguna vez hay red, el modo muere hasta cerrar.
// FUNCIONAMIENTO. Arranca el juego a toda velocidad, mete monedas y START, y guarda EN MEMORIA (nunca en disco: lleva datos del juego) el
// instante en que empieza la partida de dos. Al terminar cada combate vuelve a ese instante: los dos eligen otra vez. Entre medias:
//   - con los dos personajes elegidos se retiene la seleccion y se abre la pantalla de ESCENARIO (los controles no llegan al juego);
//   - el escenario se escribe en FF89BE antes de cargarlo; la semilla del azar (FF82C0) se cambia en cada vuelta;
//   - las reglas, el reloj, los rounds y la victoria son los del juego, sin tocar.
#include "sf2hd_versus_ui.h"
#include <vector>
#include <string>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
void Sf2MusicRestore(void);
extern UINT8* CpsRamFF;
void Sf2hdResetCamera();
void Sf2hdVersusLog(const char* text);		// sf2hd_fbneo.cpp: una linea en sf2hd/sf2hd.log
static inline int VsB(int a) { return CpsRamFF[(a & 0xffff) ^ 1]; }
static inline void VsPutB(int a, int v) { CpsRamFF[(a & 0xffff) ^ 1] = (UINT8)v; }
static inline int VsW(int a) { return (VsB(a) << 8) | VsB(a + 1); }
static inline void VsPutW(int a, int v) { VsPutB(a, v >> 8); VsPutB(a + 1, v & 255); }

enum { VS_BOOT, VS_SELECT, VS_STAGE, VS_FIGHT, VS_END, VS_DEAD };
static struct {
	int phase, bootFrames, stage, bout, counted, release, prev, repeat, keys, reloads;
	unsigned rng;
	std::vector<char> state;
	UINT8* in[2][12];
	UINT32 mapped;
	Sf2hdVersusUi ui;
} Vs = { VS_BOOT };
static const char* kVsIn[12] = { "Up", "Down", "Left", "Right", "Weak Punch", "Medium Punch", "Strong Punch", "Weak Kick", "Medium Kick", "Strong Kick", "Start", "Coin" };
enum { VB_U = 1, VB_D = 2, VB_L = 4, VB_R = 8, VB_PUNCH = 16, VB_KICK = 32 };

static void VsLog(const char* fmt, ...) { char t[256]; va_list a; va_start(a, fmt); _vsnprintf(t, 255, fmt, a); va_end(a); t[255] = 0; Sf2hdVersusLog(t); }
static bool VsAsked()
{
	static int asked = -1;
	if (asked < 0) { const char* e = getenv("SF2HD_VERSUS"); const char* c = GetCommandLineA(); asked = e && !strcmp(e, "1") && strstr(c, " -versus-local") && !strstr(c, "quark:") ? 1 : 0; }
	return asked == 1;
}
bool Sf2hdVersusOn()
{
	if (!VsAsked() || Vs.phase == VS_DEAD || !bDrvOkay || CpsRamFF == NULL) return false;
	if (kNetGame || nReplayStatus != 0 || strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce") != 0) { Vs.phase = VS_DEAD; Vs.state.clear(); memset(&Vs.ui, 0, sizeof(Vs.ui)); VsLog("sf2hd versus: apagado (red=%d, repeticion=%d)", kNetGame, nReplayStatus); return false; }
	return true;
}
const Sf2hdVersusUi* Sf2hdVersusGetUi() { return VsAsked() && Vs.phase != VS_DEAD ? &Vs.ui : NULL; }

// Estado en memoria: el mismo recorrido que usan el rollback y el runahead (BurnAreaScan), en un bloque propio.
static std::vector<char>* pVsBuf; static size_t nVsAt;
static INT32 __cdecl VsAcbRead(struct BurnArea* b) { pVsBuf->insert(pVsBuf->end(), (char*)b->Data, (char*)b->Data + b->nLen); return 0; }
static INT32 __cdecl VsAcbWrite(struct BurnArea* b) { if (nVsAt + b->nLen <= pVsBuf->size()) memcpy(b->Data, &(*pVsBuf)[nVsAt], b->nLen); nVsAt += b->nLen; return 0; }
static void VsSave() { Vs.state.clear(); Vs.state.reserve(1 << 20); pVsBuf = &Vs.state; BurnAcb = VsAcbRead; BurnAreaScan(ACB_FULLSCANL | ACB_READ, NULL); }
static unsigned VsRandom()
{
	LARGE_INTEGER q; QueryPerformanceCounter(&q);
	const char* fija = getenv("SF2HD_VERSUS_SEMILLA");		// solo pruebas: vueltas repetibles
	Vs.rng = (Vs.rng ^ (fija ? (unsigned)atoi(fija) : (unsigned)q.QuadPart)) * 2654435761u + 0x9E3779B9u + (unsigned)Vs.reloads;
	return Vs.rng ^ (Vs.rng >> 15);
}
static void VsReload(const char* why)
{
	Vs.rng ^= (unsigned)VsW(0xff82c0) << 9;		// el azar sigue desde donde quedo el combate, no desde el instante guardado
	pVsBuf = &Vs.state; nVsAt = 0; BurnAcb = VsAcbWrite; BurnAreaScan(ACB_FULLSCANL | ACB_WRITE, NULL);
	Vs.reloads++;
	int seed = (VsRandom() >> 4) & 0xffff; if (!(seed & 0xff) || !(seed >> 8)) seed |= 0x0101;
	VsPutW(0xff82c0, seed);
	BurnRecalcPal(); Sf2MusicRestore(); Sf2hdResetCamera();
	Vs.phase = VS_SELECT; Vs.bout = Vs.counted = 0; Vs.stage = -1; Vs.ui.stageOpen = 0;
	PROCESS_MEMORY_COUNTERS_EX m = { sizeof(m) }; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof(m));
	VsLog("sf2hd versus: vuelta %d a la seleccion (%s), cuadro %u, contador %d-%d, semilla %04x, memoria %u MB", Vs.reloads, why, (unsigned)nCurrentFrame, Vs.ui.win[0], Vs.ui.win[1], seed, (unsigned)(m.PrivateUsage >> 20));
}

static void VsMapInputs()
{
	if (Vs.mapped == nGameInpCount) return;
	Vs.mapped = nGameInpCount; memset(Vs.in, 0, sizeof(Vs.in));
	struct BurnInputInfo bii;
	for (UINT32 i = 0; i < nGameInpCount; i++) {
		memset(&bii, 0, sizeof(bii)); if (BurnDrvGetInputInfo(&bii, i) || bii.szName == NULL) continue;
		for (int p = 0; p < 2; p++) for (int k = 0; k < 12; k++) { char want[32]; sprintf(want, "P%d %s", p + 1, kVsIn[k]); if (!strcmp(bii.szName, want)) Vs.in[p][k] = GameInp[i].Input.pVal; }
	}
}
static inline void VsPress(int p, int k) { if (Vs.in[p][k]) *Vs.in[p][k] = 1; }
static void VsSilence() { for (int p = 0; p < 2; p++) for (int k = 0; k < 12; k++) if (Vs.in[p][k]) *Vs.in[p][k] = 0; }
static int VsPad()		// los dos jugadores juntos, con los controles que cada uno tiene puestos en el juego
{
	int m = 0;
	for (int p = 0; p < 2; p++) for (int k = 0; k < 11; k++) if (Vs.in[p][k] && *Vs.in[p][k]) m |= k < 4 ? (1 << k) : (k >= 7 && k <= 9 ? VB_KICK : VB_PUNCH);
	return m;
}

// Ultimo escenario usado, entre sesiones: sf2hd\lanzador\versus.ini
static std::wstring VsIni() { wchar_t p[MAX_PATH]; GetModuleFileNameW(NULL, p, MAX_PATH); std::wstring s = p; return s.substr(0, s.find_last_of(L"\\/")) + L"\\sf2hd\\lanzador\\versus.ini"; }

static void VsFocus(int f) { if (f != Vs.ui.focus) { Vs.ui.focus = f; Vs.ui.tFocus = GetTickCount(); } }
static void VsMove(int dx, int dy)
{
	int f = Vs.ui.focus;
	if (f < 12) {
		int c = f % 4, r = f / 4; c = (c + dx + 4) % 4; r += dy;
		if (r > 2 || r < 0) VsFocus(c == 0 ? 12 : (c == 3 ? 14 : 13)); else VsFocus(r * 4 + c);
	} else {
		if (dx) VsFocus(12 + (f - 12 + dx + 3) % 3);
		if (dy) { int c = f == 12 ? 0 : (f == 13 ? 1 : 3); VsFocus(dy < 0 ? 8 + c : c); }
	}
}
static void VsOpenStage()
{
	Vs.phase = VS_STAGE; Vs.ui.stageOpen = 1; Vs.ui.dialog = 0; Vs.release = 1; Vs.repeat = 0; Vs.keys = 0; Vs.ui.tOpen = Vs.ui.tFocus = GetTickCount();
	if (Vs.ui.focus > 12) Vs.ui.focus = 0;
	VsLog("sf2hd versus: pantalla de escenario abierta, personajes %d y %d", VsB(0xff864f), VsB(0xff894f));
}
static void VsStageTick()
{
	int pad = VsPad() | Vs.keys; Vs.keys = 0; VsSilence();
	if (Vs.release) { if (!pad) Vs.release = 0; Vs.prev = pad; return; }		// el boton con el que se eligio personaje no cuenta aqui
	int edge = pad & ~Vs.prev, dir = pad & 15; Vs.prev = pad;
	if (dir && !(edge & 15)) { if (++Vs.repeat >= 22) { Vs.repeat -= 7; edge |= dir; } } else Vs.repeat = 0;
	int dx = (edge & VB_R ? 1 : 0) - (edge & VB_L ? 1 : 0), dy = (edge & VB_D ? 1 : 0) - (edge & VB_U ? 1 : 0);
	Sf2hdVersusUi& u = Vs.ui;
	if (u.dialog) {
		if (dx || dy) u.yes = !u.yes;
		if (edge & VB_KICK) { u.dialog = 0; return; }
		if (!(edge & VB_PUNCH)) return;
		int d = u.dialog; u.dialog = 0; if (!u.yes) return;
		if (d == 1) { u.win[0] = u.win[1] = u.last = 0; u.tScore = GetTickCount(); VsLog("sf2hd versus: contador a cero"); }
		else { VsLog("sf2hd versus: volver al menu"); PostMessage(hScrnWnd, WM_CLOSE, 0, 0); }
		return;
	}
	if (dx) VsMove(dx, 0); if (dy) VsMove(0, dy);
	if (!(edge & (VB_PUNCH | VB_KICK))) return;
	if (u.focus >= 13) { u.dialog = u.focus - 12; u.yes = 0; return; }
	Vs.stage = u.focus < 12 ? u.focus : (int)(VsRandom() % 12);
	{ wchar_t v[8]; swprintf(v, 8, L"%d", u.focus); WritePrivateProfileStringW(L"versus", L"ultimo_escenario", v, VsIni().c_str()); }
	VsLog("sf2hd versus: escenario %d%s, personajes %d y %d", Vs.stage, u.focus == 12 ? " (aleatorio)" : "", VsB(0xff864f), VsB(0xff894f));
	u.stageOpen = 0; Vs.phase = VS_FIGHT;
}
// Teclado en la pantalla de escenario (flechas, Intro, Espacio, Esc), ademas de los controles del juego. 1 = tecla usada.
int Sf2hdVersusKey(int vk, int repeated)
{
	if (Vs.phase != VS_STAGE || !Sf2hdVersusOn()) return 0;
	if (repeated) return vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_RETURN || vk == VK_SPACE || vk == VK_ESCAPE;
	switch (vk) {
		case VK_UP: Vs.keys |= VB_U; return 1; case VK_DOWN: Vs.keys |= VB_D; return 1; case VK_LEFT: Vs.keys |= VB_L; return 1; case VK_RIGHT: Vs.keys |= VB_R; return 1;
		case VK_RETURN: case VK_SPACE: Vs.keys |= VB_PUNCH; return 1;
		case VK_ESCAPE: if (Vs.ui.dialog) Vs.keys |= VB_KICK; else { VsFocus(14); } return 1;
	}
	return 0;
}
int Sf2hdVersusBooting() { return Vs.phase == VS_BOOT && Sf2hdVersusOn() ? 1 : 0; }
int Sf2hdVersusStageOpen() { return Vs.phase == VS_STAGE && Sf2hdVersusOn() ? 1 : 0; }

// Una vez por cuadro emulado, con las entradas ya leidas y antes de emularlo.
static void Sf2hdVersusTick()
{
	if (!Sf2hdVersusOn()) return;
	VsMapInputs();
	const int title = VsB(0xff82d6), g = VsW(0xff8000), r = VsW(0xff8004), p = VsW(0xff8008), s = VsW(0xff800c), helper = VsB(0xffdd9e);
	const bool match = !title && g == 2 && VsB(0xff0080) != 0;
	if (Vs.phase == VS_BOOT) {
		VsSilence();
		if (match && r == 0) {
			VsSave(); Vs.phase = VS_SELECT; Vs.stage = -1;
			Vs.ui.focus = GetPrivateProfileIntW(L"versus", L"ultimo_escenario", 0, VsIni().c_str()); if (Vs.ui.focus < 0 || Vs.ui.focus > 12) Vs.ui.focus = 0;
			VsLog("sf2hd versus: listo en %d cuadros, instante guardado en memoria (%u KB)", Vs.bootFrames, (unsigned)(Vs.state.size() >> 10));
			VsReload("inicio"); return;
		}
		if (++Vs.bootFrames > 5400) { Vs.phase = VS_DEAD; VsLog("sf2hd versus: no se pudo llegar a la seleccion; queda el juego normal"); return; }
		if (title && Vs.bootFrames > 300) {		// moneda en los dos lados y START del segundo jugador = partida de dos
			int t = Vs.bootFrames % 60;
			const bool coin = VsB(0xff82d9) < 2; if (coin && t < 5) VsPress(0, 11); else if (coin && t >= 10 && t < 15) VsPress(1, 11); else if (t >= 45 && t < 50 && g == 4) VsPress(1, 10);
		}
		return;
	}
	// Los dos ya eligieron (cierre de la seleccion, antes de que el juego decida el escenario): retener y abrir la pantalla de ESCENARIO.
	if (Vs.phase == VS_SELECT && match && r == 0 && helper == 4 && VsB(0xffdd9f) == 0) VsOpenStage();
	if (Vs.phase == VS_STAGE) {
		VsPutB(0xffdd9f, 2); VsPutB(0xff89d5, 0);		// el juego sigue dibujando la seleccion a la espera de un avion que no ha salido
		VsStageTick();
		if (Vs.phase == VS_FIGHT) {			// elegido: escenario puesto y cierre normal de la seleccion, sin vuelo por el mapa
			VsPutW(0xff89be, Vs.stage); VsPutB(0xff89d4, 0); VsPutB(0xff89f3, Vs.stage == 8 ? 1 : 0);
			VsPutB(0xffdd9f, 4); VsPutW(0xffdda6, 12);
		}
		return;
	}
	for (int i = 0; i < 2; i++) { if (Vs.in[i][11]) *Vs.in[i][11] = 0; if (Vs.phase != VS_SELECT && Vs.in[i][10]) *Vs.in[i][10] = 0; }	// sin monedas ni retadores a mitad del modo
	Vs.ui.scoreOn = match && r == 0 && helper <= 2; Vs.ui.warm = match && r == 0;
	if (!match) { if (title || VsB(0xff0080) == 0) VsReload("fuera de la partida"); return; }
	if (Vs.phase == VS_FIGHT && r == 4 && p <= 6 && !Vs.counted) VsPutW(0xff89be, Vs.stage);
	if (Vs.phase == VS_FIGHT && r == 4 && p == 10) Vs.bout = 1;
	if (Vs.bout && !Vs.counted && ((r == 4 && p == 18) || r == 8)) {		// fin del combate: los rounds ganados los dice el juego
		int a = VsB(0xff864e), b = VsB(0xff894e); Vs.counted = 1;
		Vs.ui.last = a == b || VsB(0xff8a44) ? 3 : (a > b ? 1 : 2); if (Vs.ui.last < 3 && Vs.ui.win[Vs.ui.last - 1] < 999) Vs.ui.win[Vs.ui.last - 1]++;
		Vs.ui.tScore = GetTickCount();
		VsLog("sf2hd versus: fin del combate, rounds %d-%d, %s; contador %d-%d", a, b, Vs.ui.last == 3 ? "empate" : (Vs.ui.last == 1 ? "gana J1" : "gana J2"), Vs.ui.win[0], Vs.ui.win[1]);
	}
	if (Vs.counted && ((r == 4 && ((p == 18 && s >= 12) || p <= 2)) || (r == 8 && p >= 10) || (r != 4 && r != 8))) VsReload("fin del combate");
}
