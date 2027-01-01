// ---- SF2HD: los guiones de Lua en HD. Se incluye una sola vez, desde burner/luaengine.cpp.
// gui.text/box/line/pixel/gdoverlay siguen pintando sobre la imagen de 384x224 como siempre; ademas cada dibujo se apunta en una lista, y
// cuando el cuadro sale en HD el presentador (sf2hd_lua_draw.h) pinta esa lista a la resolucion de la ventana. La lista nace y muere con
// gui_data (mismas reglas: se vacia con el primer dibujo despues de mostrarse). Tabla global `sf2hd` para los guiones:
//   sf2hd.layer("world"|"screen")  pegado al mundo (zoom y recorte 16:9) o a la caja 4:3 del marcador (lo normal; se repone en cada cuadro)
//   sf2hd.estilo(nombre [, estado])  que es lo que se dibuja a partir de aqui (titulo, opcion, ayuda...): solo cambia el acabado en HD; sin nombre, o
//                                  con uno desconocido, sale como siempre (sf2hd_lua_kit.h). estado: numero, o texto corto en «direccion» y «cuenta»
//   sf2hd.hd()  sf2hd.wide()  sf2hd.language()  sf2hd.quit() (cierra este emulador, y solo este, como la X; nunca durante una partida en red)
#include "../sf2hd/sf2hd_lua_ui.h"
extern int nReplayStatus;
static SfLuaList sfLua;
static int sfLuaWorld = 0, sfLuaHd = 0, sfLuaCrisp = 0;
static struct { int kind, state; char note[6]; unsigned grp; } sfLuaSt = { 0, 0, "", 0 };
static const char* const kSfLuaKind[SLK_N] = { "", "omitir", "sombra", "panel", "area", "cabecera", "titulo", "pie", "ayuda", "divisor", "seccion", "seccion-numero", "seccion-nombre", "seccion-resumen", "punta",
	"opcion", "etiqueta", "valor", "parrafo", "lista", "campo", "hud-caja", "hud-etiqueta", "hud-valor", "hud-titulo", "hud-ayuda", "palanca", "bola", "tecla", "boton",
	"direccion", "barra", "relleno", "carga", "paso", "banda", "linea", "aviso", "cuenta" };
const SfLuaList* Sf2hdLuaList() { return LUA && gui_used != GUI_CLEAR && gui_enabled && !sfLua.cmd.empty() ? &sfLua : NULL; }
int Sf2hdLuaExpectHd() { return sfLuaCrisp; }
void Sf2hdLuaPresented(int crisp, int hd) { sfLuaCrisp = crisp; sfLuaHd = hd; }
static void SfLuaFrame() { sfLuaWorld = 0; sfLuaSt.kind = 0; }		// al empezar cada cuadro
static void SfLuaClear() { sfLua.cmd.clear(); sfLua.txt.clear(); sfLua.img.clear(); }
static SfLuaCmd* SfLuaAdd(int op, int x0, int y0, int x1, int y1, unsigned c0, unsigned c1)
{
	if (sfLua.cmd.size() >= 20000 || sfLuaSt.kind == SLK_OMITIR) return NULL;
	if ((sfLuaSt.kind == SLK_DIRECCION || sfLuaSt.kind == SLK_CUENTA) && !sfLua.cmd.empty() && sfLua.cmd.back().grp == sfLuaSt.grp) {		// dibujos hechos de cajitas: solo cuenta el sitio que ocupan
		SfLuaCmd& p = sfLua.cmd.back(); if (x0 < p.x0) p.x0 = x0; if (y0 < p.y0) p.y0 = y0; if (x1 > p.x1) p.x1 = x1; if (y1 > p.y1) p.y1 = y1; return NULL;
	}
	SfLuaCmd c = { (unsigned char)op, (unsigned char)sfLuaWorld, 0, x0, y0, x1, y1, c0, c1, 0, 0, (unsigned char)sfLuaSt.kind, (unsigned char)sfLuaSt.state, "", sfLuaSt.grp };
	if (sfLuaSt.kind) memcpy(c.note, sfLuaSt.note, sizeof(c.note)); sfLua.cmd.push_back(c); return &sfLua.cmd.back();
}
static void SfLuaBox(int x0, int y0, int x1, int y1, unsigned fill, unsigned edge) { if ((fill | edge) >> 24) SfLuaAdd(SLC_BOX, x0, y0, x1, y1, fill, edge); }
static void SfLuaLine(int x0, int y0, int x1, int y1, unsigned c)
{
	if (!(c >> 24)) return;
	if (x0 == x1 || y0 == y1) SfLuaAdd(SLC_BOX, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0, c, c); else SfLuaAdd(SLC_LINE, x0, y0, x1, y1, c, c);
}
// Los guiones hacen la sombra escribiendo antes el mismo texto en negro a (+1,+1), y la negrita repitiendolo a +1: aqui se reconocen para no
// ver letras dobles a esta resolucion.
static void SfLuaText(int x, int y, const char* s, unsigned c, unsigned back)
{
	int n = (int)strlen(s); if (!((c | back) >> 24) || !n || n > 1000) return;
	if (!sfLua.cmd.empty()) {
		SfLuaCmd& p = sfLua.cmd.back();
		if (p.op == SLC_TEXT && p.world == sfLuaWorld && p.len == n && !memcmp(&sfLua.txt[p.at], s, n)) {
			if (p.x0 == x + 1 && p.y0 == y + 1 && (p.c0 & 0xffffff) == 0 && !p.style) p.style |= SLT_SOMBRA;
			else if (p.x0 == x - 1 && p.y0 == y && p.c0 == c && p.c1 == back && !p.style) { p.style |= SLT_NEGRITA; return; }
		}
	}
	SfLuaCmd* q = SfLuaAdd(SLC_TEXT, x, y, x, y, c, back); if (!q) return;
	q->at = (int)sfLua.txt.size(); q->len = n; sfLua.txt.insert(sfLua.txt.end(), s, s + n);
}
static void SfLuaPicture(int x, int y, int w, int h, const std::vector<unsigned>& px)
{
	if (sfLua.img.size() >= 256) return;
	SfLuaCmd* q = SfLuaAdd(SLC_IMAGE, x, y, x + w - 1, y + h - 1, 0, 0); if (!q) return;
	q->at = (int)sfLua.img.size(); unsigned k = 2166136261u ^ (w * 65599 + h); for (size_t i = 0; i < px.size(); ++i) k = (k ^ px[i]) * 16777619u;
	SfLuaImage m = { k, w, h, px }; sfLua.img.push_back(m);
}

// Modo entrenamiento: SF2HD.exe pone SF2HD_TRAINING=1 solo en ese lanzamiento. Nunca en partidas, espectador o repeticiones de Fightcade.
int Sf2hdTrainingAsked()
{
	static int asked = -1;
	if (asked < 0) { const char* e = getenv("SF2HD_TRAINING"); asked = e && !strcmp(e, "1") && !strstr(GetCommandLineA(), "quark:") ? 1 : 0; }
	return asked;
}
int Sf2hdTrainingOn() { return Sf2hdTrainingAsked() && bDrvOkay && !kNetGame && nReplayStatus == 0 && !strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce"); }

static int sf2hd_layer(lua_State* L) { const char* s = luaL_checkstring(L, 1); if (strcmp(s, "world") && strcmp(s, "screen")) return luaL_error(L, "sf2hd.layer: \"world\" or \"screen\""); sfLuaWorld = s[0] == 'w'; return 0; }
static int sf2hd_estilo(lua_State* L)
{
	const char* s = luaL_optstring(L, 1, ""); int k = SLK_N; while (--k > 0 && strcmp(s, kSfLuaKind[k])) {}
	sfLuaSt.kind = k; ++sfLuaSt.grp; sfLuaSt.state = lua_type(L, 2) == LUA_TNUMBER ? (int)lua_tointeger(L, 2) : 0; sfLuaSt.note[0] = 0;
	if (lua_type(L, 2) == LUA_TSTRING) { strncpy(sfLuaSt.note, lua_tostring(L, 2), sizeof(sfLuaSt.note) - 1); sfLuaSt.note[sizeof(sfLuaSt.note) - 1] = 0; }
	return 0;
}
static int sf2hd_hd(lua_State* L) { lua_pushboolean(L, sfLuaHd); return 1; }
static int sf2hd_wide(lua_State* L) { lua_pushboolean(L, Sf2hdWideWanted()); return 1; }
static int sf2hd_language(lua_State* L) { lua_pushstring(L, Sf2hdLanguageCode()); return 1; }
static int sf2hd_quit(lua_State* L) { bool ok = !kNetGame; if (ok) PostMessage(hScrnWnd, WM_CLOSE, 0, 0); lua_pushboolean(L, ok); return 1; }
// Solo pruebas (con SF2HD_DUMP_SCREEN): guarda lo que salga en la ventana en el proximo cuadro con ese nombre.
char sfLuaShot[64] = "";
static int sf2hd_shot(lua_State* L) { const char* s = luaL_checkstring(L, 1); if (getenv("SF2HD_DUMP_SCREEN")) { strncpy(sfLuaShot, s, 63); sfLuaShot[63] = 0; } return 0; }
static const struct luaL_reg sf2hdlib[] = { { "layer", sf2hd_layer }, { "estilo", sf2hd_estilo }, { "hd", sf2hd_hd }, { "wide", sf2hd_wide }, { "language", sf2hd_language }, { "quit", sf2hd_quit }, { "shot", sf2hd_shot }, { NULL, NULL } };
