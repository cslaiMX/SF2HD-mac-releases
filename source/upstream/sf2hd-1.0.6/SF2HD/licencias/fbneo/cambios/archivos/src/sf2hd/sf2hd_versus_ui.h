// VERSUS LOCAL: lo que la logica (sf2hd_versus.h, en run.cpp) le cuenta al dibujo (sf2hd_versus_draw.h, en vid_directx9.cpp).
#ifndef SF2HD_VERSUS_UI_H
#define SF2HD_VERSUS_UI_H
struct Sf2hdVersusUi {
	int stageOpen;		// 1 = pantalla de ESCENARIO abierta
	int scoreOn;		// 1 = contador visible (seleccion de personaje)
	int warm;		// 1 = conviene tener cargadas las miniaturas (seleccion de personaje); 0 = soltarlas (pelea)
	int focus;		// 0..11 escenario, 12 ALEATORIO, 13 REINICIAR CONTADOR, 14 VOLVER AL MENU
	int dialog, yes;	// 0 nada, 1 confirmar reinicio, 2 confirmar salida; yes = foco en SI
	int win[2];		// combates ganados
	int last;		// ganador del ultimo combate: 0 nadie todavia, 1, 2, 3 = empate
	unsigned tOpen, tFocus, tScore;		// GetTickCount de cada cambio (solo para las animaciones)
};
const Sf2hdVersusUi* Sf2hdVersusGetUi();		// NULL fuera del modo
#endif
