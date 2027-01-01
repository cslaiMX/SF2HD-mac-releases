// ---- SF2HD: CASILLA AL AZAR (el «?» de la colmena, v30). El juego solo conoce 12 personajes: el «?» es nuestro y no toca ni la RAM ni la logica.
// Todo son direcciones puestas en la entrada LOCAL del propio jugador, despues de leer sus controles y antes de que se grabe o salga a la red: lo que
// recibe el juego, la grabacion y el rival es un cursor que se mueve. Avanza una vez por lectura real de los controles (nunca en cuadros que el
// rollback vuelve a emular; si la red no acepta la entrada de este cuadro, se deshace y se repite). No actua en repeticiones, espectador ni demo, ni
// si la colmena no se esta viendo (HD apagado, sin su hoja, otra pantalla): ahi el cursor da la vuelta por el borde como siempre.
//   Entrar: izquierda desde Ken o derecha desde Bison. Boton: pasa tal cual y elige al que este. Direccion: para el giro y se queda donde este.
#ifndef SF2HD_AZAR_H
#define SF2HD_AZAR_H
extern int nSf2hdGira[2];				// por asiento: 1 = su cursor esta girando al azar
extern int nSf2hdColmena;				// 1 = la colmena salio en el ultimo cuadro dibujado (lo pone sf2hd_elige_draw.h)
extern unsigned nSf2hdColmenaCuadro;	// y en que cuadro
#endif
#ifdef SF2HD_AZAR_ENTRADAS		// solo desde burner/win32/run.cpp, tras sf2hd_versus.h (usa su mapa de controles)
int nSf2hdGira[2] = { 0, 0 }, nSf2hdColmena = 0; unsigned nSf2hdColmenaCuadro = 0;
int QuarkAsiento(); int QuarkRetraso();		// fbn_ggpo.cpp
enum { AZ_U = 1, AZ_D = 2, AZ_L = 4, AZ_R = 8, AZ_BOTON = 0x7f0, AZ_PULSA = 2, AZ_CICLO = 5 };		// 2 cuadros pulsado y 3 suelto: 12 saltos por segundo
struct SfAzar { int gira, libre, calla, cuenta, dir, pausa, antes, env[24]; };		// env: direcciones ya enviadas, la ultima primero
static SfAzar sfAz[2], sfAzAntes[2];
static const unsigned char AZ_COL[12] = { 0, 1, 2, 3, 0, 1, 2, 3, 5, 4, 4, 5 }, AZ_FILA[12] = { 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0 }, AZ_ID[2][6] = { { 0, 1, 2, 3, 10, 11 }, { 4, 5, 6, 7, 9, 8 } };
static int AzMueve(int c, int d) { if (c < 0 || c > 11) return c; int x = AZ_COL[c], y = AZ_FILA[c]; if (d & AZ_L) x = (x + 5) % 6; if (d & AZ_R) x = (x + 1) % 6; if (d & AZ_U) y = 0; if (d & AZ_D) y = 1; return AZ_ID[y][x]; }
static int AzCursor(int p, int ret)		// donde estara el cursor cuando lleguen las direcciones que siguen en camino por el retraso de entrada
{
	int c = VsB(0xff864f + p * 0x300); for (int k = min(ret, 22) - 1; k >= 0; k--) c = AzMueve(c, sfAz[p].env[k] & ~sfAz[p].env[k + 1]); return c;
}
static bool AzElige(int p)		// este jugador esta eligiendo personaje y la colmena se esta viendo
{
	if (!nSf2hdColmena || nCurrentFrame - nSf2hdColmenaCuadro > 30 || CpsRamFF == NULL || VsB(0xff82d6)) return false;
	const int r = VsW(0xff8004), q = p * 0x300; if (VsW(0xff8000) != 2 || !(r == 0 || (r == 12 && VsW(0xff8008) == 6)) || VsW(0xffdd9e) != 0x200) return false;
	return VsB(0xff864c + q) && !VsB(0xff866a + q) && !VsB(0xff864d + q);
}
static unsigned AzRandom()
{
	static unsigned s = 0; static const char* fija = getenv("SF2HD_AZAR_SEMILLA");		// solo pruebas
	if (!fija) { LARGE_INTEGER q; QueryPerformanceCounter(&q); s ^= (unsigned)q.QuadPart * 2654435761u; } else if (!s) s = (unsigned)atoi(fija) * 2654435761u;
	if (!s) s = 0x9E3779B9u; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s >> 8;
}
static void AzAsiento(int p, int e, int ret)		// p: asiento en la pantalla; e: controles que lo mueven; ret: cuadros de retraso de entrada
{
	SfAzar& a = sfAz[p]; UINT8** in = Vs.in[e]; int hay = 0; for (int k = 0; k < 11; k++) if (in[k] && *in[k]) hay |= 1 << k;
	const int nuevo = hay & ~a.antes, dir = hay & 15; int sale = dir; a.antes = hay;
	if (!AzElige(p)) a.gira = a.calla = 0;
	else if (a.gira) {
		sale = 0; if (!dir) a.libre = 1;		// la pulsacion con la que entro no cuenta para parar
		if (nuevo & AZ_BOTON) a.pausa = ret + 8;		// el boton pasa y elige; quieto hasta que el juego lo sepa (si ese boton no elige, sigue girando)
		else if (a.pausa > 0) a.pausa--;
		else if (a.libre && dir) { a.gira = 0; a.calla = 1; }
		else {		// al azar entre los vecinos, sin deshacer el salto anterior: asi las 12 casillas salen por igual
			if (++a.cuenta >= AZ_CICLO) {
				a.cuenta = 0; const int op[3] = { AZ_L, AZ_R, AZ_FILA[AzCursor(p, ret) % 12] ? AZ_U : AZ_D }, no = a.dir == AZ_L ? AZ_R : a.dir == AZ_R ? AZ_L : a.dir ? op[2] : 0; int v[3], n = 0;
				for (int k = 0; k < 3; k++) if (op[k] != no) v[n++] = op[k]; a.dir = v[AzRandom() % n];
			}
			if (a.cuenta < AZ_PULSA) sale = a.dir;
		}
	}
	else if (a.calla) { sale = 0; if (!dir) a.calla = 0; }		// la direccion con la que paro no mueve: hasta que la suelte
	else if ((nuevo & (AZ_L | AZ_R)) && !(dir & AZ_U)) {
		const int c = AzCursor(p, ret);
		if ((c == 4 && (nuevo & AZ_L)) || (c == 8 && (nuevo & AZ_R))) { sale = 0; a.gira = 1; a.libre = a.pausa = a.dir = 0; a.cuenta = AZ_CICLO - 3; }
	}
	for (int k = 23; k > 0; k--) a.env[k] = a.env[k - 1]; a.env[0] = sale; nSf2hdGira[p] = a.gira;
	if (sale != dir) for (int k = 0; k < 4; k++) if (in[k]) *in[k] = (sale >> k) & 1;
}
static void Sf2hdAzarTick(bool red)
{
	VsMapInputs(); if (!red) { AzAsiento(0, 0, 0); AzAsiento(1, 1, 0); return; }
	const int p = QuarkAsiento(); if (p != 0 && p != 1) return; sfAzAntes[p] = sfAz[p]; nSf2hdGira[1 - p] = 0; AzAsiento(p, 0, QuarkRetraso());		// en red cada uno usa los controles del jugador 1, se siente donde se siente
}
static void Sf2hdAzarUndo() { const int p = QuarkAsiento(); if (p == 0 || p == 1) { sfAz[p] = sfAzAntes[p]; nSf2hdGira[p] = sfAz[p].gira; } }		// la red no acepto la entrada: este cuadro se repite
#endif
