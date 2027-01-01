// ---- SF2HD: VOLVER AL MENU. Se incluye una sola vez, desde burner/win32/run.cpp. Si el juego se abrio desde SF2HD.exe (como su juego, o por
// Fightcade con la mascara puesta), el menu sigue vivo y oculto. Windows no deja que un programa oculto se ponga delante por su cuenta, y al cerrar
// el juego quedaba a la vista el escritorio con el menu detras. Por eso el juego, que si esta delante, le cede el turno justo antes de cerrar.
// Con un menu anterior, o sin menu, el mensaje no tiene respuesta y todo sigue como siempre.
static int VolverPide(int cerrar)		// 0 nadie a quien volver, 1 el juego lo abrio el menu, 2 lo abrio Fightcade desde el menu
{
	HWND m = FindWindowW(L"SF2HDLanzador", NULL); if (!m) return 0;
	DWORD pid = 0; GetWindowThreadProcessId(m, &pid); if (cerrar) AllowSetForegroundWindow(pid);
	DWORD_PTR r = 0; return SendMessageTimeoutW(m, WM_APP + 3, cerrar, LPARAM(GetCurrentProcessId()), SMTO_ABORTIFHUNG, 1500, &r) ? int(r) : 0;
}
// ESC dos veces en 3 s = salir al menu. En una partida en red no: ahi salir es abandonar, y ESC hace lo de siempre (pasar a ventana).
static unsigned VolverAntes = 0;		// instante del primer ESC
unsigned Sf2hdVolverAviso() { return VolverAntes && GetTickCount() - VolverAntes < 3000 ? VolverAntes : 0; }		// lo dibuja sf2hd_training_legend.h
static int Sf2hdVolverKey(int vk, int repeated)		// 1 = tecla atendida
{
	if (vk != VK_ESCAPE || kNetGame || !VolverPide(0)) return 0;
	if (repeated) return 1;
	const unsigned now = GetTickCount();
	if (Sf2hdVolverAviso()) PostMessage(hScrnWnd, WM_CLOSE, 0, 0); else VolverAntes = now ? now : 1;
	return 1;
}
