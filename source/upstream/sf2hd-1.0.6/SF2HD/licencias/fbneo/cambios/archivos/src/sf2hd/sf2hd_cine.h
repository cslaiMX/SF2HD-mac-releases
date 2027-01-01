#ifndef SF2HD_CINE_H
#define SF2HD_CINE_H
// ---- SF2HD: ESCENAS A PANTALLA COMPLETA (v27, solo presentacion). El motor dice que escena toca, leyendo la RAM del juego; el dibujo
// (sf2hd_cine_draw.h) va encima de la ventana, a su resolucion, en 16:9 o en 4:3 segun la vista. El juego manda en los tiempos.
struct Sf2hdCine {
	int scene;			// 0 ninguna, 1 pantalla de VS
	int ch[2], alt[2];	// personajes (0..11) a izquierda y derecha, y si llevan el traje alterno
	int t, out;			// cuadros desde que empezo la escena, y desde que el juego empezo a apagarla (0 = todavia no)
	int warm[2];		// personajes ya decididos antes de la escena, para ir cargando (-1 = aun no se sabe)
	int wide;			// 1 = la vista elegida es 16:9
};
const Sf2hdCine* Sf2hdCineGet();	// NULL si el HD no esta mostrandose
#endif
