// SF2HD: MODO ENTRENAMIENTO y dibujo de los guiones de Lua. Lo que la logica (sf2hd_lua.h en luaengine.cpp, sf2hd_training.h en run.cpp) le
// cuenta al dibujo (sf2hd_lua_draw.h y sf2hd_training_draw.h, en vid_directx9.cpp).
#ifndef SF2HD_LUA_UI_H
#define SF2HD_LUA_UI_H
#include <vector>
enum { SLC_BOX, SLC_LINE, SLC_TEXT, SLC_IMAGE };
enum { SLT_SOMBRA = 1, SLT_NEGRITA = 2 };
// Acabado de cada pieza (sf2hd.estilo): los nombres para los guiones estan en kSfLuaKind, en este mismo orden
enum { SLK_NADA, SLK_OMITIR, SLK_SOMBRA, SLK_PANEL, SLK_AREA, SLK_CABECERA, SLK_TITULO, SLK_PIE, SLK_AYUDA, SLK_DIVISOR, SLK_SECCION, SLK_SEC_NUM, SLK_SEC_NOMBRE, SLK_SEC_RESUMEN, SLK_PUNTA,
	SLK_OPCION, SLK_ETIQUETA, SLK_VALOR, SLK_PARRAFO, SLK_LISTA, SLK_CAMPO, SLK_HUD_CAJA, SLK_HUD_ETIQUETA, SLK_HUD_VALOR, SLK_HUD_TITULO, SLK_HUD_AYUDA, SLK_PALANCA, SLK_BOLA, SLK_TECLA, SLK_BOTON,
	SLK_DIRECCION, SLK_BARRA, SLK_RELLENO, SLK_CARGA, SLK_PASO, SLK_BANDA, SLK_LINEA, SLK_AVISO, SLK_CUENTA, SLK_N };
struct SfLuaCmd {
	unsigned char op, world, style;		// world: 1 = pegado al mundo (zoom y recorte de la vista 16:9), 0 = caja 4:3 del marcador
	int x0, y0, x1, y1;		// pixeles del juego (384x224), incluidos los dos extremos
	unsigned c0, c1;		// ARGB. Caja: relleno y borde. Texto: letra y contorno
	int at, len;		// texto: posicion y largo en la bolsa de letras. Imagen: numero de imagen
	unsigned char kind, state; char note[6]; unsigned grp;		// acabado (SLK_*), su estado, su nota («left», «3», «GO») y a que llamada de sf2hd.estilo pertenece
};
struct SfLuaImage { unsigned key; int w, h; std::vector<unsigned> px; };		// ARGB
struct SfLuaList { std::vector<SfLuaCmd> cmd; std::vector<char> txt; std::vector<SfLuaImage> img; };
const SfLuaList* Sf2hdLuaList();		// NULL = ningun guion ha dibujado
int Sf2hdLuaExpectHd();		// 1 = en el ultimo cuadro los guiones se pintaron a la resolucion de la ventana
void Sf2hdLuaPresented(int crisp, int hd);
int Sf2hdLuaCrisp();		// 1 = HD encendido y no es la vista ORIGINAL: los guiones se pintan nitidos aunque este cuadro no tenga arte HD (el arranque en 4:3)

int Sf2hdTrainingAsked();		// 1 = este emulador lo abrio el menu en modo entrenamiento (SF2HD_TRAINING=1) y no es una partida de Fightcade
int Sf2hdTrainingOn();		// 1 = ademas el juego es sf2ce, sin red ni repeticion
struct Sf2hdTrainingUi { int card; float now, tIn, tOut; int modo, hold; unsigned esc; };		// modo: 2 ver un trial, 0 practicar o grabar. hold: cuadros con COIN mantenido (solo en 2). esc: instante del primer ESC
// card: 1 = tarjeta de presentacion. Segundos: ahora, arte listo y salida (-1 = todavia no); los pone el dibujo, menos tOut
Sf2hdTrainingUi* Sf2hdTrainingGetUi();		// NULL fuera del modo
int Sf2hdWideWanted();		// 1 = la vista elegida es 16:9 (aunque este cuadro no tenga imagen HD)
const char* Sf2hdLanguageCode();		// "es", "en", "pt", "fr", "it", "de", "ja"
#endif
