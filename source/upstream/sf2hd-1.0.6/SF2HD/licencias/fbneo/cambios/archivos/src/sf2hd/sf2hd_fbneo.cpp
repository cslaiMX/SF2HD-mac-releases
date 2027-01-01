// SF2HD - FBNeo adapter for the portable HD presentation core (src/sf2hd/core).
//
// PRESENTATION ONLY. This file reads the frame that the CPS1 driver has just drawn
// (latched sprite list, effective layer registers, palette, work RAM) and asks the core
// for a 1536x896 image that the Direct3D 9 "Alt" blitter shows instead of the 384x224
// one. It never writes to emulated memory, inputs, sound, savestates or netcode, adds
// nothing to BurnAreaScan. Camera smoothing keeps local UI state only; artwork is derived
// from the frame being drawn, so rollback / runahead need no special handling
// (re-simulated frames are not drawn and therefore never reach this code).
// 0043: in a GGPO game nCurrentFrame also counts re-simulated/skipped frames and is not
// restored by a state load, so camera continuity there is per DRAWN frame (FrameGap).
//
// Ranked HD is opt-in (allow_ranked=0 by default). Diagnostics are presentation only.

#include "../burn/drv/capcom/cps.h"
#include "core/sf2hd_core.h"
#include "core/sf2hd_json.h"
#include "sf2hd_session.h"
#include "sf2hd_light_gpu.h"      // v24 LUZ
#include "../intf/video/win32/stb_image.h"
#include "../dep/libs/zlib/zlib.h"      // v24p2: caches de mapas en disco

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <locale.h>
#include <string>
#include <vector>
#include <array>

#include <memory>
#include <map>
#include <set>
#include <thread>
#include <mutex>
#include <atomic>
#include <algorithm>

#if defined (_WIN32)
 #include <windows.h>
 #include <psapi.h>
 #include <bcrypt.h>
extern HWND hScrnWnd;      // v24p2: ventana del emulador (aviso de carga en el titulo)
 #pragma comment(lib, "psapi")
 #pragma comment(lib, "bcrypt")
#endif
#include "sf2hd_cine.h"           // v27: escenas a pantalla completa
#include "sf2hd_globo.h"          // v27: el mapa de la seleccion, en globo 3D
#include "sf2hd_idioma.h"         // textos en pantalla en el idioma del jugador (solo presentacion)

int nSf2hdLightGpuReady = 0;      // v24 LUZ: el blitter D3D9 tiene listos sombreador y texturas (capacidad de presentacion)
// v25e: pantalla de carga inicial (vid_directx9.cpp, solo con la salida DirectX9 Alt). Solo presentacion.
int Sf2hdLoadingAvailable();
int Sf2hdLoadingFrame(float progress, const wchar_t* label, const wchar_t* tag, const char* background);
void Sf2hdLoadingGpu(void (*step)(int done, int total));
void Sf2hdLoadingEnd();

float Sf2hdFollowAnchor(float crop);
float Sf2hdPresentAnchor(float crop); void Sf2hdResetCamera();
bool Sf2hdVersusOn();		// VERSUS LOCAL (burner/win32/run.cpp)
bool Sf2hdPerfEnabled(); double Sf2hdPerfNow(); void Sf2hdPerfMark(int,double);
extern int kNetGame;	// FBNeo run.cpp: !=0 en partida de red (GGPO). Solo se LEE.
namespace {

struct Stats {
	unsigned __int64 drawn = 0, composed = 0, presented = 0, planes = 0, ticks = 0, maxTicks = 0, verifyFrames = 0, verifyBad = 0, verifyPixels = 0;
	unsigned __int64 p1 = 0, p2 = 0, split = 0, scene = 0, guardPhase = 0, guardInter = 0, props = 0;
	unsigned __int64 cycleDrawn = 0, cyclePhase = 0, cycleFrames = 0, artPending = 0;
	double loadMs = 0;
	double firstContentMs = -1, firstPresentMs = -1;
	unsigned __int64 postfight = 0, cont = 0, gameover = 0; unsigned graySteps = 0;
	unsigned __int64 majority = 0, majorityFrames = 0;		// v23d: regiones pintadas por mayoria de celdas / cuadros con alguna
};

sf2hd::compositor* pCompositor = NULL;
bool bGpuStore = false;		// v25y FASE 3: almacen de texturas en la tarjeta (gpu_store=1 y sin fallos)
bool bGpuCompose = false, bGpuCheck = false, bFrameOnGpu = false;		// v25y FASE 4: pinta la tarjeta (gpu_compose=1) / comparar los dos pintores (pruebas) / el cuadro vigente esta en la tarjeta y no en los lienzos de aqui
bool bInitialised = false, bEnabled = true, bRanked = false, bVerify = false, bFrameValid = false, bSplit = false;
UINT32 nFrameDriver = ~0U;
std::vector<UINT32> HdFrame, NativeFrame;
// 0038: estado local de INTERFAZ; no usa nCurrentFrame ni entra en BurnAreaScan/GGPO.
INT32 nView = 0, nHdMix = 24, nFadeFrames = 24, nViewWidth = sf2hd::HD_W;
bool bViewValid = false, bWideFrame = false;
bool bGloboReady = false, bGloboFrame = false; Sf2hdGlobo Globo = {};		// v27 globo: recursos en la tarjeta / el cuadro vigente es la interfaz de la seleccion con alfa, sin mapa / su descripcion
DWORD nViewNoticeUntil = 0; bool bViewNotice = false;
std::vector<UINT32> ViewFrame, WorldFrame, HudPlane, NativeWorld, NativeHud;
unsigned char HudRows[sf2hd::HD_H]={};
INT32 nZoomMix=0;
float fViewZoom=0.0f, fViewAnchor=0.75f;
bool bViewFollow=true; float fViewFollowMargin=6.0f,fViewFollowGain=0.9f,fFrameAnchor=0.75f;
float fFollowHeight=0.0f,fFollowHead=224.0f; int nFollowActor=-1;
float fViewFollowMix=0.5f,fViewFeetMargin=6.0f;
bool bViewHeadProtect=false,bViewFeetGuard=true;
float fFollowLowHeight=0.0f,fFollowFeet=0.0f,fFollowRenderY=0.0f; int nFollowCount=0;

// 0038f: memoria LOCAL DE INTERFAZ, nunca BurnAreaScan/GGPO. Solo cuadro DIBUJADO.
float fViewSmooth=3.0f,fViewMaxSpeed=2.0f;bool bViewSubpixel=true;
// 0038g: ley HD Remix traducida; SOLO estado local de presentacion.
int nViewFollowLaw=1;float fViewFollowAlpha=0.0975f,fViewFollowVmin=14.0f;
float fHdrY[2]={40.0f,40.0f};
struct CameraUI { bool valid=false;unsigned serial=0,frame=0;int view=-1;unsigned context=0;float crop=0,pos=0,vel=0,target=0,guard=0,s=24.0f;int reset=0; } camera;
unsigned drawSerial=0,viewContext=0;
// 0038h: pie fisico independiente del arte, con el mismo desfase OBJ medido (2 ticks).
float fRawY[2]={40,40},fPhysicalFoot[2]={204.25f,204.25f},fRawRenderY=0;
struct StableFeetUI { unsigned serial=0,context=0,frame=0; bool valid=false; float y[2][3]={{40,40,40},{40,40,40}}; float cy=0; } feet;
// 0043: salto de reloj que reinicia camara/pies. Offline: criterio 0038h EXACTO.
// En red, nCurrentFrame avanza tambien en cuadros re-simulados por rollback y en
// los saltados por sincronizacion, y una carga GGPO no lo restaura: no mide el
// tiempo MOSTRADO. Alli la continuidad es por cuadro DIBUJADO; vista y contexto
// (RAM del cuadro dibujado) siguen reiniciando. Nada se escribe en RAM/estado.
// v30f: cuadros del juego emulados SIN dibujar desde el dibujo anterior (el PC no llega a 60 y RunIdle se los salta). Se apunta la altura de los dos luchadores en cada uno para que
// la camara avance los mismos pasos que si se hubieran dibujado: ni mas lenta ni a tirones. No cuentan los que recalcula el rollback ni el avance rapido.
const int SALTOS=16; struct SaltoUI { float pie[2],hdr[2]; } Salto[SALTOS]; int nSaltados=0,nPaso=0;      // nPaso: los que precedieron al cuadro que se dibuja ahora
bool FrameGap(unsigned last) {
	if (kNetGame) return false;
	return unsigned(nCurrentFrame) < last || unsigned(nCurrentFrame) > last + 2 + nPaso;
}

// 0038e: objetivo puro del cuadro actual, tambien para el viewport real.
 // auto; 42 filas arriba / 14 abajo, medido
// 0038c: parser estricto; rechaza NaN/inf, basura y valores fuera de rango.
float ViewNumber(const std::string& text,float fallback,float lo,float hi) {
	char* end=NULL; _locale_t numeric=_create_locale(LC_NUMERIC,"C");
	double v=_strtod_l(text.c_str(),&end,numeric); _free_locale(numeric);
	return !text.empty() && end && !*end && _finite(v) && v>=lo && v<=hi ? float(v) : fallback;
}

std::vector<UINT8> Scratch;
sf2hd::obj_entry ObjList[0x100], ObjNewer[2][0x100];
UINT16 ObjNewerRaw[0x100 * 4];
UINT16 PaletteRaw[0xc00];
UINT32 nPaletteValid = 0, nKey = 0, nMaskR = 0, nMaskG = 0, nMaskB = 0;
INT32 nPlaneDrawMask = 0;
Stats stats;
std::string szDumpDir, szStatsFile;
INT32 nDumpEvery = 0, nDumpFrom = 0, nDumpTo = 0x7fffffff;
// Guard phase: frames by which the displayed sprite list lags behind the work RAM read by the hook.
// MEASURED for this emulator (evidence/fbneo-port-v1/H5-guard-lag-*); it is not a tunable.
const INT32 SF2HD_FBNEO_GUARD_LAG = 3;
INT32 nGuardLag = SF2HD_FBNEO_GUARD_LAG;
FILE* pGuardLog = NULL;			// diagnostic only (SF2HD_GUARD_LOG)
FILE* pCycleLog = NULL;			// diagnostic only (SF2HD_CYCLE_LOG)
std::string szResidency;		// last "art in memory" line written by the core (per-pack megabytes)
CRITICAL_SECTION LogLock; bool bLogLock = false;

double ProcessElapsedMs();

// May be called from the art loading thread as well as from the emulation thread.
void Log(void*, const char* text)
{
	if (bLogLock) EnterCriticalSection(&LogLock);
	FILE* f = SfRegistroActivo() ? fopen("sf2hd/sf2hd.log", "a") : NULL;		// solo en modo debug (sf2hd_idioma.h)
	// v23c: the "art in memory" line also carries the time since process creation (load latency measurements)
	if (f) { if (strncmp(text, "sf2hd: arte en memoria", 22) == 0) fprintf(f, "%s | t_proceso_ms=%.0f\n", text, ProcessElapsedMs()); else fprintf(f, "%s\n", text); fclose(f); }
	if (strncmp(text, "sf2hd: arte en memoria", 22) == 0) szResidency = text;
	if (bLogLock) LeaveCriticalSection(&LogLock);
}

// v25e: avance REAL de la carga inicial para la pantalla de carga (solo presentacion; lo escriben el hilo de carga y el de
// video, lo lee el hilo del emulador). Fases: luz (paquetes, tabla de emisivos e indices de mapas), catalogo (bytes leidos del
// catalogo y paquetes registrados) y GPU (sombreadores y texturas de luz). Pesos = tiempos medidos de la v25d (604 / 456 / 271 ms).
std::atomic<int> nLoadLightDone(0), nLoadLightTotal(0), nLoadPackDone(0), nLoadPackTotal(0), nLoadGpuDone(0), nLoadGpuTotal(0);
std::atomic<long long> nLoadCatBytes(0), nLoadCatSize(0);
std::atomic<const char*> szLoadTrack(nullptr);      // ruta cuyos bytes cuenta ReadFile (el catalogo)

bool ReadFile(void*, const char* path, std::string& bytes)
{
	FILE* f = fopen(path, "rb");
	if (f == NULL) return false;
	const char* track = szLoadTrack.load(); bool count = track && strcmp(track, path) == 0;
	char buffer[65536]; size_t n;
	if (!count && fseek(f, 0, SEEK_END) == 0) {      // v25y carga-rapida: el archivo entero en UNA peticion al disco (con otro programa leyendo, 64 KB en 64 KB tardaba 60 veces mas)
		long size = ftell(f); if (fseek(f, 0, SEEK_SET) == 0 && size > 0) { size_t old = bytes.size(); bytes.resize(old + (size_t)size); n = fread(&bytes[old], 1, (size_t)size, f); bytes.resize(old + n); }
	}
	while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) { bytes.append(buffer, n); if (count) nLoadCatBytes += (long long)n; }
	fclose(f);
	return true;
}

bool LoadRgba(void*, const char* path, std::vector<std::uint32_t>& argb, int& width, int& height)
{
	int comp = 0;
	std::string raw; if (!ReadFile(NULL, path, raw) || raw.empty()) return false;      // v25y carga-rapida: una sola lectura por PNG
	unsigned char* image = stbi_load_from_memory((const stbi_uc*)raw.data(), (int)raw.size(), &width, &height, &comp, 4); std::string().swap(raw);
	if (image == NULL) return false;
	bool ok = width > 0 && height > 0 && width <= 8192 && height <= 4096;
	if (ok) {
		argb.resize((size_t)width * height);
		for (size_t i = 0; i < argb.size(); i++) {
			const unsigned char* p = image + i * 4;
			argb[i] = ((UINT32)p[3] << 24) | ((UINT32)p[0] << 16) | ((UINT32)p[1] << 8) | p[2];
		}
	}
	stbi_image_free(image);
	return ok;
}

// v23c: whole file in one sequential read (the .sf2hdpak archives; sized once, no regrowth). May run on the art threads.
bool ReadBlob(void*, const char* path, std::vector<unsigned char>& bytes)
{
	FILE* f = fopen(path, "rb");
	if (f == NULL) return false;
	bool ok = fseek(f, 0, SEEK_END) == 0;
	long size = ok ? ftell(f) : -1;
	ok = ok && size > 0 && size <= 1024L * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0;
	if (ok) { bytes.resize((size_t)size); ok = fread(&bytes[0], 1, bytes.size(), f) == bytes.size(); }
	fclose(f);
	if (!ok) std::vector<unsigned char>().swap(bytes);
	return ok;
}

// v25v: a slice of a file (one base drawing of a .sf2hdpak). May run on the art threads.
bool ReadRange(void*, const char* path, std::uint64_t offset, size_t size, std::vector<unsigned char>& bytes)
{
	FILE* f = fopen(path, "rb");
	if (f == NULL) return false;
	bool ok = size > 0 && size <= 256u * 1024 * 1024 && _fseeki64(f, (long long)offset, SEEK_SET) == 0;
	if (ok) { bytes.resize(size); ok = fread(&bytes[0], 1, size, f) == size; }
	fclose(f);
	return ok;
}

// Image size from the file header only (no decoding). Used to register art that is loaded later, per fight.
bool ImageSize(void*, const char* path, int& width, int& height)
{
	int comp = 0;
	return stbi_info(path, &width, &height, &comp) != 0 && width > 0 && height > 0 && width <= 8192 && height <= 4096;
}

// The art loading thread must never compete with emulation for a core.
void WorkerBegin(void*) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

static FILE* pMemReport = NULL; static int nMemEvery = 10;      // v25g: ver MemReport

std::string Setting(const char* env, const char* key, const char* fallback)
{
	const char* value = getenv(env);
	if (value && *value) return value;
	// sf2hd/sf2hd.ini: lines "key=value"
	std::string text;
	if (ReadFile(NULL, "sf2hd/sf2hd.ini", text)) {
		size_t pos = 0;
		while (pos < text.size()) {
			size_t end = text.find('\n', pos); if (end == std::string::npos) end = text.size();
			std::string line = text.substr(pos, end - pos); pos = end + 1;
			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' ')) line.erase(line.size() - 1);
			size_t eq = line.find('=');
			if (eq != std::string::npos && line.substr(0, eq) == key) return line.substr(eq + 1);
		}
	}
	return fallback;
}

// ---- v24 LUZ (prueba): paquete de luz y mapas de normales. Todo se lee al arrancar; durante la partida no hay E/S. ----
std::shared_ptr<sf2hd::light_config> LightConfig;
std::map<std::string, std::shared_ptr<sf2hd::normal_map>> FighterMaps;  // mapas de light_maps CARGADOS (v24p: solo los de la pelea)
// v24p: carga por pelea. Al arrancar solo se apuntan las rutas; se decodifica lo de la pelea vigente (escenario y 2 luchadores)
// en un hilo aparte y se instala entre cuadros. Politica de cache: lo que falta se dibuja con la luz apagada (sustituciones) o con
// la normal plana (mapas); nada emulado depende de ello.
struct LightRef { std::string key, file, depth; int kind = 0; bool fx = false; };      // kind 0 = sustitucion, 1 = normal del paquete (alfa = profundidad), 2 = normal de luchador
struct FighterRef { std::string key, normal, depth; unsigned chars = 0; int idx = -1; };      // v24p2: idx = indice de mapas de origen
std::vector<std::string> MapIndexPaths;      // v24p2: index.json de cada indice (cache de sus mapas en disco)
std::vector<std::vector<LightRef>> LightPackRefs;      // por configuracion (indice de LightConfigs)
std::vector<FighterRef> FighterRefs;
std::string szLightDir;
std::vector<float> LightRowSpeed;
std::vector<float> LightAmbCams, LightAmbXs, LightAmb;      // tabla de ambiente de los luchadores [cam][x][rgb]
float fLightRef = 11846.75f;
bool bLightRefl = true;      // v26e: light_reflections=0 con light_on=1 es el nivel MEDIA (sin los reflejos del piso)
bool bHdActors = true, bHdStage = true, bLightUser = true;      // v24c: menu de opciones (preferencias locales; sf2hd.ini)
bool bMenuOpen = false; int nMenuSel = 0;
float fFlare[3] = { 1.0f, 8.0f, 900.0f };      // v24d: destellos de lente (intensidad, elementos, caida fuera de cuadro)
float fPlaneShift = 0.0f;      // v24b: volumen del avion por profundidad (0 = pieza rigida, como el original)
float fTopBoost = 1.0f, fTopFill = 0.0f, fTopPost = 0.0f;        // v24u: multiplicador de la luz superior A en el pipeline de luchadores (ini light_top_boost)
FILE* pLightLog = NULL;        // v24b: diagnostico por cuadro (SF2HD_LIGHT_LOG)
bool bLightDebug = false;
std::vector<UINT32> LitAux;
std::vector<UINT32> LitBehind;      // v24q: escenario debajo de luchadores/efectos/sombras/textos (reflejo planar)
static bool bLightAnyRefl = false;
sf2hd::light_packet LitPacket;
Sf2hdGpuLight GpuLight; bool bGpuLightValid = false;
int nLightMapsLoaded = 0, nLightMapsRejected = 0;

std::string DirOf(const std::string& path) { size_t s = path.find_last_of("/\\"); return s == std::string::npos ? std::string() : path.substr(0, s + 1); }
std::string JsonText(const sf2hd::json::value* v) { return v && v->type == sf2hd::json::value::string_k ? v->text : std::string(); }
std::uint8_t Ram8(void*, std::uint32_t address);      // v24y: (definida mas abajo) contador de cuadros de la ROM para los rayos
double JsonNum(const sf2hd::json::value* v, double fallback) { return v && v->type == sf2hd::json::value::number_k ? v->number : fallback; }

// SHA-256 de un archivo (CNG de Windows). Vacio si no se pudo leer.
std::string FileSha256(const std::string& path)
{
	std::string bytes; if (!ReadFile(NULL, path.c_str(), bytes)) return std::string();
	BCRYPT_ALG_HANDLE alg = NULL; BCRYPT_HASH_HANDLE hash = NULL; unsigned char digest[32]; std::string out;
	if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0) {
		if (BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) == 0) {
			if (BCryptHashData(hash, (PUCHAR)bytes.data(), (ULONG)bytes.size(), 0) == 0 && BCryptFinishHash(hash, digest, 32, 0) == 0) {
				static const char* hex = "0123456789abcdef"; for (int i = 0; i < 32; ++i) { out += hex[digest[i] >> 4]; out += hex[digest[i] & 15]; }
			}
			BCryptDestroyHash(hash);
		}
		BCryptCloseAlgorithmProvider(alg, 0);
	}
	return out;
}


// ---- v24p2: ARRANQUE Y CARGA POR PELEA RAPIDOS (disco duro en frio). Caches en sf2hd/cache (se rehacen solas si cambia el origen):
//  - sha256.txt: sha256 de los PNG de los luchadores por tamano + fecha (antes se leian y resumian 524 MB al arrancar);
//  - luz-mapas-<indice>.bin / luz-paquete-<carpeta>.bin: mapas de normales y sustituciones ya decodificados (zlib, un solo archivo
//    contiguo por indice o paquete en lugar de cientos de PNG); valen mientras no cambien el index.json / luz.json de origen.
//  - la decodificacion de lo que no esta en cache se reparte en varios hilos de prioridad baja.
struct FileStamp { unsigned long long size = 0, mtime = 0; bool ok = false; };
static std::mutex StampLock; static std::map<std::string, std::map<std::string, FileStamp>> StampDirs;
static std::string LowerSlash(std::string p) { for (auto& c : p) { if (c == '\\') c = '/'; else c = char(tolower((unsigned char)c)); } return p; }
FileStamp StatFile(const std::string& path)      // tamano y fecha por enumeracion de su carpeta (una vez por carpeta)
{
	std::string p = LowerSlash(path); size_t cut = p.rfind('/'); std::string dir = cut == std::string::npos ? "." : p.substr(0, cut), name = cut == std::string::npos ? p : p.substr(cut + 1);
	std::lock_guard<std::mutex> g(StampLock);
	auto it = StampDirs.find(dir);
	if (it == StampDirs.end()) { auto& m = StampDirs[dir]; WIN32_FIND_DATAA fd;
		HANDLE h = FindFirstFileExA((dir + "/*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
		if (h != INVALID_HANDLE_VALUE) { do { if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue; FileStamp st;
			st.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow; st.mtime = ((unsigned long long)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime; st.ok = true;
			m[LowerSlash(fd.cFileName)] = st; } while (FindNextFileA(h, &fd)); FindClose(h); }
		it = StampDirs.find(dir); }
	auto f = it->second.find(name); return f == it->second.end() ? FileStamp() : f->second;
}
template <class F> void ParallelFor(int n, F fn)      // trabajo repartido en hilos de prioridad baja (el que llama espera)
{
	int k = int(std::thread::hardware_concurrency()) / 2; k = k < 1 ? 1 : (k > 8 ? 8 : k);
	if (n < 2 || k < 2) { for (int i = 0; i < n; ++i) fn(i); return; }
	std::atomic<int> next(0); std::vector<std::thread> th;
	for (int t = 0; t < k && t < n; ++t) th.emplace_back([&]() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;;) { int i = next++; if (i >= n) break; fn(i); } });
	for (auto& t : th) t.join();
}
static void EnsureCacheDir() { CreateDirectoryA("sf2hd/cache", NULL); }
std::string FileSha256(const std::string& path);
// sha256 de PNG con cache por tamano + fecha; los que faltan se calculan en paralelo
static std::map<std::string, std::pair<FileStamp, std::string>> ShaCache; static bool bShaCacheLoaded = false, bShaCacheDirty = false;
static void ShaCacheLoad()
{
	if (bShaCacheLoaded) return; bShaCacheLoaded = true; std::string t; if (!ReadFile(NULL, "sf2hd/cache/sha256.txt", t)) return;
	size_t pos = 0; while (pos < t.size()) { size_t e = t.find('\n', pos); if (e == std::string::npos) e = t.size(); std::string line = t.substr(pos, e - pos); pos = e + 1;
		unsigned long long sz = 0, mt = 0; char sha[80] = {}; int used = 0;
		if (sscanf(line.c_str(), "%llu %llu %70s %n", &sz, &mt, sha, &used) >= 3 && used > 0 && used <= (int)line.size()) { std::string path = line.substr(used); while (!path.empty() && (path.back() == '\r' || path.back() == ' ')) path.pop_back();
			FileStamp st; st.size = sz; st.mtime = mt; st.ok = true; ShaCache[LowerSlash(path)] = std::make_pair(st, std::string(sha)); } }
}
static void ShaCacheSave()
{
	if (!bShaCacheDirty) return; EnsureCacheDir(); FILE* f = fopen("sf2hd/cache/sha256.txt.tmp", "wb"); if (!f) return;
	for (auto const& kv : ShaCache) fprintf(f, "%llu %llu %s %s\n", kv.second.first.size, kv.second.first.mtime, kv.second.second.c_str(), kv.first.c_str());
	fclose(f); MoveFileExA("sf2hd/cache/sha256.txt.tmp", "sf2hd/cache/sha256.txt", MOVEFILE_REPLACE_EXISTING); bShaCacheDirty = false;
}
// v25y carga-rapida: carpeta copiada o descomprimida con otras fechas (p. ej. un zip en el PC de otra persona). Si casi todo (9 de cada 10) conserva su tamano
// pero cambio de fecha, se resumen solo 32 archivos repartidos: si los 32 son los de siempre se da por buena la lista y se anotan las fechas nuevas, sin leer
// los 524 MB. Si alguno no coincide, o si solo cambiaron unos pocos (arte nuevo), se resumen de verdad, como antes.
static void ShaCacheMoved()
{
	static bool done = false; if (done) return; done = true;
	std::vector<std::pair<const std::string, std::pair<FileStamp, std::string>>*> moved; std::vector<FileStamp> now; size_t seen = 0;
	for (auto& kv : ShaCache) { FileStamp st = StatFile(kv.first); if (!st.ok) continue; ++seen; if (st.size == kv.second.first.size && st.mtime != kv.second.first.mtime) { moved.push_back(&kv); now.push_back(st); } }
	if (moved.size() < 64 || moved.size() * 10 < seen * 9) return;
	const int n = 32; std::atomic<int> bad(0);
	ParallelFor(n, [&](int i) { auto const* e = moved[(moved.size() - 1) * size_t(i) / size_t(n - 1)]; if (FileSha256(e->first) != e->second.second) ++bad; });
	if (!bad) { for (size_t i = 0; i < moved.size(); ++i) moved[i]->second.first = now[i]; bShaCacheDirty = true; }
	char line[200]; _snprintf(line, sizeof(line), "sf2hd luz: %d dibujos con otra fecha y el mismo tamano (carpeta copiada): muestra de %d, %d distintos -> %s", (int)moved.size(), n, bad.load(), bad ? "se comprueban todos" : "se dan por buenos");
	line[sizeof(line) - 1] = 0; Log(NULL, line);
}
static std::vector<std::string> ShaMany(const std::vector<std::string>& paths)
{
	ShaCacheLoad(); ShaCacheMoved(); std::vector<std::string> out(paths.size()); std::vector<int> miss; std::vector<FileStamp> st(paths.size());
	for (size_t i = 0; i < paths.size(); ++i) { st[i] = StatFile(paths[i]); if (!st[i].ok) continue; auto it = ShaCache.find(LowerSlash(paths[i]));
		if (it != ShaCache.end() && it->second.first.size == st[i].size && it->second.first.mtime == st[i].mtime) out[i] = it->second.second; else miss.push_back(int(i)); }
	ParallelFor(int(miss.size()), [&](int k) { out[size_t(miss[k])] = FileSha256(paths[size_t(miss[k])]); });
	for (int i : miss) if (!out[size_t(i)].empty()) { ShaCache[LowerSlash(paths[size_t(i)])] = std::make_pair(st[size_t(i)], out[size_t(i)]); bShaCacheDirty = true; }
	return out;
}
// Archivo de mapas/sustituciones ya decodificados: "SF2HDLC2", sello del origen, n; por entrada: clave, tipo, w, h, bytes comprimidos, datos zlib de
// w*h uint32. Lectura: un solo fread contiguo + descompresion en paralelo.
// v25y carga-rapida: el sello es el CONTENIDO del luz.json / index.json de origen (tamano + FNV-1a de 64 bits), no su fecha: vale en una copia y en un zip.
// Las caches "SF2HDLC1" (sello por fecha) se rehacen solas.
struct CacheBlob { std::string key; int kind = 0, w = 0, h = 0; std::vector<std::uint32_t> px; std::string z; };      // z = px comprimidos (solo lo recien decodificado)
static std::mutex SourceLock, CacheWriteLock; static std::map<std::string, FileStamp> SourceStamps;
static FileStamp SourceSeen(const std::string& path, const std::string& text)      // el json ya se lee al arrancar: sellarlo no cuesta otra lectura
{
	unsigned long long h = 14695981039346656037ULL; for (unsigned char c : text) { h ^= c; h *= 1099511628211ULL; }
	FileStamp st; st.size = text.size(); st.mtime = h; st.ok = true; std::lock_guard<std::mutex> g(SourceLock); SourceStamps[LowerSlash(path)] = st; return st;
}
static FileStamp SourceStamp(const std::string& path)
{
	{ std::lock_guard<std::mutex> g(SourceLock); auto it = SourceStamps.find(LowerSlash(path)); if (it != SourceStamps.end()) return it->second; }
	std::string t; return ReadFile(NULL, path.c_str(), t) ? SourceSeen(path, t) : FileStamp();
}
static std::string CacheName(const std::string& prefix, const std::string& dir)
{
	std::string d = LowerSlash(dir); while (!d.empty() && d.back() == '/') d.pop_back(); size_t c = d.rfind('/'); if (c != std::string::npos) d = d.substr(c + 1);
	for (auto& ch : d) if (!isalnum((unsigned char)ch) && ch != '-' && ch != '_') ch = '_';
	return "sf2hd/cache/" + prefix + d + ".bin";
}
static bool CacheHead(const char* b, size_t n, const FileStamp& src)
{
	unsigned long long sz, mt; if (!src.ok || n < 28 || memcmp(b, "SF2HDLC2", 8) != 0) return false; memcpy(&sz, b + 8, 8); memcpy(&mt, b + 16, 8); return sz == src.size && mt == src.mtime;
}
static bool CacheValid(const std::string& file, const FileStamp& src)      // solo la cabecera (28 bytes): una caducada no se lee entera
{
	FILE* f = fopen(file.c_str(), "rb"); if (!f) return false; char h[28]; size_t n = fread(h, 1, sizeof(h), f); fclose(f); return CacheHead(h, n, src);
}
struct CacheEntry { size_t key, klen, data, clen; int kind, w, h; };
static bool CacheOpen(const std::string& file, const FileStamp& src, std::string& b, std::vector<CacheEntry>& at)
{
	if (!CacheValid(file, src) || !ReadFile(NULL, file.c_str(), b) || !CacheHead(b.data(), b.size(), src)) return false;
	unsigned n; memcpy(&n, &b[24], 4); size_t p = 28;
	for (unsigned i = 0; i < n; ++i) { if (p + 2 > b.size()) return false; unsigned short kl; memcpy(&kl, &b[p], 2); p += 2; CacheEntry a; a.key = p; a.klen = kl; p += kl;
		if (p + 16 > b.size()) return false; memcpy(&a.kind, &b[p], 4); memcpy(&a.w, &b[p + 4], 4); memcpy(&a.h, &b[p + 8], 4); unsigned cl; memcpy(&cl, &b[p + 12], 4); p += 16;
		a.data = p; a.clen = cl; if (cl > b.size() - p) return false; p += cl; if (a.w <= 0 || a.h <= 0 || a.w > 8192 || a.h > 8192) return false; at.push_back(a); }
	return true;
}
// v25g: want = solo se descomprimen esas claves (las demas quedan con w = 0, sin pixeles): menos memoria de paso al cargar una pelea.
static bool CacheRead(const std::string& file, const FileStamp& src, std::vector<CacheBlob>& out, const std::set<std::string>* want = nullptr)
{
	std::string b; std::vector<CacheEntry> at; if (!CacheOpen(file, src, b, at)) return false;
	out.assign(at.size(), CacheBlob()); std::atomic<int> bad(0);
	ParallelFor(int(at.size()), [&](int i) { auto const& a = at[size_t(i)]; CacheBlob& o = out[size_t(i)]; o.key.assign(&b[a.key], a.klen); o.kind = a.kind; o.w = a.w; o.h = a.h;
		if (want && !want->count(o.key)) { o.w = 0; return; }
		o.px.resize(size_t(a.w) * a.h); uLongf len = uLongf(o.px.size() * 4);
		if (uncompress((Bytef*)o.px.data(), &len, (const Bytef*)&b[a.data], uLong(a.clen)) != Z_OK || len != o.px.size() * 4) ++bad; });
	return bad == 0;
}
static void CachePack(CacheBlob& c)      // comprime en el mismo hilo que decodifica: el archivo se escribe DESPUES de entregar los datos
{
	if (c.w <= 0) return; uLongf len = compressBound(uLong(c.px.size() * 4)); c.z.resize(len);
	if (compress2((Bytef*)&c.z[0], &len, (const Bytef*)c.px.data(), uLong(c.px.size() * 4), 1) == Z_OK) { c.z.resize(len); c.z.shrink_to_fit(); } else c.z.clear();
}
// Anade lo recien decodificado a lo que la cache ya tenia (si su sello vale) y la reescribe entera.
static void CacheAdd(const std::string& file, const FileStamp& src, const std::vector<CacheBlob>& fresh)
{
	if (!src.ok) return; std::lock_guard<std::mutex> g(CacheWriteLock);
	std::string old; std::vector<CacheEntry> at; if (!CacheOpen(file, src, old, at)) at.clear();
	struct Out { int kind, w, h; const char* z; size_t n; }; std::map<std::string, Out> all;
	for (auto const& a : at) all[std::string(&old[a.key], a.klen)] = Out{ a.kind, a.w, a.h, &old[a.data], a.clen };
	for (auto const& c : fresh) if (c.w > 0 && !c.z.empty()) all[c.key] = Out{ c.kind, c.w, c.h, c.z.data(), c.z.size() };
	EnsureCacheDir(); std::string tmp = file + ".tmp"; FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return;
	unsigned n = unsigned(all.size()); fwrite("SF2HDLC2", 1, 8, f); fwrite(&src.size, 8, 1, f); fwrite(&src.mtime, 8, 1, f); fwrite(&n, 4, 1, f);
	for (auto const& kv : all) { unsigned short kl = (unsigned short)kv.first.size(); unsigned cl = unsigned(kv.second.n);
		fwrite(&kl, 2, 1, f); fwrite(kv.first.data(), 1, kl, f); fwrite(&kv.second.kind, 4, 1, f); fwrite(&kv.second.w, 4, 1, f); fwrite(&kv.second.h, 4, 1, f); fwrite(&cl, 4, 1, f); fwrite(kv.second.z, 1, cl, f); }
	bool ok = ferror(f) == 0; if (fclose(f) != 0) ok = false; if (ok) MoveFileExA(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING); else DeleteFileA(tmp.c_str());
}

// Mapa de normales (RGB) + profundidad opcional (gris) -> normal_map (A = profundidad), a la resolucion de la normal.
std::shared_ptr<sf2hd::normal_map> LoadNormalMap(const std::string& normal, const std::string& depth, bool alphaIsDepth = false)
{
	std::vector<std::uint32_t> n, d; int nw = 0, nh = 0, dw = 0, dh = 0;
	if (!LoadRgba(NULL, normal.c_str(), n, nw, nh)) return nullptr;
	bool hasDepth = !depth.empty() && LoadRgba(NULL, depth.c_str(), d, dw, dh);
	// v24c: los mapas grandes se guardan a media resolucion (la luz usa normales difuminadas; ahorra memoria del proceso de 32 bits)
	int sc = (nw * nh > 40000) ? 2 : 1, ow = (nw + sc - 1) / sc, oh = (nh + sc - 1) / sc;
	auto nm = std::make_shared<sf2hd::normal_map>(); nm->w = ow; nm->h = oh; nm->px.resize(size_t(ow) * oh);
	for (int oy = 0; oy < oh; ++oy) for (int ox = 0; ox < ow; ++ox) {
		unsigned acc[4] = { 0, 0, 0, 0 }, cnt = 0;
		for (int yy = 0; yy < sc; ++yy) for (int xx = 0; xx < sc; ++xx) {
			int x = ox * sc + xx, y = oy * sc + yy; if (x >= nw || y >= nh) continue;
			std::uint32_t p = n[size_t(y) * nw + x]; unsigned depthv = 179;
			if (hasDepth) depthv = (d[size_t(y * dh / nh) * dw + x * dw / nw] >> 16) & 255;      // gris: canal R
			else if (alphaIsDepth) depthv = p >> 24;                                            // paquete propio: A ya es la profundidad
			acc[0] += (p >> 16) & 255; acc[1] += (p >> 8) & 255; acc[2] += p & 255; acc[3] += depthv; ++cnt;
		}
		if (!cnt) cnt = 1;
		nm->px[size_t(oy) * ow + ox] = ((acc[3] / cnt) << 24) | ((acc[0] / cnt) << 16) | ((acc[1] / cnt) << 8) | (acc[2] / cnt);
	}
	return nm;
}

// v24p: personajes de un indice de mapas por su carpeta (mapas-luz-<nombre>-v1); 0xffff si no se reconoce (se carga siempre)
unsigned MapIndexChars(const std::string& path)
{
	static const char* names[] = { "ryu", "honda", "blanka", "guile", "ken", "chunli", "zangief", "dhalsim", "bison", "sagat", "balrog", "vega" };
	std::string p = path; for (auto& c : p) c = char(tolower((unsigned char)c));
	size_t at = p.find("mapas-luz-"); if (at == std::string::npos) return 0xffffu;
	std::string who = p.substr(at + 10); unsigned m = 0;
	if (who.compare(0, 8, "ryu-ken-") == 0) return 1u | (1u << 4);
	for (int i = 0; i < 12; ++i) { std::string n = names[i]; if (who.compare(0, n.size() + 1, n + "-") == 0) m |= 1u << i; }
	return m ? m : 0xffffu;
}

// Indice de mapas de personajes (agente MAPAS): lista o {"entries": [...]} de {pack, png, sha256, normal, depth}.
// La textura se reconoce por su ruta instalada (sf2hd/<pack>/<png>); si trae sha256 se exige que el PNG instalado coincida.
void LoadMapIndex(const std::string& indexPath)
{
	std::string text; sf2hd::json::value doc;
	if (!ReadFile(NULL, indexPath.c_str(), text) || !sf2hd::json::parser::run(text, doc)) { Log(NULL, ("sf2hd luz: indice de mapas ilegible " + indexPath).c_str()); return; }
	SourceSeen(indexPath, text);
	const sf2hd::json::value* list = doc.type == sf2hd::json::value::array_k ? &doc : (doc.get("entries") ? doc.get("entries") : doc.get("items"));
	if (!list || list->type != sf2hd::json::value::array_k) return;
	std::string base = DirOf(indexPath);
	auto resolve = [&](const std::string& p) { return p.empty() ? p : ((p.find(':') != std::string::npos || p[0] == '/' || p[0] == '\\') ? p : base + p); };
	int idx = int(MapIndexPaths.size()); MapIndexPaths.push_back(indexPath); unsigned chars = MapIndexChars(indexPath);
	struct Item { std::string texture, sha, normal, depth; }; std::vector<Item> items; std::vector<std::string> need; std::vector<int> needAt;
	for (auto const& e : list->items) {
		std::string pack = JsonText(e.get("pack")), png = JsonText(e.get("png")), sha = JsonText(e.get("sha256"));
		std::string normal = resolve(JsonText(e.get("normal"))), depth = resolve(JsonText(e.get("depth")));
		if (pack.empty() || png.empty() || normal.empty()) continue;
		std::string texture = png.compare(0, pack.size() + 1, pack + "/") == 0 ? "sf2hd/" + png : "sf2hd/" + pack + "/" + png;      // "png" puede traer ya la carpeta del paquete
		for (auto& ch : sha) if (ch >= 'A' && ch <= 'F') ch = char(ch - 'A' + 'a');
		if (!sha.empty()) { need.push_back(texture); needAt.push_back(int(items.size())); }
		items.push_back(Item{ texture, sha, normal, depth });
	}
	std::vector<std::string> got = ShaMany(need);      // v24p2: cache por tamano + fecha, el resto en paralelo
	std::vector<char> okv(items.size(), 1); for (size_t k = 0; k < need.size(); ++k) if (got[k] != items[size_t(needAt[k])].sha) okv[size_t(needAt[k])] = 0;
	for (size_t i = 0; i < items.size(); ++i) {
		if (!okv[i]) { ++nLightMapsRejected; continue; }      // el PNG instalado no es el dibujo del mapa: normal plana
		// v24p: solo la ruta; se carga con la pelea de ese personaje (bits del indice: mapas-luz-<personaje>-v1)
		FighterRef fr; fr.key = sf2hd::light_key(items[i].texture); fr.normal = items[i].normal; fr.depth = items[i].depth; fr.chars = chars; fr.idx = idx;
		FighterRefs.push_back(fr); ++nLightMapsLoaded;
	}
}

// v24f: varios paquetes de luz (light_pack=a/luz.json;b/luz.json). Cada uno con su escena, su sombreador y sus texturas.
std::vector<std::shared_ptr<sf2hd::light_config>> LightConfigs;
std::vector<std::string> LightDirs, LightKinds;
std::vector<float> BisonRowSpeed; std::vector<float> BisonLamps;      // Bison: velocidad por fila y faroles (u, v, i)
// v24g: luz superior de los luchadores por paquete: [0] = color*intensidad (A), R (B); [1] = direccion U, w0; [2] = w1. Neutra si falta.
std::vector<std::array<std::array<float, 4>, 3>> LightTops;
// v24i: luz de los luchadores en los escenarios sin paquete propio (pipeline "fighters"): una por configuracion (por escenario).
struct StageLightDef { float u = 0, v = 0, z = 0, col[3] = { 1, 1, 1 }, I = 1, radius = 600, rim = 0, dif = 1; int layer = 3; };      // v24r: layer 2 = (u, v) en la textura del Scroll2 (sigue su fila)      // v24k: luz fija del escenario (px HD de su capa S3)
struct LightMainDef { float dir[3] = { 0.0f, 0.7f, 0.7f }, I = 0.3f, col[3] = { 1, 1, 1 }, amb[3] = { 0.55f, 0.55f, 0.55f }, rim = 0.0f, rimcol[3] = { 1, 1, 1 };
	std::vector<StageLightDef> pts; float floorY = 0, reflK = 0, reflectivity = 0.55f;
	// v24q: reflejo planar (luz.json "reflejo_planar"; px HD = px de la referencia 1920 x escala)
	bool rp = false; std::string rpMap; float rpK = 0.7f, rpStep = 32, rpFade = 336, rpBright = 0.9f, rpMax = 0.92f, rpPuddle = 0.6f, rpLift = 0.35f;
	float lrK = 1.0f, lrStep = 32, lrFade = 192, lrMax = 0.95f, rpPool = 0.35f, lampPool = 0.0f;
	bool sun = false; std::string sunMap, sunLut; float sunU = 0, sunV = 0, sunR = 32.88f;
	// v24y: rayos horneados (rayos-blanka-v2): mapa en el espacio de los haces; sol (x, y), v de la copa, u0, escala, s3x0, s3y_ref, fila_ref, y_piso, L, nivel
	bool rays = false; std::string raysMap; float rySol[2] = { -1810, -7000 }, ryCopa = -90, ryU0 = -256, ryEsc = 2, ryS3x0 = 30, ryS3yRef = -64, ryFilaRef = 87.5f, ryYPiso = 800, ryL[3] = { -0.55f, 0.70f, 0.45f }, ryNivel = 1; };      // v24s: sol del Buda (u, v en px HD de la textura de S1)      // v24r: charco calido de las luces fijas en el piso
std::vector<LightMainDef> LightMains;
bool LoadGenericPack(const sf2hd::json::value& doc, const std::string& dir, const std::string& path);

bool LoadOnePack(const std::string& path, int index)
{
	std::string text; sf2hd::json::value doc;
	if (!ReadFile(NULL, path.c_str(), text) || !sf2hd::json::parser::run(text, doc)) { Log(NULL, ("sf2hd luz: paquete de luz ilegible " + path).c_str()); return false; }
	SourceSeen(path, text);
	auto cfg = std::make_shared<sf2hd::light_config>();
	std::string dir = DirOf(path), kind = JsonText(doc.get("pipeline")); if (kind.empty()) kind = "guile";
	if (kind == "fighters") return LoadGenericPack(doc, dir, path);      // v24i
	cfg->pack = index;
	cfg->scene = JsonText(doc.get("scene"));
	if (auto v = doc.get("hide_regions")) for (auto const& i : v->items) cfg->hide_regions.push_back(i.text);
	if (auto v = doc.get("hide_props")) for (auto const& i : v->items) cfg->hide_props.push_back(i.text);
	if (auto v = doc.get("gpu_layers")) { cfg->gpu_layers = 0; for (auto const& i : v->items) cfg->gpu_layers |= 1u << int(i.number); }
	if (auto v = doc.get("region_mats")) for (auto const& m : v->members) cfg->region_mats[m.first] = int(m.second.number);
	if (auto v = doc.get("dip")) for (auto const& m : v->members) cfg->dip[sf2hd::light_key(m.first)] = float(m.second.number);
	if (auto r = doc.get("regions")) if (auto fe = r->get("fence")) if (fe->items.size() == 2) { cfg->fence_x = int(fe->items[0].number); cfg->fence_y = int(fe->items[1].number); }
	float pcScale = 1.0f;
	if (auto h = doc.get("hado")) { cfg->hado_i = float(JsonNum(h->get("i"), 7.0)); if (kind == "guile") fLightRef = float(JsonNum(h->get("ref_emission"), fLightRef)); }
	if (auto p = doc.get("pc")) pcScale = float(JsonNum(p->get("I_PC"), 13.0)) / cfg->hado_i;
	std::vector<float> speed; if (auto v = doc.get("row_speed")) for (auto const& i : v->items) speed.push_back(float(i.number));
	if (kind == "guile") {
		fPlaneShift = float(JsonNum(doc.get("plane_depth_shift"), 0.0));
		if (auto fl = doc.get("lens_flare")) { fFlare[0] = float(JsonNum(fl->get("intensity"), 1.0)); fFlare[1] = float(JsonNum(fl->get("elements"), 8.0)); fFlare[2] = float(JsonNum(fl->get("falloff_px"), 900.0)); }
		LightRowSpeed = speed;
		if (auto a = doc.get("ambient")) {
			if (auto v = a->get("cams")) for (auto const& i : v->items) LightAmbCams.push_back(float(i.number));
			if (auto v = a->get("xs_out")) for (auto const& i : v->items) LightAmbXs.push_back(float(i.number));
			if (auto t = a->get("table")) for (auto const& row : t->items) for (auto const& cell : row.items) for (auto const& ch : cell.items) LightAmb.push_back(float(ch.number));
			if (LightAmb.size() != LightAmbCams.size() * LightAmbXs.size() * 3) LightAmb.clear();
		}
	} else {
		BisonRowSpeed = speed;
		if (auto v = doc.get("lamps")) for (auto const& l : v->items) if (l.items.size() == 3) for (int k = 0; k < 3; ++k) BisonLamps.push_back(float(l.items[k].number));
	}
	std::vector<LightRef> refs;      // v24p: normales y sustituciones se cargan con la pelea de su escenario
	if (auto v = doc.get("normals")) for (auto const& e : v->items) { LightRef r; r.kind = 1; r.key = sf2hd::light_key(JsonText(e.get("texture"))); r.file = dir + JsonText(e.get("map")); refs.push_back(r); }
	int nOver = 0;
	if (auto v = doc.get("overrides")) for (auto const& e : v->items) { LightRef r; r.kind = 0; r.key = sf2hd::light_key(JsonText(e.get("texture"))); r.file = dir + JsonText(e.get("file")); refs.push_back(r); ++nOver; }
	if (auto v = doc.get("fx")) for (auto const& e : v->items) {
		sf2hd::fx_template t; std::string k = JsonText(e.get("kind")); t.projectile = k == "proj"; t.kind = k == "pc" ? 1 : 0;
		t.mat = int(JsonNum(e.get("mat"), sf2hd::MAT_FX));
		if (auto l = e.get("lights")) for (auto const& q : l->items) if (q.items.size() == 3) { sf2hd::fx_light_template p; p.x = float(q.items[0].number); p.y = float(q.items[1].number);
			p.rel = float(q.items[2].number) * (t.kind == 1 ? pcScale : 1.0f); t.lights.push_back(p); }
		if (auto g = e.get("glow_color")) if (g->items.size() == 3) for (int kk = 0; kk < 3; ++kk) t.glow[kk] = float(g->items[kk].number);
		cfg->fx[sf2hd::light_key(JsonText(e.get("texture")))] = t;
	}
	cfg->on = !cfg->scene.empty() && speed.size() >= 224 && atoi(Setting("SF2HD_LIGHT", "light", "1").c_str()) != 0;
	std::array<std::array<float, 4>, 3> top = {{ {{ 0.60f, 0.60f, 0.60f, 0.65f }}, {{ 0.0f, 0.979f, 0.205f, 0.25f }}, {{ 0.85f, 0.0f, 0.0f, 0.0f }} }};
	if (auto t = doc.get("luz_superior")) {      // v24g
		float I = float(JsonNum(t->get("intensidad"), 0.60)), col[3] = { 1.0f, 1.0f, 1.0f };
		if (auto c = t->get("color")) if (c->items.size() == 3) for (int k = 0; k < 3; ++k) col[k] = float(c->items[k].number);
		for (int k = 0; k < 3; ++k) top[0][k] = col[k] * I; top[0][3] = float(JsonNum(t->get("anular_R"), 0.65));
		if (auto d = t->get("dir")) if (d->items.size() == 3) { float n = 0; for (int k = 0; k < 3; ++k) n += float(d->items[k].number * d->items[k].number); n = sqrtf(n > 1e-6f ? n : 1.0f);
			for (int k = 0; k < 3; ++k) top[1][k] = float(d->items[k].number) / n; }
		if (auto w = t->get("anular_w")) if (w->items.size() == 2) { top[1][3] = float(w->items[0].number); top[2][0] = float(w->items[1].number); }
	}
	LightConfigs.push_back(cfg); LightDirs.push_back(dir); LightKinds.push_back(kind); LightTops.push_back(top); LightMains.push_back(LightMainDef()); LightPackRefs.push_back(refs);
	char line[512];
	_snprintf(line, sizeof(line), "sf2hd luz: paquete %d (%s) %s escena=%s activo=%d normales=%d sustituciones=%d efectos=%d",
		index, kind.c_str(), path.c_str(), cfg->scene.c_str(), cfg->on ? 1 : 0, (int)refs.size() - nOver, nOver, (int)cfg->fx.size());
	line[sizeof(line) - 1] = 0; Log(NULL, line);
	return true;
}

// v24i: paquete generico de luchadores. Un solo luz.json con "escenarios": {escena: {principal...}}; una configuracion por escena.
// El fondo HD no se toca (gpu_layers 0: la CPU lo compone entero, como la v23J); la GPU solo re-ilumina a los luchadores.
bool LoadGenericPack(const sf2hd::json::value& doc, const std::string& dir, const std::string& path)
{
	auto esc = doc.get("escenarios"); if (!esc) return false;
	float hadoI = 7.0f; if (auto h = doc.get("hado")) hadoI = float(JsonNum(h->get("i"), 7.0));
	std::map<std::string, sf2hd::fx_template> fx;
	if (auto v = doc.get("fx")) for (auto const& e : v->items) {
		sf2hd::fx_template t; std::string k = JsonText(e.get("kind")); t.projectile = k == "proj"; t.kind = 0;
		t.mat = int(JsonNum(e.get("mat"), sf2hd::MAT_FX));
		if (auto l = e.get("lights")) for (auto const& q : l->items) if (q.items.size() == 3) { sf2hd::fx_light_template p; p.x = float(q.items[0].number); p.y = float(q.items[1].number); p.rel = float(q.items[2].number); t.lights.push_back(p); }
		if (auto g = e.get("glow_color")) if (g->items.size() == 3) for (int kk = 0; kk < 3; ++kk) t.glow[kk] = float(g->items[kk].number);
		fx[sf2hd::light_key(JsonText(e.get("texture")))] = t;
	}
	std::array<std::array<float, 4>, 3> top0 = {{ {{ 0.60f, 0.60f, 0.60f, 0.65f }}, {{ 0.0f, 0.979f, 0.205f, 0.25f }}, {{ 0.85f, 0.0f, 0.0f, 0.0f }} }};
	// v24n: "luz_superior" del paquete y, si lo trae, de cada escenario (intensidad 0 y anular_R 0 = sin luz superior)
	auto read_top = [](const sf2hd::json::value* t, std::array<std::array<float, 4>, 3>& top) {
		float I = float(JsonNum(t->get("intensidad"), 0.60)), col[3] = { 1.0f, 1.0f, 1.0f };
		if (auto c = t->get("color")) if (c->items.size() == 3) for (int k = 0; k < 3; ++k) col[k] = float(c->items[k].number);
		for (int k = 0; k < 3; ++k) top[0][k] = col[k] * I; top[0][3] = float(JsonNum(t->get("anular_R"), 0.65)); };
	if (auto t = doc.get("luz_superior")) read_top(t, top0);
	auto vec3 = [](const sf2hd::json::value* v, float* out) { if (v && v->items.size() == 3) for (int k = 0; k < 3; ++k) out[k] = float(v->items[k].number); };
	// v24k: sustituciones, normales y materiales de capas del paquete (la fundicion de Zangief); vacios en el generico
	std::map<std::string, std::shared_ptr<sf2hd::override_tex>> overrides; std::map<std::string, std::shared_ptr<sf2hd::normal_map>> normals; std::map<std::string, int> regionMats;
	std::vector<LightRef> refs;      // v24p: se cargan con la pelea de su escenario
	if (auto v = doc.get("overrides")) for (auto const& e : v->items) { LightRef r; r.kind = 0; r.key = sf2hd::light_key(JsonText(e.get("texture"))); r.file = dir + JsonText(e.get("file")); refs.push_back(r); }
	if (auto v = doc.get("normals")) for (auto const& e : v->items) { LightRef r; r.kind = 1; r.key = sf2hd::light_key(JsonText(e.get("texture"))); r.file = dir + JsonText(e.get("map")); refs.push_back(r); }
	if (auto v = doc.get("region_mats")) for (auto const& m : v->members) regionMats[m.first] = int(m.second.number);
	bool on = atoi(Setting("SF2HD_LIGHT", "light", "1").c_str()) != 0; int n = 0;
	for (auto const& m : esc->members) {
		auto cfg = std::make_shared<sf2hd::light_config>(); cfg->pack = (int)LightConfigs.size(); cfg->scene = m.first; cfg->gpu_layers = 0;
		cfg->hado_i = hadoI; cfg->fx = fx; cfg->on = on;
		LightMainDef d; auto const& e = m.second;
		if (auto o = e.get("s3_origen")) if (o->items.size() == 2) { cfg->fence_x = int(o->items[0].number); cfg->fence_y = int(o->items[1].number); }      // v24k
		if (auto v = e.get("puntos")) for (auto const& q : v->items) { StageLightDef s; s.u = float(JsonNum(q.get("u"), 0)); s.v = float(JsonNum(q.get("v"), 0)); s.z = float(JsonNum(q.get("z"), 0));
			vec3(q.get("color"), s.col); s.I = float(JsonNum(q.get("I"), 1.0)); s.radius = float(JsonNum(q.get("radio"), 600.0)); s.rim = float(JsonNum(q.get("borde"), 0.0)); s.dif = float(JsonNum(q.get("difusa"), 1.0)); s.layer = int(JsonNum(q.get("capa"), 3)); d.pts.push_back(s); }
		if (auto rp = e.get("reflejo_planar")) {      // v24q
			float k = float(JsonNum(rp->get("escala_px"), 0.8)); d.rp = true; d.rpMap = dir + JsonText(rp->get("mapa"));
			cfg->refl.on = true; if (rp->get("region")) cfg->refl.region = JsonText(rp->get("region")); cfg->refl.floor_v = int(JsonNum(rp->get("fila_piso_textura"), 0));
			if (auto es = rp->get("escenario")) { d.rpK = float(JsonNum(es->get("fuerza"), 0.7)); d.rpStep = k * float(JsonNum(es->get("paso_px"), 40)); d.rpFade = k * float(JsonNum(es->get("desvanecer_px"), 420));
				d.rpBright = float(JsonNum(es->get("realce"), 0.9)); d.rpLift = float(JsonNum(es->get("realce_base"), 0.35)); d.rpMax = float(JsonNum(es->get("maximo"), 0.92)); d.rpPuddle = float(JsonNum(es->get("charco_nitido"), 0.6)); }
			if (auto lr = rp->get("luchadores")) { d.lrK = float(JsonNum(lr->get("fuerza"), 1.0)); d.lrStep = k * float(JsonNum(lr->get("paso_px"), 40)); d.lrFade = k * float(JsonNum(lr->get("desvanecer_px"), 240)); d.lrMax = float(JsonNum(lr->get("maximo"), 0.95)); }
			d.rpPool = float(JsonNum(rp->get("charco_poder"), 0.35)); d.lampPool = float(JsonNum(rp->get("charco_farol"), 0.0)); bLightAnyRefl = true; }
		if (auto so = e.get("sol")) { d.sun = true; d.sunMap = dir + JsonText(so->get("mapa")); d.sunLut = dir + JsonText(so->get("patron"));      // v24s
			d.sunU = float(JsonNum(so->get("u_hd"), 0)); d.sunV = float(JsonNum(so->get("v_hd"), 0)); d.sunR = float(JsonNum(so->get("radio_hd"), 32.88)); }
		if (auto ry = e.get("rayos")) { d.rays = true; d.raysMap = dir + JsonText(ry->get("mapa")); cfg->hud_mat = true;      // v24y
			if (auto v = ry->get("sol")) if (v->items.size() >= 2) { d.rySol[0] = float(JsonNum(&v->items[0], -1810)); d.rySol[1] = float(JsonNum(&v->items[1], -7000)); }
			d.ryCopa = float(JsonNum(ry->get("v_copa"), -90)); d.ryU0 = float(JsonNum(ry->get("u0"), -256)); d.ryEsc = float(JsonNum(ry->get("escala"), 2));
			d.ryS3x0 = float(JsonNum(ry->get("s3x0"), 30)); d.ryS3yRef = float(JsonNum(ry->get("s3y_ref"), -64)); d.ryFilaRef = float(JsonNum(ry->get("fila_ref"), 87.5)); d.ryYPiso = float(JsonNum(ry->get("y_piso"), 800));
			if (ry->get("luz")) vec3(ry->get("luz"), d.ryL); d.ryNivel = float(JsonNum(ry->get("nivel"), 1)); }
		if (auto f = e.get("piso")) { d.floorY = float(JsonNum(f->get("y_hd"), 0)); d.reflK = float(JsonNum(f->get("reflejo"), 0)); d.reflectivity = float(JsonNum(f->get("reflectividad"), 0.55)); }
		if (auto sh = e.get("sombra")) { cfg->shadow_alpha = float(JsonNum(sh->get("elipse_opacidad"), 0)); cfg->shadow_ry_hd = float(JsonNum(sh->get("elipse_ry_hd"), 0));
			cfg->contact_alpha = float(JsonNum(sh->get("contacto_opacidad"), 0)); cfg->contact_h_hd = float(JsonNum(sh->get("contacto_alto_hd"), 0)); }
		cfg->overrides = overrides; cfg->normals = normals; cfg->region_mats = regionMats; cfg->fighters_only = regionMats.empty();
		// v24n: "zona_sombra": mascara de sombra del piso (en el marco de la textura de "region"), factores y OBJ del piso
		if (auto zs = e.get("zona_sombra")) { auto &z = cfg->zona; std::vector<std::uint32_t> px; int w = 0, h = 0;
			if (LoadRgba(NULL, (dir + JsonText(zs->get("mascara"))).c_str(), px, w, h) && w > 0 && h > 0) {
				z.mask.resize(px.size()); for (size_t i = 0; i < px.size(); ++i) z.mask[i] = std::uint8_t((px[i] >> 16) & 255); z.w = w; z.h = h; z.on = true;
				if (zs->get("region")) z.region = JsonText(zs->get("region"));
				z.row = int(JsonNum(zs->get("fila"), 200)); z.half = int(JsonNum(zs->get("media_px"), 12));
				z.sol = float(JsonNum(zs->get("sol"), 0.60)); z.borde = float(JsonNum(zs->get("borde"), 0.85)); z.obj = float(JsonNum(zs->get("obj"), 0.55));
				auto v3 = [](const sf2hd::json::value* v, float* o) { if (v && v->items.size() == 3) for (int k = 0; k < 3; ++k) o[k] = float(v->items[k].number); };
				v3(zs->get("ambiente"), z.amb); v3(zs->get("superior"), z.sup); z.sup_k = float(JsonNum(zs->get("superior_k"), 0));
				if (auto cl = zs->get("cielo")) { v3(cl->get("dir"), z.cielo_dir); v3(cl->get("color"), z.cielo_col); z.cielo_i = float(JsonNum(cl->get("intensidad"), 0)); z.cielo_wrap = float(JsonNum(cl->get("wrap"), 0.6));
					float nn = sqrtf(z.cielo_dir[0] * z.cielo_dir[0] + z.cielo_dir[1] * z.cielo_dir[1] + z.cielo_dir[2] * z.cielo_dir[2]); if (nn > 1e-6f) for (int k = 0; k < 3; ++k) z.cielo_dir[k] /= nn; }
				if (auto rb = zs->get("rebote")) { z.reb_dy = float(JsonNum(rb->get("dir_y"), -0.15)); z.reb_dz = float(JsonNum(rb->get("dir_z"), 0.25)); v3(rb->get("color"), z.reb_col);
					z.reb_i = float(JsonNum(rb->get("intensidad"), 0)); z.reb_borde = float(JsonNum(rb->get("borde"), 0)); z.lado_px = int(JsonNum(rb->get("lado_px"), 48)); z.lado_umbral = float(JsonNum(rb->get("lado_umbral"), 0.05)); }
				if (auto fl = zs->get("filo")) { v3(fl->get("color"), z.filo_col); z.filo_ancho = float(JsonNum(fl->get("ancho_hd"), 3.2)); z.filo_i = float(JsonNum(fl->get("intensidad"), 0)); }
				if (auto ob = zs->get("obj_piso")) for (auto const& q : ob->items) { sf2hd::light_config::zona_obj o; o.prefix = JsonText(q.get("prefijo")); o.row = int(JsonNum(q.get("fila"), -1)); o.half = int(JsonNum(q.get("media_px"), 4)); z.objs.push_back(o); } } }
		// v24m: "niveles_fondo": Niveles de Photoshop (por canal, 0-255) para el fondo y el publico con la luz encendida
		if (auto nv = e.get("niveles_fondo")) { double ib = JsonNum(nv->get("in_negro"), 0), g = JsonNum(nv->get("gamma"), 1), iw = JsonNum(nv->get("in_blanco"), 255),
			ob = JsonNum(nv->get("out_negro"), 0), ow = JsonNum(nv->get("out_blanco"), 255);
			if (iw > ib && g > 0) { cfg->niveles = true; for (int v = 0; v < 256; ++v) { double x = (v - ib) / (iw - ib); x = x < 0 ? 0 : (x > 1 ? 1 : x);
				double o = ob + pow(x, 1.0 / g) * (ow - ob); cfg->niveles_lut[v] = std::uint8_t(o < 0 ? 0 : (o > 255 ? 255 : int(floor(o + 0.5)))); } } }
		vec3(e.get("dir"), d.dir); vec3(e.get("color"), d.col); vec3(e.get("ambiente"), d.amb); vec3(e.get("color_borde"), d.rimcol);
		d.I = float(JsonNum(e.get("intensidad"), 0.3)); d.rim = float(JsonNum(e.get("borde"), 0.0));
		float nn = sqrtf(d.dir[0] * d.dir[0] + d.dir[1] * d.dir[1] + d.dir[2] * d.dir[2]); if (nn > 1e-6f) for (int k = 0; k < 3; ++k) d.dir[k] /= nn;
		auto top = top0; if (auto t = e.get("luz_superior")) read_top(t, top);      // v24n
		LightConfigs.push_back(cfg); LightDirs.push_back(dir); LightKinds.push_back("fighters"); LightTops.push_back(top); LightMains.push_back(d); LightPackRefs.push_back(refs); ++n;
	}
	char line[512]; _snprintf(line, sizeof(line), "sf2hd luz: paquete generico de luchadores %s: %d escenarios, efectos=%d", path.c_str(), n, (int)fx.size());
	line[sizeof(line) - 1] = 0; Log(NULL, line);
	return n > 0;
}

// v24t: tabla comun de emisivos (luz.json "fx" + "nativos"), para TODOS los paquetes de luz: colores propios de cada poder, parpadeo
// sin estado, arte de luchador emisivo y dibujos nativos emisivos. "forzar" sustituye la plantilla del paquete; sin "forzar" solo se
// anade si el paquete no la trae (y su "parpadeo" pasa a la del paquete).
static std::string szFxShader;      // v24v: sombreador de las particulas de impacto
static FILE* pFxLog = NULL;         // v24v: diagnostico por cuadro (SF2HD_FX_LOG)
void LoadFxTable(const std::string& path)
{
	std::string text; sf2hd::json::value doc;
	if (!ReadFile(NULL, path.c_str(), text) || !sf2hd::json::parser::run(text, doc)) { Log(NULL, ("sf2hd luz: tabla de emisivos ilegible " + path).c_str()); return; }
	int nfx = 0, nnat = 0;
	if (auto v = doc.get("fx")) for (auto const& e : v->items) {
		sf2hd::fx_template t; std::string k = JsonText(e.get("kind")); t.projectile = k == "proj"; t.kind = 0;
		t.mat = int(JsonNum(e.get("mat"), sf2hd::MAT_FX)); t.flicker = float(JsonNum(e.get("parpadeo"), 0.0)); t.actor = JsonNum(e.get("actor"), 0.0) != 0;
		if (auto l = e.get("lights")) for (auto const& q : l->items) if (q.items.size() == 3) { sf2hd::fx_light_template p; p.x = float(q.items[0].number); p.y = float(q.items[1].number); p.rel = float(q.items[2].number); t.lights.push_back(p); }
		if (auto g = e.get("glow_color")) if (g->items.size() == 3) for (int kk = 0; kk < 3; ++kk) t.glow[kk] = float(g->items[kk].number);
		bool force = JsonNum(e.get("forzar"), 0.0) != 0; std::string key = sf2hd::light_key(JsonText(e.get("texture")));
		std::string only = JsonText(e.get("solo"));      // v24w: "fighters" = solo los paquetes del sombreador generico
		for (size_t ci = 0; ci < LightConfigs.size(); ++ci) { auto& cfg = LightConfigs[ci];
			if (!only.empty() && ci < LightKinds.size() && LightKinds[ci] != only) continue;
			auto it = cfg->fx.find(key);
			if (it == cfg->fx.end() || force) cfg->fx[key] = t; else if (t.flicker > 0) it->second.flicker = t.flicker; }
		++nfx;
	}
	// v25d: "sustituciones" de la tabla: valen en TODOS los escenarios que no traen la suya (p. ej. el torpedo violeta del Psycho Crusher,
	// que antes solo estaba en el paquete de Bison y en los demas escenarios salia amarillo). Se cargan con la pelea, como las del paquete.
	int nsub = 0;
	if (auto v = doc.get("sustituciones")) for (auto const& e : v->items) {
		LightRef r; r.kind = 0; r.fx = true; r.key = sf2hd::light_key(JsonText(e.get("texture"))); r.file = DirOf(path) + JsonText(e.get("file")); if (r.key.empty()) continue;
		for (auto& refs : LightPackRefs) { bool has = false; for (auto const& q : refs) if (q.kind == 0 && q.key == r.key) { has = true; break; } if (!has) refs.push_back(r); }
		++nsub; }
	if (nsub) Log(NULL, ("sf2hd luz: tabla de emisivos: " + std::to_string(nsub) + " sustituciones para todos los escenarios").c_str());
	if (auto v = doc.get("variantes")) for (auto const& e : v->items) {      // v24u: efecto distinto segun el atacante
		sf2hd::light_config::fx_variant fv; fv.attacker = int(JsonNum(e.get("atacante"), -1.0)); fv.key = sf2hd::light_key(JsonText(e.get("clave"))); fv.rojo = JsonNum(e.get("rojo"), 0.0) != 0;
		auto t = std::make_shared<sf2hd::override_tex>(); std::string file = DirOf(path) + JsonText(e.get("file"));
		if ((fv.attacker < 0 && !fv.rojo) || !LoadRgba(NULL, file.c_str(), t->px, t->w, t->h)) { Log(NULL, ("sf2hd luz: variante ilegible " + file).c_str()); continue; }
		fv.tex = t; std::string key = sf2hd::light_key(JsonText(e.get("texture")));
		for (auto& cfg : LightConfigs) { auto& vs = cfg->variants[key]; bool put = false; for (auto& q : vs) if (q.rojo == fv.rojo && q.attacker == fv.attacker) { q = fv; put = true; } if (!put) vs.push_back(fv); } }
	if (auto v = doc.get("nativos")) for (auto const& e : v->items) {
		sf2hd::native_emitter ne; if (auto c = e.get("codes")) for (auto const& q : c->items) ne.codes.push_back(std::uint16_t(strtoul(q.text.c_str(), NULL, 16)));
		std::sort(ne.codes.begin(), ne.codes.end()); ne.row = int(JsonNum(e.get("fila"), -1.0)); ne.rel = float(JsonNum(e.get("rel"), 1.0));
		ne.flicker = float(JsonNum(e.get("parpadeo"), 0.0)); ne.min_count = int(JsonNum(e.get("min"), 1.0)); ne.palette = JsonNum(e.get("color_paleta"), 0.0) != 0;
		if (auto g = e.get("glow_color")) if (g->items.size() == 3) for (int kk = 0; kk < 3; ++kk) ne.glow[kk] = float(g->items[kk].number);
		if (ne.codes.empty() && ne.row < 0) continue;      // sin codigos: todos los OBJ de mundo (< 0x8000) de esa fila de paleta
		for (auto& cfg : LightConfigs) cfg->native_fx.push_back(ne);
		++nnat;
	}
	if (auto v = doc.get("particulas")) {      // v24v: particulas de impacto sin estado (sf2hd_fx.h)
		sf2hd::light_config::particulas_cfg c; c.on = JsonNum(v->get("on"), 1.0) != 0;
		c.hadouken = JsonNum(v->get("hadouken"), 1.0) != 0; c.sonic = JsonNum(v->get("sonic"), 1.0) != 0; c.tiger = JsonNum(v->get("tiger"), 1.0) != 0;
		c.yoga = JsonNum(v->get("yoga"), 1.0) != 0; c.blanka = JsonNum(v->get("blanka"), 1.0) != 0; c.psycho = JsonNum(v->get("psycho"), 1.0) != 0;
		c.luz = float(JsonNum(v->get("luz"), 1.0)); c.ganancia = float(JsonNum(v->get("ganancia"), 1.0)); c.reflejo = float(JsonNum(v->get("reflejo"), 0.8)); c.bajada = float(JsonNum(v->get("bajada"), 1.0)); c.relieve = JsonNum(v->get("relieve"), 0.0) != 0;
		std::string sh = JsonText(v->get("sombreador")); if (sh.empty()) sh = "particulas.hlsl"; szFxShader = DirOf(path) + sh;
		{ FILE* f = fopen(szFxShader.c_str(), "rb"); if (f) fclose(f); else { c.on = false; Log(NULL, ("sf2hd luz: falta el sombreador de particulas " + szFxShader).c_str()); szFxShader.clear(); } }
		// v25h: light_fx_shader=<particulas.hlsl nuevo> (el que sabe dibujar las estelas detras de los luchadores). estelas=100 (porcentaje, 0 = ninguna);
		// blanka_electricidad=2 (0 como la v25g, 1 suave, 2 medio). Sin ese sombreador no se emite ninguna estela.
		{ std::string alt = Setting("SF2HD_LIGHT_FX_SHADER", "light_fx_shader", ""); FILE* f = alt.empty() ? NULL : fopen(alt.c_str(), "rb");
			if (f) { fclose(f); szFxShader = alt; double e = atof(Setting("SF2HD_ESTELAS", "estelas", "100").c_str()); c.estelas = e < 0 ? 0.0f : (e > 300 ? 3.0f : float(e / 100.0)); }
			c.elec = atoi(Setting("SF2HD_BLANKA_ELECTRICIDAD", "blanka_electricidad", "2").c_str());
			c.rayos_alt = atoi(Setting("SF2HD_BLANKA_RAYOS_ALT", "blanka_rayos_alt", "0").c_str());      // v25l: 0 = amarillos, 1 = celestes con el traje alterno
			char l[160]; _snprintf(l, sizeof(l), "sf2hd luz: estelas de movimiento %d %%, electricidad de Blanka nivel %d, rayos del traje alterno %s", int(c.estelas * 100.0f + 0.5f), c.elec, c.rayos_alt == 1 ? "celestes" : "amarillos"); l[sizeof(l) - 1] = 0; Log(NULL, l); }
		if (const char* e = getenv("SF2HD_FX_OFF")) if (atoi(e)) c.on = false;      // solo pruebas: sin particulas
		for (auto& cfg : LightConfigs) cfg->particulas = c;
		Log(NULL, c.on ? "sf2hd luz: particulas de impacto activas" : "sf2hd luz: particulas de impacto apagadas"); }
	char line[512]; _snprintf(line, sizeof(line), "sf2hd luz: tabla de emisivos %s: efectos=%d nativos=%d", path.c_str(), nfx, nnat); line[sizeof(line) - 1] = 0; Log(NULL, line);
}

void LightPrecacheAll();
void LoadLight()
{
	std::string list = Setting("SF2HD_LIGHT_PACK", "light_pack", "");
	if (list.empty()) return;
	{ const char* lp = getenv("SF2HD_LIGHT_LOG"); if (lp && *lp) pLightLog = fopen(lp, "w"); }
	{ auto count = [](const std::string& s) { int n = 0; for (size_t pos = 0; pos <= s.size(); ) { size_t end = s.find(';', pos); if (end == std::string::npos) end = s.size(); if (end > pos) ++n; pos = end + 1; } return n; };      // v25e: avance
	  nLoadLightTotal = count(list) + count(Setting("SF2HD_LIGHT_FX", "light_fx", "")) + count(Setting("SF2HD_LIGHT_MAPS", "light_maps", "")); }
	for (size_t pos = 0; pos <= list.size(); ) { size_t end = list.find(';', pos); if (end == std::string::npos) end = list.size();
		std::string one = list.substr(pos, end - pos); pos = end + 1; if (!one.empty()) { LoadOnePack(one, (int)LightConfigs.size()); ++nLoadLightDone; } }
	if (LightConfigs.empty()) return;
	{ std::string fxt = Setting("SF2HD_LIGHT_FX", "light_fx", ""); if (!fxt.empty()) { LoadFxTable(fxt); ++nLoadLightDone; } }      // v24t
	fTopBoost = float(atof(Setting("SF2HD_LIGHT_TOP_BOOST", "light_top_boost", "1").c_str())); if (fTopBoost < 0) fTopBoost = 0;      // v24u
	fTopFill = float(atof(Setting("SF2HD_LIGHT_TOP_FILL", "light_top_fill", "0").c_str()));
	fTopPost = float(atof(Setting("SF2HD_LIGHT_TOP_POST", "light_top_post", "0").c_str()));
	// Mapas de los luchadores (agente MAPAS): uno o varios index.json separados por ';'; valen en todos los escenarios con luz.
	std::string maps = Setting("SF2HD_LIGHT_MAPS", "light_maps", "");
	for (size_t pos = 0; pos <= maps.size(); ) { size_t end = maps.find(';', pos); if (end == std::string::npos) end = maps.size();
		std::string one = maps.substr(pos, end - pos); pos = end + 1; if (!one.empty()) { LoadMapIndex(one); ++nLoadLightDone; } }
	ShaCacheSave();      // v24p2
	// v24p2: SF2HD_LIGHT_PRECACHE=1 (solo para preparar una jugable): escribe en sf2hd/cache los mapas y sustituciones de TODOS los
	// indices y paquetes (uno a uno, soltando cada resultado), para que la primera pelea de cada personaje no lea cientos de PNG.
	if (getenv("SF2HD_LIGHT_PRECACHE") && atoi(getenv("SF2HD_LIGHT_PRECACHE"))) LightPrecacheAll();
	// v24p: nada decodificado aqui (carga por pelea: LightResidencyTick)
	LightConfig = LightConfigs[0]; szLightDir = LightDirs[0];
	bLightDebug = atoi(Setting("SF2HD_LIGHT_DEBUG", "light_debug", "0").c_str()) != 0;
	char line[256]; _snprintf(line, sizeof(line), "sf2hd luz: %d paquetes; mapas de luchadores %d apuntados (carga por pelea), %d rechazados", (int)LightConfigs.size(), nLightMapsLoaded, nLightMapsRejected);
	line[sizeof(line) - 1] = 0; Log(NULL, line);
}
bool LightAnyOn() { for (auto const& c : LightConfigs) if (c->on) return true; return false; }
// Ambiente del luchador: tabla precalculada (ambient_behind de la prueba v3) por camara y x de salida, interpolada.
void LightAmbient(float cam, float xout, float* rgb)
{
	rgb[0] = 0.66f; rgb[1] = 0.49f; rgb[2] = 0.40f;
	if (LightAmb.empty()) return;
	int nc = (int)LightAmbCams.size(), nx = (int)LightAmbXs.size();
	auto locate = [](const std::vector<float>& v, float x, int& i, float& t) { int n = (int)v.size(); i = 0; while (i + 2 < n && x > v[i + 1]) ++i;
		t = v[i + 1] > v[i] ? (x - v[i]) / (v[i + 1] - v[i]) : 0; t = t < 0 ? 0 : (t > 1 ? 1 : t); };
	int ic, ix; float tc, tx; locate(LightAmbCams, cam, ic, tc); locate(LightAmbXs, xout, ix, tx);
	for (int k = 0; k < 3; ++k) {
		auto at = [&](int c, int x) { return LightAmb[(size_t(c) * nx + x) * 3 + k]; };
		float a = at(ic, ix) * (1 - tx) + at(ic, ix + 1) * tx, b = at(ic + 1, ix) * (1 - tx) + at(ic + 1, ix + 1) * tx;
		rgb[k] = a * (1 - tc) + b * tc;
	}
	(void)nc;
}

// v24p: CARGA POR PELEA de los datos de luz (politica de cache; ver LightPackRefs). Cada cuadro, antes de componer:
//  1. Lo que quiere la pelea vigente lo dice el nucleo (los mismos personajes y escenario que el arte, leidos de la RAM).
//  2. Lo que ya no se quiere se suelta en el acto (configuracion sin sustituciones/normales, mapas de esos personajes fuera).
//  3. Lo que falta se decodifica en un hilo aparte (prioridad baja) y se instala entre dos cuadros (solo punteros).
// Mientras falta algo, ese cuadro sale con la luz apagada en esas texturas o con normal plana: nunca bloquea la emulacion.
// v25y carga-rapida: DOS filas. El escenario (configuraciones, sustituciones y normales) va en la suya y no espera a nadie; los mapas de los luchadores van en
// otra, y mientras el escenario este cargando (o falte arte por leer, si ellos salen de PNG) dejan libre el disco. Se entrega antes de escribir la cache.
struct LightLoaded { std::map<int, std::vector<std::pair<LightRef, std::shared_ptr<void>>>> packs; std::map<std::string, std::shared_ptr<sf2hd::normal_map>> fighters;
	std::set<int> cfgs, subs; unsigned chars = 0; double ms = 0; int n_maps = 0, n_over = 0, from_cache = 0, decoded = 0, skipped = 0; };      // cfgs = completas; subs = con sus sustituciones; v25g: skipped = mapas de dibujos sustituidos
struct LightLoader { std::mutex lock; std::vector<LightLoaded> out; std::atomic<bool> busy{ false };
	std::atomic<unsigned> job{ 0 };               // escenario: cambia si ya se quiere otro (el trabajo en curso se abandona)
	std::atomic<bool> slow{ false };              // escenario: hay que decodificar PNG; mientras, se ve su version sin luz
	std::atomic<unsigned> want{ ~0u };            // luchadores: los que siguen haciendo falta
	std::atomic<int> hold{ 0 }; };                // luchadores: 2 = carga el escenario, 1 = falta arte por leer, 0 = via libre
static std::shared_ptr<LightLoader> pStageLoader, pFighterLoader;
static std::set<int> LightHaveCfgs, LightWantCfgs, LightHaveSubs, LightStageJob; static unsigned LightHaveChars = 0; static ULONGLONG LightWantSince = 0;
static std::map<int, std::map<std::string, std::shared_ptr<sf2hd::normal_map>>> LightOwnNormals;
static std::map<int, std::map<std::string, std::shared_ptr<sf2hd::override_tex>>> LightOwnOverrides;
static double LightMs(const LARGE_INTEGER& t0) { LARGE_INTEGER t1, fq; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t1); return double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart); }

static void LightStageWorker(std::shared_ptr<LightLoader> L, std::set<int> cfgs, unsigned job)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
	auto stop = [&]() { return L->job.load() != job; };
	struct Plan { int cfg = 0; FileStamp st; std::string cf; std::vector<CacheBlob> blobs, fresh; std::vector<int> miss; }; std::vector<Plan> plans(cfgs.size());
	std::map<std::string, CacheBlob*> have_; std::set<std::string> seen; int misses = 0, total = 0;
	auto keyOf = [](const LightRef& r) { return std::to_string(r.kind) + "|" + r.file; };
	{ size_t k = 0; for (int i : cfgs) { Plan& p = plans[k++]; p.cfg = i; p.st = SourceStamp(LightDirs[i] + "luz.json"); p.cf = CacheName("luz-paquete-", LightDirs[i]); if (!CacheValid(p.cf, p.st)) L->slow = true; } }
	for (auto& p : plans) { if (stop()) break; if (CacheRead(p.cf, p.st, p.blobs)) for (auto& c : p.blobs) have_.insert(std::make_pair(c.key, &c)); }
	for (auto& p : plans) { auto const& refs = LightPackRefs[p.cfg]; total += int(refs.size()); p.fresh.resize(refs.size());
		for (size_t k = 0; k < refs.size(); ++k) { std::string key = keyOf(refs[k]); if (have_.count(key) || !seen.insert(key).second) continue; p.miss.push_back(int(k)); ++misses; } }
	if (misses) L->slow = true;
	std::map<std::string, std::shared_ptr<void>> made;      // "tipo|archivo" -> objeto (compartido entre configuraciones)
	for (int phase = 0; phase < 2 && !stop(); ++phase) {      // primero las sustituciones (con ellas ya se ve el escenario con luz), luego las normales
		LightLoaded r; r.subs = cfgs; if (phase) r.cfgs = cfgs;
		for (auto& p : plans) { auto const& refs = LightPackRefs[p.cfg]; std::vector<int> todo; for (int k : p.miss) if ((refs[size_t(k)].kind != 0) == (phase != 0)) todo.push_back(k);
			ParallelFor(int(todo.size()), [&](int m) { if (stop()) return; auto const& ref = refs[size_t(todo[size_t(m)])]; CacheBlob& c = p.fresh[size_t(todo[size_t(m)])]; c.key = keyOf(ref); c.kind = ref.kind;
				if (ref.kind == 0) { if (LoadRgba(NULL, ref.file.c_str(), c.px, c.w, c.h)) { for (auto& q : c.px) if (!(q >> 24)) q = 0; } else c.w = 0; }
				else if (auto nm = LoadNormalMap(ref.file, std::string(), true)) { c.w = nm->w; c.h = nm->h; c.px.swap(nm->px); }
				CachePack(c); });
			for (int k : todo) if (p.fresh[size_t(k)].w > 0) have_[p.fresh[size_t(k)].key] = &p.fresh[size_t(k)]; }
		if (stop()) break;
		for (int pass = misses ? phase : 0; pass <= phase; ++pass) for (auto& p : plans) for (auto const& ref : LightPackRefs[p.cfg]) { if ((ref.kind != 0) != (pass != 0)) continue; std::string key = keyOf(ref); std::shared_ptr<void> obj;
			auto mk = made.find(key); if (mk != made.end()) obj = mk->second;
			else { auto h = have_.find(key); if (h == have_.end() || h->second->w <= 0) continue; CacheBlob& c = *h->second;
				if (ref.kind == 0) { auto o = std::make_shared<sf2hd::override_tex>(); o->w = c.w; o->h = c.h; o->px.swap(c.px); obj = o; }
				else { auto nm = std::make_shared<sf2hd::normal_map>(); nm->w = c.w; nm->h = c.h; nm->px.swap(c.px); obj = nm; }
				made[key] = obj; }
			r.packs[p.cfg].push_back(std::make_pair(ref, obj)); if (ref.kind == 0) ++r.n_over; else ++r.n_maps; }
		if (!phase && !misses) continue;      // todo en la cache: una sola entrega
		r.ms = LightMs(t0); r.decoded = misses; r.from_cache = total - misses;
		std::lock_guard<std::mutex> g(L->lock); L->out.push_back(std::move(r));
	}
	const bool done = !stop(); L->busy = false;
	if (done) for (auto& p : plans) if (!p.miss.empty()) { for (auto& c : p.fresh) std::vector<std::uint32_t>().swap(c.px); CacheAdd(p.cf, p.st, p.fresh); }
}

static void LightFighterWorker(std::shared_ptr<LightLoader> L, unsigned chars, unsigned have, std::shared_ptr<const std::set<std::string>> skip)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
	LightLoaded r; r.chars = chars;      // v25v: solo los personajes pedidos; los indices compartidos (chars ffff) marcaban tambien al rival elegido durante la carga y se quedaba sin luz
	std::atomic<bool> dead(false);      // ninguno de los pedidos hace ya falta: se guarda lo hecho y no se entrega nada
	auto wait = [&](int level) { while (!dead) { if (!(chars & L->want.load())) dead = true; else if (L->hold.load() < level) break; else Sleep(4); } return !dead; };
	std::map<int, std::vector<const FighterRef*>> byIdx;      // un archivo de cache por indice (Ryu/Ken comparten el suyo)
	// v25g: los mapas de texturas que ningun dibujo vigente usa (sustituidas por un paquete posterior) no se instalan: nunca se pintan
	for (auto const& f : FighterRefs) if ((f.chars & chars) && !(f.chars & have)) { if (skip && skip->count(f.key)) { ++r.skipped; continue; } byIdx[f.idx].push_back(&f); }
	for (auto& kv : byIdx) {
		if (!wait(2)) break;
		std::string ip = kv.first >= 0 && kv.first < (int)MapIndexPaths.size() ? MapIndexPaths[size_t(kv.first)] : std::string();
		FileStamp st = SourceStamp(ip); std::string cf = CacheName("luz-mapas-", DirOf(ip));
		auto const& list = kv.second; std::set<std::string> want; for (auto const* f : list) want.insert(f->normal + "|" + f->depth);      // v25g: solo lo que se instala
		std::vector<CacheBlob> blobs; std::map<std::string, CacheBlob*> have_; if (CacheRead(cf, st, blobs, &want)) for (auto& c : blobs) if (c.w > 0) have_[c.key] = &c;
		std::vector<CacheBlob> fresh(list.size()); std::vector<int> miss; std::set<std::string> seen;
		for (size_t k = 0; k < list.size(); ++k) { std::string key = list[k]->normal + "|" + list[k]->depth; if (have_.count(key) || seen.count(key)) continue; seen.insert(key); miss.push_back(int(k)); }
		ParallelFor(int(miss.size()), [&](int m) { if (!wait(1)) return; auto const& f = *list[size_t(miss[m])]; CacheBlob& c = fresh[size_t(miss[m])]; c.key = f.normal + "|" + f.depth; c.kind = 2;
			if (auto nm = LoadNormalMap(f.normal, f.depth)) { c.w = nm->w; c.h = nm->h; c.px.swap(nm->px); } CachePack(c); });
		for (int k : miss) if (fresh[size_t(k)].w > 0) have_[fresh[size_t(k)].key] = &fresh[size_t(k)];
		if (!miss.empty()) { CacheAdd(cf, st, fresh); r.decoded += int(miss.size()); for (auto& c : fresh) std::string().swap(c.z); } else r.from_cache += int(list.size());
		std::map<std::string, std::shared_ptr<sf2hd::normal_map>> nmOf;      // mismo mapa para varias texturas (alternativos, espejos)
		for (auto const* f : list) { std::string key = f->normal + "|" + f->depth; std::shared_ptr<sf2hd::normal_map> nm;
			auto e = nmOf.find(key); if (e != nmOf.end()) nm = e->second;
			else { auto h = have_.find(key); if (h == have_.end() || h->second->w <= 0) continue; nm = std::make_shared<sf2hd::normal_map>(); nm->w = h->second->w; nm->h = h->second->h; nm->px.swap(h->second->px); nmOf[key] = nm; ++r.n_maps; }
			r.fighters[f->key] = nm; }
	}
	r.ms = LightMs(t0); if (!dead) { std::lock_guard<std::mutex> g(L->lock); L->out.push_back(std::move(r)); } L->busy = false;
}

void LightPrecacheAll()
{
	LARGE_INTEGER t0; QueryPerformanceCounter(&t0); int jobs = 0;
	for (size_t i = 0; i < LightConfigs.size(); ++i) if (!LightPackRefs[i].empty()) { std::set<int> one; one.insert(int(i)); LightStageWorker(std::make_shared<LightLoader>(), one, 0u); ++jobs; }
	std::set<unsigned> seen; for (auto const& fr : FighterRefs) if (seen.insert(fr.chars).second) { LightFighterWorker(std::make_shared<LightLoader>(), fr.chars, 0u, nullptr); ++jobs; }
	char line[160]; _snprintf(line, sizeof(line), "sf2hd luz: cache preparada (%d cargas) en %.0f ms", jobs, LightMs(t0)); line[sizeof(line) - 1] = 0; Log(NULL, line);
	if (atoi(getenv("SF2HD_LIGHT_PRECACHE")) == 2) TerminateProcess(GetCurrentProcess(), 0);      // 2 = solo preparar la cache y salir (no reescribe la configuracion del emulador)
}

// Rehace las tablas de cada configuracion con lo instalado (propias del paquete + mapas de los luchadores; mandan las propias).
static unsigned LightSubsGen = 1;      // v24p: cambia al instalar o soltar sustituciones
static void LightRebuild()
{
	++LightSubsGen;
	for (size_t i = 0; i < LightConfigs.size(); ++i) { auto& c = *LightConfigs[i]; c.normals.clear(); c.overrides.clear();
		auto n = LightOwnNormals.find(int(i)); if (n != LightOwnNormals.end()) c.normals = n->second;
		auto o = LightOwnOverrides.find(int(i)); if (o != LightOwnOverrides.end()) c.overrides = o->second;
		for (auto const& m : FighterMaps) c.normals.insert(m); }
	if (bGpuStore && pCompositor) {      // v25y FASE 5: los mapas de relieve tambien van al almacen de la tarjeta
		std::vector<std::pair<std::string, std::shared_ptr<const sf2hd::normal_map>>> maps(FighterMaps.begin(), FighterMaps.end()); const size_t own = maps.size();
		for (auto const& kv : LightOwnNormals) maps.insert(maps.end(), kv.second.begin(), kv.second.end()); pCompositor->store_maps(std::move(maps), own); }
}

// v25y carga-rapida: que escenario se ve (solo con el registro de depuracion): una linea cada vez que cambia durante una pelea.
static void StageDiag(bool fight, int regions, bool lit, unsigned g, unsigned r, unsigned m, unsigned s)
{
	static int last = -1; static unsigned lastStage = ~0u; if (!SfRegistroActivo() || !pCompositor) return; if (!fight) { last = -1; return; }
	bool full = true; for (size_t i = 0; i < LightConfigs.size(); ++i) if (!LightPackRefs[i].empty() && pCompositor->light_want_scene(LightConfigs[i]->scene) && !LightHaveCfgs.count(int(i))) full = false;
	int now = regions <= 0 ? 0 : (!lit ? 1 : (full ? 3 : 2)); unsigned stage = Ram8(NULL, 0xff89bf); if (now == last && stage == lastStage) return; last = now; lastStage = stage;
	static const char* const names[4] = { "ORIGINAL", "HD SIN LUZ", "HD CON LUZ, FALTAN DATOS", "HD CON LUZ" };
	char line[200]; _snprintf(line, sizeof(line), "sf2hd: escenario en pantalla: %s | cuadro %u ms %.0f escenario %u regiones %d estado %x/%x/%x/%x", names[now], (unsigned)nCurrentFrame, ProcessElapsedMs(), stage, regions, g, r, m, s);
	line[sizeof(line) - 1] = 0; Log(NULL, line);
}

void LightResidencyTick()
{
	if (LightConfigs.empty() || pCompositor == NULL) return;
	if (!pStageLoader) { pStageLoader = std::make_shared<LightLoader>(); pFighterLoader = std::make_shared<LightLoader>(); }
	bool changed = false, busy[2]; LightLoader* rows[2] = { pStageLoader.get(), pFighterLoader.get() };
	for (int w = 0; w < 2; ++w) { busy[w] = rows[w]->busy; std::vector<LightLoaded> got; { std::lock_guard<std::mutex> g(rows[w]->lock); got.swap(rows[w]->out); }      // busy se mira ANTES de recoger
		for (auto& r : got) {
			for (auto& kv : r.packs) for (auto& pr : kv.second) {
				if (pr.first.kind == 0) LightOwnOverrides[kv.first][pr.first.key] = std::static_pointer_cast<sf2hd::override_tex>(pr.second);
				else LightOwnNormals[kv.first][pr.first.key] = std::static_pointer_cast<sf2hd::normal_map>(pr.second); }
			for (auto& f : r.fighters) FighterMaps[f.first] = f.second;
			LightHaveCfgs.insert(r.cfgs.begin(), r.cfgs.end()); LightHaveSubs.insert(r.subs.begin(), r.subs.end()); LightHaveChars |= r.chars; changed = true;
			char line[360]; _snprintf(line, sizeof(line), "sf2hd luz: carga por pelea lista en %.0f ms (cuadro %u): %s, %d configuraciones, personajes %03x, %d mapas, %d sustituciones (de la cache %d, decodificados %d); v25g mapas de dibujos sustituidos sin cargar %d",
				r.ms, (unsigned)nCurrentFrame, w ? "luchadores" : (r.cfgs.empty() ? "escenario (sustituciones)" : "escenario"), (int)r.subs.size(), r.chars, r.n_maps, r.n_over, r.from_cache, r.decoded, r.skipped); line[sizeof(line) - 1] = 0; Log(NULL, line); } }
	// Lo que quiere la pelea vigente
	unsigned wc = pCompositor->light_want_chars(); std::set<int> wcfg;
	for (size_t i = 0; i < LightConfigs.size(); ++i) if (!LightPackRefs[i].empty() && pCompositor->light_want_scene(LightConfigs[i]->scene)) wcfg.insert(int(i));
	if (wcfg != LightWantCfgs) { LightWantCfgs = wcfg; ++LightSubsGen; LightWantSince = GetTickCount64(); }
	for (auto it = LightHaveSubs.begin(); it != LightHaveSubs.end(); ) { if (wcfg.count(*it)) { ++it; continue; }
		for (auto const& o : LightOwnOverrides[*it]) pCompositor->drop_override(o.first);
		LightOwnOverrides.erase(*it); LightOwnNormals.erase(*it); LightHaveCfgs.erase(*it); it = LightHaveSubs.erase(it); changed = true; }
	if (LightHaveChars & ~wc) { for (auto const& f : FighterRefs) if (!(f.chars & wc)) FighterMaps.erase(f.key); LightHaveChars &= wc; changed = true; }      // los de un indice compartido quedan si uno de sus personajes sigue
	if (changed) LightRebuild();
	// Fila del escenario: arranca en el acto; si se quiere otro, lo que se estaba cargando se abandona.
	std::set<int> need; for (int i : wcfg) if (!LightHaveCfgs.count(i)) need.insert(i);
	if (busy[0]) { for (int i : LightStageJob) if (!wcfg.count(i)) { ++pStageLoader->job; break; } }
	else if (!need.empty()) { LightStageJob = need; pStageLoader->slow = false; pStageLoader->busy = busy[0] = true; std::thread(LightStageWorker, pStageLoader, need, ++pStageLoader->job).detach(); }
	// Fila de los luchadores: cede el disco al escenario y al arte.
	unsigned needChars = wc & ~LightHaveChars; pFighterLoader->want = wc;
	if (busy[1] || needChars) pFighterLoader->hold = busy[0] ? 2 : (pCompositor->residency_idle() ? 0 : 1);
	if (busy[1] || !needChars) return;
	auto skip = std::make_shared<std::set<std::string>>(); pCompositor->superseded_keys(needChars, *skip);      // v25g: mapas de dibujos sustituidos (el nucleo ya registro los paquetes de estos personajes)
	pFighterLoader->busy = true; std::thread(LightFighterWorker, pFighterLoader, needChars, LightHaveChars, skip).detach();
}
// Estan en memoria las sustituciones propias de los escenarios que se quieren? (Las comunes de los poderes no cuentan: no son del fondo.)
static bool LightStageReady()
{
	for (int i : LightWantCfgs) if (!LightHaveSubs.count(i)) for (auto const& r : LightPackRefs[size_t(i)]) if (r.kind == 0 && !r.fx) return false;
	return true;
}

// Constantes del sombreador para el cuadro descrito por LitPacket (ver luz.hlsl). Solo datos del cuadro actual.
// v24t: color propio de cada poder para los sombreadores de Guile y Bison (c70..c85). Los azules del Hadouken (azul dominante) quedan
// con w = 0 y el sombreador usa su HADO_BLUE de siempre: el Hadouken se ve igual que antes en esos escenarios.
static void FillLightColors(const sf2hd::light_packet& pk, Sf2hdGpuLight& g)
{
	for (int i = 0; i < pk.nlights && i < 16; ++i) { const sf2hd::light_point& l = pk.lights[i];
		bool own = l.kind == 0 && !(l.b >= l.r && l.b >= l.g && l.r < 0.45f);
		g.lcol[i][0] = l.r; g.lcol[i][1] = l.g; g.lcol[i][2] = l.b; g.lcol[i][3] = own ? 1.0f : 0.0f; }
}

void FillGpuLight()
{
	const sf2hd::light_packet& pk = LitPacket; Sf2hdGpuLight& g = GpuLight;
	memset(&g, 0, sizeof(g));
	g.valid = 1; g.aux = LitAux.data(); g.diag_frame = (int)nCurrentFrame; g.pack = pk.pack;
	{	// v24v: particulas de impacto del cuadro (primitivas ya calculadas por el nucleo, sin estado)
		const std::string kind = (pk.pack >= 0 && pk.pack < (int)LightKinds.size()) ? LightKinds[pk.pack] : std::string();
		g.fx_n = pk.fx.nquads; g.fx_quads = pk.fx.nquads ? &pk.fx.quads[0].x : NULL; g.fx_ndips = pk.fx.ndips;
		for (int k = 0; k < pk.fx.ndips && k < 4; ++k) { g.fx_dips[k][0] = pk.fx.dips[k].x; g.fx_dips[k][1] = pk.fx.dips[k].y; g.fx_dips[k][2] = pk.fx.dips[k].baja * pk.fx_dip; g.fx_dips[k][3] = pk.fx.dips[k].radio; }
		g.fx_par[0] = pk.fx_gain; g.fx_par[1] = pk.fx_refl; g.fx_par[2] = pk.fx_dip; g.fx_s2y = float(pk.s2y);
		g.fx_par[3] = kind == "bison" ? 2.0f : ((kind == "fighters" && LightMains[pk.pack].rp && pk.refl_ok && !LitBehind.empty()) ? 1.0f : 0.0f);
		if (!pFxLog) { static bool tried = false; if (!tried) { tried = true; const char* fp = getenv("SF2HD_FX_LOG"); if (fp && *fp) pFxLog = fopen(fp, "w"); } }
		if (pFxLog) {      // cuadro, paquete, suelo del scroll / de las sombras, camara presentada / de la RAM, fila, x RAM de P1 y P2, sombras, primitivas, luces, bajadas, CPU (us), eventos
			fprintf(pFxLog, "%u pack %d G %.1f gy %.1f cam %.0f camram %d row %d p1x %d p2x %d sh %d %.1f %.1f q %d l %d d %d us %d ev", (unsigned)nCurrentFrame, pk.pack, pk.fx_G, pk.ground_y, pk.fx_cam, pk.fx_camram, pk.fx_row, pk.fx_px[0], pk.fx_px[1], pk.fx_nsh, pk.fx_shx[0], pk.fx_shx[1], pk.fx.nquads, pk.fx.nlights, pk.fx.ndips, pk.fx_us);
			for (int k = 0; k < pk.fx.ninfo; ++k) fprintf(pFxLog, " %d:%d:%.1f", pk.fx.info[k].tipo, pk.fx.info[k].jugador, pk.fx.info[k].edad);
			fputc('\n', pFxLog); } }
	if (pk.pack >= 0 && pk.pack < (int)LightTops.size()) for (int r = 0; r < 3; ++r) for (int k = 0; k < 4; ++k) g.top[r][k] = LightTops[pk.pack][r][k];      // v24g
	if (pk.pack >= 0 && pk.pack < (int)LightKinds.size() && LightKinds[pk.pack] != "guile") { if (LightKinds[pk.pack] == "fighters") for (int k = 0; k < 3; ++k) g.top[0][k] *= fTopBoost; if (g.top[0][3] < fTopFill) g.top[0][3] = fTopFill; g.top[2][1] = fTopPost; }      // v24u: B y post en luchadores y Bison (h62); Guile como la v24t (user)      // v24u: A mas notoria; B (anular el oscurecimiento hacia arriba) al menos light_top_fill
	if (pLightLog && pk.pack >= 0 && pk.pack < (int)LightKinds.size() && LightKinds[pk.pack] != "fighters") {      // v24t: diagnostico (Guile/Bison)
		fprintf(pLightLog, "%u %s pack=%d poderes=%d |", (unsigned)nCurrentFrame, LightKinds[pk.pack].c_str(), pk.pack, pk.nlights);
		for (int i = 0; i < pk.nlights && i < 16; ++i) fprintf(pLightLog, " %.0f,%.0f,%.2f,k%d", pk.lights[i].x, pk.lights[i].y, pk.lights[i].i, pk.lights[i].kind);
		fputc('\n', pLightLog); }
	if (pk.pack >= 0 && pk.pack < (int)LightKinds.size() && LightKinds[pk.pack] == "fighters") {      // v24i: luchadores en escenarios sin paquete propio
		const LightMainDef& d = LightMains[pk.pack];
		float c0[4] = { float(pk.nlights), float(pk.emitter), bLightDebug ? 1.0f : 0.0f, 0.0f }; memcpy(g.c[0], c0, sizeof(c0));
		float c1[4] = { d.amb[0], d.amb[1], d.amb[2], 0.0f }; memcpy(g.c[1], c1, sizeof(c1));
		float c2[4] = { d.dir[0], d.dir[1], d.dir[2], d.I }; memcpy(g.c[2], c2, sizeof(c2));
		float c3[4] = { d.col[0], d.col[1], d.col[2], d.rim }; memcpy(g.c[3], c3, sizeof(c3));
		float c4[4] = { d.rimcol[0], d.rimcol[1], d.rimcol[2], 0.0f }; memcpy(g.c[4], c4, sizeof(c4));
		// v24k: primero las luces fijas del escenario (se mueven con el scroll REAL de S3 de este cuadro), luego las de los poderes
		int n = 0, ns = 0;
		for (auto const& s : d.pts) { if (n >= 5) break; float x = s.u - 4.0f * float(pk.s3x), y = s.v - 4.0f * float(pk.s3y);
			if (s.layer == 2) { int row = int(floorf(s.v / 4.0f)) - pk.s2y; row = row < 0 ? 0 : (row > 223 ? 223 : row);      // v24r: con el scroll REAL de su fila de S2
				x = s.u - 4.0f * pk.s2_row[row]; y = s.v - 4.0f * float(pk.s2y); }
			g.lights[n][0] = 1.25f * x; g.lights[n][1] = 1.25f * y - 20.0f; g.lights[n][2] = s.I; g.lights[n][3] = s.rim;
			g.extra[n][0] = s.col[0]; g.extra[n][1] = s.col[1]; g.extra[n][2] = s.col[2]; g.extra[n][3] = s.radius;
			if (n < 4) { g.c[5][n] = s.z; g.c[7][n] = s.dif; } else { g.c[6][0] = s.z; g.c[8][0] = s.dif; } ++n; }
		ns = n;
		for (int i = 0; i < pk.nlights && n < 16; ++i, ++n) { g.lights[n][0] = 1.25f * pk.lights[i].x; g.lights[n][1] = 1.25f * pk.lights[i].y - 20.0f; g.lights[n][2] = pk.lights[i].i; g.lights[n][3] = 0.0f;
			g.extra[n][0] = pk.lights[i].r; g.extra[n][1] = pk.lights[i].g; g.extra[n][2] = pk.lights[i].b; g.extra[n][3] = pk.lights[i].owner >= 0 ? -1.0f - float(pk.lights[i].owner) : 0.0f; }      // v24t: w < 0 = luz del arte de ese luchador
		g.nlights = n; g.c[0][0] = float(n); g.c[8][1] = float(ns); g.c[8][2] = d.reflectivity;
		if (pLightLog) {      // v24t: diagnostico de los poderes que emiten (cuadro, paquete, luces fijas, luces de poderes: x y I color)
			fprintf(pLightLog, "%u fighters pack=%d fijas=%d poderes=%d suelo=%.0f |", (unsigned)nCurrentFrame, pk.pack, ns, pk.nlights, pk.ground_y);
			for (int i = 0; i < pk.nlights && i < 16; ++i) fprintf(pLightLog, " %.0f,%.0f,%.2f,(%.2f %.2f %.2f)", pk.lights[i].x, pk.lights[i].y, pk.lights[i].i, pk.lights[i].r, pk.lights[i].g, pk.lights[i].b);
			fputc('\n', pLightLog); fflush(pLightLog); }
		{ float G = 0; int k = 0; for (int a = 0; a < 2; ++a) if (pk.actor_on[a] && pk.sole_y[a] > 0 && pk.grounded[a] >= 0.5f) { G += pk.sole_y[a]; ++k; }
			G = k ? G / k - 0.5f : pk.ground_y; g.c[6][1] = G; g.c[6][2] = d.floorY; g.c[6][3] = d.reflK; }
		{ const sf2hd::light_config* cf = (pk.pack >= 0 && pk.pack < (int)LightConfigs.size()) ? LightConfigs[pk.pack].get() : nullptr;      // v24n: zona de sombra
			if (cf && cf->zona.on) { auto const& z = cf->zona;
				float z0[4] = { pk.shade_s[0], pk.shade_s[1], z.sol, z.borde }; memcpy(g.zone[0], z0, sizeof(z0));
				for (int k = 0; k < 3; ++k) { g.zone[1][k] = z.amb[k]; g.zone[2][k] = z.sup[k]; g.zone[4][k] = z.reb_col[k]; g.zone[5][k] = z.cielo_dir[k]; g.zone[6][k] = z.cielo_col[k]; }
				g.zone[1][3] = z.sup_k; g.zone[2][3] = z.reb_dz; g.zone[4][3] = z.reb_dy;
				float z3[4] = { pk.shade_side[0], pk.shade_side[1], z.reb_i, z.reb_borde }; memcpy(g.zone[3], z3, sizeof(z3));
				g.zone[5][3] = z.cielo_i; g.zone[6][3] = z.cielo_wrap;
				float z7[4] = { z.filo_col[0] * z.filo_i, z.filo_col[1] * z.filo_i, z.filo_col[2] * z.filo_i, z.filo_ancho }; memcpy(g.zone[7], z7, sizeof(z7)); } }
		if (d.rays) {      // v24y: rayos de Blanka: scroll REAL de S3, rowscroll de la fila 200 del piso y contador de cuadros de la ROM (sin estado)
			int fr = 200 - pk.s2y; fr = fr < 0 ? 0 : (fr > 223 ? 223 : fr); float Ln = sqrtf(d.ryL[0] * d.ryL[0] + d.ryL[1] * d.ryL[1] + d.ryL[2] * d.ryL[2]); if (Ln < 1e-6f) Ln = 1.0f;
			float r0[4] = { 1.0f, float(pk.s3x), float(pk.s3y), pk.s2_row[fr] }, r1[4] = { float(Ram8(NULL, 0xff82f9)), d.rySol[0], d.rySol[1], d.ryCopa },
				r2[4] = { d.ryU0, d.ryEsc, 0.0f, 0.0f }, r3[4] = { d.ryS3x0, d.ryS3yRef, d.ryFilaRef, d.ryYPiso }, r4[4] = { d.ryL[0] / Ln, d.ryL[1] / Ln, d.ryL[2] / Ln, d.ryNivel };
			if (d.ryNivel > 3.25f) { float k = float(15 + 2 * pk.level) / 45.0f; r2[0] *= k; r2[1] *= k; r4[1] *= k; }      // v27: el mar del bonus se funde con la escena (nivel 15: k = 1 exacto); el de Ken (nivel 3) no pasa por aqui
			g.rays_on = 1; memcpy(g.rays[0], r0, sizeof(r0)); memcpy(g.rays[1], r1, sizeof(r1)); memcpy(g.rays[2], r2, sizeof(r2)); memcpy(g.rays[3], r3, sizeof(r3)); memcpy(g.rays[4], r4, sizeof(r4)); }
		if (d.sun) {      // v24s: sol del Buda: posicion con el scroll REAL de S1 de este cuadro; centros de los luchadores para su contraluz
			g.sun_on = 1; float s0[4] = { 1.0f, d.sunU - 4.0f * float(pk.s1x), d.sunV - 4.0f * float(pk.s1y), d.sunR }; memcpy(g.sun[0], s0, sizeof(s0));
			g.sun[1][0] = 4.0f * float(pk.s1x); g.sun[1][1] = 4.0f * float(pk.s1y);
			for (int a = 0; a < 2; ++a) g.sun[2][a] = pk.actor_on[a] ? 0.5f * float(pk.actor_box[a][0] + pk.actor_box[a][2]) : 768.0f; }
		if (d.rp && pk.refl_ok && !LitBehind.empty()) {      // v24q: reflejo planar del piso mojado
			g.refl_on = 1; g.behind = LitBehind.data();
			float r0[4] = { 1.0f, float(pk.refl_ys), pk.refl_wrap ? 4.0f * float(pk.refl_period) : 0.0f, d.rpK }; memcpy(g.refl[0], r0, sizeof(r0));
			float r1[4] = { d.rpStep, d.rpFade, d.rpBright, d.rpMax }; memcpy(g.refl[1], r1, sizeof(r1));
			float r2[4] = { d.rpPuddle, d.rpLift, d.lrK, d.lrStep }; memcpy(g.refl[2], r2, sizeof(r2));
			float r3[4] = { d.lrFade, d.lrMax, d.rpPool, d.lampPool }; memcpy(g.refl[3], r3, sizeof(r3));
			// eje de cada luchador: apoyado = su linea de plantas - 0,5 (el reflejo nace pegado a la planta); en el aire = el suelo
			float G = 0; int ng = 0; for (int a = 0; a < 2; ++a) if (pk.actor_on[a] && pk.sole_y[a] > 0 && pk.grounded[a] >= 0.5f) { G += pk.sole_y[a]; ++ng; }
			G = ng ? G / ng - 0.5f : (pk.ground_y > 0 ? pk.ground_y : 800.0f);
			for (int a = 0; a < 2; ++a) { float M = (pk.sole_y[a] > 0 && pk.grounded[a] >= 0.5f) ? pk.sole_y[a] - 0.5f : G;
				float ra[4] = { M, float(pk.actor_box[a][0]), float(pk.actor_box[a][2]), pk.actor_on[a] ? 1.0f : 0.0f }; memcpy(g.refl[5 + a], ra, sizeof(ra)); }
			g.refl[7][0] = G;
			for (int r = 0; r < 256; ++r) { int rr = r < 224 ? r : 223; g.rows[r][0] = pk.refl_rows[rr][0]; g.rows[r][1] = pk.refl_rows[rr][1]; g.rows[r][2] = r < 224 ? pk.refl_rows[rr][2] : 0.0f; g.rows[r][3] = 0.0f; }
		}
		return;
	}
	if (pk.pack >= 0 && pk.pack < (int)LightKinds.size() && LightKinds[pk.pack] == "bison") {      // v24f: escenario de Bison al anochecer
		float k = 1.0f - pk.dip * 0.18f;
		float c0[4] = { float(pk.s2y), pk.dip, float(pk.nlights), float(pk.emitter) }; memcpy(g.c[0], c0, sizeof(c0));
		float c1[4] = { 0.50f * k, 0.48f * k, 0.64f * k, 0.0f }; memcpy(g.c[1], c1, sizeof(c1));
		float c2[4] = { float(pk.fx_box[0]), float(pk.fx_box[1]), float(pk.fx_box[2]), float(pk.fx_box[3]) }; memcpy(g.c[2], c2, sizeof(c2));
		float c3[4] = { float(15 + 2 * pk.level) / 45.0f, 0.68f, 20.0f, 110.0f }; memcpy(g.c[3], c3, sizeof(c3));
		float c4[4] = { 330.0f, bLightDebug ? 1.0f : 0.0f, float(BisonLamps.size() / 3), pk.ground_y }; memcpy(g.c[4], c4, sizeof(c4));      // v24g: w = suelo (px HD)
		for (int a = 0; a < 2; ++a) if (pk.actor_on[a]) for (int q = 0; q < 4; ++q) g.c[6 + a][q] = float(pk.actor_box[a][q]);      // cajas para el reflejo
		// v24h: eje del espejo. Luchador en el suelo: su linea de plantas (la de la sombra de contacto) - 0,5, asi el reflejo nace pegado
		// a la planta. Suelo comun (torpedo, efectos, luchador en el aire): plantas de los apoyados, o la linea de las sombras.
		{ float G = 0; int n = 0;
			for (int a = 0; a < 2; ++a) if (pk.actor_on[a] && pk.sole_y[a] > 0 && pk.grounded[a] >= 0.5f) { G += pk.sole_y[a]; ++n; }
			G = n ? G / n - 0.5f : pk.ground_y;
			for (int a = 0; a < 2; ++a) if (pk.actor_on[a]) g.c[6 + a][3] = (pk.sole_y[a] > 0 && pk.grounded[a] >= 0.5f) ? pk.sole_y[a] - 0.5f : G;
			g.c[4][3] = G; }
		g.nlights = pk.nlights;
		for (int i = 0; i < pk.nlights && i < 16; ++i) { g.lights[i][0] = 1.25f * pk.lights[i].x; g.lights[i][1] = 1.25f * pk.lights[i].y - 20.0f; g.lights[i][2] = pk.lights[i].i;
			g.lights[i][3] = pk.lights[i].kind == 1 ? -pk.lights[i].rel : pk.lights[i].rel; }
		FillLightColors(pk, g);      // v24t
		for (int i = 0; i < pk.nlights && i < 16; ++i) if (g.lcol[i][3] > 0.5f) g.lights[i][2] *= 0.60f;      // v24t: Bison pinta el piso mas fuerte que el generico
		for (int l = 0; l < 8 && size_t(l) * 3 + 2 < BisonLamps.size(); ++l) { g.extra[l][0] = BisonLamps[l * 3]; g.extra[l][1] = BisonLamps[l * 3 + 1]; g.extra[l][2] = BisonLamps[l * 3 + 2]; }
		for (int r = 0; r < 256; ++r) { int rr = r < 224 ? r : 223; g.rows[r][0] = pk.s2_row[rr]; g.rows[r][1] = rr < (int)BisonRowSpeed.size() ? BisonRowSpeed[rr] : 1.0f; }
		if (pLightLog) {      // v24f: cuadro, Scroll2 filas 60/200, y, bajada, emisor, luces (x y i rel)
			fprintf(pLightLog, "%u bison s2r60=%.0f s2r200=%.0f s2y=%d dip=%.3f emit=%d nl=%d maps=%d |", (unsigned)nCurrentFrame, pk.s2_row[60], pk.s2_row[200], pk.s2y, pk.dip, pk.emitter, pk.nlights, pk.fighters_with_maps);
			for (int i = 0; i < pk.nlights && i < 16; ++i) fprintf(pLightLog, " %.0f,%.0f,%.2f,%.2f", g.lights[i][0], g.lights[i][1], g.lights[i][2], g.lights[i][3]);
			fputc('\n', pLightLog); fflush(pLightLog);
		}
		return;
	}
	// v24b: el avion es una pieza RIGIDA con el desplazamiento REAL del Scroll2 en su fila (100) de ESTE cuadro, como lo mueve
	// el juego (antes: 0,7526*cam con cam deducida de la fila 200 -> hasta 1,2 px nativos de error y tirones).
	float u0 = 4.0f * pk.s2_row[100];
	float cam = (pk.s2_row[100] - 235.0f) / 0.7526f + 192.0f;           // solo para destellos y tabla de ambiente
	float c0[4] = { float(pk.s1x), float(pk.s1y), float(pk.s2y), float(pk.s3x) }; memcpy(g.c[0], c0, sizeof(c0));
	float c1[4] = { float(pk.s3y), float(15 + 2 * pk.level) / 45.0f, cam, fPlaneShift * (cam - 192.0f) / 192.0f }; memcpy(g.c[1], c1, sizeof(c1));
	float sunx = 2100.0f - 4.0f * pk.s1x, suny = 208.0f - 4.0f * pk.s1y;    // sol en el lienzo del cielo (px HD) -> pantalla
	float c2[4] = { 1.25f * sunx, 1.25f * suny - 20.0f, 0.0f, float(pk.nlights) }; memcpy(g.c[2], c2, sizeof(c2));
	float c3[4] = { float(pk.fx_box[0]), float(pk.fx_box[1]), float(pk.fx_box[2]), float(pk.fx_box[3]) }; memcpy(g.c[3], c3, sizeof(c3));
	for (int a = 0; a < 2; ++a) {
		float x = pk.actor_on[a] ? 1.25f * 0.5f * float(pk.actor_box[a][0] + pk.actor_box[a][2]) : 960.0f;
		LightAmbient(cam, x, g.c[4 + a]); g.c[4 + a][3] = pk.actor_on[a] ? 1.0f : 0.0f;
	}
	float xc = 1.25f * (1470.0f - u0);                                      // centro de la cupula en pantalla (salida)
	float s0 = (1900.0f - xc) / 2000.0f; s0 = s0 < 0 ? 0 : (s0 > 1 ? 1 : s0);
	float c6[4] = { s0, u0, pk.boost, 1.25f * pk.pool_x }; memcpy(g.c[6], c6, sizeof(c6));
	float boost = pk.boost < 1.6f ? pk.boost : 1.6f;
	float c7[4] = { pk.nlights ? 1.6f * boost : 0.0f, 0.9f, bLightDebug ? 1.0f : 0.0f, 0.0f }; memcpy(g.c[7], c7, sizeof(c7));
	float c8[4] = { 0.05f, 0.47f, 1.0f, fLightRef * 1.5625f }; memcpy(g.c[8], c8, sizeof(c8));
	float c9[4] = { fFlare[0], fFlare[1], fFlare[2], 0.0f }; memcpy(g.c[9], c9, sizeof(c9));
	g.nlights = pk.nlights;
	for (int i = 0; i < pk.nlights && i < 16; ++i) { g.lights[i][0] = 1.25f * pk.lights[i].x; g.lights[i][1] = 1.25f * pk.lights[i].y - 20.0f; g.lights[i][2] = pk.lights[i].i; g.lights[i][3] = pk.lights[i].rel; }
	FillLightColors(pk, g);      // v24t
	// v24t: el pipeline de Guile pinta las luces mas fuertes que el generico (x1,4 y radio de la valla): los poderes con color propio
	// (calibrados para el generico) se atenuan aqui (x0,55; v24u: el resplandor ya no lava el propio efecto) para no quemar; el Hadouken (azul, w = 0) queda como en la v24d aprobada.
	for (int i = 0; i < pk.nlights && i < 16; ++i) if (g.lcol[i][3] > 0.5f) { g.lights[i][2] *= 0.55f; g.lights[i][3] *= 0.55f; }
	for (int r = 0; r < 256; ++r) { int rr = r < 224 ? r : 223; g.rows[r][0] = pk.s2_row[rr]; g.rows[r][1] = rr < (int)LightRowSpeed.size() ? LightRowSpeed[rr] : 1.0f; }
	if (pLightLog) {      // cuadro, fila 100, formula v24 (vieja), x OBJ cupula / deriva, tramos de filas con el mismo desplazamiento
		float camOld = pk.s2_row[200] - 43.0f, uOld = 90.0f + 0.7552f * 192.0f + 0.7526f * (camOld - 192.0f);
		fprintf(pLightLog, "%u %.0f %.3f %d %d |", (unsigned)nCurrentFrame, pk.s2_row[100], uOld, pk.hidden_x[0], pk.hidden_x[1]);
		for (int r = 0; r < 224; ) { int e = r; while (e + 1 < 224 && pk.s2_row[e + 1] == pk.s2_row[r]) ++e; fprintf(pLightLog, " %d-%d:%.0f", r, e, pk.s2_row[r]); r = e + 1; }
		fputc('\n', pLightLog); fflush(pLightLog);
	}
}

// 0041: solo presentacion. No altera iRanked, GGPO, entradas ni estado de juego.
bool RankedSession()
{
    static bool checked=false,refuse=false;
    if(checked)return refuse;
    checked=true;
    const char* raw=GetCommandLineA();
    const std::string cmd=raw ? raw : "";
    sf2hd_session::Session session=sf2hd_session::parse(cmd);
    const bool allowed=sf2hd_session::allow(Setting("SF2HD_ALLOW_RANKED","allow_ranked","0"));
    refuse=session.refuse && !allowed;
    Log(NULL,("sf2hd: linea de comandos completa: "+cmd).c_str());
    std::string info="sf2hd: sesion modo="+session.mode+" juego="+session.game+
        " puerto="+std::to_string(session.port)+" puerto_remoto="+std::to_string(session.remote_port)+
        " delay="+std::to_string(session.delay)+" ranked="+std::to_string(session.ranked)+
        " campos_leidos="+std::to_string(session.read)+" campos_totales="+std::to_string(session.fields)+
        " valido="+(session.valid ? "1" : "0")+" motivo="+session.reason+
        " allow_ranked="+(allowed ? "1" : "0")+" rechazo_hd="+(refuse ? "1" : "0");
    Log(NULL,info.c_str());
    if(session.refuse)Log(NULL,allowed ?
        "sf2hd: sesion ranked detectada (o ilegible); HD PERMITIDO por allow_ranked=1" :
        "sf2hd: sesion ranked detectada (o ilegible); presentacion HD rechazada; allow_ranked=0");
    return refuse;
}

// v25e: pantalla de carga. Avance = suma ponderada de fases, cada una medida por lo que de verdad se ha cargado.
float LoadFraction(const wchar_t** label)
{
	auto part = [](int d, int t) { return t > 0 ? (d >= t ? 1.0f : float(d) / float(t)) : 0.0f; };
	float l = part(nLoadLightDone, nLoadLightTotal), p = part(nLoadPackDone, nLoadPackTotal), g = part(nLoadGpuDone, nLoadGpuTotal);
	long long cs = nLoadCatSize.load(); float c = cs > 0 ? float(double(nLoadCatBytes.load()) / double(cs)) : 0.0f; if (c > 1.0f) c = 1.0f;
	if (label) *label = SfT(l < 1.0f ? SFT_CARGA_LUZ : (c < 1.0f ? SFT_CARGA_CATALOGO : (p < 1.0f ? SFT_CARGA_PANTALLAS : SFT_CARGA_TEXTURAS)));
	return 0.45f * l + 0.12f * c + 0.23f * p + 0.20f * g;
}
// Escenario forzado (modo debug del lanzador o JUGAR-*-TEST.bat): variable SF2HD_ESCENARIO, la que lee forzar-escenario.lua.
int LoadDebugStage() { const char* s = getenv("SF2HD_ESCENARIO"); if (!s || !*s) return -1; int v = atoi(s); return v >= 0 && v <= 14 ? v : -1; }		// 12 auto, 13 barriles, 14 tambores
const wchar_t* LoadTag()
{
	static const wchar_t* names[12] = { L"RYU", L"E. HONDA", L"BLANKA", L"GUILE", L"KEN", L"CHUN-LI", L"ZANGIEF", L"DHALSIM", L"M. BISON", L"SAGAT", L"BALROG", L"VEGA" };
	static wchar_t tag[96]; int s = LoadDebugStage(); if (s < 0) return Sf2hdVersusOn() ? SfT(SFT_ETIQUETA_VERSUS) : NULL;
	if (s >= 12) _snwprintf(tag, 95, SfT(SFT_ETIQUETA_BONUS), SfT((SfTxt)(SFT_BONUS_AUTO + s - 12))); else _snwprintf(tag, 95, SfT(SFT_ETIQUETA_DEBUG), names[s]); tag[95] = 0; return tag;
}
const char* LoadBackground()
{
	static char path[96]; int s = LoadDebugStage();
	if (s >= 0) { _snprintf(path, 95, "sf2hd/lanzador/escenarios/escenario-%02d.jpg", s); path[95] = 0; if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return path; }
	return "sf2hd/lanzador/fondo-carga.jpg";
}
bool LoadingScreenWanted()
{
	return Cps == 1 && strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce") == 0 && atoi(Setting("SF2HD_LOADING_SCREEN", "loading_screen", "1").c_str()) != 0;
}

void Initialise()
{
	bInitialised = true;
	bRanked = RankedSession();
	bEnabled = atoi(Setting("SF2HD_ENABLED", "enabled", "1").c_str()) != 0;
	bVerify = atoi(Setting("SF2HD_VERIFY", "verify", "0").c_str()) != 0;
	bSplit = atoi(Setting("SF2HD_SPLIT", "split", "0").c_str()) != 0;
	nView = atoi(Setting("SF2HD_VIEW", "view", "0").c_str()); if (nView < 0 || nView > 2) nView = 0;
	// v24c: menu de opciones HD (Alt+F12). Solo presentacion; por defecto todo HD y luz encendida.
	bHdActors = atoi(Setting("SF2HD_HD_ACTORS", "hd_actors", "1").c_str()) != 0;
	bHdStage = atoi(Setting("SF2HD_HD_STAGE", "hd_stage", "1").c_str()) != 0;
	bLightUser = atoi(Setting("SF2HD_LIGHT_ON", "light_on", "1").c_str()) != 0;
	bLightRefl = atoi(Setting("SF2HD_LIGHT_REFLECTIONS", "light_reflections", "1").c_str()) != 0;
	nFadeFrames = atoi(Setting("SF2HD_VIEW_FADE", "view_fade_frames", "24").c_str());
	if (nFadeFrames < 0 || nFadeFrames > 30) nFadeFrames = 24;
	nHdMix = nView == 2 ? 0 : nFadeFrames;
	nZoomMix = nView == 1 ? nFadeFrames : 0;
	fViewZoom=ViewNumber(Setting("SF2HD_VIEW_ZOOM","view_zoom","auto"),0.0f,1.0f,3.0f);
	fViewAnchor=ViewNumber(Setting("SF2HD_VIEW_ANCHOR","view_anchor","0.75"),0.75f,0.0f,1.0f);
	bViewFollow=ViewNumber(Setting("SF2HD_VIEW_FOLLOW","view_follow","1"),1.0f,0.0f,1.0f)!=0;
    nViewFollowLaw=int(ViewNumber(Setting("SF2HD_VIEW_FOLLOW_LAW","view_follow_law","1"),1.0f,0.0f,1.0f));
    fViewFollowAlpha=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_ALPHA","view_follow_alpha","0.0975"),0.0975f,0.000001f,1.0f);
    fViewFollowVmin=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_VMIN","view_follow_vmin","14"),14.0f,0.0f,45.0f);
    fViewSmooth=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_SMOOTH","view_follow_smooth","3"),3.0f,0.0f,120.0f);
    fViewMaxSpeed=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_MAXSPEED","view_follow_maxspeed","2"),2.0f,0.05f,56.0f);
    bViewSubpixel=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_SUBPIXEL","view_follow_subpixel","1"),1.0f,0.0f,1.0f)!=0;

	fViewFollowMargin=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_MARGIN","view_follow_margin","6"),6.0f,0.0f,56.0f);
	fViewFollowGain=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_GAIN","view_follow_gain","0.9"),0.9f,0.0f,3.0f);
	fViewFollowMix=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_MIX","view_follow_mix","0.5"),0.5f,0.0f,1.0f);
	bViewHeadProtect=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_HEAD_PROTECT","view_follow_head_protect","0"),0.0f,0.0f,1.0f)!=0;
	bViewFeetGuard=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_FEET_GUARD","view_follow_feet_guard","1"),1.0f,0.0f,1.0f)!=0;
	fViewFeetMargin=ViewNumber(Setting("SF2HD_VIEW_FOLLOW_FEET_MARGIN","view_follow_feet_margin","6"),6.0f,0.0f,56.0f);

	szDumpDir = Setting("SF2HD_DUMP_DIR", "dump_dir", "");
	nDumpEvery = atoi(Setting("SF2HD_DUMP_EVERY", "dump_every", "0").c_str());
	nDumpFrom = atoi(Setting("SF2HD_DUMP_FROM", "dump_from", "0").c_str());
	nDumpTo = atoi(Setting("SF2HD_DUMP_TO", "dump_to", "2147483647").c_str());
	szStatsFile = Setting("SF2HD_STATS", "stats", "");
	// guard_interp=0 keeps the base guard pose (no x2 in-betweens). SF2HD_GUARD_LAG is a measuring aid only.
	nGuardLag = atoi(Setting("SF2HD_GUARD_INTERP", "guard_interp", "1").c_str()) != 0 ? atoi(Setting("SF2HD_GUARD_LAG", "guard_lag_diagnostic", "3").c_str()) : -1;
	{ std::string log = Setting("SF2HD_GUARD_LOG", "guard_log", ""); if (!log.empty()) pGuardLog = fopen(log.c_str(), "wb"); }
	InitializeCriticalSection(&LogLock); bLogLock = true;
	if (bRanked) return;
	// v25e: pantalla de carga solo en sf2ce, con la salida DirectX9 Alt y si no se ha apagado (loading_screen=0 en sf2hd.ini)
	const bool screen = LoadingScreenWanted() && Sf2hdLoadingAvailable() != 0;

	std::string pack = Setting("SF2HD_COMBAT_PACK", "combat_pack", "sf2hd/combat/combat-manifest.json");
	LARGE_INTEGER t0, t1, freq; QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
	// v24p2: aviso en el titulo de la ventana mientras se prepara el arte (que no parezca colgado) y tiempos de cada fase en el registro
	char oldTitle[256] = ""; if (hScrnWnd) { GetWindowTextA(hScrnWnd, oldTitle, sizeof(oldTitle)); SetWindowTextW(hScrnWnd, SfT(SFT_VENTANA_CARGANDO)); }
	{ const char* mp = getenv("SF2HD_MEM_REPORT"); if (mp && *mp && !pMemReport) { pMemReport = fopen(mp, "w"); const char* me = getenv("SF2HD_MEM_EVERY"); if (me && atoi(me) > 0) nMemEvery = atoi(me); } }      // v25g
	auto phase = [&](const char* what) { LARGE_INTEGER t; QueryPerformanceCounter(&t); char line[200];
		PROCESS_MEMORY_COUNTERS_EX pm; memset(&pm, 0, sizeof(pm)); GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm));      // v25g: memoria de cada fase
		_snprintf(line, sizeof(line), "sf2hd: arranque: %s a los %.0f ms (memoria privada %.1f MB)", what, double(t.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart), double(pm.PrivateUsage) / 1048576.0); line[sizeof(line) - 1] = 0; Log(NULL, line); };
	// v25e: la carga de siempre, sin cambios, en una funcion; con pantalla de carga corre en un hilo aparte mientras este hilo dibuja
	// el avance (el emulador sigue detenido en este mismo cuadro, como antes). Sin pantalla (otra salida de video) corre aqui mismo.
	auto work = [&]() {
	sf2hd::host_api host; host.read_file = ReadFile; host.load_rgba = LoadRgba; host.log = Log; host.image_size = ImageSize; host.worker_begin = WorkerBegin;
	host.read_blob = ReadBlob;			// v23c: .sf2hdpak
	host.read_range = ReadRange;		// v25v: base de un alterno cuando no esta en memoria
	host.progress = [](void*, int done, int total) { nLoadPackTotal = total; nLoadPackDone = done; };      // v25e: avance real
	sf2hd::compositor* loaded = new sf2hd::compositor();
	// preload=fight (default): only the two fighters and the stage of the current match are kept decoded; they are
	// read from work RAM at the VS screen and decoded on a separate thread. preload=all: everything listed, at start
	// (the behaviour up to V7). preload=sync: per fight but decoded inside the hook (deterministic test runs only).
	{ std::string mode = Setting("SF2HD_PRELOAD", "preload", "fight");
	  loaded->set_residency(host, mode == "all" ? sf2hd::RESIDENCY_ALL : (mode == "sync" ? sf2hd::RESIDENCY_FIGHT_SYNC : sf2hd::RESIDENCY_FIGHT)); }
	loaded->set_lazy_screens(atoi(Setting("SF2HD_LAZY_SCREENS", "lazy_screens", "1").c_str()) != 0);      // v25v: 0 = titulo, Continue, ranking y creditos siempre en memoria
	loaded->set_prune(atoi(Setting("SF2HD_PRUNE", "prune", "1").c_str()) != 0);      // v25g: 0 = cargar tambien los dibujos sustituidos (como la v25f)
	bGpuStore = atoi(Setting("SF2HD_GPU_STORE", "gpu_store", "0").c_str()) != 0; if (bGpuStore) loaded->store_enable(true);      // v25y FASE 3: apagado de fabrica
	bGpuCompose = bGpuStore && atoi(Setting("SF2HD_GPU_COMPOSE", "gpu_compose", "0").c_str()) != 0; bGpuCheck = bGpuStore && getenv("SF2HD_GPU_VERIFY") != NULL;      // v25y FASE 4: apagado de fabrica; exige gpu_store=1
	// v23c (presentation only, cache policy): early_load=1 starts loading each fighter when its player confirms and the CPU rival
	// from the stage; pak=1 reads the art from sf2hd/paks/*.sf2hdpak (index pak_index) with the loose PNG as fallback.
	// early_load=0 / pak=0 restore the v23b behaviour (for comparison).
	loaded->set_early_load(atoi(Setting("SF2HD_EARLY_LOAD", "early_load", "1").c_str()) != 0);
	// v23d (presentation only): mirror_fix=1 gives a drawing claimed by both actors of a mirror match to its owner (colour set, else nearest) and lets the other look again.
	// v23d (presentation only): stage_screens=1 opens the scene context on screens that draw a stage (ranking).
	// v23d (presentation only): edge_optional=1 lets a fighter drawing cut by the screen edge (tiles the game does not emit) match its full signature.
	loaded->set_edge_optional(atoi(Setting("SF2HD_EDGE_OPTIONAL", "edge_optional", "1").c_str()) != 0);
	loaded->set_stage_screens(atoi(Setting("SF2HD_STAGE_SCREENS", "stage_screens", "1").c_str()) != 0);
	loaded->set_mirror_fix(atoi(Setting("SF2HD_MIRROR_FIX", "mirror_fix", "1").c_str()) != 0);
	// v24 LUZ (prueba): light_pack=sf2hd/<paquete>/luz.json activa el escenario por capas iluminado en la GPU (solo con el
	// blitter DirectX9 Alt). light_maps=<index.json>[;...] anade mapas de normales de luchadores. Sin light_pack = v23J.
	LoadLight(); phase("luz apuntada");
	if (nLoadLightTotal <= 0 || nLoadLightDone < nLoadLightTotal) { nLoadLightTotal = 1; nLoadLightDone = 1; }      // v25e: fase terminada
	for (auto& c : LightConfigs) if (c->on) loaded->set_light(c);      // v24f: todos los paquetes
	// v23d (presentation only): scene_majority=1 paints the majority variant of a stage animation in the frames where the game has
	// rewritten only part of its tiles (scene_majority_pct = threshold, default 60; scene_majority_single_pct for single-variant groups, default 85). scene_majority=0 restores the v23c behaviour.
	loaded->set_scene_majority(atoi(Setting("SF2HD_SCENE_MAJORITY", "scene_majority", "1").c_str()) != 0 ? atoi(Setting("SF2HD_SCENE_MAJORITY_PCT", "scene_majority_pct", "60").c_str()) : 0,
		atoi(Setting("SF2HD_SCENE_MAJORITY_SINGLE_PCT", "scene_majority_single_pct", "85").c_str()));
	if (atoi(Setting("SF2HD_PAK", "pak", "1").c_str()) != 0) loaded->use_paks(host, Setting("SF2HD_PAK_INDEX", "pak_index", "sf2hd/paks/paks.idx").c_str());
	// v25v (prototype, off by default): alternate costume computed from the normal drawing (guide + colour tables) where a guide exists.
	if (atoi(Setting("SF2HD_ALT_POR_PROGRAMA", "alt_por_programa", "0").c_str()) != 0) { char t[96]; snprintf(t, sizeof(t), "sf2hd: alt_por_programa: %d dibujos alternativos por guia", loaded->use_guides(host, "sf2hd/guias/guias.txt")); host.log(host.user, t); }
	phase("paks");
	// Several packs may be listed separated by ';' (signatures accumulate)
	bool any = false;
	std::string catalogPath = Setting("SF2HD_CATALOG", "catalog", "sf2hd/catalog-v20.bin");      // v25e: bytes del catalogo para el avance
	{ WIN32_FILE_ATTRIBUTE_DATA fa; if (GetFileAttributesExA(catalogPath.c_str(), GetFileExInfoStandard, &fa)) nLoadCatSize = ((long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow; }
	szLoadTrack = catalogPath.c_str();
	any = loaded->load_catalog(host, catalogPath.c_str(), pack);
	szLoadTrack = nullptr; nLoadCatBytes = nLoadCatSize.load();
	if (!any) for (size_t pos = 0; pos <= pack.size(); ) {
		size_t end = pack.find(';', pos); if (end == std::string::npos) end = pack.size();
		std::string one = pack.substr(pos, end - pos); pos = end + 1;
		if (!one.empty() && loaded->load_pack(host, one.c_str())) any = true;
	}
	if (any) {
		pCompositor = loaded;
		loaded->debug_force_owner_maps(atoi(Setting("SF2HD_FORCE_OWNER", "force_owner", "0").c_str()) != 0);
		HdFrame.resize((size_t)sf2hd::HD_W * sf2hd::HD_H);
		NativeFrame.resize((size_t)sf2hd::NATIVE_W * sf2hd::NATIVE_H);
		Scratch.resize((size_t)sf2hd::NATIVE_W * sf2hd::NATIVE_H * 4);
		std::string log = Setting("SF2HD_CYCLE_LOG", "cycle_log", "");
		if (!log.empty()) {
			pCycleLog = fopen(log.c_str(), "wb");
			// index -> pose key, cycle and drawing, for the validator (tests/cycle_validate.py)
			FILE* f = fopen((log + ".poses.txt").c_str(), "w");
			if (f) { for (int i = 0; i < loaded->pose_count(); i++) fprintf(f, "%d\t%s\t%d\t%s\t%d\n", i, loaded->pose_key(i), loaded->pose_cycle(i), loaded->cycle_id(loaded->pose_cycle(i)), loaded->pose_cycle_drawing(i)); fclose(f); }
		}
	} else {
		delete loaded;				// no art -> the original image is always shown
	}
	phase("catalogo y arte inicial");
	if (nLoadPackTotal <= 0) { nLoadPackTotal = 1; nLoadPackDone = 1; }
	};      // v25e: fin de la carga de siempre (work)
	if (!screen) work();
	else {
		// v25e: el hilo de carga hace exactamente lo mismo; este hilo (el del emulador, que es el del dispositivo D3D) dibuja el avance
		// unas 30 veces por segundo. Despues prepara aqui mismo la luz de la GPU (lo que antes se hacia en el primer cuadro) con su avance.
		std::atomic<bool> fin(false);
		std::thread th([&]() { work(); fin = true; });
		DWORD start = GetTickCount(), peek = start;
		while (!fin.load()) {
			const wchar_t* label;
			Sf2hdLoadingFrame(LoadFraction(&label), label, LoadTag(), LoadBackground());
			for (int i = 0; i < 15 && !fin.load(); ++i) Sleep(2);
			// carga larga (disco muy ocupado): que Windows no marque la ventana como "No responde" (solo mira la cola, no saca mensajes)
			if (GetTickCount() - start > 2000 && GetTickCount() - peek > 250) { MSG m; PeekMessageA(&m, NULL, 0, 0, PM_NOREMOVE); peek = GetTickCount(); }
		}
		th.join();
	}
	if (hScrnWnd) SetWindowTextA(hScrnWnd, oldTitle);
	QueryPerformanceCounter(&t1);
	stats.loadMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
	if (screen) {
		static DWORD lastDraw = 0; lastDraw = GetTickCount();
		Sf2hdLoadingGpu([](int done, int total) { nLoadGpuTotal = total; nLoadGpuDone = done;
			if (GetTickCount() - lastDraw >= 40) { const wchar_t* label; Sf2hdLoadingFrame(LoadFraction(&label), label, LoadTag(), LoadBackground()); lastDraw = GetTickCount(); } });
		nLoadGpuTotal = 1; nLoadGpuDone = 1;
		Sf2hdLoadingFrame(1.0f, SfT(SFT_CARGA_LISTO), LoadTag(), LoadBackground());
		Sf2hdLoadingEnd();
		phase("pantalla de carga cerrada (luz de la GPU preparada)");
	}
}

inline UINT32 Expand(UINT32 value, UINT32 mask)
{
	if (mask == 0) return 0;
	int shift = 0; while (!((mask >> shift) & 1)) shift++;
	UINT32 top = mask >> shift, v = (value & mask) >> shift;
	return (v * 255 + top / 2) / top;
}

UINT32 ToArgb(UINT32 pixel) { return 0xff000000 | (Expand(pixel, nMaskR) << 16) | (Expand(pixel, nMaskG) << 8) | Expand(pixel, nMaskB); }

UINT32 Lut16[0x10000];
UINT32 nLutR = 0, nLutG = 0;

void PrepareFormat()
{
	nMaskR = BurnHighCol(255, 0, 0, 0); nMaskG = BurnHighCol(0, 255, 0, 0); nMaskB = BurnHighCol(0, 0, 255, 0);
	if (nBurnBpp == 2 && (nLutR != nMaskR || nLutG != nMaskG)) {
		for (UINT32 i = 0; i < 0x10000; i++) Lut16[i] = ToArgb(i);
		nLutR = nMaskR; nLutG = nMaskG;
	}
	// A key colour that no palette entry can produce in this frame
	if (nBurnBpp == 2) {
		static UINT8 used[0x10000];
		memset(used, 0, sizeof(used));
		for (INT32 i = 0; i < 0xc00; i++) used[CpsPal[i] & 0xffff] = 1;
		nKey = 0xf81f; while (used[nKey]) nKey = (nKey + 0x9e37) & 0xffff;
	} else {
		nKey = 0x00ff00fe;
		for (bool again = true; again; ) { again = false; for (INT32 i = 0; i < 0xc00; i++) if (CpsPal[i] == nKey) { nKey = (nKey + 0x010203) & 0x00ffffff; again = true; break; } }
	}
}

void Convert(const UINT8* source, INT32 pitch, UINT32* argb, bool keyed, INT32 x0 = 0, INT32 y0 = 0, INT32 x1 = sf2hd::NATIVE_W, INT32 y1 = sf2hd::NATIVE_H)
{
	for (INT32 y = y0; y < y1; y++) {
		UINT32* out = argb + y * sf2hd::NATIVE_W;
		if (nBurnBpp == 2) {
			const UINT16* in = (const UINT16*)(source + y * pitch);
			for (INT32 x = x0; x < x1; x++) out[x] = (keyed && in[x] == nKey) ? 0 : Lut16[in[x]];
		} else {
			const UINT32* in = (const UINT32*)(source + y * pitch);
			for (INT32 x = x0; x < x1; x++) out[x] = (keyed && (in[x] & 0x00ffffff) == nKey) ? 0 : ToArgb(in[x]);
		}
	}
}

bool RenderPlane(void*, int kind, int a, int b, std::uint32_t* argb)
{
	INT32 pitch = sf2hd::NATIVE_W * nBurnBpp;
	if (nBurnBpp == 2) { UINT16* p = (UINT16*)&Scratch[0]; for (INT32 i = 0; i < sf2hd::NATIVE_W * sf2hd::NATIVE_H; i++) p[i] = (UINT16)nKey; }
	else { UINT32* p = (UINT32*)&Scratch[0]; for (INT32 i = 0; i < sf2hd::NATIVE_W * sf2hd::NATIVE_H; i++) p[i] = nKey; }
	if (Sf2hdCps1RenderPlane(kind, a, b, nPlaneDrawMask, &Scratch[0], pitch)) return false;
	Convert(&Scratch[0], pitch, argb, true);
	stats.planes++;
	return true;
}

// Same as RenderPlane() but only the rectangle [x0,x1) x [y0,y1) is cleared, drawn into and converted.
// The caller guarantees that the requested sprites lie inside it (their bounding box, clipped to the screen).
bool RenderPlaneRect(void*, int kind, int a, int b, std::uint32_t* argb, int x0, int y0, int x1, int y1)
{
	INT32 pitch = sf2hd::NATIVE_W * nBurnBpp;
	if (x0 < 0 || y0 < 0 || x1 > sf2hd::NATIVE_W || y1 > sf2hd::NATIVE_H || x0 >= x1 || y0 >= y1) return false;
	for (INT32 y = y0; y < y1; y++) {
		if (nBurnBpp == 2) { UINT16* p = (UINT16*)&Scratch[0] + y * sf2hd::NATIVE_W; for (INT32 x = x0; x < x1; x++) p[x] = (UINT16)nKey; }
		else { UINT32* p = (UINT32*)&Scratch[0] + y * sf2hd::NATIVE_W; for (INT32 x = x0; x < x1; x++) p[x] = nKey; }
	}
	if (Sf2hdCps1RenderPlane(kind, a, b, nPlaneDrawMask, &Scratch[0], pitch)) return false;
	Convert(&Scratch[0], pitch, argb, true, x0, y0, x1, y1);
	stats.planes++;
	return true;
}

UINT8* LayerTilemap[4] = { NULL, NULL, NULL, NULL };
INT32 LayerScroll[4][2];
INT32 Layer2Rows[3];

// Tilemap cell words exactly as stored in graphics RAM (scan order of the CPS1 hardware).
bool TilemapCell(void*, int layer, int col, int row, std::uint16_t& code, std::uint16_t& attr)
{
	if (layer < 1 || layer > 3 || LayerTilemap[layer] == NULL) return false;
	INT32 index;
	if (layer == 1) index = (row & 0x1f) + ((col & 0x3f) << 5) + ((row & 0x20) << 6);
	else if (layer == 2) index = (row & 0x0f) + ((col & 0x3f) << 4) + ((row & 0x30) << 6);
	else index = (row & 0x07) + ((col & 0x3f) << 3) + ((row & 0x38) << 6);
	const UINT16* cell = (const UINT16*)(LayerTilemap[layer] + index * 4);
	code = BURN_ENDIAN_SWAP_INT16(cell[0]); attr = BURN_ENDIAN_SWAP_INT16(cell[1]);
	return true;
}

std::uint32_t PlaneColor(void*, int index)
{
	if (index < 0 || index >= 0xc00) return 0;
	return nBurnBpp == 2 ? Lut16[CpsPal[index ^ 15] & 0xffff] : ToArgb(CpsPal[index ^ 15]);
}

std::uint8_t Ram8(void*, std::uint32_t address)
{
	if ((address & 0xff0000) != 0xff0000 || CpsRamFF == NULL) return 0;
#ifdef LSB_FIRST
	return CpsRamFF[(address & 0xffff) ^ 1];
#else
	return CpsRamFF[address & 0xffff];
#endif
}

void Dump(const char* kind, const UINT32* argb, INT32 width, INT32 height)
{
	char path[1024];
	_snprintf(path, sizeof(path), "%s/%s-%06u.bgra", szDumpDir.c_str(), kind, (unsigned)nCurrentFrame);
	FILE* f = fopen(path, "wb");
	if (f) { INT32 header[2] = { width, height }; fwrite(header, 4, 2, f); fwrite(argb, 4, (size_t)width * height, f); fclose(f); }
}

double ProcessElapsedMs()
{
	FILETIME created, ended, kernel, user, now;
	if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) return -1;
	GetSystemTimeAsFileTime(&now);
	ULARGE_INTEGER a, b; a.LowPart = created.dwLowDateTime; a.HighPart = created.dwHighDateTime;
	b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
	return double(b.QuadPart - a.QuadPart) / 10000.0;
}

// v25g: DESGLOSE DE MEMORIA (solo diagnostico; SF2HD_MEM_REPORT=<archivo csv>, cada SF2HD_MEM_EVERY cuadros, 10 por defecto). Una fila por
// muestra: memoria privada del proceso, espacio de direcciones (privado/mapeado/imagen comprometidos, reservado, mayor hueco libre) y lo que
// ocupa cada parte del arte y de la luz (bytes reservados de sus vectores). No toca nada emulado.
template <class M> static std::uint64_t MapBytes(const M& m, std::set<const void*>& seen) { std::uint64_t b = 0;
	for (auto const& kv : m) if (kv.second && seen.insert(kv.second.get()).second) b += std::uint64_t(kv.second->px.capacity()) * sizeof(kv.second->px[0]); return b; }
void MemReport()
{
	if (!pMemReport || !pCompositor || (nCurrentFrame % unsigned(nMemEvery))) return;
	static bool head = false;
	if (!head) { head = true; fprintf(pMemReport, "cuadro,privada,ws,va_privada,va_mapeada,va_imagen,va_reservada,va_libre,va_hueco_max,arte_luchadores,arte_escenario,arte_pantallas,arte_otros,arte_indices,arte_sustitucion_luz,arte_niveles,catalogo,pak_abierto,"
		"mapas_luchadores,normales_escenario,sustituciones_luz,buferes,texturas,sustituidas,sustituidas_listadas,poses,firmas_vencidas,alternos_base_sustituida,tenidos_bytes,tenidos_n,tenidos_us,tenidos_us_max");
		for (int c = 0; c < 12; ++c) fprintf(pMemReport, ",c%d,c%da", c, c); fputc('\n', pMemReport); }
	PROCESS_MEMORY_COUNTERS_EX pmc; memset(&pmc, 0, sizeof(pmc)); GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc));
	std::uint64_t vp = 0, vm = 0, vi = 0, vr = 0, vf = 0, vmax = 0; MEMORY_BASIC_INFORMATION mi; unsigned char* a = NULL;
	while (VirtualQuery(a, &mi, sizeof(mi)) == sizeof(mi)) { std::uint64_t s = mi.RegionSize;
		if (mi.State == MEM_FREE) { vf += s; if (s > vmax) vmax = s; } else if (mi.State == MEM_RESERVE) vr += s;
		else if (mi.Type == MEM_PRIVATE) vp += s; else if (mi.Type == MEM_MAPPED) vm += s; else vi += s;
		unsigned char* n = (unsigned char*)mi.BaseAddress + mi.RegionSize; if (n <= a) break; a = n; }
	sf2hd::compositor::memory_report r; pCompositor->memory(r);
	std::uint64_t fight = 0; for (int c = 0; c < 16; ++c) fight += r.fighter[c][0] + r.fighter[c][1];
	std::set<const void*> seen; std::uint64_t fm = MapBytes(FighterMaps, seen), sn = 0, so = 0;
	for (auto const& kv : LightOwnNormals) sn += MapBytes(kv.second, seen);
	for (auto const& kv : LightOwnOverrides) so += MapBytes(kv.second, seen);
	std::uint64_t buf = (HdFrame.capacity() + NativeFrame.capacity() + LitAux.capacity() + LitBehind.capacity() + ViewFrame.capacity() + WorldFrame.capacity() + HudPlane.capacity() + NativeWorld.capacity() + NativeHud.capacity()) * 4 + Scratch.capacity();
	fprintf(pMemReport, "%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%d,%d,%llu,%d,%d,%d", (unsigned)nCurrentFrame,
		(unsigned long long)pmc.PrivateUsage, (unsigned long long)pmc.WorkingSetSize, vp, vm, vi, vr, vf, vmax, fight, r.scene, r.screens, r.other, r.overhead, r.ovr, r.lv, r.catalog, r.pak_open,
		fm, sn, so, buf, r.textures, r.superseded, r.superseded_listed, r.poses, r.dead_poses, r.delta_fallback);
	fprintf(pMemReport, ",%llu,%llu,%d,%d", (unsigned long long)r.tint, (unsigned long long)r.tint_n, int(r.tint_ms * 1000), int(r.tint_max * 1000));
	for (int c = 0; c < 12; ++c) fprintf(pMemReport, ",%llu,%llu", r.fighter[c][0], r.fighter[c][1]);
	fputc('\n', pMemReport); fflush(pMemReport);
}

void WriteStats()
{
	if (szStatsFile.empty()) return;
	FILE* f = fopen(szStatsFile.c_str(), "w");
	if (f == NULL) return;
	LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
	double us = 1000000.0 / (double)freq.QuadPart;
	fprintf(f, "postfight_hd_frames=%I64u\ncontinue_hd_frames=%I64u\ngameover_hd_frames=%I64u\ngray_steps_mask=%u\n",stats.postfight,stats.cont,stats.gameover,stats.graySteps);
	fprintf(f, "process_first_content_ms=%.1f\nprocess_first_present_ms=%.1f\n", stats.firstContentMs, stats.firstPresentMs);
	fprintf(f, "frames_drawn=%I64u\nframes_composed=%I64u\nframes_presented_hd=%I64u\nactor_p1_replaced_frames=%I64u\nactor_p2_replaced_frames=%I64u\n", stats.drawn, stats.composed, stats.presented, stats.p1, stats.p2);
	fprintf(f, "planes_rendered=%I64u\nhook_avg_us=%.1f\nhook_max_us=%.1f\n", stats.planes, stats.composed ? (double)stats.ticks * us / (double)stats.composed : 0.0, (double)stats.maxTicks * us);
	fprintf(f, "verify_frames=%I64u\nverify_bad_frames=%I64u\nverify_bad_pixels=%I64u\n", stats.verifyFrames, stats.verifyBad, stats.verifyPixels);
	fprintf(f, "pack_load_ms=%.1f\npack_poses=%d\npack_usable_poses=%d\npack_textures=%d\npack_texture_bytes=%I64u\n", stats.loadMs,
		pCompositor ? pCompositor->pose_count() : 0, pCompositor ? pCompositor->usable_pose_count() : 0, pCompositor ? pCompositor->texture_count() : 0, pCompositor ? (unsigned __int64)pCompositor->texture_bytes() : 0);
	fprintf(f, "actor_frames_split_by_foreign_obj=%I64u\nowner_maps_built=%d\n", stats.split, pCompositor ? pCompositor->owner_map_count() : 0);
	fprintf(f, "scene_regions_loaded=%d\nscene_region_frames=%I64u\n", pCompositor ? pCompositor->scene_region_count() : 0, stats.scene);
	fprintf(f, "scene_props_loaded=%d\nscene_prop_instance_frames=%I64u\n", pCompositor ? pCompositor->scene_prop_count() : 0, stats.props);
	fprintf(f, "scene_majority_regions=%I64u\nscene_majority_frames=%I64u\n", stats.majority, stats.majorityFrames);		// v23d
	fprintf(f, "guard_lag_frames=%d\nguard_phase_actor_frames=%I64u\nguard_intermediate_actor_frames=%I64u\n", (int)nGuardLag, stats.guardPhase, stats.guardInter);
	fprintf(f, "cycles_loaded=%d\ncycle_drawing_actor_frames=%I64u\ncycle_phase_actor_frames=%I64u\ncycle_frame_actor_frames=%I64u\nart_pending_actor_frames=%I64u\n", pCompositor ? pCompositor->cycle_count() : 0, stats.cycleDrawn, stats.cyclePhase, stats.cycleFrames, stats.artPending);
	fprintf(f, "art_resident_bytes=%I64u\nart_resident_peak_bytes=%I64u\nart_listed_bytes=%I64u\nart_resident_textures=%d\nart_idle=%d\n", pCompositor ? (unsigned __int64)pCompositor->resident_bytes() : 0,
		pCompositor ? (unsigned __int64)pCompositor->peak_resident_bytes() : 0, pCompositor ? (unsigned __int64)pCompositor->listed_bytes() : 0, pCompositor ? pCompositor->resident_textures() : 0, pCompositor ? (int)pCompositor->residency_idle() : 1);
	{ int opened = 0, fromPak = 0, fromPng = 0; if (pCompositor) pCompositor->pak_stats(opened, fromPak, fromPng);
	  fprintf(f, "pak_files_read=%d\npak_textures=%d\npng_textures=%d\n", opened, fromPak, fromPng); }      // v23c
	if (bLogLock) EnterCriticalSection(&LogLock);
	fprintf(f, "art_report=%s\n", szResidency.c_str());
	if (bLogLock) LeaveCriticalSection(&LogLock);
	fprintf(f, "frame_buffers_bytes=%u\nburn_bpp=%d\n", (unsigned)(HdFrame.size() * 4 + NativeFrame.size() * 4 + Scratch.size()), nBurnBpp);
#if defined (_WIN32)
	PROCESS_MEMORY_COUNTERS_EX pmc; memset(&pmc, 0, sizeof(pmc));
	if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
		fprintf(f, "process_private_bytes=%u\nprocess_working_set=%u\nprocess_peak_working_set=%u\n", (unsigned)pmc.PrivateUsage, (unsigned)pmc.WorkingSetSize, (unsigned)pmc.PeakWorkingSetSize);
#endif
	fclose(f);
}

}

// v27 globo: describe el cuadro para la escena que sustituye al mapa de la seleccion. Solo lee la RAM y no guarda nada entre cuadros. Devuelve si
// este cuadro puede salir con el globo. El reloj del viaje sale del propio avioncito del juego (objeto FFCBB6): espera 50 cuadros, vuela 3 px
// nativos por cuadro y, ya en destino, la pantalla se queda 61 cuadros antes de apagarse. FF8004 = 0C con FF8008 = 6 es la misma seleccion
// cuando entra un retador a media partida.
static bool GloboState()
{
	auto b = [](unsigned a) { return int(Ram8(NULL, a)); }; auto w = [&](unsigned a) { return b(a) << 8 | b(a + 1); };
	static const short at[12][2] = { { 190, 171 }, { 196, 179 }, { 300, 140 }, { 279, 172 }, { 274, 187 }, { 174, 182 }, { 136, 191 }, { 146, 163 }, { 160, 160 }, { 164, 164 }, { 259, 176 }, { 78, 182 } };		// punto nativo de cada personaje en el mapa del juego
	const int g = w(0xff8000), r = w(0xff8004), m = w(0xff8008), sub = w(0xff800c); const bool people = b(0xff864c) || b(0xff894c), demo = b(0xff82d6) != 0;
	const bool pick = g == 2 && (r == 0 || (r == 12 && m == 6)), between = g == 2 && r == 4 && m <= 2; Globo.on = 0; Globo.wide = nView == 1; Globo.frame = nCurrentFrame; Globo.light = 1;
	Globo.warm = !demo && nView != 2 && (g == 4 || (people && (g == 0 || (g == 2 && (r == 0 || r == 10 || r == 12 || (r == 8 && m >= 12) || (r == 4 && (m < 4 || (m == 18 && sub >= 2))))))));
	if (demo || !people || !(pick || between)) return false;
	for (int i = 0; i < 2; ++i) { const unsigned p = i * 0x300u; Globo.human[i] = b(0xff864c + p) != 0; Globo.cursor[i] = b(0xff864f + p); if (Globo.cursor[i] > 11) Globo.human[i] = 0, Globo.cursor[i] = 0; Globo.chosen[i] = b(0xff866a + p) || b(0xff864d + p);
		Globo.alt[i] = Globo.chosen[i] && b(0xff8672 + p); Globo.gris[i] = pick && !Globo.chosen[i] && (b(i ? 0xffc80a : 0xffc8ca) & 0x80); }		// v30: FFC8C0 y FFC800 son los objetos de los marcos de 1P y 2P; el bit 7 de +0A es su mitad gris (2 cuadros de cada 4)
	if (pick && Globo.chosen[0] && Globo.chosen[1] && Globo.cursor[0] == Globo.cursor[1] && Globo.alt[0] == Globo.alt[1]) Globo.alt[1] ^= 1;		// como en la pantalla de VS
	Globo.pick = pick;
	Globo.beaten = 0; for (int i = 0; i < 12; ++i) if (b(0xff89dd + i) == 1) Globo.beaten |= 1u << i;
	const int from = b(0xffcc36), to = b(0xffcc37); Globo.phase = pick ? 0 : 1; Globo.from = between ? b(0xff89db) : -1; Globo.to = between ? b(0xff89bf) : -1; if (Globo.from > 11) Globo.from = -1; if (Globo.to > 11) Globo.to = -1; Globo.t = between ? -float(b(0xff8013)) : 0; Globo.fly = Globo.end = 0;
	const int step = w(0xffdd9e); const bool known = pick ? step == 0x402 || step == 0x404 || step == 0x600 : w(0xffcc3a) != 0 || (from == to && b(0xff8013) == 0);		// ya se sabe la pareja
	if (known && from < 12 && to < 12) {
		const float x0 = at[from][0], y0 = at[from][1], x1 = at[to][0], y1 = at[to][1], x = float(short(w(0xffcbbc))), y = float(short(w(0xffcbc0)));
		const bool plane = from != to; const float n = plane ? sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)) / 3 : 0, wait = plane ? 50.0f : 0; const int st = b(0xffcbb8), done = b(0xffcbb9);
		Globo.phase = 2; Globo.from = from; Globo.to = to; Globo.fly = n; Globo.end = wait + n + 61;
		if (plane && (!w(0xffcc3a) || st == 0)) Globo.t = w(0xffcc3a) ? 50.0f - b(0xffcbd4) : 0;
		else if (plane && !done) { const float p = sqrtf((x - x0) * (x - x0) + (y - y0) * (y - y0)) / 3; Globo.t = 50 + (p < n ? p : n); }
		else if (pick) Globo.t = wait + n + (step == 0x402 ? 0 : 1 + 60 - b(0xffdda7)); else { const int left = b(0xff8013); Globo.t = wait + n + (left || sub == 4 ? 60 - left : 0); }		// en el cuadro de llegada la cuenta aun no ha empezado
	}
	return bGloboReady;
}

// Called by the CPS driver right after it has drawn a frame into pBurnDraw.
// v25j retador: por que el cuadro no sale en HD (0 = sale). Solo diagnostico: no decide nada.
static int nSkipWhy = 0;
// v30: apunta el color de los Hadouken mientras vuelan; al chocar, la ROM suelta la ranura sin dejar dicho si era azul (ver hadouken_rojo en core/sf2hd_fx.h).
// Se llama en cada cuadro emulado, tambien en los que el rollback recalcula sin dibujar. Solo lee la RAM; no forma parte del estado de la partida.
static unsigned nProyAzules = 0, nProyViejas = 0;
static sf2hd::fx::notas ProyNotas;      // v30h: en que cuadro revento cada proyectil
void Sf2hdProyectiles(const unsigned char* ram)
{
	if (ram == NULL) return;
	sf2hd::fx::apuntar([ram](unsigned a) { return int(ram[(a & 0xffff) ^ 1]); }, ProyNotas);
	for (int k = 0; k < 8; k++) {
		const unsigned s = 0x98b6u - unsigned(k) * 0xc0u; if (!ram[s ^ 1]) continue;
		const unsigned dueno = (unsigned(ram[(s + 0x26) ^ 1]) << 8) | ram[(s + 0x27) ^ 1]; if (dueno != 0x83be && dueno != 0x86be) continue;
		if (ram[(s + 0x13) ^ 1] == 1) nProyAzules &= ~(1u << k); else nProyAzules |= 1u << k;
		nProyViejas &= ~(1u << k);
		for (int j = 0; j < 8; j++) { const unsigned q = 0x98b6u - unsigned(j) * 0xc0u; if (j != k && !ram[q ^ 1] && ((unsigned(ram[(q + 0x26) ^ 1]) << 8) | ram[(q + 0x27) ^ 1]) == dueno) nProyViejas |= 1u << j; }
	}
}

void Sf2hdFrameHook()
{
	++drawSerial; nSkipWhy = 1; nPaso = nSaltados; nSaltados = 0;
	bFrameValid = false; bViewValid = false; bWideFrame = false; bGpuLightValid = false; bGloboFrame = false; Globo.on = 0;
	fFrameAnchor=fViewAnchor;fFollowHeight=0;fFollowHead=224;nFollowActor=-1;
	fFollowLowHeight=0;fFollowFeet=0;fFollowRenderY=0;nFollowCount=0; // 0038d: desde cero CADA cuadro
	if (pBurnDraw == NULL || Cps != 1) return;
	if (!bInitialised) Initialise();
	nSkipWhy = !bEnabled ? 2 : bRanked ? 3 : 4;
	if (!bEnabled || bRanked || pCompositor == NULL) {Sf2hdResetCamera();return;}
	nSkipWhy = 5;
	if (nBurnBpp != 2 && nBurnBpp != 4) return;
	if (strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce") != 0) return;

	// v24c, SOLO PRUEBAS: SF2HD_TEST_MENU="cuadro:p|f|l|v,..." cambia personajes/fondos/luz/vista en esos cuadros (como el menu, sin
	// guardar en el ini) y SF2HD_TEST_MENU_OPEN="a-b" muestra el menu en ese tramo. Preferencias de presentacion, no estado.
	{ static const char* ms = getenv("SF2HD_TEST_MENU"); static const char* mo = getenv("SF2HD_TEST_MENU_OPEN");
	  if (ms) for (const char* p = ms; *p; ) { int fr = atoi(p); const char* c = strchr(p, ':'); if (!c) break;
		if (fr == (int)nCurrentFrame) { if (c[1] == 'p') bHdActors = !bHdActors; else if (c[1] == 'f') bHdStage = !bHdStage; else if (c[1] == 'l') bLightUser = !bLightUser; else if (c[1] == 'v') { nView = (nView + 1) % 3; bViewValid = false; } }
		const char* nx = strchr(c, ','); if (!nx) break; p = nx + 1; }
	  if (mo) { int a = atoi(mo); const char* d = strchr(mo, '-'); int b = d ? atoi(d + 1) : a; bMenuOpen = (int)nCurrentFrame >= a && (int)nCurrentFrame <= b; } }
	double perfHook=Sf2hdPerfNow(),perfPhase=0;
	LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
	stats.drawn++;

	sf2hd::frame_source source;
	const UINT16* list = NULL; INT32 count = 0, order[4];
	nSkipWhy = 6; if (Sf2hdCps1ObjList(&list, &count) || count > 0x100) return;
	nSkipWhy = 7; if (Sf2hdCps1LayerInfo(order, &nPlaneDrawMask)) return;

	for (INT32 i = 0; i < count; i++) {
		sf2hd::obj_entry& o = ObjList[i];
		o.x = BURN_ENDIAN_SWAP_INT16(list[i * 4 + 0]); o.y = BURN_ENDIAN_SWAP_INT16(list[i * 4 + 1]);
		o.code = BURN_ENDIAN_SWAP_INT16(list[i * 4 + 2]); o.attr = BURN_ENDIAN_SWAP_INT16(list[i * 4 + 3]);
		o.mapped = GfxRomBankMapper(GFXTYPE_SPRITES, o.code);
	}

	// Logical palette (page * 0x200 + row * 16 + pen) from the source words latched by
	// CpsPalUpdate(), following the same page walk. Pages that are not enabled are
	// reported as not valid, so anything that depends on them falls back to the original.
	{
		const UINT16* ram = Sf2hdCpsPalSrc();
		const UINT16* start = ram;
		INT32 ctrl = CpsReg[nCpsPalCtrlReg];
		nPaletteValid = 0;
		for (INT32 page = 0; page < 6; page++) {
			if (ctrl & (1 << page)) {
				for (INT32 offset = 0; offset < 0x200; offset++) PaletteRaw[page * 0x200 + offset] = BURN_ENDIAN_SWAP_INT16(*ram++);
				nPaletteValid |= 1 << page;
			} else if (ram != start) {
				ram += 0x200;
			}
		}
		// Cross-check the sprite page against the palette the driver really draws with.
		if (nPaletteValid & 1) {
			for (INT32 i = 0; i < 0x200; i++) {
				UINT32 c = sf2hd::cps1_rgb888(PaletteRaw[i]);
				if (BurnHighCol((c >> 16) & 255, (c >> 8) & 255, c & 255, 0) != CpsPal[i ^ 15]) { nPaletteValid &= ~1U; break; }
			}
		}
	}

	PrepareFormat();
	// The native frame in ARGB is only needed by diagnostics (self-check, split screen, dumps)
	bool bNeedNative = bVerify || bSplit || !szDumpDir.empty() || stats.firstContentMs < 0 || nView == 2 || nHdMix < nFadeFrames;
	// v26b: vista ORIGINAL fija (SIN HD en el menu): no se compone el HD ni se carga su arte; al volver al HD se retoma en el cuadro siguiente
	const bool bPlain = nView == 2 && (nFadeFrames == 0 || nHdMix == 0) && nZoomMix == 0 && !bVerify && !bSplit;
	if (bNeedNative) Convert(pBurnDraw, nBurnPitch, &NativeFrame[0], false);
	if (stats.firstContentMs < 0) { int lit = 0; for (size_t i = 0; i < NativeFrame.size(); ++i) {
		UINT32 c = NativeFrame[i]; lit += (((c >> 16) & 255) > 16 || ((c >> 8) & 255) > 16 || (c & 255) > 16);
		if (lit >= 32) { stats.firstContentMs = ProcessElapsedMs(); break; }
	} }


	source.objs = ObjList; source.obj_count = count;
	if (pLightLog && getenv("SF2HD_LIGHT_LOG_OBJS")) {      // v24t: diagnostico, OBJ del cuadro (codigo:atributo:x:y)
		fprintf(pLightLog, "%u objs", (unsigned)nCurrentFrame);
		for (INT32 i = 0; i < count; ++i) fprintf(pLightLog, " %x:%x:%d:%d", ObjList[i].code, ObjList[i].attr, ObjList[i].x & 511, ObjList[i].y & 511);
		fputc('\n', pLightLog); }
	if (pLightLog && getenv("SF2HD_LIGHT_LOG_RAM")) {      // v24t: diagnostico, 256 bytes de cada jugador (bases 0xFF83BE / 0xFF86BE)
		for (int pl = 0; pl < 2; ++pl) { fprintf(pLightLog, "%u ram%d ", (unsigned)nCurrentFrame, pl + 1);
			for (unsigned a = 0; a < 256; ++a) fprintf(pLightLog, "%02x", (unsigned)Ram8(NULL, (pl ? 0xff86beu : 0xff83beu) + a));
			fputc('\n', pLightLog); } }
	source.palette_raw = PaletteRaw; source.palette_valid_pages = nPaletteValid;
	for (INT32 i = 0; i < 4; i++) source.layer_order[i] = order[i];
	source.backdrop_argb = nBurnBpp == 2 ? Lut16[CpsPal[0xbff ^ 15] & 0xffff] : ToArgb(CpsPal[0xbff ^ 15]);
	source.native_argb = bNeedNative ? &NativeFrame[0] : NULL;
	Sf2hdProyectiles(CpsRamFF); source.proy_azules = nProyAzules; source.proy_viejas = nProyViejas; source.proy_notas = &ProyNotas;
	source.ram8 = Ram8; source.render_plane = RenderPlane; source.render_plane_rect = RenderPlaneRect;
	source.tilemap_cell = TilemapCell; source.plane_color = PlaneColor;
	source.guard_lag_frames = nGuardLag;
	// Newer sprite lists (the ones that will be shown 1 and 2 frames from now), read-only
	if (nGuardLag >= 0) for (INT32 k = 0; k < 2; k++) {
		INT32 n = 0;
		if (Sf2hdCps1ObjListAhead(k + 1, ObjNewerRaw, &n) || n > 0x100) continue;
		for (INT32 i = 0; i < n; i++) {
			sf2hd::obj_entry& o = ObjNewer[k][i];
			o.x = BURN_ENDIAN_SWAP_INT16(ObjNewerRaw[i * 4 + 0]); o.y = BURN_ENDIAN_SWAP_INT16(ObjNewerRaw[i * 4 + 1]);
			o.code = BURN_ENDIAN_SWAP_INT16(ObjNewerRaw[i * 4 + 2]); o.attr = BURN_ENDIAN_SWAP_INT16(ObjNewerRaw[i * 4 + 3]);
			o.mapped = GfxRomBankMapper(GFXTYPE_SPRITES, o.code);
		}
		source.newer_objs[k] = ObjNewer[k]; source.newer_obj_count[k] = n;
	}
	source.guard_debug = pGuardLog != NULL;
	for (INT32 layer = 1; layer <= 3; layer++) {
		static const INT32 period[4] = { 0, 512, 1024, 2048 };
		INT32 sx = 0, sy = 0, start = 0; UINT16* rows = NULL;
		LayerTilemap[layer] = NULL;
		if (Sf2hdCps1LayerGeometry(layer, &sx, &sy, &LayerTilemap[layer], &rows, &start) == 0) {
			source.layers[layer].enabled = (nPlaneDrawMask & (1 << layer)) != 0;
			source.layers[layer].scroll_x = sx; source.layers[layer].scroll_y = sy;
			source.layers[layer].rowscroll = rows; source.layers[layer].rowscroll_start = start;
			source.layers[layer].period = period[layer];
			LayerScroll[layer][0] = sx; LayerScroll[layer][1] = sy;
			if (layer == 2) for (INT32 n = 0; n < 3; n++) Layer2Rows[n] = rows ? (INT32)rows[(start + n * 111) & 0x3ff] : 0;
		}
	}

	// Which art must be in memory (the two fighters and the stage read from work RAM). Presentation policy only.
	if (!bPlain) pCompositor->update_residency(source);
	if (!bPlain) LightResidencyTick();      // v24p: datos de luz de la pelea vigente
	MemReport();      // v25g: solo diagnostico
	if (pCycleLog) { static int written = -1; if (written != pCompositor->pose_count()) {
		written = pCompositor->pose_count(); std::string log = Setting("SF2HD_CYCLE_LOG", "cycle_log", "");
		FILE* f = fopen((log + ".poses.txt").c_str(), "w");
		if (f) { for (int i = 0; i < written; ++i) fprintf(f, "%d\t%s\t%d\t%s\t%d\n", i, pCompositor->pose_key(i), pCompositor->pose_cycle(i), pCompositor->cycle_id(pCompositor->pose_cycle(i)), pCompositor->pose_cycle_drawing(i)); fclose(f); }
	} }

	sf2hd::frame_result result;

    // 0038f: en16:9 mundo+HUD se reconocen UNA vez. El cuadro completo
    // solo se calcula si una herramienta lo solicita. Ruta4:3 intacta.
    bool dumpFrame=!szDumpDir.empty() && nDumpEvery>0 && int(nCurrentFrame)>=nDumpFrom && int(nCurrentFrame)<=nDumpTo && nCurrentFrame%nDumpEvery==0;
    auto read16=[&](unsigned a){return (int(Ram8(NULL,a))<<8)|Ram8(NULL,a+1);};
    int vg=read16(0xff8000),vr=read16(0xff8004),vm=read16(0xff8008),vs=read16(0xff800c);
    // v25j: pelea congelada bajo "HERE COMES A NEW CHALLENGER" (FF8004 = 0x0C, FF8008 0..4): mismo encuadre que la pelea. Con las dos
    // vidas > 0; en los retratos de derrota la del que perdio vale -1 y se quedan en 4:3 como antes de pulsar START.
    auto alive=[&](unsigned a){int v=short(read16(a));return v>0 && v<=200;};
    const bool arcade=!Ram8(NULL, 0xff82d6);      // v27: la presentacion (titulo, historia) usa los mismos numeros de estado que una partida; en ella nunca hay pelea con g==2
    bool frozenFight=arcade && vg==2 && vr==12 && vm<=4 && alive(0xff83e8) && alive(0xff86e8); if(frozenFight) vr=4;
    viewContext=unsigned(vg) | (unsigned(vr)<<8) | (unsigned(read16(0xffdd5e))<<16);
    viewContext^=unsigned(Ram8(NULL,0xff864f))*0x10201u ^ unsigned(Ram8(NULL,0xff894f))*0x40103u;
    if(vm==8)viewContext^=0x80000000u; // ROUND/FIGHT -> pelea: reinicio de pantalla

    int vw=Ram8(NULL,0xff864f); bool wonFade=arcade && vg==2 && vr==6 && (vm==0 || vm==2) && vs==0 && vw<12 && vw!=2 && vw!=3 && vw!=4 && vw!=6; // v25s: fundido de la ultima pelea ganada (finales sin prologo)
    bool viewFight=(arcade && vg==2 && vr==4 && ((vm==8 && vs==4)||(vm==10 && vs==0)||vm==12||vm==14||vm==16||(vm==18 && vs<=4))) || (arcade && vg==2 && vr==8 && vm<=2) /* v25f: fundido al perder */ || (vg==10 && vr==2 && vm==2 && (vs==4 || vs==6)) || (vg==12 && vr==2 && vm==0) || frozenFight || wonFade;
    bool planeReady=(nView==1 || (nFadeFrames>0 && nZoomMix>1)) && viewFight;
    if(planeReady) {WorldFrame.resize(HdFrame.size());HudPlane.resize(HdFrame.size());source.view_plane=1;source.view_hud=HudPlane.data();source.view_hud_rows=HudRows;}
    // v24 LUZ: solo en las vistas limpias (HD 4:3 o 16:9 sin fundido entre vistas) y con el blitter listo.
    bool viewClean = nFadeFrames == 0 ? nView != 2 : (nHdMix == nFadeFrames && (nZoomMix == 0 || nZoomMix == nFadeFrames));
    bool litWant = LightAnyOn() && nSf2hdLightGpuReady && viewClean && !bSplit && bLightUser && bHdStage;
    const bool stageReady = LightStageReady(); bool litOn = litWant && stageReady;      // v25y carga-rapida: sin las sustituciones del escenario, el cuadro sale como con la luz apagada
    // v24p: con la luz encendida, el original de cada textura de escena sustituida no hace falta en memoria (lo suelta el nucleo)
    // v25y carga-rapida: 2 = luz lista (los originales sobran); 1 = las sustituciones llegan enseguida de la cache (no se piden los originales; un segundo de plazo);
    // 0 = se cargan los originales: luz apagada, o las sustituciones tardan (hay que decodificarlas o el disco esta ocupado) y mientras se ve el HD sin luz.
    { static unsigned lastGen = 0; static int lastMode = -1; const int mode = litOn ? 2 : (litWant && pStageLoader && !pStageLoader->slow && GetTickCount64() - LightWantSince < 1000 ? 1 : 0);
      if (LightSubsGen != lastGen || mode != lastMode) { std::set<std::string> subs, have;
        if (mode) for (int i : LightWantCfgs) for (auto const& r : LightPackRefs[i]) if (r.kind == 0) subs.insert(r.key);
        if (mode == 2) for (auto const& kv : LightOwnOverrides) for (auto const& o : kv.second) have.insert(o.first);
        pCompositor->set_light_substitutes(subs, have); lastGen = LightSubsGen; lastMode = mode; } }
    pCompositor->set_presentation(bHdActors, bHdStage);      // v24c: menu de opciones
    const bool globoWant = GloboState() && viewClean && !bSplit && !bVerify && bHdStage; if (globoWant) source.view_plane = 3;      // v27 globo: si el mapa HD no esta en este cuadro, compose lo trata como un cuadro normal
    const bool litShow = litOn && (nView == 0 || planeReady);      // v27: en 16:9, una pantalla en encuadre 4:3 (prologo de un final) se ensena sin sombreador: el nucleo tiene que pintar tambien el fondo
    if (litShow) { LitAux.resize(size_t(sf2hd::HD_W) * sf2hd::HD_H); source.lit_aux = LitAux.data(); source.lit_packet = &LitPacket;
      if (bLightAnyRefl) { LitBehind.resize(size_t(sf2hd::HD_W) * sf2hd::HD_H); source.lit_behind = LitBehind.data(); } }
    // v25y FASE 4 y 5: pinta la tarjeta solo si nadie va a leer los lienzos de aqui: vista limpia, sin fundido, sin diagnosticos. Con la luz encendida, solo si el cuadro
    // va a salir iluminado (4:3, o 16:9 de una pelea reconocida): las demas combinaciones ensenan el lienzo sin sombreador
    static const bool readers = getenv("SF2HD_HASH_LOG") != NULL, dumpToo = getenv("SF2HD_DUMP_GPU") != NULL;
    bFrameOnGpu = false; source.gpu = bGpuCheck ? sf2hd::GPU_CHECK : (bGpuCompose && (!litOn || nView == 0 || planeReady || globoWant) && !bSplit && !readers && (!dumpFrame || dumpToo) && nView != 2 && (nFadeFrames == 0 || nHdMix == nFadeFrames)) ? sf2hd::GPU_SHOW : sf2hd::GPU_OFF;
    perfPhase=Sf2hdPerfNow();
    bool presented = !bPlain && pCompositor->compose(source, planeReady ? WorldFrame.data() : &HdFrame[0], result);
    source.view_plane=0;source.view_hud=NULL;
    source.lit_aux=NULL;source.lit_packet=NULL;source.lit_behind=NULL;
    bFrameOnGpu = result.on_gpu; if (source.gpu == sf2hd::GPU_SHOW) source.gpu = sf2hd::GPU_OFF;      // v25y FASE 4: solo la composicion principal
    bool litFrame = litShow && presented && LitPacket.valid;
    bGloboFrame = presented && result.map_out; Globo.on = bGloboFrame ? 1 : 0; Globo.light = result.map_out ? float(15 + 2 * result.map_level) / 45.0f : 1.0f;      // v27 globo
    // Si falta arte, el fallback necesita el cuadro nativo ACTUAL. Normal16:9
    // reconocido evita esta conversion; las pantallas sin firmas no pueden
    // reutilizar el NativeFrame del ultimo diagnostico/ORIGINAL.
    if(!presented && !bNeedNative && (nView!=0 || nHdMix<nFadeFrames || nZoomMix>0)) {
        Convert(pBurnDraw,nBurnPitch,NativeFrame.data(),false);
        bNeedNative=true;source.native_argb=NativeFrame.data();
    }

    if(planeReady && (dumpFrame || bSplit)) {sf2hd::frame_result diagnostic;pCompositor->compose(source,HdFrame.data(),diagnostic);}

	Sf2hdPerfMark(0,Sf2hdPerfNow()-perfPhase);
	stats.composed++;
	for (INT32 a = 0; a < 2; a++) {
		stats.cycleDrawn += result.cycle_index[a] >= 0; stats.cyclePhase += result.cycle_tick[a] >= 0; stats.cycleFrames += result.cycle_frame[a] >= 0;
		stats.artPending += result.actor_reason[a] == sf2hd::REASON_ART_PENDING;
	}
	// Diagnostic split screen: left half = original image (x4 nearest), right half = HD, same frame
	if (presented && bSplit) {
		for (INT32 y = 0; y < sf2hd::HD_H; y++) {
			const UINT32* in = &NativeFrame[(y / 4) * sf2hd::NATIVE_W]; UINT32* out = &HdFrame[(size_t)y * sf2hd::HD_W];
			for (INT32 x = 0; x < sf2hd::HD_W / 2; x++) out[x] = in[x / 4];
			out[sf2hd::HD_W / 2 - 1] = out[sf2hd::HD_W / 2] = 0xffff00ff;
		}
	}
	StageDiag(viewFight, presented ? result.scene_regions : 0, litFrame, (unsigned)vg, (unsigned)vr, (unsigned)vm, (unsigned)vs);      // v25y carga-rapida
	nSkipWhy = nView == 2 ? 9 : !presented ? 8 : !(nPaletteValid & 1) ? 10 : 0;
	if (presented) {
		bFrameValid = true; nFrameDriver = nBurnDrvActive; stats.presented++;
		stats.p1 += result.actor_reason[0] == 0; stats.p2 += result.actor_reason[1] == 0;
		stats.split += (result.actor_segments[0] > 1) + (result.actor_segments[1] > 1);
		stats.scene += result.scene_regions; stats.props += result.scene_props;
		// v25d: diagnostico en el sf2hd.log (pocas lineas por sesion): luchador que cae al pixel art en plena pelea con su arte ya cargado
		// (sin firma, paleta, ambiguo o entrelazado), con su lista OBJ, para identificar firmas que falten (p. ej. la llave de Zangief).
		{ static int nNativeLogged = 0; static unsigned nNativeNext = 0; for (int a = 0; a < 2 && nNativeLogged < 24; ++a) { int r = result.actor_reason[a];
			if ((r == sf2hd::REASON_NO_MATCH || r == sf2hd::REASON_PALETTE || r == sf2hd::REASON_AMBIGUOUS || r == sf2hd::REASON_INTERLEAVED) && result.actor_reason[1 - a] == 0 && Ram8(NULL, 0xff8005) == 4 && Ram8(NULL, 0xff8001) == 2 && count > 0 && (unsigned)nCurrentFrame >= nNativeNext) { nNativeNext = (unsigned)nCurrentFrame + 20;      // solo si el OTRO luchador esta en HD (no en transiciones); una linea cada 20 cuadros
				std::string t = "sf2hd: luchador " + std::to_string(a + 1) + " en pixel art: motivo " + std::to_string(r) + ", cuadro " + std::to_string((unsigned)nCurrentFrame) + ", personajes " + std::to_string(Ram8(NULL, 0xff864f)) + " " + std::to_string(Ram8(NULL, 0xff894f)) + ", objs";
				char e[48]; for (INT32 i = 0; i < count; i++) { _snprintf(e, sizeof(e), " %x:%x:%x:%x", ObjList[i].x, ObjList[i].y, ObjList[i].code, ObjList[i].attr); e[sizeof(e) - 1] = 0; t += e; }
				Log(NULL, t.c_str()); ++nNativeLogged; } } }
		stats.majority += result.scene_majority; stats.majorityFrames += result.scene_majority != 0;		// v23d
		stats.postfight += (result.screen_contexts & 1) != 0; stats.cont += (result.screen_contexts & 2) != 0; stats.gameover += (result.screen_contexts & 4) != 0;
		if (result.screen_contexts & 4) stats.graySteps |= 1u << ((result.screen_gray*8+127)/255);
		stats.guardPhase += (result.guard_record[0] >= 0) + (result.guard_record[1] >= 0);
		stats.guardInter += (result.guard_intermediate[0] ? 1 : 0) + (result.guard_intermediate[1] ? 1 : 0);
	}
	QueryPerformanceCounter(&t1);
	unsigned __int64 ticks = (unsigned __int64)(t1.QuadPart - t0.QuadPart);
	stats.ticks += ticks; if (ticks > stats.maxTicks) stats.maxTicks = ticks;

	// Diagnostics (off by default; never used in normal play)
	if (pGuardLog) {
		// frame, recognised pose / guard letter / phase per actor, and work RAM 0xFF8000-0xFF8FFF of this frame
		INT32 head[3] = { (INT32)nCurrentFrame, result.actor_pose[0], result.actor_pose[1] };
		signed char info[16] = { (signed char)result.guard_letter[0], (signed char)result.guard_letter[1], (signed char)result.guard_record[0], (signed char)result.guard_record[1],
			(signed char)result.guard_tick[0], (signed char)result.guard_tick[1], (signed char)result.guard_intermediate[0], (signed char)result.guard_intermediate[1],
			(signed char)(result.actor_reason[0] == 0), (signed char)(result.actor_reason[1] == 0), (signed char)presented, 0,
			(signed char)result.guard_newer[0][0], (signed char)result.guard_newer[1][0], (signed char)result.guard_newer[0][1], (signed char)result.guard_newer[1][1] };
		UINT8 ram[0x1000]; for (INT32 i = 0; i < 0x1000; i++) ram[i] = Ram8(NULL, 0xff8000 + i);
		fwrite(head, 4, 3, pGuardLog); fwrite(info, 1, 16, pGuardLog); fwrite(ram, 1, 0x1000, pGuardLog); fflush(pGuardLog);
	}
	if (pCycleLog) {
		// Same record size as the guard log: frame and recognised poses, 16 diagnostic bytes, work RAM 0xFF8000-0xFF8FFF
		INT32 head[3] = { (INT32)nCurrentFrame, result.actor_pose[0], result.actor_pose[1] };
		signed char info[16] = { (signed char)result.actor_reason[0], (signed char)result.actor_reason[1], (signed char)result.cycle_index[0], (signed char)result.cycle_index[1],
			(signed char)result.cycle_tick[0], (signed char)result.cycle_tick[1], (signed char)result.cycle_frame[0], (signed char)result.cycle_frame[1],
			(signed char)result.guard_letter[0], (signed char)result.guard_letter[1], (signed char)presented, (signed char)(result.scene_regions > 127 ? 127 : result.scene_regions),
			(signed char)result.guard_tick[0], (signed char)result.guard_tick[1], (signed char)result.guard_intermediate[0], (signed char)result.guard_intermediate[1] };
		UINT8 ram[0x1000]; for (INT32 i = 0; i < 0x1000; i++) ram[i] = Ram8(NULL, 0xff8000 + i);
		fwrite(head, 4, 3, pCycleLog); fwrite(info, 1, 16, pCycleLog); fwrite(ram, 1, 0x1000, pCycleLog); fflush(pCycleLog);
	}
	if (bVerify) {
		int different = pCompositor->verify_decomposition(source);
		stats.verifyFrames++;
		if (different != 0) { stats.verifyBad++; stats.verifyPixels += different > 0 ? different : 0; }
	}
	if (!szDumpDir.empty() && nDumpEvery > 0 && (INT32)nCurrentFrame >= nDumpFrom && (INT32)nCurrentFrame <= nDumpTo && (nCurrentFrame % nDumpEvery) == 0) {
		Dump("native", &NativeFrame[0], sf2hd::NATIVE_W, sf2hd::NATIVE_H);
		if (presented) Dump("hd", &HdFrame[0], sf2hd::HD_W, sf2hd::HD_H);
		char line[4096];
		_snprintf(line, sizeof(line), "frame %u presented %d p1 pose %d (%s) reason %d p2 pose %d (%s) reason %d objs %d segs %d %d props %d cycle %d/%d/%d %d/%d/%d regions %d", (unsigned)nCurrentFrame, presented ? 1 : 0,
			result.actor_pose[0], pCompositor->pose_key(result.actor_pose[0]), result.actor_reason[0], result.actor_pose[1], pCompositor->pose_key(result.actor_pose[1]), result.actor_reason[1], (int)count, result.actor_segments[0], result.actor_segments[1], result.scene_props,
			result.cycle_index[0], result.cycle_tick[0], result.cycle_frame[0], result.cycle_index[1], result.cycle_tick[1], result.cycle_frame[1], result.scene_regions);
		line[sizeof(line) - 1] = 0;
		if (result.scene_majority) { size_t n = strlen(line); _snprintf(line + n, sizeof(line) - n, " majority %d", result.scene_majority); line[sizeof(line) - 1] = 0; }      // v23d (diagnostico)
		if (getenv("SF2HD_DUMP_NATIVE") && result.native_n) { size_t n = strlen(line); _snprintf(line + n, sizeof(line) - n, " native");      // v24l: OBJ en nativo (indice:codigo:attr)
			for (int k = 0; k < result.native_n; ++k) { const auto& o = source.objs[result.native_idx[k]]; n = strlen(line); if (n + 20 >= sizeof(line)) break; _snprintf(line + n, sizeof(line) - n, " %d:%x:%x", result.native_idx[k], o.code, o.attr); }
			line[sizeof(line) - 1] = 0; }
		if (result.actor_cut[0] || result.actor_cut[1]) { size_t n = strlen(line); _snprintf(line + n, sizeof(line) - n, " cut %d%d", result.actor_cut[0] ? 1 : 0, result.actor_cut[1] ? 1 : 0); line[sizeof(line) - 1] = 0; }      // v23d fase 4 (diagnostico)
		FILE* f = fopen((szDumpDir + "/frames.txt").c_str(), "a"); if (f) { fprintf(f, "%s\n", line); fclose(f); }
		// v23c (diagnostico de fundidos, solo con SF2HD_DUMP_PALETTES): paginas de paleta vigentes, registro de control, mascara y orden de capas
		if (getenv("SF2HD_DUMP_PALETTES")) { FILE* gf = fopen((szDumpDir + "/pages.txt").c_str(), "a"); if (gf) { fprintf(gf, "%u valid %x ctrl %x mask %x order %d %d %d %d", (unsigned)nCurrentFrame, (unsigned)nPaletteValid, (unsigned)CpsReg[nCpsPalCtrlReg], (unsigned)nPlaneDrawMask, source.layer_order[0], source.layer_order[1], source.layer_order[2], source.layer_order[3]);
			// v23d (diagnostico): por capa, activa y desplazamiento de su mapa en la RAM grafica (0x900000 + x), -1 = sin mapa
			for (int k = 1; k <= 3; k++) fprintf(gf, " l%d %d %x", k, source.layers[k].enabled ? 1 : 0, LayerTilemap[k] ? (unsigned)(LayerTilemap[k] - CpsRam90) : 0xffffffffu);
			fprintf(gf, "\n"); fclose(gf); } }
		if (getenv("SF2HD_DUMP_PALETTES")) { char name[1024]; _snprintf(name,sizeof(name),"%s/palette-%06u.bin",szDumpDir.c_str(),(unsigned)nCurrentFrame); name[sizeof(name)-1]=0; FILE *pf=fopen(name,"wb"); if(pf) { fwrite(PaletteRaw,sizeof(PaletteRaw),1,pf); fclose(pf); } }
		// V20 screen test: the actual logical palette supplied to the compositor (read-only).
		if (Ram8(NULL, 0xff8001) == 2 && Ram8(NULL, 0xff8005) == 10) {
			FILE* pf = fopen((szDumpDir + "/screen-palette.txt").c_str(), "a");
			if (pf) { fprintf(pf, "frame %u valid %u ctrl %x scroll %d %d context %u gray %d raw", (unsigned)nCurrentFrame, (unsigned)nPaletteValid, CpsReg[nCpsPalCtrlReg], source.layers[2].scroll_x, source.layers[2].scroll_y, result.screen_contexts, result.screen_gray);
				for (int i = 0; i < 16; ++i) fprintf(pf, " %04x", PaletteRaw[64*16+i]); fprintf(pf, "\n"); fclose(pf); }
		}
		// hito 19: lista OBJ del cuadro (diagnostico de OBJ de escena): "frame N" y por entrada indice x y codigo atributo
		f = fopen((szDumpDir + "/objs.txt").c_str(), "a");
		if (f) { fprintf(f, "frame %u ctx %02x%02x %02x%02x %02x%02x %02x%02x chars %d %d alt %d %d pres %d %d sel %d %d n %d", (unsigned)nCurrentFrame,
			Ram8(NULL, 0xff8000), Ram8(NULL, 0xff8001), Ram8(NULL, 0xff8004), Ram8(NULL, 0xff8005), Ram8(NULL, 0xff8008), Ram8(NULL, 0xff8009), Ram8(NULL, 0xff800c), Ram8(NULL, 0xff800d),
			Ram8(NULL, 0xff864f), Ram8(NULL, 0xff894f), Ram8(NULL, 0xff8672), Ram8(NULL, 0xff8972), Ram8(NULL, 0xff864c), Ram8(NULL, 0xff894c), Ram8(NULL, 0xff8673), Ram8(NULL, 0xff8973), (int)count); for (INT32 i = 0; i < count; i++) fprintf(f, " %d:%x:%x:%x:%x", i, ObjList[i].x, ObjList[i].y, ObjList[i].code, ObjList[i].attr); fputc('\n', f); fclose(f); }
		// hito 17: origen de la firma de cada actor y sombras (caja opaca original, caja de comandos, entradas, codigo/atributo)
		f = fopen((szDumpDir + "/shadows.txt").c_str(), "a");
		if (f) { fprintf(f, "%u o1 %d %d o2 %d %d n %d", (unsigned)nCurrentFrame, result.actor_origin[0][0], result.actor_origin[0][1], result.actor_origin[1][0], result.actor_origin[1][1], result.shadows);
			for (int k = 0; k < result.shadows; ++k) fprintf(f, " | %d %d %d %d c %d %d %d %d e %d %x %x", result.shadow_box[k][0], result.shadow_box[k][1], result.shadow_box[k][2], result.shadow_box[k][3],
				result.shadow_box[k][4], result.shadow_box[k][5], result.shadow_box[k][6], result.shadow_box[k][7], result.shadow_entries[k], result.shadow_code[k], result.shadow_attr[k]);
			fprintf(f, "\n"); fclose(f); }
		// Effective scroll used for this frame (screen offsets included) and three row scroll samples (lines 0, 111, 222)
		f = fopen((szDumpDir + "/scroll.txt").c_str(), "a");
		if (f) { fprintf(f, "%u %d %d %d %d %d %d %d %d %d %d\n", (unsigned)nCurrentFrame, presented ? 1 : 0, LayerScroll[1][0], LayerScroll[1][1], LayerScroll[2][0], LayerScroll[2][1],
			Layer2Rows[0], Layer2Rows[1], Layer2Rows[2], LayerScroll[3][0], LayerScroll[3][1]); fclose(f); }
	}
	// 0038c: dos preferencias de interfaz, nunca serializadas: arte y geometria.
	if(nFadeFrames==0) { nHdMix=0; nZoomMix=0; }
	else {
		if(nView==2) {if(nHdMix>0)--nHdMix;} else if(nHdMix<nFadeFrames)++nHdMix;
		if(nView==1) {if(nZoomMix<nFadeFrames)++nZoomMix;} else if(nZoomMix>0)--nZoomMix;
	}
	if(!bGloboFrame && (nView!=0 || nHdMix<nFadeFrames || nZoomMix>0)) {      // v27 globo: la interfaz va tal cual, la reparte sf2hd_globo_draw.h
		auto rd16=[&](unsigned a){return (int(Ram8(NULL,a))<<8)|Ram8(NULL,a+1);};
		int g=rd16(0xff8000),r=rd16(0xff8004),mode=rd16(0xff8008),sub=rd16(0xff800c);
		bool fight=(arcade && g==2 && r==4 && ((mode==8 && sub==4)||(mode==10 && sub==0)||mode==12||mode==14||mode==16||(mode==18 && sub<=4))) || (arcade && g==2 && r==8 && mode<=2) /* v25f */ || (g==10 && r==2 && mode==2 && (sub==4 || sub==6)) || (g==12 && r==2 && mode==0) || frozenFight || wonFade;
		bWideFrame=(nView==1 || nZoomMix>0) && fight && presented; if(bWideFrame && !planeReady) bFrameOnGpu=false;      // v25y FASE 4: mundo y marcador los hara el procesador
		// 0038d: solo presentacion. Anclas y cajas del MISMO OBJ latched que se pinta.
		// Ya incluyen C_renderY; NO sumamos ni restamos otra vez el scroll nativo.
		// La altura visual relativa a la fila de suelo205 es una funcion del cuadro,
		// no de Y logica adelantada, temporizadores ni posiciones de cuadros pasados.
		if(bWideFrame && bViewFollow) {
			// Scroll renderizado del cuadro; SOLO descuenta presupuesto visual.
			// Las coordenadas OBJ ya lo incluyen: no se vuelven a transformar.
			fFollowRenderY=max(0.0f,min(16.0f,float(((784+CpsLayer2YOffs-source.layers[2].scroll_y+512)&1023)-512)));
            // Y fisica (RAM adelantada ~2 ticks respecto a OBJ): solo lectura.
            // El filtro absorbe esa diferencia; cy SI pertenece al cuadro dibujado.
            for(int k=0;k<2;++k) {
                unsigned y=k ? 0xff86c8u : 0xff83c8u,excluded=k ? 0xff8821u : 0xff8521u;
                fHdrY[k]=Ram8(NULL,excluded) ? 40.0f : float(rd16(y));
            }
            // El pie no depende de pose, paleta, cobertura HD ni caja alfa.
            // Ancla OBJ suelo206; pie HD idle204.25 (offset fijo -1.75). RAM adelanta2ticks.
            fRawRenderY=fFollowRenderY;
            bool resetFeet=!feet.valid || feet.context!=viewContext || FrameGap(feet.frame);
            if(resetFeet) { feet=StableFeetUI();feet.valid=true;feet.context=viewContext;feet.cy=fRawRenderY; }
            if(feet.serial!=drawSerial) {
                if(!resetFeet) for(int i=0;i<nPaso && i<SALTOS;++i) for(int k=0;k<2;++k) {feet.y[k][2]=feet.y[k][1];feet.y[k][1]=feet.y[k][0];feet.y[k][0]=Salto[i].pie[k];}      // v30f
                for(int k=0;k<2;++k) {
                    fRawY[k]=float(short(rd16(k ? 0xff86c8u : 0xff83c8u)));
                    if(resetFeet) for(int j=0;j<3;++j) feet.y[k][j]=fRawY[k];
                    else {feet.y[k][2]=feet.y[k][1];feet.y[k][1]=feet.y[k][0];feet.y[k][0]=fRawY[k];}
                }
                // La sacudida de la ROM es visual; no perseguir su alternancia +3.
                if(!rd16(0xff8acc))feet.cy+=max(-1.0f-nPaso,min(1.0f+nPaso,fRawRenderY-feet.cy));
                feet.serial=drawSerial;feet.frame=unsigned(nCurrentFrame);
            }
            fFollowRenderY=feet.cy;
            for(int k=0;k<2;++k) {
                fPhysicalFoot[k]=204.25f+fRawRenderY-(feet.y[k][2]-40.0f);
                fFollowFeet=max(fFollowFeet,fPhysicalFoot[k]);
                float height=max(0.0f,feet.y[k][2]-40.0f);
                float head=result.actor_pose[k]>=0 ? result.actor_box_hd[k][1]/4.0f : fPhysicalFoot[k]-96.0f;
                if(k==0 || height<fFollowLowHeight)fFollowLowHeight=height;
                if(nFollowActor<0 || height>fFollowHeight) {nFollowActor=k;fFollowHeight=height;fFollowHead=head;}
                if(result.actor_pose[k]>=0)++nFollowCount; // diagnostico; nunca decide la guarda
            }

			// El blitter conoce el viewport/zoom real. Le pasamos el dato del cuadro;
			// este ancla equivalente se usa en el lienzo diagnostico16:9.
			float zoom=fViewZoom>0 ? fViewZoom : 4.0f/3.0f;
			float crop=max(0.0f,224.0f-224.0f/zoom);
			if(crop>0) {
				float rest=crop*fViewAnchor;
				fFrameAnchor=Sf2hdPresentAnchor(crop);
			}
		}
		nViewWidth=bWideFrame ? 2048 : sf2hd::HD_W;
		ViewFrame.resize(size_t(nViewWidth)*sf2hd::HD_H);
		unsigned a=nFadeFrames>0 ? nHdMix : (nView==2 ? 0 : 1),d=nFadeFrames>0 ? nFadeFrames : 1;
		auto mix=[&](UINT32 h,UINT32 n) {
			return 0xff000000u | (((((h>>16)&255)*a+((n>>16)&255)*(d-a)+d/2)/d)<<16) | (((((h>>8)&255)*a+((n>>8)&255)*(d-a)+d/2)/d)<<8) | (((h&255)*a+(n&255)*(d-a)+d/2)/d);
		};
		if(bWideFrame) {
			WorldFrame.resize(HdFrame.size());HudPlane.resize(HdFrame.size());sf2hd::frame_result aux;
			perfPhase=Sf2hdPerfNow();
			source.view_plane=1;bool ok=planeReady ? presented : pCompositor->compose(source,WorldFrame.data(),aux);
			Sf2hdPerfMark(1,Sf2hdPerfNow()-perfPhase);perfPhase=Sf2hdPerfNow();
			source.view_plane=2;if(!planeReady){ok=pCompositor->compose(source,HudPlane.data(),aux)&&ok;memset(HudRows,1,sizeof(HudRows));}
			Sf2hdPerfMark(2,Sf2hdPerfNow()-perfPhase);
			if(ok && a<d) {
				NativeWorld.resize(HdFrame.size());NativeHud.resize(HdFrame.size());source.view_native=true;
				source.view_plane=1;ok=pCompositor->compose(source,NativeWorld.data(),aux)&&ok;
				source.view_plane=2;ok=pCompositor->compose(source,NativeHud.data(),aux)&&ok;
				if(ok && !szDumpDir.empty() && nDumpEvery>0 && (INT32)nCurrentFrame>=nDumpFrom && (INT32)nCurrentFrame<=nDumpTo && nCurrentFrame%nDumpEvery==0) {
					Dump("world-hd",WorldFrame.data(),sf2hd::HD_W,sf2hd::HD_H);Dump("hud-hd",HudPlane.data(),sf2hd::HD_W,sf2hd::HD_H);
					Dump("world-native",NativeWorld.data(),sf2hd::HD_W,sf2hd::HD_H);Dump("hud-native",NativeHud.data(),sf2hd::HD_W,sf2hd::HD_H);
				}
				if(ok) for(size_t i=0;i<WorldFrame.size();++i) {
					WorldFrame[i]=mix(WorldFrame[i],NativeWorld[i]);
					UINT32 h=HudPlane[i],n=NativeHud[i];unsigned alpha=((h>>24)*a+(n>>24)*(d-a)+d/2)/d;
					HudPlane[i]=(mix(h,n)&0xffffffu)|(alpha<<24);
				}
                memset(HudRows,1,sizeof(HudRows)); // el fundido tambien puede tocar filas nativas
			}
			source.view_plane=0;source.view_native=false;
			if(!ok) { bWideFrame=false;nViewWidth=sf2hd::HD_W;ViewFrame.resize(HdFrame.size()); }
		}
		// Lienzo diagnostico 16:9, misma geometria uniforme que la GPU. La salida real
		// usa directamente WorldFrame y el HUD; no reescala este lienzo.
		float zoom=fViewZoom>0 ? fViewZoom : 4.0f/3.0f;
		float t=nFadeFrames ? float(nZoomMix)/nFadeFrames : (nView==1 ? 1.0f : 0.0f);
		float z=1+(zoom-1)*t;
		float left=(2048-sf2hd::HD_W*z)/2,top=-(sf2hd::HD_H*z-sf2hd::HD_H)*fFrameAnchor;
		perfPhase=Sf2hdPerfNow();
		if((!bWideFrame && !bFrameOnGpu) || dumpFrame) for(int y=0;y<sf2hd::HD_H;++y) for(int x=0;x<nViewWidth;++x) {
			UINT32 c=bWideFrame ? 0xff000000u : (presented ? HdFrame[size_t(y)*sf2hd::HD_W+x] : NativeFrame[size_t(y/4)*sf2hd::NATIVE_W+x/4]);
			if(bWideFrame) {
				int sx=int(floor((x+0.5f-left)/z)),sy=int(floor((y+0.5f-top)/z));
				c=(sx>=0 && sx<sf2hd::HD_W && sy>=0 && sy<sf2hd::HD_H) ? WorldFrame[size_t(sy)*sf2hd::HD_W+sx] : 0xff000000u;
				int hx=x-256;if(hx>=0 && hx<sf2hd::HD_W) {
					UINT32 h=HudPlane[size_t(y)*sf2hd::HD_W+hx];unsigned ia=255-(h>>24);
					c=0xff000000u | (((((h>>16)&255)+((((c>>16)&255)*ia+127)/255)))<<16) | (((((h>>8)&255)+((((c>>8)&255)*ia+127)/255)))<<8) | ((h&255)+(((c&255)*ia+127)/255));
				}
			} else if(a<d || nView==2) c=mix(c,NativeFrame[size_t(y/4)*sf2hd::NATIVE_W+x/4]);
			ViewFrame[size_t(y)*nViewWidth+x]=c;
		}
		Sf2hdPerfMark(3,Sf2hdPerfNow()-perfPhase);
		bViewValid=true;nFrameDriver=nBurnDrvActive;
	}
	if(!szDumpDir.empty() && nDumpEvery>0 && (INT32)nCurrentFrame>=nDumpFrom && (INT32)nCurrentFrame<=nDumpTo && nCurrentFrame%nDumpEvery==0 && (bViewValid || getenv("SF2HD_DUMP_VIEW"))) {
		Dump("view",bViewValid ? ViewFrame.data() : HdFrame.data(),bViewValid ? nViewWidth : sf2hd::HD_W,sf2hd::HD_H);
		if(bWideFrame) { Dump("hud",HudPlane.data(),sf2hd::HD_W,sf2hd::HD_H);Dump("world",WorldFrame.data(),sf2hd::HD_W,sf2hd::HD_H); }
		FILE* f=fopen((szDumpDir+"/views.txt").c_str(),"a");if(f){fprintf(f,"%u view %d wide %d mix %d/%d size %d 896 zoom_mix %d/%d zoom %.9g anchor %.9g\n",(unsigned)nCurrentFrame,nView,bWideFrame,nHdMix,nFadeFrames,nViewWidth,nZoomMix,nFadeFrames,fViewZoom,fFrameAnchor);fclose(f);}
		f=fopen((szDumpDir+"/actorbounds.txt").c_str(),"a");if(f){fprintf(f,"%u",(unsigned)nCurrentFrame);for(int k=0;k<2;++k)for(int j=0;j<4;++j)fprintf(f," %d",result.actor_box_hd[k][j]);fprintf(f,"\n");fclose(f);}
	}

	// v24 LUZ: constantes del sombreador para el cuadro que se va a presentar (HdFrame en 4:3 o WorldFrame en 16:9).
	if (litFrame && (bViewValid ? bWideFrame : true)) { FillGpuLight(); bGpuLightValid = true; }
	if (litFrame && !szDumpDir.empty() && nDumpEvery>0 && (INT32)nCurrentFrame>=nDumpFrom && (INT32)nCurrentFrame<=nDumpTo && nCurrentFrame%nDumpEvery==0) {
		FILE* f=fopen((szDumpDir+"/light.txt").c_str(),"a");
		if(f){ fprintf(f,"%u gpu %d s1 %d %d s2y %d s3 %d %d row0 %.0f row100 %.0f row200 %.0f row223 %.0f cam %.2f level %d lights %d boost %.2f pool %.1f newer %d maps %d fxbox %d %d %d %d sombra %.3f %.3f\n",(unsigned)nCurrentFrame,(int)bGpuLightValid,
			LitPacket.s1x,LitPacket.s1y,LitPacket.s2y,LitPacket.s3x,LitPacket.s3y,LitPacket.s2_row[0],LitPacket.s2_row[100],LitPacket.s2_row[200],LitPacket.s2_row[223],LitPacket.s2_row[200]-43.0f,LitPacket.level,LitPacket.nlights,LitPacket.boost,LitPacket.pool_x,(int)LitPacket.fx_from_newer,LitPacket.fighters_with_maps,
			LitPacket.fx_box[0],LitPacket.fx_box[1],LitPacket.fx_box[2],LitPacket.fx_box[3],LitPacket.shade_s[0],LitPacket.shade_s[1]); fclose(f); }
	}
	if(!bWideFrame)Sf2hdResetCamera();
    // 0038h trace: opt-in, buffered, RAM SOLO LECTURA, una fila por dibujo.
    if(getenv("SF2HD_VIEW_TRACE") && atoi(getenv("SF2HD_VIEW_TRACE")) && nCurrentFrame>=2100) {
        static FILE* tr=NULL;
        if(!tr) { const char* path=getenv("SF2HD_VIEW_TRACE_FILE");tr=fopen(path?path:"sf2hd-view-trace.csv","w");
            if(tr) {setvbuf(tr,NULL,_IOFBF,65536);fputs("frame,serial,wide,context,law,y1,y2,exclude1,exclude2,used_y1,used_y2,cy_raw,cy_effective,h1,h2,s,v,v_effective,feet_used,feet_source,feet_alpha,y0,target,reset,crop,state1,state2,input1,input2,x1,x2,hp1,hp2,stunwin1,stunwin2,stun1,stun2,shake,freeze,cy_ram,cy_shadow,gameframe,gametick,tick_executed,slow,g,r,mode,sub,id1,id2,step1,step2,anchor1,anchor2,alpha1,alpha2,pose1,pose2,reason1,reason2,recognized,foot1,foot2\n",tr);} }
        if(tr) { _locale_t numeric=_create_locale(LC_NUMERIC,"C");
            double vals[]={double(unsigned(nCurrentFrame)),double(drawSerial),double(int(bWideFrame)),double(viewContext),double(nViewFollowLaw),double(read16(0xff83c8)),double(read16(0xff86c8)),double(int(Ram8(NULL,0xff8521))),double(int(Ram8(NULL,0xff8821))),double(fHdrY[0]),double(fHdrY[1]),double(float(((784+CpsLayer2YOffs-source.layers[2].scroll_y+512)&1023)-512)),double(fFollowRenderY),double(fHdrY[0]-16-fFollowRenderY),double(fHdrY[1]-16-fFollowRenderY),double(camera.s),double(max(fViewFollowVmin,min(45.0f,0.7f*(camera.s-20)))),double(camera.crop-camera.pos),double(min(224.0f,fFollowFeet)),double(1),double(fFollowFeet),double(camera.pos),double(camera.target),double(camera.reset),double(camera.crop),double(int(Ram8(NULL,0xff83c1))),double(int(Ram8(NULL,0xff86c1))),double(read16(0xff8650)),double(read16(0xff8950)),double(read16(0xff83c4)),double(read16(0xff86c4)),double(read16(0xff83e8)),double(read16(0xff86e8)),double(read16(0xff841a)),double(read16(0xff871a)),double(read16(0xff841c)),double(read16(0xff871c)),double(read16(0xff8acc)),double(int(Ram8(NULL,0xff8ace))),double(read16(0xff8bc8)),double(read16(0xff8062)),double(int(Ram8(NULL,0xff801c))),double(int(Ram8(NULL,0xff801d))),double(int(Ram8(NULL,0xff82de))),double(int(Ram8(NULL,0xff82e2))),double(read16(0xff8000)),double(read16(0xff8004)),double(read16(0xff8008)),double(read16(0xff800c)),double(int(Ram8(NULL,0xff864f))),double(int(Ram8(NULL,0xff894f))),double(int(Ram8(NULL,0xff83c2))),double(int(Ram8(NULL,0xff86c2))),double(result.actor_anchor_y[0]),double(result.actor_anchor_y[1]),double(result.actor_box_hd[0][3]/4.0f),double(result.actor_box_hd[1][3]/4.0f),double(result.actor_pose[0]),double(result.actor_pose[1]),double(result.actor_reason[0]),double(result.actor_reason[1]),double(nFollowCount),double(fPhysicalFoot[0]),double(fPhysicalFoot[1])};
            for(unsigned j=0;j<sizeof(vals)/sizeof(vals[0]);++j)_fprintf_l(tr,j?",%.9g":"%.9g",numeric,vals[j]);
            fputc('\n',tr);fflush(tr);_free_locale(numeric);
        }
    }

	// v25v FASE 1 (diagnostico, apagado salvo SF2HD_HASH_LOG=archivo): una fila por cuadro con la huella de la imagen compuesta, para comparar
	// cuadro a cuadro dos partidas iguales a velocidad real, sin escribir imagenes. No altera nada.
	{ static FILE* hl=NULL; static int hs=-1; static size_t hn=0; if(hs<0) { const char* p=getenv("SF2HD_HASH_LOG"); hl=p&&*p?fopen(p,"w"):NULL; hs=hl?1:0; if(hl) setvbuf(hl,NULL,_IOFBF,1<<16); }
	  if(hs) {
		auto hash=[](const UINT32* w,size_t n,unsigned* h){ unsigned a=0,b=0; for(size_t i=0;i<n;++i) { unsigned v=w[i],k=unsigned(i); a+=v*(2*k+1); b+=(v^(v>>15))*((k*2654435761u)|1u); } h[0]=a; h[1]=b; };
		unsigned h[4]={0,0,0,0}; if(bWideFrame) { hash(WorldFrame.data(),WorldFrame.size(),h); hash(HudPlane.data(),HudPlane.size(),h+2); }
		else { if(presented) hash(HdFrame.data(),HdFrame.size(),h); hash(&NativeFrame[0],size_t(sf2hd::NATIVE_W)*sf2hd::NATIVE_H,h+2); }
		fprintf(hl,"%u %.1f %x/%x/%x/%x %d %d %d %d %08x%08x %08x%08x %d %d\n",(unsigned)nCurrentFrame,ProcessElapsedMs(),vg,(Ram8(NULL,0xff8004)<<8)|Ram8(NULL,0xff8005),vm,vs,presented?1:0,bWideFrame?1:0,result.scene_regions,result.scene_props,h[0],h[1],h[2],h[3],result.actor_reason[0],result.actor_reason[1]);
		// v25y (diagnostico, SF2HD_HASH_EXTRA=1): otra fila con las huellas de aux y behind, si el cuadro lleva luz
		static const bool extra=getenv("SF2HD_HASH_EXTRA")!=NULL; if(extra && litFrame) { unsigned e[4]={0,0,0,0}; hash(LitAux.data(),LitAux.size(),e); hash(LitBehind.data(),LitBehind.size(),e+2); fprintf(hl,"+ %u %08x%08x %08x%08x\n",(unsigned)nCurrentFrame,e[0],e[1],e[2],e[3]); }
		if(++hn%300==0) fflush(hl); } }

	// Diagnostico optativo, una fila por cuadro; no altera la respuesta.
	if(getenv("SF2HD_MEASURE_CAMERA") && nCurrentFrame>=2200) {
		FILE* f=fopen(getenv("SF2HD_MEASURE_CAMERA"),"a");if(f){
			int cy=((784+CpsLayer2YOffs-source.layers[2].scroll_y+512)&1023)-512;
			fprintf(f,"%u %d %.9g %.9g %.9g %.9g %d %d %d %d %d %d %d %d %d %d %d %d",(unsigned)nCurrentFrame,bWideFrame?1:0,fFrameAnchor,fFollowHeight,fFollowHead,fViewFollowGain,nFollowActor,cy,source.layers[1].scroll_y,source.layers[2].scroll_y,source.layers[3].scroll_y,result.actor_anchor_y[0],result.actor_anchor_y[1],result.actor_box_hd[0][1],result.actor_box_hd[1][1],result.actor_pose[0],result.actor_pose[1],int(Ram8(NULL,0xff8009)));
			fprintf(f," %.9g %.9g %.9g %d %.9g %d %d %.9g %d %d\n",fFollowLowHeight,fFollowFeet,fViewFollowMix,nFollowCount,fViewFeetMargin,bViewHeadProtect?1:0,bViewFeetGuard?1:0,Sf2hdFollowAnchor(56.0f)*56.0f,result.actor_box_hd[0][3],result.actor_box_hd[1][3]);fclose(f);
		}
	}

    if(getenv("SF2HD_MEASURE_SMOOTH") && nCurrentFrame>=2200) {
        FILE* f=fopen(getenv("SF2HD_MEASURE_SMOOTH"),"a");if(f){
            _locale_t numeric=_create_locale(LC_NUMERIC,"C");
            _fprintf_l(f,"%u %u %d %.9g %.9g %.9g %.9g %.9g %d %.9g %d\n",numeric,(unsigned)nCurrentFrame,drawSerial,bWideFrame?1:0,camera.crop,camera.target,camera.pos,camera.vel,camera.guard,camera.reset,fFollowFeet,nFollowCount);
            _free_locale(numeric);fclose(f);
        }
    }
    if(getenv("SF2HD_MEASURE_HDR") && nCurrentFrame>=2200) {
        FILE* f=fopen(getenv("SF2HD_MEASURE_HDR"),"a");if(f){
            _locale_t numeric=_create_locale(LC_NUMERIC,"C");
            _fprintf_l(f,"%u %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d\n",numeric,(unsigned)nCurrentFrame,bWideFrame?1:0,nViewFollowLaw,fHdrY[0],fHdrY[1],fFollowRenderY,camera.s,fViewFollowAlpha,fViewFollowVmin,camera.pos,camera.reset);
            _free_locale(numeric);fclose(f);
        }
    }
	if(getenv("SF2HD_MEASURE_BOUNDS") && nCurrentFrame>=2200) {
		FILE* f=fopen(getenv("SF2HD_MEASURE_BOUNDS"),"a");if(f){
			fprintf(f,"%u %u %u %u %u %u %u",(unsigned)nCurrentFrame,(unsigned)Ram8(NULL,0xff864f),(unsigned)Ram8(NULL,0xff894f),(unsigned)Ram8(NULL,0xff8001),(unsigned)Ram8(NULL,0xff8005),(unsigned)Ram8(NULL,0xff8009),(unsigned)Ram8(NULL,0xff800d));
			for(int k=0;k<2;++k)for(int j=0;j<4;++j)fprintf(f," %d",result.actor_box_hd[k][j]);fprintf(f," | %s | %s\n",pCompositor->pose_key(result.actor_pose[0]),pCompositor->pose_key(result.actor_pose[1]));fclose(f);
		}
	}
	Sf2hdPerfMark(4,Sf2hdPerfNow()-perfHook);
	if (!szStatsFile.empty() && (stats.composed % 120) == 0) WriteStats();
}


// 0038f: perfil optativo QPC. CSV bufferizado; resumen cada120 presentaciones.
// No lecturas GPU sincronicamente, no afecta RAM ni serializacion.
bool Sf2hdPerfEnabled() { static int on=-1; if(on<0) on=getenv("SF2HD_PERF") && atoi(getenv("SF2HD_PERF"))!=0; return on!=0; }
double Sf2hdPerfNow() { if(!Sf2hdPerfEnabled()) return 0; LARGE_INTEGER q,f;QueryPerformanceCounter(&q);QueryPerformanceFrequency(&f);return double(q.QuadPart)*1000.0/double(f.QuadPart); }
static double sfPerf[14]={},sfPerfSum[14]={},sfPerfMax[14]={};
void Sf2hdPerfMark(int k,double ms) { if(Sf2hdPerfEnabled() && k>=0 && k<14) sfPerf[k]+=ms; }
namespace sf2hd { extern double sf2hd_core_prof[8]; }
void Sf2hdPerfEnd(int width,int height) {
 { static FILE* pc=NULL; static bool tried=false; if(!tried){tried=true;const char* p=getenv("SF2HD_PERF_CORE");if(p&&*p){pc=fopen(p,"w");if(pc){setvbuf(pc,NULL,_IOFBF,getenv("SF2HD_AUD_TRACE")?8<<20:65536);fprintf(pc,"frame,total,lock_wait,scene_layer,draw_pose,draw_prop,upscale,raster,render_plane\n");}}}
   if(pc){_locale_t numeric=_create_locale(LC_NUMERIC,"C");fprintf(pc,"%u",(unsigned)nCurrentFrame);for(int k=0;k<8;++k)_fprintf_l(pc,",%.3f",numeric,sf2hd::sf2hd_core_prof[k]);fprintf(pc,"\n");_free_locale(numeric);}
   for(int k=0;k<8;++k)sf2hd::sf2hd_core_prof[k]=0; }      // v24p2: perfil del compositor por secciones (diagnostico)
 if(!Sf2hdPerfEnabled()) return;
 static FILE* csv=NULL;static FILE* log=NULL;static int count=0;
 int from=getenv("SF2HD_PERF_FROM") ? atoi(getenv("SF2HD_PERF_FROM")) : 2200;
 if(int(nCurrentFrame)>=from) {
  if(!csv) {const char* p=getenv("SF2HD_PERF_FILE");csv=fopen(p ? p : "sf2hd/perf.csv","w");if(csv){setvbuf(csv,NULL,_IOFBF,getenv("SF2HD_AUD_TRACE")?16<<20:65536);fprintf(csv,"frame,view,wide,width,height,compose_ms,world_ms,hud_ms,diagnostic_ms,hook_ms,upload_ms,hud_upload_ms,render_ms,present_ms,simulation_draw_ms,gpu_ms,lock_ms,lit_gpu_ms,lit_unused\n");} }
  if(csv){_locale_t numeric=_create_locale(LC_NUMERIC,"C");fprintf(csv,"%u,%d,%d,%d,%d",(unsigned)nCurrentFrame,nView,bWideFrame?1:0,width,height);for(int k=0;k<14;++k)_fprintf_l(csv,",%.6f",numeric,sfPerf[k]);fprintf(csv,"\n");_free_locale(numeric);}
  for(int k=0;k<14;++k){sfPerfSum[k]+=sfPerf[k];if(sfPerf[k]>sfPerfMax[k])sfPerfMax[k]=sfPerf[k];}
  if(++count%120==0 && !getenv("SF2HD_AUD_TRACE")) {if(csv)fflush(csv);if(!log){const char* p=getenv("SF2HD_PERF_FILE");std::string path=std::string(p ? p : "sf2hd/perf.csv")+".log";log=fopen(path.c_str(),"w");}if(log){fprintf(log,"frames=%d view=%d wide=%d size=%dx%d",count,nView,bWideFrame?1:0,width,height);for(int k=0;k<14;++k)fprintf(log," phase%d_avg_ms=%.6f phase%d_max_ms=%.6f",k,sfPerfSum[k]/count,k,sfPerfMax[k]);fprintf(log,"\n");fflush(log);} }
 }
 for(int k=0;k<14;++k)sfPerf[k]=0;
}

// ---- v24c: menu de opciones HD (Alt+F12). Preferencias LOCALES de presentacion: no tocan RAM, entradas, savestates ni red.
// Se guardan en sf2hd/sf2hd.ini (hd_actors, hd_stage, light_on). Las teclas del menu solo se consumen con el menu abierto.
static int nMenuStartHeld = 0, nMenuPrevPad = 0, nMenuCanPause = 0; static bool bMenuStartLatch = false, bMenuReleaseWait = false, bMenuRedraw = false;
static void MenuToggleSel(int dir = 1);
static void SaveOption(const char* key, bool on)
{
	std::string text; ReadFile(NULL, "sf2hd/sf2hd.ini", text);
	std::string out, want = std::string(key) + "="; bool done = false; size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos); if (end == std::string::npos) end = text.size(); else ++end;
		std::string line = text.substr(pos, end - pos); pos = end;
		if (line.compare(0, want.size(), want) == 0) { out += want + (on ? "1" : "0") + "\r\n"; done = true; } else out += line;
	}
	if (!done) { if (!out.empty() && out[out.size() - 1] != '\n') out += "\r\n"; out += want + (on ? "1" : "0") + "\r\n"; }
	FILE* f = fopen("sf2hd/sf2hd.ini", "wb"); if (f) { fwrite(out.data(), 1, out.size(), f); fclose(f); }
}
void Sf2hdVersusLog(const char* text) { Log(NULL, text); }		// VERSUS LOCAL (sf2hd_versus.h)
int Sf2hdMenuKey(int vk, int alt)
{
	if (!bInitialised || pCompositor == NULL) return 0;
	if (alt && vk == VK_F12) { bMenuOpen = !bMenuOpen; if (!bMenuOpen) bMenuReleaseWait = true; return 1; }
	if (!bMenuOpen) return 0;
	switch (vk) {
		case VK_UP: nMenuSel = (nMenuSel + 2) % 3; return 1;
		case VK_DOWN: nMenuSel = (nMenuSel + 1) % 3; return 1;
		case VK_LEFT: MenuToggleSel(-1); return 1;
		case VK_RIGHT: case VK_RETURN: case VK_SPACE: MenuToggleSel(); return 1;
		case VK_ESCAPE: bMenuOpen = false; bMenuReleaseWait = true; return 1;
	}
	return 0;
}
// ---- v24e: menu con el mando y pausa contra la maquina. Solo presentacion/interfaz: no escribe RAM ni entradas.
// Gesto: mantener START ~1 s (60 cuadros dibujados) abre o cierra. Dentro: arriba/abajo eligen, izquierda/derecha o golpe
// debil cambian, patada debil cierra. canPause = no es partida de red (kNetGame) ni reproduccion de grabacion.
static void MenuToggleSel(int dir)
{
	if (nMenuSel == 0) { bHdActors = !bHdActors; SaveOption("hd_actors", bHdActors); }
	else if (nMenuSel == 1) { bHdStage = !bHdStage; SaveOption("hd_stage", bHdStage); }
	else {      // v26e: ALTA -> MEDIA -> APAGADA (izquierda, al reves)
		int level = ((bLightUser ? (bLightRefl ? 0 : 1) : 2) + dir + 3) % 3; bLightUser = level != 2; SaveOption("light_on", bLightUser);
		if (bLightUser) { bLightRefl = level == 0; SaveOption("light_reflections", bLightRefl); } }
	bMenuRedraw = true;
}
int Sf2hdMenuPadTick(int up, int down, int left, int right, int ok, int back, int start, int canPause)
{
	nMenuCanPause = canPause;
	if (!bInitialised || pCompositor == NULL) return 0;
	// START solo cuenta del jugador HUMANO presente (FF864C / FF894C = 1, solo lectura): el START del lado libre seria "nuevo
	// retador" con creditos; el de un jugador que ya juega no hace nada en SF2CE durante la pelea.
	start = ((start & 1) && Ram8(NULL, 0xff864c)) || ((start & 2) && Ram8(NULL, 0xff894c)) || ((start & 4) != 0);
	int pad = (up ? 1 : 0) | (down ? 2 : 0) | (left ? 4 : 0) | (right ? 8 : 0) | (ok ? 16 : 0) | (back ? 32 : 0) | (start ? 64 : 0);
	int edge = pad & ~nMenuPrevPad; nMenuPrevPad = pad;
	// v26c (pedido de user): desde el mando NO se abre, cierra ni cambia nada: solo el teclado (Alt+F12 y flechas). SF2HD_TEST_PAD_MENU (pruebas) conserva el gesto.
	static const bool padMenu = getenv("SF2HD_TEST_PAD_MENU") != NULL;
	if (padMenu && start) { if (++nMenuStartHeld >= 60 && !bMenuStartLatch) { bMenuStartLatch = true; bMenuOpen = !bMenuOpen; if (!bMenuOpen) bMenuReleaseWait = true; } }
	else { nMenuStartHeld = 0; bMenuStartLatch = false; }
	if (padMenu && bMenuOpen && !start) {
		if (edge & 1) nMenuSel = (nMenuSel + 2) % 3;
		if (edge & 2) nMenuSel = (nMenuSel + 1) % 3;
		if (edge & (4 | 8 | 16)) MenuToggleSel();
		if (edge & 32) { bMenuOpen = false; bMenuReleaseWait = true; }
	}
	// tras cerrar, la emulacion espera a que se suelten los controles del menu: nada de lo pulsado llega al juego
	if (bMenuReleaseWait && !pad) bMenuReleaseWait = false;
	{ static bool was = false; static int ticks = 0; if (bMenuOpen || bMenuReleaseWait) ++ticks;      // diagnostico en sf2hd.log
	  bool now = bMenuOpen || bMenuReleaseWait;
	  if (now != was) { char line[160]; _snprintf(line, sizeof(line), "sf2hd menu: %s en el cuadro %u (pausa=%d, ticks de interfaz con menu=%d) luz=%d personajes=%d fondos=%d",
		now ? "abierto" : "cerrado", (unsigned)nCurrentFrame, nMenuCanPause, ticks, (int)bLightUser, (int)bHdActors, (int)bHdStage); line[sizeof(line) - 1] = 0; Log(NULL, line); if (!now) ticks = 0; }
	  was = now; }
	return 1;
}
int Sf2hdMenuPaused() { return nMenuCanPause && (bMenuOpen || bMenuReleaseWait) ? 1 : 0; }
int Sf2hdMenuTakeRedraw() { int r = bMenuRedraw ? 1 : 0; bMenuRedraw = false; return r; }
int Sf2hdMenuIsOpen() { return bMenuOpen ? 1 : 0; }

// Estado para dibujar el menu: devuelve 1 si esta abierto. lightAvail = 0 si no hay paquete de luz o la luz no puede verse
// (fondos originales o salida de video sin sombreador).
int Sf2hdMenuState(int* sel, int* actors, int* stage, int* light, int* lightAvail)
{
	*sel = nMenuSel; *actors = bHdActors; *stage = bHdStage; *light = bLightUser ? (bLightRefl ? 2 : 1) : 0;      // v26e: 2 alta, 1 media, 0 apagada
	
	*lightAvail = (LightAnyOn() && nSf2hdLightGpuReady) ? 1 : 0;
	return bMenuOpen ? 1 : 0;
}

// v24 LUZ: interfaz con el blitter D3D9 (sf2hd_light_gpu.h).
const Sf2hdGpuLight* Sf2hdGetLight() { return (bGpuLightValid && bEnabled && !bRanked && nFrameDriver == nBurnDrvActive) ? &GpuLight : NULL; }
int Sf2hdLightReflections() { return bLightRefl ? 1 : 0; }
const char* Sf2hdLightPackDir() { return (bInitialised && LightAnyOn()) ? szLightDir.c_str() : NULL; }
// v24f: paquetes para el blitter (indice = light_packet::pack)
int Sf2hdLightPackCount() { return bInitialised ? (int)LightConfigs.size() : 0; }
const char* Sf2hdLightPackDirAt(int i) { return i >= 0 && i < (int)LightDirs.size() && LightConfigs[i]->on ? LightDirs[i].c_str() : NULL; }
const char* Sf2hdLightPackKind(int i) { return i >= 0 && i < (int)LightKinds.size() ? LightKinds[i].c_str() : ""; }
const char* Sf2hdLightSunMap(int i) { return i >= 0 && i < (int)LightMains.size() && LightMains[i].sun ? LightMains[i].sunMap.c_str() : NULL; }
const char* Sf2hdLightSunLut(int i) { return i >= 0 && i < (int)LightMains.size() && LightMains[i].sun ? LightMains[i].sunLut.c_str() : NULL; }
const char* Sf2hdLightFxShader() { return (bInitialised && !szFxShader.empty()) ? szFxShader.c_str() : NULL; }
const char* Sf2hdLightRaysMap(int i) { return i >= 0 && i < (int)LightMains.size() && LightMains[i].rays && !LightMains[i].raysMap.empty() ? LightMains[i].raysMap.c_str() : NULL; }
float Sf2hdLightRaysLevel(int i) { return i >= 0 && i < (int)LightMains.size() ? LightMains[i].ryNivel : 0.0f; }      // v30f: 1 = Blanka, 2 = Honda, 3 o mas = mar
const char* Sf2hdLightReflMap(int i) { return i >= 0 && i < (int)LightMains.size() && LightMains[i].rp && !LightMains[i].rpMap.empty() ? LightMains[i].rpMap.c_str() : NULL; }
// v25y FASE 3: almacen de texturas en la tarjeta. Lo llama solo el blitter (sf2hd_store_gpu.h), en el hilo de video.
bool Sf2hdStoreOn() { return bGpuStore && pCompositor != NULL; }
void Sf2hdStoreAccess(sf2hd::store_fn fn, void* user) { if (Sf2hdStoreOn()) pCompositor->store_access(fn, user); }
// v25y FASE 4: pintor de la tarjeta (sf2hd_paint_gpu.h)
int Sf2hdGpuWanted() { return Sf2hdStoreOn() && (bGpuCompose || bGpuCheck) ? 1 : 0; }
void Sf2hdGpuPainter(const sf2hd::gpu_painter* p) { if (pCompositor) pCompositor->set_gpu_painter(p); }
bool Sf2hdFrameOnGpu() { return bFrameOnGpu; }
void Sf2hdStoreLog(const char* text) { Log(NULL, (std::string("sf2hd: almacen de texturas: ") + text).c_str()); }
void Sf2hdStoreOff(const char* why) { if (!bGpuStore) return; bGpuStore = false; if (pCompositor) pCompositor->store_enable(false); Sf2hdStoreLog((std::string("APAGADO, el juego sigue por el procesador: ") + why).c_str()); }
void Sf2hdNetLog(const char* text) { Log(NULL, (std::string("sf2hd: fightcade: ") + text).c_str()); }
void Sf2hdSetLightGpuReady(int on) { nSf2hdLightGpuReady = on; if (on) Log(NULL, "sf2hd luz: blitter D3D9 listo (sombreador y texturas cargados)"); }

// 0041: diagnostico de arranque, antes de procesar quark; no crea compositor.
void Sf2hdLogSessionStartup() { RankedSession(); }
// v25e: primer cuadro de la pantalla de carga en cuanto existe el dispositivo D3D (antes del primer cuadro emulado). Una sola vez por
// proceso: un reinicio del dispositivo (pantalla completa, cambio de tamano) no la vuelve a mostrar.
int Sf2hdLoadingWanted() { static bool shown = false; if (shown || bInitialised || RankedSession() || !LoadingScreenWanted()) return 0; shown = true; return 1; }
const wchar_t* Sf2hdLoadingTag() { return LoadTag(); }
const char* Sf2hdLoadingBackground() { return LoadBackground(); }

// Used by the video blitter: the HD image for the frame currently in pVidImage, or NULL.
const unsigned int* Sf2hdGetFrame(int* pnWidth, int* pnHeight)
{
	if (stats.firstContentMs >= 0 && stats.firstPresentMs < 0) {
		stats.firstPresentMs = ProcessElapsedMs(); char line[128];
		sprintf(line, "sf2hd: primer cuadro con contenido enviado al blitter en %.1f ms desde crear proceso", stats.firstPresentMs); Log(NULL, line);
	}

	if (bEnabled && !bRanked && bViewValid && nFrameDriver == nBurnDrvActive) { *pnWidth=bWideFrame ? sf2hd::HD_W : nViewWidth; *pnHeight=sf2hd::HD_H; return bWideFrame ? WorldFrame.data() : ViewFrame.data(); }
	if (!bFrameValid || !bEnabled || nFrameDriver != nBurnDrvActive || HdFrame.empty()) return NULL;
	*pnWidth = sf2hd::HD_W; *pnHeight = sf2hd::HD_H;
	return (const unsigned int*)&HdFrame[0];
}

// v25j retador: el blitter avisa en cada cuadro pintado de si salio la imagen HD. Una linea en sf2hd.log cuando el pixel art dura
// mas de 1 s seguido y otra cuando vuelve el HD (max. 40 por sesion): la proxima vez el registro dice QUE condicion lo apago.
void Sf2hdReportPresented(int uploaded)
{
	static int run = 0, lines = 0; static bool off = false;
	if (strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce") != 0) return;
	int why = nSkipWhy ? nSkipWhy : (uploaded ? 0 : 11);
	if (!why) { if (off && lines < 40) { ++lines; char l[96]; _snprintf(l, sizeof(l), "sf2hd: vuelve el HD en el cuadro %u", (unsigned)nCurrentFrame); l[95] = 0; Log(NULL, l); } off = false; run = 0; return; }
	if (off || ++run < 60 || lines >= 40) return;
	off = true; ++lines;
	static const char* text[12] = { "", "sin dibujo", "HD apagado (Alt+H)", "partida clasificatoria", "sin compositor", "formato de video", "lista OBJ", "capas (estrellas o fuera de lo previsto)", "nada reconocido", "vista ORIGINAL", "paleta de OBJ distinta de la dibujada", "la GPU no acepto la imagen" };
	char l[320]; _snprintf(l, sizeof(l), "sf2hd: PIXEL ART desde hace 60 cuadros, cuadro %u: motivo %d (%s); vista %d, fase %04x %04x %04x %04x, humanos %d %d, personajes %d %d, escenario %d, paleta %x", (unsigned)nCurrentFrame, why, text[why], nView,
		(Ram8(NULL,0xff8000)<<8)|Ram8(NULL,0xff8001), (Ram8(NULL,0xff8004)<<8)|Ram8(NULL,0xff8005), (Ram8(NULL,0xff8008)<<8)|Ram8(NULL,0xff8009), (Ram8(NULL,0xff800c)<<8)|Ram8(NULL,0xff800d),
		Ram8(NULL,0xff864c), Ram8(NULL,0xff894c), Ram8(NULL,0xff864f), Ram8(NULL,0xff894f), Ram8(NULL,0xff89bf), (unsigned)nPaletteValid); l[sizeof(l)-1] = 0; Log(NULL, l);
}

// Alt+H. Local display preference only; returns the new state.
int Sf2hdToggle()
{
	if (!bInitialised) Initialise();
	Sf2hdResetCamera();
	bEnabled = !bEnabled;
	if (!bEnabled) bFrameValid = false;
	return bEnabled && !bRanked && pCompositor != NULL;
}

// 0038b: tecla Win32 local; lectura unica del ini, sin arrancar el compositor.
// 0 desactiva; nombres ScrollLock/F13..F24 o codigo virtual decimal/hex.
int Sf2hdViewKey() {
    static int key = -1;
    if (key < 0) {
        std::string value=Setting("SF2HD_VIEW_KEY","view_key","ScrollLock");
        if (!_stricmp(value.c_str(),"ScrollLock")) key=VK_SCROLL;
        else if (!_stricmp(value.c_str(),"none") || !_stricmp(value.c_str(),"off")) key=0;
        else if (!value.empty() && (value[0]=='F' || value[0]=='f') && atoi(value.c_str()+1)>=13 && atoi(value.c_str()+1)<=24)
            key=VK_F1+atoi(value.c_str()+1)-1;
        else {
            char* end=NULL; long parsed=strtol(value.c_str(),&end,0);
            key=(!value.empty() && end && !*end && parsed>=0 && parsed<=255) ? int(parsed) : VK_SCROLL;
        }
        // No secuestrar atajos de savestates, pausa ni teclas modificadoras.
        if ((key>=VK_F5 && key<=VK_F12) || key==VK_PAUSE || key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU) key=VK_SCROLL;
    }
    return key;
}

// 0038: llamados solo por la interfaz/video; estado local, nunca serializado.
int Sf2hdCycleView() {
	if (!bInitialised) Initialise();
	if (bRanked || !pCompositor || strcmp(BurnDrvGetTextA(DRV_NAME),"sf2ce")) return -1;
	Sf2hdResetCamera();
	bEnabled=true; nView=(nView+1)%3; bViewValid=false; nViewNoticeUntil=GetTickCount()+1500; bViewNotice=true; return nView;
}
// v27: que escena a pantalla completa toca en este cuadro (sf2hd_cine_draw.h la dibuja). Solo lee la RAM; el cuadro de inicio se guarda para
// contar desde el, asi que rebobinar unos cuadros en linea no la reinicia.
const Sf2hdCine* Sf2hdCineGet() {
	static Sf2hdCine c = {}; static unsigned start = 0, outAt = 0; static int seen[2] = { -1, -1 }, still[2] = { 0, 0 };
	if (!bEnabled || bRanked || !pCompositor || nView == 2 || nFrameDriver != nBurnDrvActive || strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce")) { c.scene = 0; return NULL; }
	const int g = Ram8(NULL, 0xff8000) << 8 | Ram8(NULL, 0xff8001), r = Ram8(NULL, 0xff8004) << 8 | Ram8(NULL, 0xff8005), m = Ram8(NULL, 0xff8008) << 8 | Ram8(NULL, 0xff8009), sub = Ram8(NULL, 0xff800c) << 8 | Ram8(NULL, 0xff800d);
	const bool game = g == 2 && !Ram8(NULL, 0xff82d6), vs = game && r == 4 && m == 4; const unsigned now = nCurrentFrame;
	int id[2] = { Ram8(NULL, 0xff864f), Ram8(NULL, 0xff894f) }; c.alt[0] = Ram8(NULL, 0xff8672) != 0; c.alt[1] = Ram8(NULL, 0xff8972) != 0; c.wide = nView == 1;
	if (id[0] == id[1] && c.alt[0] == c.alt[1]) c.alt[Ram8(NULL, 0xff894c) && !Ram8(NULL, 0xff864c) ? 0 : 1] ^= 1;		// mismo personaje: el rival lleva el otro traje
	if (vs && id[0] < 12 && id[1] < 12) {
		if (!c.scene || now < start) { start = now; outAt = 0; } c.scene = 1; c.ch[0] = id[0]; c.ch[1] = id[1]; c.t = int(now - start);
		if (sub == 4) { if (!outAt || now < outAt) outAt = now; c.out = int(now - outAt) + 1; } else { outAt = 0; c.out = 0; }
		c.warm[0] = id[0]; c.warm[1] = id[1]; return &c;
	}
	c.scene = 0; c.out = c.t = 0;
	if (game && r == 0) {		// seleccion y mapa: el rival de la maquina ya se sabe por el destino del avion
		const bool h0 = Ram8(NULL, 0xff864c) != 0, h1 = Ram8(NULL, 0xff894c) != 0; if (h0 && !h1) id[1] = Ram8(NULL, 0xffcc37); else if (h1 && !h0) id[0] = Ram8(NULL, 0xffcc37);
		for (int i = 0; i < 2; ++i) { if (id[i] != seen[i]) { seen[i] = id[i]; still[i] = 0; } else ++still[i]; c.warm[i] = still[i] > 45 && id[i] < 12 ? id[i] : -1; }
	} else if (!(game && r == 4 && m < 4)) { c.warm[0] = c.warm[1] = -1; seen[0] = seen[1] = -1; }
	return &c;
}
int Sf2hdWideWanted() { return bEnabled && !bRanked && nView==1; }
int Sf2hdLuaCrisp() { return bEnabled && !bRanked && pCompositor && nView!=2 && !strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce"); }
const char* Sf2hdLanguageCode() { static const char* const c[9]={"es","en","pt","fr","it","de","ja","zh-tw","ko"}; return c[SfIdioma()]; }
const Sf2hdGlobo* Sf2hdGloboGet() { return bEnabled && !bRanked && pCompositor && nFrameDriver == nBurnDrvActive && !strcmp(BurnDrvGetTextA(DRV_NAME), "sf2ce") ? &Globo : NULL; }
void Sf2hdGloboReady(int on) { bGloboReady = on != 0; }
int Sf2hdWideView() { return bEnabled && !bRanked && bViewValid && bWideFrame && nFrameDriver==nBurnDrvActive; }
void Sf2hdZoomGeometry(float* zoom,float* anchor,float* phase) {
	*zoom=fViewZoom;*anchor=fFrameAnchor;*phase=nFadeFrames ? float(nZoomMix)/nFadeFrames : (nView==1 ? 1.0f : 0.0f);
}
float Sf2hdFollowAnchor(float crop) {
	if(!bViewFollow || crop<=0) return fViewAnchor;
    if(nViewFollowLaw==1) {
        float v=max(fViewFollowVmin,min(45.0f,0.7f*(camera.s-20.0f)));
        float effective=v-fFollowRenderY;
        if(bViewFeetGuard && bWideFrame) {
            float foot=min(224.0f,fFollowFeet);
            float margin=min(fViewFeetMargin,max(0.0f,224.0f-foot));
            effective=min(effective,224.0f-foot-margin);
        }
        // Fraccion continua (precision mejor que 0.25 fila), vertices FLOAT.
        return max(0.0f,min(crop,crop-effective))/crop;
    }
	// Actor sin firma/caja: encuadre conservador al borde inferior del lienzo.
	// No consultar posiciones de cuadros previos ni RAM adelantada para suplirlo.
	if(nFollowActor<0) return bViewFeetGuard && bWideFrame ? 1.0f : fViewAnchor;
	float rest=crop*fViewAnchor;
	// Con head_protect=1 se recupera la solicitud VISTAS4 (sin umbral/mix).
	// feet_guard se aplica despues y SIEMPRE gana a la cabeza si hay conflicto.
	float height=bViewHeadProtect ? fFollowHeight : max(0.0f,
		fViewFollowMix*fFollowHeight+(1.0f-fViewFollowMix)*fFollowLowHeight-40.0f);
	float shift=height*fViewFollowGain;
	if(!bViewHeadProtect) shift=min(shift,max(0.0f,(224.0f-crop)*0.20f-fFollowRenderY));
	float top=min(rest,rest-shift);
	if(bViewHeadProtect) top=min(top,fFollowHead-fViewFollowMargin);
	top=max(0.0f,min(crop,top));
	if(bViewFeetGuard && bWideFrame) {
		// y_pie <= top+(224-crop)-margen. Si el margen es imposible dentro
		// del lienzo, cede primero el margen; nunca se inventan filas exteriores.
		float foot=min(224.0f,fFollowFeet);
		float margin=min(fViewFeetMargin,max(0.0f,224.0f-foot));
		top=max(top,min(crop,max(0.0f,foot+margin-(224.0f-crop))));
	}
	return top/crop;
}

// v30f: lo llama RunFrame en cada cuadro emulado que no se dibuja. Solo lee la RAM.
void Sf2hdSkippedFrame() {
	if(!Sf2hdLuaCrisp()) return;
	if(nSaltados<SALTOS) for(int k=0;k<2;++k) { const unsigned y=k ? 0xff86c8u : 0xff83c8u; const int v=(int(Ram8(NULL,y))<<8)|Ram8(NULL,y+1);
		Salto[nSaltados].pie[k]=float(short(v)); Salto[nSaltados].hdr[k]=Ram8(NULL,k ? 0xff8821u : 0xff8521u) ? 40.0f : float(v); }
	++nSaltados;
}
// v30f: para el pintor, que trabaja antes de mover la camara: cuadros del juego que va a avanzar en este dibujo; 0 = se reinicia o esta cambiando la vista (no se puede prever)
int Sf2hdCameraSteps() {
	return nViewFollowLaw==1 && nView==1 && !bGpuCheck && (nFadeFrames==0 || nZoomMix==nFadeFrames) && camera.valid && camera.view==nView && camera.context==viewContext && !FrameGap(camera.frame) ? 1+nPaso : 0;
}
void Sf2hdResetCamera() { camera.valid=false;camera.vel=0;camera.s=24.0f;feet.valid=false; }
float Sf2hdPresentAnchor(float crop) {

    if(nViewFollowLaw==1) {
        if(!bViewFollow || crop<=0){Sf2hdResetCamera();return fViewAnchor;}
        // Hook y blitter consultan el mismo cuadro. Integrar SOLO una vez por
        // drawSerial; la re-simulacion GGPO sin dibujo nunca llega aqui.
        bool advance=!camera.valid || camera.serial!=drawSerial;
        if(advance) {
            int reset=!camera.valid ? 1 : camera.view!=nView ? 2 : camera.context!=viewContext ? 3 :
                FrameGap(camera.frame) ? 5 : 0;
            float previous=camera.pos;
            if(reset)camera.s=24.0f;
            float mean=(fHdrY[0]+fHdrY[1])*0.5f-16.0f-fFollowRenderY;
            const int pasos=reset ? 0 : min(nPaso,SALTOS);      // v30f
            for(int i=0;i<pasos;++i) camera.s+=fViewFollowAlpha*((Salto[i].hdr[0]+Salto[i].hdr[1])*0.5f-16.0f-fFollowRenderY-camera.s);
            camera.s+=fViewFollowAlpha*(mean-camera.s);
            camera.reset=reset;camera.valid=true;camera.serial=drawSerial;
            camera.frame=unsigned(nCurrentFrame);camera.view=nView;camera.context=viewContext;
            camera.target=Sf2hdFollowAnchor(crop)*crop;
            // Recuperacion anticipada al caer: llegar al suelo con pasos de1fila
            // en vez de esperar a que la guarda dura corrija el ultimo cuadro.
            // Estimacion conservadora SOLO de presentacion; no modifica s/v.
            if(bViewFeetGuard) for(int k=0;k<2;++k) {
                float height=max(0.0f,feet.y[k][0]-40.0f);
                float falling=feet.y[k][1]-feet.y[k][0];
                if(height>0 && falling>=0) {
                    float g=0.6f;
                    float until=(sqrtf(falling*falling+2*g*height)-falling)/g+2.0f;
                    float landing=max(0.0f,204.25f-(224.0f-crop));
                    camera.target=max(camera.target,landing-until);
                }
                // 0043: el pie MOSTRADO (lag2) aterriza con el scroll del arcade
                // (cy) aun subido: guarda futura 204.25+cy. Acercarse a <=2 filas
                // de ella antes del aterrizaje mostrado, tambien en los 2 dibujos
                // en que la RAM ya toco suelo. Evita escalones >2 de la guarda.
                // SOLO en red: offline debe quedar bit a bit como 0038h (cambiaria
                // la traza de saltos VISTAS8); activarlo offline es decision aparte.
                if(kNetGame && feet.y[k][2]>40.0f && (height>0 ? falling>=0 : true)) {
                    float g=0.6f;
                    float until=height>0 ? (sqrtf(falling*falling+2*g*height)-falling)/g+2.0f : (feet.y[k][1]>40.0f ? 2.0f : 1.0f);
                    float landing=min(crop,max(0.0f,204.25f+fRawRenderY-(224.0f-crop)));
                    camera.target=max(camera.target,landing-until-2.0f);
                }
            }
            // Limite por cuadro DIBUJADO. La guarda fisica dura tiene prioridad
            // si un aterrizaje/savestate deja pies realmente fuera del recorte.
            camera.pos=reset ? camera.target : previous+max(-1.0f-pasos,min(1.0f+pasos,camera.target-previous));
            float hard=bViewFeetGuard ? min(crop,max(0.0f,min(224.0f,fFollowFeet)-(224.0f-crop))) : 0.0f;
            camera.pos=max(hard,min(crop,camera.pos));camera.vel=reset ? 0.0f : camera.pos-previous;
            camera.crop=crop;camera.guard=bViewFeetGuard ? min(crop,max(0.0f,min(224.0f,fFollowFeet)-(224.0f-crop))) : 0.0f;
        }
        // Hook/blitter: conservar desplazamiento en filas al cambiar el crop real.
        float target=camera.target+(crop-camera.crop);
        float hard=bViewFeetGuard ? min(crop,max(0.0f,min(224.0f,fFollowFeet)-(224.0f-crop))) : 0.0f;
        return max(hard,min(crop,target+camera.pos-camera.target))/crop;
    }
    float target=Sf2hdFollowAnchor(crop)*crop;
    if(!bViewFollow || crop<=0){Sf2hdResetCamera();return fViewAnchor;}
    // Misma guarda que el objetivo VISTAS5, SIEMPRE despues de suavizar.
    float guard=0;
    if(bViewFeetGuard && bWideFrame) {
        float foot=min(224.0f,fFollowFeet);
        // El objetivo V5 ya reserva feet_margin. La correccion DURA es
        // la minima para conservar el pie real: ese margen absorbe el retardo
        // temporal en vez de imponer escalones de pose a la camara.
        guard=min(crop,max(0.0f,foot-(224.0f-crop)));
    }
    if(camera.valid && camera.serial==drawSerial) {
        // El hook avanza UNA vez; el blitter puede pedir el crop real con redondeos
        // distintos del viewport. Conserva el error temporal en px, no vuelve a
        // integrar ni reinicia por esa diferencia. smooth0 es EXACTAMENTE V5.
        return max(guard,min(crop,target+(camera.pos-camera.target)))/crop;
    }
    int reset=!camera.valid ? 1 : camera.view!=nView ? 2 : camera.context!=viewContext ? 3 :
        fabs(camera.crop-crop)>0.01f ? 4 : (!kNetGame && unsigned(nCurrentFrame)!=camera.frame+1 && unsigned(nCurrentFrame)!=camera.frame) ? 5 :
        fabs(target-camera.target)>28.0f ? 6 : 0;
    camera.reset=reset;
    if(reset || fViewSmooth==0) {camera.pos=target;camera.vel=0;}
    else {
        // Solucion exacta del resorte criticamente amortiguado para dt=1 cuadro.
        float omega=2.0f/max(1.0f,fViewSmooth),e=expf(-omega),delta=camera.pos-target;
        float temp=camera.vel+omega*delta;
        float next=target+(delta+temp)*e;
        float step=max(-fViewMaxSpeed,min(fViewMaxSpeed,next-camera.pos));
        float accel=fViewMaxSpeed/max(1.0f,fViewSmooth*0.5f);
        step=max(camera.vel-accel,min(camera.vel+accel,step));
        // Nunca sobrepasar el objetivo ni acumular deriva de redondeo en reposo.
        if((target-camera.pos)*(target-camera.pos-step)<=0)step=target-camera.pos;
        camera.pos+=step;camera.vel=step;
        if(fabs(target-camera.pos)<0.000244140625f && fabs(camera.vel)<0.000244140625f){camera.pos=target;camera.vel=0;}
    }
    // La seguridad geometrica puede exceder limite dinamico: pies tienen prioridad.
    float safe=max(guard,min(crop,max(0.0f,camera.pos)));
    if(safe!=camera.pos){camera.vel=0;camera.pos=safe;}
    if(!bViewSubpixel && fViewSmooth>0)camera.pos=max(guard,min(crop,floorf(camera.pos*4+0.5f)*0.25f));
    camera.valid=true;camera.serial=drawSerial;camera.frame=unsigned(nCurrentFrame);camera.view=nView;
    camera.context=viewContext;camera.crop=crop;camera.target=target;camera.guard=guard;
    return camera.pos/crop;
}

int Sf2hdOriginalView() { return bEnabled && nView==2 && nHdMix==0; }
const unsigned char* Sf2hdGetHudRows(){return Sf2hdWideView() ? HudRows : NULL;}
const unsigned int* Sf2hdGetHud() { return Sf2hdWideView() ? HudPlane.data() : NULL; }
const wchar_t* Sf2hdViewNotice() {
	if (!bViewNotice) return NULL;
	if ((LONG)(nViewNoticeUntil-GetTickCount())<=0) { bViewNotice=false; return L""; }
	return nView==0 ? L"HD 4:3" : nView==1 ? L"HD 16:9 zoom" : SfT(SFT_VISTA_ORIGINAL);
}
extern char sfLuaShot[64];      // sf2hd.shot("nombre"), solo pruebas (sf2hd_lua.h)
int Sf2hdWantsScreenDump() {
	if (sfLuaShot[0] && !szDumpDir.empty()) return 1;
	return getenv("SF2HD_DUMP_SCREEN") && !szDumpDir.empty() && nDumpEvery>0 && (INT32)nCurrentFrame>=nDumpFrom && (INT32)nCurrentFrame<=nDumpTo && nCurrentFrame%nDumpEvery==0;
}
// v24 LUZ: volcado optativo del cuadro iluminado por la GPU (1536x896, antes de escalarlo a la ventana). SF2HD_DUMP_LIT=1.
int Sf2hdWantsLitDump() {
	return getenv("SF2HD_DUMP_LIT") && !szDumpDir.empty() && nDumpEvery>0 && (INT32)nCurrentFrame>=nDumpFrom && (INT32)nCurrentFrame<=nDumpTo && nCurrentFrame%nDumpEvery==0;
}
void Sf2hdLitDump(const void* pixels,int w,int h,int pitch) {
	std::vector<UINT32> packed(size_t(w)*h);
	for (int y=0;y<h;++y) memcpy(packed.data()+size_t(y)*w,(const unsigned char*)pixels+y*pitch,w*4);
	Dump("lit",packed.data(),w,h);
	if (getenv("SF2HD_DUMP_AUX") && LitAux.size() == size_t(1536) * 896) Dump("aux", LitAux.data(), 1536, 896);      // v24u: material/normales del cuadro
}
void Sf2hdScreenDump(const void* pixels,int w,int h,int pitch) {
	std::vector<UINT32> packed(size_t(w)*h);
	for (int y=0;y<h;++y) memcpy(packed.data()+size_t(y)*w,(const unsigned char*)pixels+y*pitch,w*4);
	if (sfLuaShot[0]) { Dump(sfLuaShot,packed.data(),w,h); sfLuaShot[0]=0; return; }
	Dump("screen",packed.data(),w,h);
}
