#ifndef SF2HD_GLOBO_H
#define SF2HD_GLOBO_H
// ---- SF2HD: GLOBO (v27, solo presentacion). El mapa de la pantalla de seleccion pasa a ser un globo terraqueo en 3D con el avion viajando de
// pais en pais; encima siguen la barra de personajes, las fotos y los textos del juego. El motor describe el cuadro leyendo la RAM (nunca
// escribe) y el dibujo esta en sf2hd_globo_draw.h. Todo sale del cuadro actual: vale con avance rapido, estados guardados y rebobinado en linea.
struct Sf2hdGlobo {
	int on;				// 1 = el cuadro vigente salio sin mapa: hay que pintar el globo debajo
	int warm;			// 1 = conviene tener el globo cargado (titulo, seleccion, mapa entre peleas)
	int wide;			// 1 = la vista elegida es 16:9
	int phase;			// 0 eligiendo, 1 mapa entre peleas antes de saber el viaje, 2 viaje
	int human[2], cursor[2], chosen[2];		// eligiendo: quien juega, sobre que personaje esta (0..11) y si ya eligio
	int from, to;		// viaje: personajes de origen y destino (iguales = sin avion)
	float t, fly, end;	// viaje: cuadros desde que se sabe la pareja, cuadros que vuela el avioncito original, y cuadro en que empieza el fundido
	unsigned beaten;	// bit i = rival i vencido
	int pick;			// v30: 1 = pantalla de elegir (0 = el mapa entre peleas, sin titulo ni 1P/2P)
	int alt[2], gris[2];	// v30: traje alterno (cuando ya eligio) y mitad apagada del parpadeo del marco (mientras elige)
	float light;		// brillo que el juego le da a la pantalla en este cuadro (0..1)
	unsigned frame;		// contador de cuadros, solo para adornos (nubes, ondas de las banderas)
};
const Sf2hdGlobo* Sf2hdGloboGet();		// NULL si no toca
void Sf2hdGloboReady(int on);			// lo avisa el dibujo: recursos en la tarjeta (sin ellos queda la pantalla de siempre)
#endif
