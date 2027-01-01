// Run module
#include "burner.h"
#include "../../sf2hd/sf2hd_music.h"
#include "../../sf2hd/sf2hd_idioma.h"
#include <string.h>

int bRunPause = 0;
int bAltPause = 0;
int bAlwaysDrawFrames = 0;

int bShowFPS = 0;
static unsigned int nDoFPS = 0;

static bool bMute = false;
static int nOldAudVolume;

int kNetVersion = NET_VERSION;			// Network version
int kNetGame = 0;						// Non-zero if network is being used
int kNetSpectator = 0;					// Non-zero if network replay is active
int kNetLua = 1;						// Allow lua in network game
char kNetQuarkId[128] = {};				// Network quark id

#ifdef FBNEO_DEBUG
int counter;								// General purpose variable used when debugging
#endif

static double nFrameLast = 0;
static bool bAppDoStep = 0;
static bool bAppDoFast = 0;
static bool bAppDoFastToggled = 0;
static int nFastSpeed = 10;
static int nSkipFrames = 0;
static int nRunQuark = 1;
static int nSf2hdMidLeft = 0;				// SF2HD: cuadros que faltan por emular en este RunIdle (solo para la cola de audio)
// SF2HD: cuadros que el juego lleva de retraso y va a recuperar enseguida; aud_dsound3.cpp lo usa para no recolocar la cola antes de tiempo. Solo lee el reloj.
double Sf2hdAudPending() { double d = (timeGetTime() - nFrameLast) * nAppVirtualFps / (1000.0 * 100.0); return nSf2hdMidLeft + (d < 0 ? 0 : d > 11 ? 11 : d); }

// SF2HD v30f: con el HD en pantalla, el PC que no llega a 60 se salta DIBUJOS (nunca cuadros del juego) aunque en el menu este quitado "Auto Frameskip" (bAlwaysDrawFrames 1, lo
// normal en Fightcade): dibujarlo todo ponia el juego en camara lenta y cortaba el sonido. No cambia la opcion; con el HD apagado, otro juego u otra salida de video, manda ella.
extern int Sf2hdLuaCrisp(); extern void Sf2hdSkippedFrame();
static bool Sf2hdDrawAll()
{
	if (!bAlwaysDrawFrames) return false;
#ifdef INCLUDE_AVI_RECORDING
	if (nAviStatus) return true;			// grabando video: todos los cuadros
#endif
	return nVidSelect != 4 || !Sf2hdLuaCrisp();
}

int bRestartVideo = 0;
int bDrvExit = 0;
int bMediaExit = 0;

// For System Macros (below)
static int prevPause = 0, prevFFWD = 0, prevFrame = 0, prevSState = 0, prevLState = 0, prevUState = 0;
UINT32 prevPause_debounce = 0;

void EmulatorAppDoFast(bool dofast) {
	bAppDoFast = dofast;
	bAppDoFastToggled = 0;
}

struct lua_hotkey_handler {
	int prev_value;
	UINT8 * macroSystemLuaHotkey_ref;
	UINT8 macroSystemLuaHotkey_val;
	std::string hotkey_name;

	lua_hotkey_handler(
		UINT8 * _macroSystemLuaHotkey_ref,
		UINT8 _macroSystemLuaHotkey_val,
		int _prev_value = 0,
		std::string hotkey_name = "lua_hotkey"
	) : macroSystemLuaHotkey_ref(_macroSystemLuaHotkey_ref) {}

};

std::vector<lua_hotkey_handler> hotkey_debounces = {
	{ &macroSystemLuaHotkey1, macroSystemLuaHotkey1, 0 },
	{ &macroSystemLuaHotkey2, macroSystemLuaHotkey2, 0 },
	{ &macroSystemLuaHotkey3, macroSystemLuaHotkey3, 0 },
	{ &macroSystemLuaHotkey4, macroSystemLuaHotkey4, 0 },
	{ &macroSystemLuaHotkey5, macroSystemLuaHotkey5, 0 },
	{ &macroSystemLuaHotkey6, macroSystemLuaHotkey6, 0 },
	{ &macroSystemLuaHotkey7, macroSystemLuaHotkey7, 0 },
	{ &macroSystemLuaHotkey8, macroSystemLuaHotkey8, 0 },
	{ &macroSystemLuaHotkey9, macroSystemLuaHotkey9, 0 },
};

static void CheckSystemMacros() // These are the Pause / FFWD macros added to the input dialog
{
    // 0038b: reutiliza macros del frontend. Flanco local, no modifica entradas emuladas.
    extern UINT8 macroSystemView;
    static UINT8 prevView=0;
    if (macroSystemView && !prevView && bHasFocus && bDrvOkay && !bEditActive) {
        extern int Sf2hdCycleView(); int v=Sf2hdCycleView();
        if(v>=0) VidSNewShortMsg(v==0 ? _T("HD 4:3") : v==1 ? _T("HD 16:9") : SfT(SFT_VISTA_ORIGINAL),0,90);
    }
    prevView=macroSystemView;
	// Pause
	if (macroSystemPause && macroSystemPause != prevPause && timeGetTime() > prevPause_debounce+90) {
		if (bHasFocus) {
			PostMessage(hScrnWnd, WM_KEYDOWN, VK_PAUSE, 0);
			prevPause_debounce = timeGetTime();
		}
	}
	prevPause = macroSystemPause;
	if (!kNetGame || kNetSpectator) {
		// FFWD
		if (macroSystemFFWD) {
			bAppDoFast = 1; prevFFWD = 1;
		} else if (prevFFWD) {
			bAppDoFast = 0; prevFFWD = 0;
		}
		// Frame
		if (macroSystemFrame) {
			bRunPause = 1;
			if (!prevFrame) {
				bAppDoStep = 1;
				prevFrame = 1;
			}
		} else {
			prevFrame = 0;
		}
	}
	if (!kNetGame) {
		// Lua hotkeys
		for (int hotkey_num = 0; hotkey_num <= hotkey_debounces.size() - 1; hotkey_num++) {
			// Use the reference to the hotkey variable in order to update our stored value
			// Because the hotkeys are hard coded into variables this allows us to iterate on them
			hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val = *hotkey_debounces[hotkey_num].macroSystemLuaHotkey_ref;
			if (
				hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val &&
				hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val != hotkey_debounces[hotkey_num].prev_value
				) {
				CallRegisteredLuaFunctions((LuaCallID)(LUACALL_HOTKEY_1 + hotkey_num));
			}
			hotkey_debounces[hotkey_num].prev_value = hotkey_debounces[hotkey_num].macroSystemLuaHotkey_val;
		}
	}
	// Load State
	if (macroSystemLoadState && macroSystemLoadState != prevLState) {
		PostMessage(hScrnWnd, WM_KEYDOWN, VK_F9, 0);
	}
	prevLState = macroSystemLoadState;
	// Save State
	if (macroSystemSaveState && macroSystemSaveState != prevSState) {
		PostMessage(hScrnWnd, WM_KEYDOWN, VK_F10, 0);
	}
	prevSState = macroSystemSaveState;
	// UNDO State
	if (macroSystemUNDOState && macroSystemUNDOState != prevUState) {
		scrnSSUndo();
	}
	prevUState = macroSystemUNDOState;
}

void Sf2hdAudMidFrame();	// SF2HD: entrega continua del audio, aud_dsound3.cpp
void Sf2hdAudMark(char kind, int a, int b, int c, int d);	// SF2HD: traza de audio (solo diagnostico), aud_dsound3.cpp

static int GetInput(bool bCopy)
{
	// get input
	InputMake(bCopy);

	if (bCopy) {
		GameInpClearOpposites(bCopy);
		GameInpUpdateNext(bCopy);
		GameInpFixDiagonals(bCopy);
		GameInpUpdatePrev(bCopy);

	}

	if (!kNetGame || kNetSpectator) {
		CheckSystemMacros();
	}

	// Update Input dialog every 3rd frame
	static unsigned int i = 0;
	if ((i%2) == 0) {
		InpdUpdate();
	}
	i++;

	// Update Input Set dialog
	InpsUpdate();
	return 0;
}

static time_t fpstimer;
static unsigned int nPreviousFrames;

static void DisplayFPSInit()
{
	nDoFPS = 0;
	fpstimer = 0;
	nPreviousFrames = nFramesRendered;
}

static void DisplayFPS()
{
	time_t temptime = clock();
	double fps = (double)(nFramesRendered - nPreviousFrames) * CLOCKS_PER_SEC / (temptime - fpstimer);
	if (bAppDoFast) {
		fps *= nFastSpeed+1;
	}

	if (kNetGame) {
		QuarkUpdateStats(fps);
	} else {
		if (fpstimer && (temptime - fpstimer) > 0) { // avoid strange fps values
			VidSSetStats(fps, 0, 0);
			VidOverlaySetStats(fps, 0, 0);
		}
	}

	fpstimer = temptime;
	nPreviousFrames = nFramesRendered;
}

// define this function somewhere above RunMessageLoop()
void ToggleLayer(unsigned char thisLayer)
{
	nBurnLayer ^= thisLayer;				// xor with thisLayer
	VidRedraw();
	VidPaint(0);
}

int bRunaheadFrame = 0;
int gAcbGameBufferSize = 0;
char gAcbGameBuffer[16 * 1024 * 1024];
char *gAcbGameScanPointer;

int RunaheadReadAcb(struct BurnArea* pba)
{
	memcpy(gAcbGameScanPointer, pba->Data, pba->nLen);
	gAcbGameScanPointer += pba->nLen;
	return 0;
}

int RunaheadWriteAcb(struct BurnArea* pba)
{
	memcpy(pba->Data, gAcbGameScanPointer, pba->nLen);
	gAcbGameScanPointer += pba->nLen;
	return 0;
}

void RunaheadSaveState()
{
	bRunaheadFrame = 1;
	gAcbGameScanPointer = gAcbGameBuffer;
	BurnAcb = RunaheadReadAcb;
	BurnAreaScan(ACB_FULLSCANL | ACB_READ, NULL);
	gAcbGameBufferSize = gAcbGameScanPointer - gAcbGameBuffer;
	bRunaheadFrame = 0;
}

void RunaheadLoadState()
{
	bRunaheadFrame = 1;
	gAcbGameScanPointer = gAcbGameBuffer;
	BurnAcb = RunaheadWriteAcb;
	BurnAreaScan(ACB_FULLSCANL | ACB_WRITE, NULL);
	bRunaheadFrame = 0;
}

#include "../../sf2hd/sf2hd_versus.h"		// SF2HD: VERSUS LOCAL (dos jugadores en este PC); aislado, ver el archivo
#include "../../sf2hd/sf2hd_volver.h"		// SF2HD: al salir, el menu SF2HD.exe pasa delante
#include "../../sf2hd/sf2hd_training.h"		// SF2HD: MODO ENTRENAMIENTO (guiones de Ulgrot); solo con SF2HD_TRAINING=1
#define SF2HD_AZAR_ENTRADAS
#include "../../sf2hd/sf2hd_azar.h"			// SF2HD: casilla al azar de la seleccion; solo pone direcciones en la entrada local

// With or without sound, run one frame.
// If bDraw is true, it's the last frame before we are up to date, and so we should draw the screen
int RunFrame(int bDraw, int bPause, int bInput)
{
	Sf2MusicConfigure(kNetGame,nVidRunahead);
	if (!bDrvOkay) {
		return 1;
	}
	
	if (bPause && !bAppDoFast) {
		GetInput(false);						// Update burner inputs, but not game inputs
	} else {
		nFramesEmulated++;
		nCurrentFrame++;

		if (kNetGame) {
			if (bInput) {
				GetInput(true);						// Update inputs
				if (!kNetSpectator) Sf2hdAzarTick(true);		// SF2HD: casilla al azar, antes de salir a la red
				VidDisplayInputs(0, 0);
				if (NetworkGetInput()) {	// Synchronize input with Network
					if (!kNetSpectator) Sf2hdAzarUndo();		// SF2HD: la entrada no entro; se repite entera
					VidDisplayInputs(1, 1);
					DetectFreeze();
					return 1;
				}
				VidDisplayInputs(1, 2);
				DetectTurbo();
			} else {
				VidDisplayInputs(0, 3);
				if (NetworkGetInput()) {
					VidDisplayInputs(1, 1);
					DetectFreeze();
					return 1;
				}
				VidDisplayInputs(1, 4);
			}
		} else {
			if (nReplayStatus == 2) {
				GetInput(false);					// Update burner inputs, but not game inputs
				if (ReplayInput()) {		  // Read input from file
					SetPauseMode(1);        // Replay has finished
					bAppDoFast = 0;
					bAppDoFastToggled = 0;  // Disable FFWD
					MenuEnableItems();
					InputSetCooperativeLevel(false, false);
					return 0;
				}
			} else {
				GetInput(true);						// Update inputs
				VidDisplayInputs(0, 0);
			}
		}

		Sf2hdTrainingTick();		// SF2HD: MODO ENTRENAMIENTO; no hace nada fuera de ese modo

		if (kNetLua) {
			CallRegisteredLuaFunctions(LUACALL_BEFOREEMULATION); //TODO: find proper place
			if (FBA_LuaUsingJoypad()) {
				FBA_LuaReadJoypad();
			}
		}

		Sf2hdVersusTick();		// SF2HD: VERSUS LOCAL; no hace nada fuera de ese modo
		if (!kNetGame && nReplayStatus != 2) Sf2hdAzarTick(false);		// SF2HD: casilla al azar, antes de que se grabe la entrada

		if (nReplayStatus == 1) {
			RecordInput();					  	// Write input to file
		}

		Sf2MusicBeginFrame();
		// Render frame with video or audio
		if (bDraw) {
			if (nVidRunahead > 0 && nVidRunahead <= 3 && !kNetSpectator) {
				// Runahead frames, first frame is audio only
				pBurnDraw = NULL;
				pBurnSoundOut = nAudNextSound; 
				BurnDrvFrame();
				// Save state
				RunaheadSaveState();
				// Intermediate frames don't have audio or video
				for (int i = 0; i < (nVidRunahead-1); i++) {
					pBurnDraw = NULL;
					pBurnSoundOut = NULL;
					BurnDrvFrame();
				}
				// Last frame is video only
				pBurnSoundOut = NULL;
				VidFrame();
				// Restore state
				RunaheadLoadState();
			} else {
				// Render video and audio
				pBurnSoundOut = nAudNextSound;
				VidFrame();
			}
			// add audio from last frame
			AudSoundFrame();
		} else {
			pBurnDraw = NULL;
			pBurnSoundOut = nAudNextSound;
			BurnDrvFrame();
			if (bInput && !bAppDoFast) Sf2hdSkippedFrame();		// SF2HD v30f: la camara cuenta tambien los cuadros sin dibujar
			if (bInput && !bAppDoFast) Sf2hdAudMidFrame();	// SF2HD: el audio de los cuadros sin dibujar tambien se entrega. bInput 0 = cuadro que el rollback vuelve a emular: ya sono
			Sf2hdAudMark(bInput ? 'S' : 'Z', 0, 0, 0, 0);
		}

		Sf2MusicEndFrame();
		if (kNetGame) {
			QuarkIncrementFrame();
		}

		DetectorUpdate();

		if (kNetLua) {
			FBA_LuaFrameBoundary();
			CallRegisteredLuaFunctions(LUACALL_AFTEREMULATION); // TODO: find proper place
		}

#ifdef INCLUDE_AVI_RECORDING
		if (nAviStatus) {
			if (AviRecordFrame(bDraw)) {
				AviStop();
			}
		}
#endif
	}

	return 0;
}

// ---- SF2HD v24e: menu de opciones HD con el mando. Lee los controles P1/P2 tal como estan asignados al juego (mando o teclado),
// sin modificarlos. Contra la maquina el menu pausa la emulacion (no corre ningun cuadro, nada llega al juego); en red (kNetGame)
// o reproduciendo una grabacion (nReplayStatus 2) nunca pausa. SF2HD_TEST_PAD_AT=<cuadro> (solo pruebas) simula en esta misma
// capa de lectura una secuencia de botones del P1: mantener START, bajar dos veces, cambiar la opcion, cerrar con patada debil.
extern int Sf2hdMenuPadTick(int, int, int, int, int, int, int, int);
extern int Sf2hdMenuPaused();
extern int Sf2hdMenuTakeRedraw();
extern int Sf2hdMenuIsOpen();
INT32 Sf2hdInputSwitch(INT32 nCode);
static void Sf2hdMenuPad()
{
	if (Sf2hdVersusStageOpen()) return;		// VERSUS LOCAL: en la pantalla de escenario START es aceptar
	if (!bDrvOkay || GameInp == NULL) return;
	static const char* names[7] = { "Up", "Down", "Left", "Right", "Weak Punch", "Weak Kick", "Start" };
	static INT32 code[2][7]; static UINT32 mapped = ~0U;
	if (mapped != nGameInpCount) {
		mapped = nGameInpCount;
		for (int p = 0; p < 2; p++) for (int k = 0; k < 7; k++) code[p][k] = -1;
		struct BurnInputInfo bii; struct GameInp* pgi = GameInp;
		for (UINT32 i = 0; i < nGameInpCount; i++, pgi++) {
			memset(&bii, 0, sizeof(bii)); if (BurnDrvGetInputInfo(&bii, i) || bii.szName == NULL || pgi->nInput != GIT_SWITCH) continue;
			for (int p = 0; p < 2; p++) for (int k = 0; k < 7; k++) {
				char want[32]; sprintf(want, "P%d %s", p + 1, names[k]);
				if (strcmp(bii.szName, want) == 0) code[p][k] = pgi->Input.Switch.nCode;
			}
		}
	}
	int s[7] = { 0, 0, 0, 0, 0, 0, 0 };
	for (int p = 0; p < 2; p++) for (int k = 0; k < 7; k++) if (code[p][k] > 0 && Sf2hdInputSwitch(code[p][k])) s[k] |= (k == 6 ? (1 << p) : 1);      // START: bit por jugador
	// prueba: secuencia simulada en la capa de lectura (en ticks de interfaz desde el cuadro indicado)
	static const char* at = getenv("SF2HD_TEST_PAD_AT"); static int tick0 = -1, tick = 0;
	if (at) {
		if (tick0 < 0 && (int)nCurrentFrame >= atoi(at)) tick0 = tick;
		if (tick0 >= 0) { int t = tick - tick0;
			if (t < 70) s[6] |= 1;                                  // mantener START (P1) 70 ticks: abre
			else if (t >= 80 && t < 84) s[1] = 1;                   // abajo
			else if (t >= 90 && t < 94) s[1] = 1;                   // abajo -> Iluminacion
			else if (t >= 100 && t < 104) s[3] = 1;                 // derecha: cambia
			else if (t >= 120 && t < 124) s[4] = 1;                 // golpe debil: cambia otra vez
			else if (t >= 140 && t < 150) s[5] = 1;                 // patada debil: cierra
		}
		tick++;
	}
	int wasOpen = Sf2hdMenuIsOpen();
	Sf2hdMenuPadTick(s[0], s[1], s[2], s[3], s[4], s[5], s[6], (!kNetGame && nReplayStatus != 2) ? 1 : 0);
	if (!wasOpen && Sf2hdMenuIsOpen() && nVidSelect != 4)
		VidSNewShortMsg(SfT(SFT_AVISO_DX9ALT), 0, 400);
	if (Sf2hdMenuTakeRedraw() && (bRunPause || Sf2hdMenuPaused())) { VidRedraw(); }      // ver el cambio aunque este en pausa
}

// ---- SF2HD v25f: VELOCIDAD DE DEPURACION (pedido A de user: capturar cuadros con calma). Solo el MODO DEBUG del lanzador:
// SF2HD_DEBUG_SPEED = 100 | 50 | 25 (el lanzador la pone solo en el modo debug y la quita de todo lo demas) Y la linea de
// comandos lleva el guion del modo debug (forzar-escenario.lua, que Fightcade nunca pasa) Y no hay partida en red (kNetGame) ni
// grabacion reproduciendose. Cambia solo el RITMO REAL al que se emulan los cuadros (1/2 o 1/4 de los ~59,6 por segundo): cada
// cuadro se emula igual, con las mismas entradas leidas una vez por cuadro; el reloj interno del juego no cambia. Audio en silencio
// mientras va lento o en pausa (repetir trozos sonaba a golpes). Teclas (solo ahi): F4 pausa / sigue, F6 avanza UN cuadro en pausa,
// F7 cambia 100 -> 50 -> 25 %. (F12 de FBNeo guarda la imagen ORIGINAL, no la HD.)
static int nSf2hdDbgSlow = 1;			// 1, 2 o 4 (divisor del ritmo)
static bool bSf2hdDbgPause = false, bSf2hdDbgStep = false;
static int Sf2hdDbgAllowed()
{
	static int allowed = -1;
	if (allowed < 0) {
		const char* s = getenv("SF2HD_DEBUG_SPEED"); allowed = 0;
		if (s && *s && strstr(GetCommandLineA(), "forzar-escenario.lua")) {
			int v = atoi(s); allowed = 1; nSf2hdDbgSlow = v == 50 ? 2 : (v == 25 ? 4 : 1);
		}
	}
	return allowed == 1 && !kNetGame && nReplayStatus != 2;
}
static void Sf2hdDbgMsg()
{
	if (bSf2hdDbgPause) VidSNewShortMsg(SfT(SFT_AVISO_PAUSA), 0xFFFF40, 240);
	else { wchar_t m[64]; _snwprintf(m, 63, SfT(SFT_AVISO_VELOCIDAD), 100 / nSf2hdDbgSlow); m[63] = 0; VidSNewShortMsg(m, 0xFFFF40, 120); }
}
int Sf2hdDbgSpeedKey(int vk)
{
	if (!Sf2hdDbgAllowed()) return 0;
	// v25g: con Ctrl, Shift o Alt pulsados la tecla es del emulador (p. ej. Ctrl+F4 = salir), no del modo debug
	if ((GetKeyState(VK_CONTROL) | GetKeyState(VK_SHIFT) | GetKeyState(VK_MENU)) & 0x8000) return 0;
	if (vk == VK_F4) { bSf2hdDbgPause = !bSf2hdDbgPause; bSf2hdDbgStep = false; Sf2hdDbgMsg(); return 1; }
	if (vk == VK_F6) { if (bSf2hdDbgPause) bSf2hdDbgStep = true; else { bSf2hdDbgPause = true; Sf2hdDbgMsg(); } return 1; }
	if (vk == VK_F7) { nSf2hdDbgSlow = nSf2hdDbgSlow == 1 ? 2 : (nSf2hdDbgSlow == 2 ? 4 : 1); Sf2hdDbgMsg(); return 1; }
	return 0;
}

int RunIdle()
{
	if (bAudPlaying) {
		AudSoundCheck();
	}

	// Render loop with sound
	double nTime = timeGetTime();
	double nAccTime = nTime - nFrameLast;
	double nFps = 1000.0 * 100.0 / nAppVirtualFps;
	// SF2HD v25f: modo debug lento / en pausa (ver Sf2hdDbgAllowed). Nunca en red ni sin el lanzador en modo debug.
	if (Sf2hdDbgAllowed() && !bRunPause && !Sf2hdMenuPaused()) {
		static bool once = false; if (!once && nFramesRendered > 0) { once = true; if (nSf2hdDbgSlow > 1) Sf2hdDbgMsg(); }
		if (bSf2hdDbgPause && !bSf2hdDbgStep) {
			nFrameLast = nTime;
			int fast = bAppDoFast; bAppDoFast = 0;
			RunFrame(1, 1, 1);					// solo lee los controles: no avanza la emulacion
			bAppDoFast = fast;
			Sf2hdMenuPad();
			VidPaint(3);
			AudBlankSound();
			Sleep(1);
			return 0;
		}
		if (bSf2hdDbgStep || nSf2hdDbgSlow > 1) {
			if (!bSf2hdDbgStep && nAccTime < nFps * nSf2hdDbgSlow) { GetInput(false); Sleep(1); return 0; }
			bSf2hdDbgStep = false;
			nFrameLast = nTime;
			int fast = bAppDoFast; bAppDoFast = 0;
			RunFrame(1, 0, 1);					// un cuadro emulado normal (entradas incluidas)
			bAppDoFast = fast;
			AudBlankSound();					// silencio mientras va lento
			Sf2hdMenuPad();
			nFramesRendered++;
			VidPaint(3);
			return 0;
		}
	}
	if (nFramesRendered > 0 && !bRunPause && Sf2hdVersusBooting()) {	// SF2HD: VERSUS LOCAL llega a la seleccion a toda velocidad, sin dibujar ni sonar
		int fast = bAppDoFast; bAppDoFast = 1;
		for (int i = 0; i < 60 && Sf2hdVersusBooting(); i++) RunFrame(0, 0, 1);
		bAppDoFast = fast;
		AudBlankSound(); nFrameLast = timeGetTime();
		return 0;
	}
	double nFpsIdle = nFps - 1.0;

	if (nAccTime < nFps || (kNetGame && nRunQuark)) {
		// No need to do anything for a bit
		if (kNetGame) {
			if (nAccTime < nFpsIdle || nRunQuark) {
				GetInput(false);
				QuarkRunIdle(1);
				nRunQuark = 0;
			}
		}
		else {
			if (nAccTime < nFpsIdle) {
				GetInput(false);
				Sleep(1);
			}
		}
		return 0;
	}
	nRunQuark = 1;

	Sf2hdAudMark('B', (int)nAccTime, 0, 0, 0);
	// frame accumulator
	int nCount = -1;
	do {
		nAccTime -= nFps;
		nFrameLast += nFps;
		nCount++;
	} while (nAccTime > nFps);

	if (nCount > 10) {						// Limit frame skipping
		nCount = 10;
	}

	if (!bRunPause && Sf2hdMenuPaused()) {	// SF2HD v24e: menu abierto contra la maquina -> ningun cuadro emulado
		int fast = bAppDoFast; bAppDoFast = 0;
		RunFrame(1, 1, 1);					// solo lee los controles (GetInput(false)): no avanza la emulacion
		bAppDoFast = fast;
		Sf2hdMenuPad();
		VidPaint(3);
		AudBlankSound();
		return 0;
	}
	if (bRunPause) {
		Sf2hdMenuPad();
		if (bAppDoStep) {					  // Step one frame
			nCount = 0;
		} else {
			RunFrame(1, 1, 1);				// Paused
			VidPaint(3);
			AudBlankSound();
			return 0;
		}
	}
	bAppDoStep = 0;

	if (kNetGame && !kNetSpectator)
	{
		int skip = Sf2hdDrawAll() ? nSkipFrames : (nCount > nSkipFrames ? nCount : nSkipFrames);
		// skip frames (for rift balance or auto frame skip)
		for (int i = skip; i > 0; i--) {
			nSf2hdMidLeft = i;
			RunFrame(0, 0, 1);
		}
		nSf2hdMidLeft = 0;
		nSkipFrames = 0;
		RunFrame(1, 0, 1);					    // End-frame
	} else {
		if (bAppDoFast) {				    // do more frames
			for (int i = 0; i < nFastSpeed; i++) {
#ifdef INCLUDE_AVI_RECORDING
				if (nAviStatus) {
					RunFrame(1, 0, 1);
				} else {
					RunFrame(0, 0, 1);
				}
#else
				RunFrame(0, 0, 1);
#endif
			}
		}
		if (!Sf2hdDrawAll()) {
			for (int i = nCount; i > 0; i--) {	// Mid-frames
				nSf2hdMidLeft = i;
				RunFrame(0, 0, 1);
				if (Sf2hdTrainingOn() || bAlwaysDrawFrames) FBA_LuaGuiSkipped();		// SF2HD: MODO ENTRENAMIENTO; los guiones no pierden el cuadro
			}
			nSf2hdMidLeft = 0;
		}
		RunFrame(1, 0, 1);					// End-frame
	}

	Sf2hdMenuPad();							// SF2HD v24e: menu con el mando (una vez por cuadro dibujado)
	Sf2hdAudMark('E', nCount, 0, 0, 0);
	// render
	nFramesRendered++;
	VidPaint(3);
	Sf2hdAudMark('R', nCount, 0, 0, 0);

	// fps
	if (nDoFPS < nFramesRendered) {
		DisplayFPS();
		nDoFPS = nFramesRendered + 30;
	}

	return 0;
}

int RunReset()
{
	// Reset FPS display
	DisplayFPSInit();

	// Reset the speed throttling code
	nFrameLast = timeGetTime();

	return 0;
}

int RunInit()
{
	AudSoundPlay();

	RunReset();

	return 0;
}

int RunExit()
{
	// Stop sound if it was playing
	AudSoundStop();

	nFrameLast = 0;

	bAppDoFast = 0;
	bAppDoFastToggled = 0;

	return 0;
}

// Keyboard callback function, a way to provide a driver with shifted/unshifted ASCII data from the keyboard.  see drv/msx/d_msx.cpp for usage
void (*cBurnerKeyCallback)(UINT8 code, UINT8 KeyType, UINT8 down) = NULL;

static void BurnerHandlerKeyCallback(MSG *Msg, INT32 KeyDown, INT32 KeyType)
{
	INT32 shifted = (GetAsyncKeyState(VK_SHIFT) & 0x80000000) ? 0xf0 : 0;
	INT32 scancode = (Msg->lParam >> 16) & 0xFF;
	UINT8 keyboardState[256];
	GetKeyboardState(keyboardState);
	char charvalue[2];
	if (ToAsciiEx(Msg->wParam, scancode, keyboardState, (LPWORD)&charvalue[0], 0, GetKeyboardLayout(0)) == 1) {
		cBurnerKeyCallback(charvalue[0], shifted|KeyType, KeyDown);
	}
}

// The main message loop
int RunMessageLoop()
{
	MSG Msg;

	do {
		bRestartVideo = 0;
		bDrvExit = 0;

		// Remove pending initialisation messages from the queue
		while (PeekMessage(&Msg, NULL, WM_APP + 0, WM_APP + 0, PM_NOREMOVE)) {
			if (Msg.message != WM_QUIT)	{
				PeekMessage(&Msg, NULL, WM_APP + 0, WM_APP + 0, PM_REMOVE);
			}
		}

		RunInit();

		ShowWindow(hScrnWnd, nAppShowCmd);								// Show the screen window
		nAppShowCmd = SW_NORMAL;
		SetForegroundWindow(hScrnWnd);

		GameInpCheckLeftAlt();
		GameInpCheckMouse();															// Hide the cursor

		if (bVidDWMSync) {
			bprintf(0, _T("[Win7+] Sync to DWM is enabled (if available).\n"));
			SuperWaitVBlankInit();
		}

		/*
		if (bAutoLoadGameList && !nVidFullscreen) {
			static INT32 bLoaded = 0; // only do this once (at startup!)
			if (bLoaded == 0)
				PostMessage(hScrnWnd, WM_KEYDOWN, VK_F6, 0);
			bLoaded = 1;
		}
		*/

		while (1) {
			if (PeekMessage(&Msg, NULL, 0, 0, PM_REMOVE)) {
				// A message is waiting to be processed
				if (Msg.message == WM_QUIT)	{											// Quit program
					VolverPide(1);		// SF2HD: el menu (o Fightcade) se pone delante antes de que desaparezca esta ventana
					VidOverlayQuit();
					break;
				}
				if (Msg.message == (WM_APP + 0)) {										// Restart video
					bRestartVideo = 1;
					break;
				}

				if (bDrvExit)
				{
					DrvExit();
					bDrvExit = 0;
					continue;
				}

				if (bMediaExit)
				{
					MediaExit(true);
					break;
				}

				if (bMenuEnabled && nVidFullscreen == 0) {								// Handle keyboard messages for the menu
					if (MenuHandleKeyboard(&Msg)) {
						continue;
					}
				}

				if (Msg.message == WM_SYSKEYDOWN || Msg.message == WM_KEYDOWN) {
                    // v24c: menu de opciones HD (Alt+F12; con el menu abierto, flechas/Intro/Espacio/Esc). Solo presentacion.
                    // v25f: velocidad del modo debug (F4 pausa, F6 un cuadro, F7 velocidad); solo con el lanzador en modo debug, nunca en red
                    if (Msg.message == WM_KEYDOWN && bDrvOkay && !bEditActive && !(Msg.lParam & 0x40000000) && !(Msg.lParam & 0x20000000) && Sf2hdDbgSpeedKey(int(Msg.wParam))) continue;
                    if (Msg.message == WM_KEYDOWN && bDrvOkay && !bEditActive && !(Msg.lParam & 0x20000000) && Sf2hdVersusKey(int(Msg.wParam), (Msg.lParam & 0x40000000) ? 1 : 0)) continue;	// VERSUS LOCAL: pantalla de escenario
                    extern int Sf2hdMenuKey(int, int);
                    if (bDrvOkay && !bEditActive && !(Msg.lParam & 0x40000000) && Sf2hdMenuKey(int(Msg.wParam), (Msg.lParam & 0x20000000) ? 1 : 0)) continue;
                    if (Msg.message == WM_KEYDOWN && bDrvOkay && !bEditActive && !(Msg.lParam & 0x20000000) && Sf2hdTrainingKey(int(Msg.wParam), (Msg.lParam & 0x40000000) ? 1 : 0)) continue;	// MODO ENTRENAMIENTO: ESC sale
                    if (Msg.message == WM_KEYDOWN && bDrvOkay && !bEditActive && !(Msg.lParam & 0x20000000) && Sf2hdVolverKey(int(Msg.wParam), (Msg.lParam & 0x40000000) ? 1 : 0)) continue;	// ESC dos veces: al menu
                    // 0038b: tecla simple, local a la ventana, sin repeticion ni chat.
                    extern int Sf2hdViewKey();
                    if (Msg.message==WM_KEYDOWN && bDrvOkay && !bEditActive &&
                        !(Msg.lParam & 0x20000000) && !(GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_SHIFT)&0x8000) &&
                        Sf2hdViewKey()!=0 && Msg.wParam==WPARAM(Sf2hdViewKey())) {
                        if (!(Msg.lParam & 0x40000000)) {
                            extern int Sf2hdCycleView(); int v=Sf2hdCycleView();
                            if(v>=0) VidSNewShortMsg(v==0 ? _T("HD 4:3") : v==1 ? _T("HD 16:9") : SfT(SFT_VISTA_ORIGINAL),0,90);
                        }
                        continue;
                    }
					if (Msg.lParam & 0x20000000) {
						// An Alt/AltGr-key was pressed
						switch (Msg.wParam) {

#if defined (FBNEO_DEBUG)
							case 'C': {
								static int count = 0;
								if (count == 0) {
									count++;
									{ char* p = NULL; if (*p) { printf("crash...\n"); } }
								}
								break;
							}
#endif
							case 'W':
								if (kNetGame) {
									QuarkTogglePerfMon();
								}
								break;

							// SF2HD: Alt+H toggles the optional HD presentation (local display only)
							case 'H': {
								extern int Sf2hdToggle();
								VidSNewShortMsg(SfT(Sf2hdToggle() ? SFT_AVISO_HD_ON : SFT_AVISO_HD_OFF));
								break;
							}

							// 0038: Alt+F11 libre (F9/F10/F11 sin Alt son savestates). Ignorar autorrepeticion.
							case VK_F11: {
								if (!(Msg.lParam & 0x40000000) && !bEditActive && bDrvOkay) {
									extern int Sf2hdCycleView(); int v=Sf2hdCycleView();
									if (v>=0) VidSNewShortMsg(v==0 ? _T("HD 4:3") : v==1 ? _T("HD 16:9") : SfT(SFT_VISTA_ORIGINAL),0,90);
								} continue; // consumir Alt+F11 antes de TranslateAccelerator (tambien mensajes sinteticos)
							}

							// Open (L)ua Dialog
							case 'L': {
								LuaOpenDialog();
								break;
							}
							// (T)erminate Lua Window
							case 'T': {
								if (kNetLua) {
									PostMessage(LuaConsoleHWnd, WM_CLOSE, 0, 0);
								}
								break;
							}
							// (E)xecute Lua Script
							case 'E': {
								if (kNetLua) {
									PostMessage(LuaConsoleHWnd, WM_COMMAND, IDC_BUTTON_LUARUN, 0);
								}
								break;
							}
							// (P)ause Lua Scripting (This is the stop button)
							case 'P': {
								if (kNetLua) {
									PostMessage(LuaConsoleHWnd, WM_COMMAND, IDC_BUTTON_LUASTOP, 0);
								}
								break;
							}
							// (B)rowse Lua Scripts
							case 'B': {
								if (kNetLua) {
									PostMessage(LuaConsoleHWnd, WM_COMMAND, IDC_BUTTON_LUABROWSE, 0);
								}
								break;
							}

							// 'Silence' & 'Sound Restored' Code (added by CaptainCPS-X)
							case 'S': {
								TCHAR buffer[60];
								bMute = !bMute;

								if (bMute) {
									nOldAudVolume = nAudVolume;
									nAudVolume = 0;// mute sound
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE, true), nAudVolume / 100);
								} else {
									nAudVolume = nOldAudVolume;// restore volume
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE_OFF, true), nAudVolume / 100);
								}
								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}

							case VK_OEM_PLUS: {
								if (bMute) break; // if mute, not do this
								nOldAudVolume = nAudVolume;
								nAudVolume += 500;
								if (nAudVolume > 10000) {
									nAudVolume = 10000;
								}

								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									TCHAR buffer[60];
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_VOLUMESET, true), nAudVolume / 100);
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}
							case VK_OEM_MINUS: {
								if (bMute) break; // if mute, not do this
								nOldAudVolume = nAudVolume;
								nAudVolume -= 500;
								if (nAudVolume < 0) {
									nAudVolume = 0;
								}

								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									TCHAR buffer[60];
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_VOLUMESET, true), nAudVolume / 100);
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}
							case VK_MENU: {
								continue;
							}
							case '1':
							case '2':
							case '3':
							case '4':
							case '5':
							case '6':
							case '7':
							case '8':
							case '9':
								if (kNetLua) {
									CallRegisteredLuaFunctions((LuaCallID)(LUACALL_HOTKEY_1 + Msg.wParam - '1'));
								}
								break;
						}
					} else {

						if (cBurnerKeyCallback)
							BurnerHandlerKeyCallback(&Msg, (Msg.message == WM_KEYDOWN) ? 1 : 0, 0);

						switch (Msg.wParam) {

#if 0	//defined (FBNEO_DEBUG)
							case 'N':
								counter--;
								if (counter < 0) {
									bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X (%d).\n"), counter, counter);
								} else {
									bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X.\n"), counter);
								}
								break;
							case 'M':
								counter++;
								if (counter < 0) {
									bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X (%d).\n"), counter, counter);
								} else {
									bprintf(PRINT_IMPORTANT, _T("*** New counter value: %04X.\n"), counter);
								}
								break;
#endif
							case VK_ESCAPE:
								if (bEditActive) {
									if (!nVidFullscreen) {
										DeActivateChat();
									}
								} else {
									if (nVidFullscreen) {
										nVidFullscreen = 0;
										POST_INITIALISE_MESSAGE;
									}
								}
								break;

							case VK_RETURN:
								if (bEditActive) {
									int i = 0;
									while (EditText[i]) {
										if (EditText[i++] != 0x20) {
											break;
										}
									}
									if (i) {
										char text[MAX_CHAT_SIZE + 1];
										TCHARToANSI(EditText, text, MAX_CHAT_SIZE + 1);
										if (kNetGame) {
											QuarkSendChatText(text);
										}
									}
									DeActivateChat();
									break;
								}

								if (GetAsyncKeyState(VK_CONTROL) & 0x80000000) {
									bMenuEnabled = !bMenuEnabled;
									POST_INITIALISE_MESSAGE;
									break;
								}

								break;

							case VK_F1:
								if (!kNetGame) {
									if (Msg.lParam & 0x20000000) {
										bool bOldAppDoFast = bAppDoFast;

										if (((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_SHIFT)) & 0x80000000) == 0) {
											if (bRunPause) {
												bAppDoStep = 1;
											} else {
												bAppDoFast = 1;
											}
										}

										if ((GetAsyncKeyState(VK_SHIFT) & 0x80000000) && !GetAsyncKeyState(VK_CONTROL)) { // Shift-F1: toggles FFWD state
											bAppDoFast = !bAppDoFast;
											bAppDoFastToggled = bAppDoFast;
										}

										if (bOldAppDoFast != bAppDoFast) {
											DisplayFPSInit(); // resync fps display
										}
									}
								}
								break;

							case VK_BACK:
								if ((GetAsyncKeyState(VK_SHIFT) & 0x80000000) && !GetAsyncKeyState(VK_CONTROL))
								{ // Shift-Backspace: toggles recording/replay frame counter
									bReplayFrameCounterDisplay = !bReplayFrameCounterDisplay;
									if (!bReplayFrameCounterDisplay) {
										VidSKillTinyMsg();
									}
								} else if (!bEditActive) { // Backspace: toggles FPS
									bShowFPS = (bShowFPS + 1) % (kNetGame ? 4 : 2);
									VidOverlaySetWarning(-5000, 1);
									VidOverlaySetWarning(-5000, 2);
									VidOverlaySetWarning(-5000, 3);
									DisplayFPS();
									MenuUpdate();
								}
								break;

							case 'T':
								if (kNetGame && !bEditActive) {
									if (AppMessage(&Msg)) {
										ActivateChat();
									}
								}
								break;

							case VK_TAB:
								if (GetAsyncKeyState(VK_SHIFT) & 0x80000000) {
									nVidRunahead = (nVidRunahead + 1) % 3;
									MenuUpdate();
								}
								else if (kNetGame && !bEditActive) {
									if (!bVidOverlay) {
										bVidOverlay = !bVidOverlay;
										bVidBigOverlay = false;
									}
									else if (!bVidBigOverlay) {
										bVidBigOverlay = true;
									}
									else {
										bVidOverlay = false;
										bVidBigOverlay = false;
									}
									MenuUpdate();
								}
								break;
							// 'Silence' & 'Sound Restored' Code (added by CaptainCPS-X)
							case VK_MULTIPLY: if (bKeypadVolume) {
								TCHAR buffer[60];
								bMute = !bMute;

								if (bMute) {
									nOldAudVolume = nAudVolume;
									nAudVolume = 0;// mute sound
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE, true), nAudVolume / 100);
								} else {
									nAudVolume = nOldAudVolume;// restore volume
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_MUTE_OFF, true), nAudVolume / 100);
								}
								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}
							case VK_ADD: if (bKeypadVolume) {
								if (bMute) break; // if mute, not do this
								nOldAudVolume = nAudVolume;
								nAudVolume += 500;
								if (nAudVolume > 10000) {
									nAudVolume = 10000;
								}

								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									TCHAR buffer[60];
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_VOLUMESET, true), nAudVolume / 100);
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}
							case VK_SUBTRACT: if (bKeypadVolume) {
								if (bMute) break; // if mute, not do this
								nOldAudVolume = nAudVolume;
								nAudVolume -= 500;
								if (nAudVolume < 0) {
									nAudVolume = 0;
								}

								if (AudSoundSetVolume() == 0) {
									VidSNewShortMsg(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
									VidOverlayShowVolume(FBALoadStringEx(hAppInst, IDS_SOUND_NOVOLUME, true));
								} else {
									TCHAR buffer[60];
									_stprintf(buffer, FBALoadStringEx(hAppInst, IDS_SOUND_VOLUMESET, true), nAudVolume / 100);
									VidSNewShortMsg(buffer);
									VidOverlayShowVolume(buffer);
								}
								break;
							}
						}
					}
				} else {
					if (Msg.message == WM_SYSKEYUP || Msg.message == WM_KEYUP) {

						if (cBurnerKeyCallback)
							BurnerHandlerKeyCallback(&Msg, (Msg.message == WM_KEYDOWN) ? 1 : 0, 0);

						switch (Msg.wParam) {
							case VK_MENU:
								continue;
							case VK_F1:
								if (!kNetGame) {
									bool bOldAppDoFast = bAppDoFast;

									if (!bAppDoFastToggled)
										bAppDoFast = 0;
									bAppDoFastToggled = 0;
									if (bOldAppDoFast != bAppDoFast) {
										DisplayFPSInit(); // resync fps display
									}
								}
								break;
						}
					}
				}

				// Check for messages for dialogs etc.
				if (AppMessage(&Msg)) {
					if (TranslateAccelerator(hScrnWnd, hAccel, &Msg) == 0) {
						if (bEditActive) {
							TranslateMessage(&Msg);
						}
						DispatchMessage(&Msg);
					}
				}
			} else {
				// No messages are waiting
				SplashDestroy(0);
				RunIdle();
			}
		}

		RunExit();
		MediaExit(true);
		if (bRestartVideo) {
			MediaInit();
			PausedRedraw();
		}
	} while (bRestartVideo);

	return 0;
}
