// SF2HD v25y FASE 3: ALMACEN DE TEXTURAS EN LA TARJETA (lo incluye vid_directx9.cpp). Ver core/sf2hd_store.h.
// Los hilos de carga leen y descomprimen, como siempre; aqui, en el hilo de video, se sube a la tarjeta lo que ya esta en RAM, con un tope por
// cuadro y en este orden: lo que usa ESTE cuadro, los luchadores de la pelea, el resto. Todavia no se dibuja con estas texturas.
//  - Apagado de fabrica (gpu_store=0): SfStoreTick sale en la primera linea; no hay memoria, texturas ni DXGI.
//  - Nunca espera a la tarjeta: si el bufer de subida sigue ocupado, se sigue en el cuadro siguiente.
//  - Si algo falla se apaga solo hasta cerrar el juego y lo escribe en el registro; el juego sigue por el procesador, igual que hoy.
//  - D3DPOOL_DEFAULT: con el cambio de modo se pierde todo y se vuelve a subir desde RAM (que no se suelta).
#pragma once
#include "core/sf2hd_store.h"
#include <unordered_map>
#include <dxgi1_4.h>
extern bool Sf2hdStoreOn(); extern void Sf2hdStoreAccess(sf2hd::store_fn fn, void* user); extern void Sf2hdStoreOff(const char* why); extern void Sf2hdStoreLog(const char* text);

enum { SFST_BUDGET = 4 * 1024 * 1024, SFST_W = 4096, SFST_H = 256, SFST_RING = 4, SFST_PER_TICK = 2, SFST_CREATE = 64, SFST_MARGIN_MB = 128, SFST_LIMIT_MB = 600 };      // FASE 5: LIMIT = lo mas que puede pedir una pelea, con sus mapas de relieve
struct SfStoreTex { IDirect3DTexture9* t = NULL; unsigned gen = 0; int w = 0, h = 0, rows = 0; bool ready = false, seen = false, checked = false; const sf2hd::store_item* src = NULL; };
struct SfStoreStrip { IDirect3DTexture9* t; int stage, x, y, w, rows; };
struct SfStoreGpu {
	bool ready = false; std::unordered_map<unsigned, SfStoreTex> map; std::vector<unsigned> order; size_t cursor = 0; unsigned epoch = 0;
	unsigned __int64 bytes = 0, pending = 0;      // en la tarjeta (creadas) / por subir
	IDirect3DSurface9* stage[SFST_RING] = {}; int next = 0;
	IDXGIAdapter3* dxgi = NULL; unsigned __int64 usage = 0, budget = 0; unsigned roomTick = 0;
	std::vector<SfStoreStrip> strips; unsigned tick = 0; const char* fail = NULL;
	bool over = false; unsigned overs = 0; unsigned __int64 total = 0;      // FASE 5: esta pelea no cabe (total = lo que pide): no se sube nada y pinta el procesador
	// diagnostico (se acumula hasta que se escribe una linea)
	unsigned __int64 upBytes = 0; double ms = 0, msMax = 0, accessMs = 0; unsigned full = 0, part = 0, waits = 0, created = 0, released = 0; int lost = 0;
};
static SfStoreGpu sfStore;
// Pruebas (solo por variable de entorno): SF2HD_STORE_FAIL = "ancho" | "crear:N" (falla la creacion numero N) | "memoria:N" (como si la tarjeta tuviera N MB) | "limite:N" (tope por pelea de N MB)
static int SfStoreFail(const char* what) { static const char* e = getenv("SF2HD_STORE_FAIL"); size_t n = strlen(what); if (!e || strncmp(e, what, n)) return -1; return e[n] == ':' ? atoi(e + n + 1) : 0; }

static void SfStoreRelease()      // se pierde el dispositivo (cambio de modo, salida) o se apaga
{
	SfStoreGpu& s = sfStore; if (!s.ready && s.map.empty()) return;
	for (auto& kv : s.map) RELEASE(kv.second.t)
	for (int i = 0; i < SFST_RING; ++i) RELEASE(s.stage[i])
	RELEASE(s.dxgi)
	std::unordered_map<unsigned, SfStoreTex>().swap(s.map); std::vector<unsigned>().swap(s.order); std::vector<SfStoreStrip>().swap(s.strips);
	s.ready = s.over = false; s.total = 0; s.cursor = 0; s.epoch = 0; s.bytes = s.pending = 0; s.next = 0; s.fail = NULL; ++s.lost;
}
static void SfStoreShut(const char* why) { SfStoreRelease(); Sf2hdStoreOff(why); }

// Memoria de video de ESTE proceso segun Windows (la misma cuenta que usa el Administrador de tareas) y su tope. false = no se sabe.
static bool SfStoreMemory()
{
	SfStoreGpu& s = sfStore; int fake = SfStoreFail("memoria"); if (!s.dxgi) return false;
	DXGI_QUERY_VIDEO_MEMORY_INFO q; if (FAILED(s.dxgi->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &q))) return false;
	s.usage = q.CurrentUsage; s.budget = fake >= 0 ? (unsigned __int64)fake << 20 : q.Budget; return s.budget != 0;
}
static bool SfStoreInit()
{
	SfStoreGpu& s = sfStore; D3DCAPS9 c; memset(&c, 0, sizeof(c)); char line[240];
	if (bVidDX9LegacyRenderer) { SfStoreShut("el renderizador antiguo no lo admite"); return false; }
	if (FAILED(pD3DDevice->GetDeviceCaps(&c))) { SfStoreShut("la tarjeta no da sus datos"); return false; }
	if (SfStoreFail("ancho") >= 0) c.MaxTextureWidth = 2048;
	if (c.MaxTextureWidth < SFST_W || c.MaxTextureHeight < SFST_W || (c.TextureCaps & (D3DPTEXTURECAPS_POW2 | D3DPTEXTURECAPS_SQUAREONLY))) {
		sprintf(line, "la tarjeta solo admite texturas de %u x %u", (unsigned)c.MaxTextureWidth, (unsigned)c.MaxTextureHeight); SfStoreShut(line); return false; }
	for (int i = 0; i < SFST_RING; ++i) if (FAILED(pD3DDevice->CreateOffscreenPlainSurface(SFST_W, SFST_H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &s.stage[i], NULL))) { s.ready = true; SfStoreShut("no hay memoria para los buferes de subida"); return false; }
	// DXGI solo para preguntar cuanta memoria de video queda (el dispositivo sigue siendo D3D9): el mismo adaptador, por su LUID.
	typedef HRESULT (WINAPI *pfnFactory)(REFIID, void**); LUID id; HMODULE dll = LoadLibraryW(L"dxgi.dll"); pfnFactory make = dll ? (pfnFactory)GetProcAddress(dll, "CreateDXGIFactory1") : NULL; IDXGIFactory1* f = NULL;
	if (make && SUCCEEDED(pD3D->GetAdapterLUID(nD3DAdapter, &id)) && SUCCEEDED(make(__uuidof(IDXGIFactory1), (void**)&f))) {
		IDXGIAdapter1* a = NULL; for (UINT i = 0; !s.dxgi && f->EnumAdapters1(i, &a) == S_OK; ++i) { DXGI_ADAPTER_DESC1 d; if (SUCCEEDED(a->GetDesc1(&d)) && !memcmp(&d.AdapterLuid, &id, sizeof(id))) a->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&s.dxgi); a->Release(); } }
	RELEASE(f)
	s.ready = true; bool known = SfStoreMemory();
	{ D3DADAPTER_IDENTIFIER9 who; if (SUCCEEDED(pD3D->GetAdapterIdentifier(nD3DAdapter, 0, &who))) { who.Description[80] = 0; Sf2hdStoreLog((std::string("tarjeta: ") + who.Description).c_str()); } }
	if (known) sprintf(line, "encendido%s: texturas de hasta %u px, memoria de video %u de %u MB usados", s.lost ? " otra vez" : "", (unsigned)c.MaxTextureWidth, unsigned(s.usage >> 20), unsigned(s.budget >> 20));
	else sprintf(line, "encendido%s: texturas de hasta %u px, memoria de video disponible (aproximada) %u MB", s.lost ? " otra vez" : "", (unsigned)c.MaxTextureWidth, unsigned(pD3DDevice->GetAvailableTextureMem() >> 20));
	Sf2hdStoreLog(line); return true;
}
// Cabe lo que falta por subir? Se pregunta como mucho dos veces por segundo (now = en el acto).
static bool SfStoreRoom(bool now = false)
{
	SfStoreGpu& s = sfStore; if (!now && s.roomTick && s.tick - s.roomTick < 30) return true; s.roomTick = s.tick ? s.tick : 1;
	const unsigned __int64 margin = (unsigned __int64)SFST_MARGIN_MB << 20;
	if (SfStoreMemory()) return s.usage + s.pending + margin <= s.budget;
	return s.pending + margin <= pD3DDevice->GetAvailableTextureMem();
}

// FASE 5: la pelea pasa del limite (o de lo que Windows da a esta tarjeta): se suelta todo y pinta el procesador hasta que otra pelea quepa.
static void SfStoreOver(const char* why)
{
	SfStoreGpu& s = sfStore; if (!s.over && s.overs < 40) { char line[260]; _snprintf(line, sizeof(line), "SIN SITIO, pinta el procesador: la pelea pide %u MB y %s (Windows: %u de %u MB usados; limite %d MB)", unsigned(s.total >> 20), why, unsigned(s.usage >> 20), unsigned(s.budget >> 20), int(SFST_LIMIT_MB)); line[sizeof(line) - 1] = 0; Sf2hdStoreLog(line); }
	if (!s.over) ++s.overs; s.over = true; for (auto& kv : s.map) { SfStoreTex& e = kv.second; if (e.t) { RELEASE(e.t) ++s.released; } e.rows = 0; e.ready = e.checked = false; } s.bytes = 0; s.pending = s.total; s.cursor = 0;
}

// Diagnostico (SF2HD_STORE_CHECK=archivo): lee de vuelta cada textura ya subida, una vez por generacion, y la compara byte a byte con la RAM.
static FILE* SfStoreCheckFile() { static FILE* f = NULL; static bool tried = false; if (!tried) { tried = true; const char* p = getenv("SF2HD_STORE_CHECK"); if (p && *p) { f = fopen(p, "w"); if (f) fputs("tick,pieza,numero,generacion,ancho,alto,bytes_distintos,nombre\n", f); } } return f; }
static long long SfStoreReadback(const SfStoreTex& e)
{
	IDirect3DSurface9 *src = NULL, *rt = NULL, *cpu = NULL; long long bad = -1; D3DLOCKED_RECT lr;
	if (SUCCEEDED(e.t->GetSurfaceLevel(0, &src)) && SUCCEEDED(pD3DDevice->CreateRenderTarget(e.w, e.h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, NULL)) &&
		SUCCEEDED(pD3DDevice->CreateOffscreenPlainSurface(e.w, e.h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, NULL)) && SUCCEEDED(pD3DDevice->StretchRect(src, NULL, rt, NULL, D3DTEXF_NONE)) &&
		SUCCEEDED(pD3DDevice->GetRenderTargetData(rt, cpu)) && SUCCEEDED(cpu->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
		bad = 0; for (int y = 0; y < e.h; ++y) { const unsigned char *a = (const unsigned char*)lr.pBits + size_t(y) * lr.Pitch, *b = (const unsigned char*)(e.src->px + size_t(y) * e.w); if (memcmp(a, b, size_t(e.w) * 4)) for (int x = 0; x < e.w * 4; ++x) bad += a[x] != b[x]; }
		cpu->UnlockRect(); }
	RELEASE(src) RELEASE(rt) RELEASE(cpu) return bad;
}

// Con el arte quieto (el nucleo tiene tomado su cerrojo): casa el almacen con lo que hay en RAM y copia a los buferes de subida lo que toque.
static void SfStoreStep(void*, const sf2hd::store_view& v)
{
	SfStoreGpu& s = sfStore;
	if (v.epoch != s.epoch) {      // algo entro o salio: lo que ya no esta en RAM (o es otra generacion) se suelta tambien aqui
		for (auto& kv : s.map) kv.second.seen = false;
		s.order.clear(); s.pending = s.total = 0; s.cursor = 0; s.epoch = v.epoch;
		for (size_t i = 0; i < v.items_n; ++i) { const sf2hd::store_item& it = v.items[i]; if (it.w > SFST_W || it.h > SFST_W) continue; SfStoreTex& e = s.map[it.id];
			if (e.t && (e.gen != it.gen || e.w != it.w || e.h != it.h)) { s.bytes -= (unsigned __int64)e.w * e.h * 4; RELEASE(e.t) ++s.released; }
			if (!e.t) { e.rows = 0; e.ready = e.checked = false; e.gen = it.gen; e.w = it.w; e.h = it.h; }
			e.seen = true; e.src = &it; s.order.push_back(it.id); s.total += (unsigned __int64)it.w * it.h * 4; if (!e.ready) s.pending += (unsigned __int64)(e.h - e.rows) * e.w * 4; }
		for (auto i = s.map.begin(); i != s.map.end(); ) if (i->second.seen) ++i; else { if (i->second.t) { s.bytes -= (unsigned __int64)i->second.w * i->second.h * 4; RELEASE(i->second.t) ++s.released; } i = s.map.erase(i); }
		static const int fakeLimit = SfStoreFail("limite"); const unsigned __int64 limit = (unsigned __int64)(fakeLimit > 0 ? fakeLimit : int(SFST_LIMIT_MB)) << 20;
		if (s.total > limit) SfStoreOver("pasa del limite por pelea"); else if (!SfStoreRoom(true)) SfStoreOver("no cabe en lo que Windows da a esta tarjeta");
		else if (s.over) { s.over = false; char line[100]; sprintf(line, "vuelve a caber (%u MB): sube otra vez", unsigned(s.total >> 20)); Sf2hdStoreLog(line); }
	}
	if (s.over) { ++s.part; return; }
	if (FILE* f = SfStoreCheckFile()) { int n = 0; for (size_t i = 0; i < s.order.size() && n < 3; ++i) { SfStoreTex& e = s.map[s.order[i]]; if (!e.ready || e.checked) continue; e.checked = true; ++n;
		fprintf(f, "%u,%u,%u,%u,%d,%d,%lld,%s\n", s.tick, s.order[i] >> 28, s.order[i] & 0x0fffffffu, e.gen, e.w, e.h, SfStoreReadback(e), e.src->name); } if (n) fflush(f); }
	if (s.pending && !SfStoreRoom()) { SfStoreOver("ya no cabe en lo que Windows da a esta tarjeta"); return; }
	size_t left = SFST_BUDGET; int used = 0, x = SFST_W, creates = 0; D3DLOCKED_RECT lr = {}; int cur = -1;
	// Sube lo que quepa de un dibujo (en franjas de hasta 256 filas: uno grande sigue en el cuadro siguiente). false = no cabe mas en este cuadro.
	auto put = [&](SfStoreTex& e) -> bool {
		while (!e.ready) {
			int rows = int(left / (size_t(e.w) * 4)); if (rows > SFST_H) rows = SFST_H; if (rows > e.h - e.rows) rows = e.h - e.rows; if (rows <= 0) return false;
			if (!e.t) { if (++creates > SFST_CREATE) return false; static int count = 0; int failAt = SfStoreFail("crear"); ++count;
				if (failAt == count || FAILED(pD3DDevice->CreateTexture(e.w, e.h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &e.t, NULL))) { e.t = NULL; s.fail = "no se pudo crear una textura"; return false; }
				s.bytes += (unsigned __int64)e.w * e.h * 4; ++s.created; }
			if (x + e.w > SFST_W) {      // otro bufer (el anterior esta lleno a lo ancho)
				if (used == SFST_PER_TICK) return false;
				HRESULT r = s.stage[s.next]->LockRect(&lr, NULL, D3DLOCK_DONOTWAIT); if (FAILED(r)) { if (r == D3DERR_WASSTILLDRAWING) ++s.waits; else s.fail = "no se pudo escribir el bufer de subida"; return false; }
				if (cur >= 0) s.stage[cur]->UnlockRect(); cur = s.next; s.next = (s.next + 1) % SFST_RING; ++used; x = 0; }
			for (int y = 0; y < rows; ++y) memcpy((unsigned char*)lr.pBits + size_t(y) * lr.Pitch + size_t(x) * 4, e.src->px + size_t(e.rows + y) * e.w, size_t(e.w) * 4);
			SfStoreStrip p = { e.t, cur, x, e.rows, e.w, rows }; s.strips.push_back(p);
			size_t n = size_t(rows) * e.w * 4; x += e.w; left -= n; s.pending -= n; s.upBytes += n; e.rows += rows; e.ready = e.rows == e.h;
		}
		return true; };
	bool room = true, all = !v.frame_gaps;
	for (size_t i = 0; i < v.frame_n; ++i) { auto k = s.map.find(v.frame[i].id); if (k == s.map.end() || k->second.gen != v.frame[i].gen) { all = false; continue; }
		if (!k->second.ready && room && !s.fail) room = put(k->second); all = all && k->second.ready; }
	if (v.frame_n || v.frame_gaps) ++(all ? s.full : s.part);      // con las imagenes de este cuadro, se podria pintar entero desde la tarjeta?
	while (s.pending && room && !s.fail && s.cursor < s.order.size()) { room = put(s.map[s.order[s.cursor]]); if (room) ++s.cursor; }
	if (cur >= 0) s.stage[cur]->UnlockRect();
}

// Una vez por cuadro pintado, antes de dibujar.
static void SfStoreTick()
{
	if (!Sf2hdStoreOn()) return;
	SfStoreGpu& s = sfStore; if (!s.ready && !SfStoreInit()) return;
	LARGE_INTEGER a, b, m, hz; QueryPerformanceFrequency(&hz); QueryPerformanceCounter(&a);
	++s.tick; s.strips.clear(); Sf2hdStoreAccess(SfStoreStep, NULL); QueryPerformanceCounter(&m);
	for (size_t i = 0; i < s.strips.size() && !s.fail; ++i) { const SfStoreStrip& p = s.strips[i]; IDirect3DSurface9* d = NULL; RECT r = { p.x, 0, p.x + p.w, p.rows }; POINT at = { 0, p.y };
		if (FAILED(p.t->GetSurfaceLevel(0, &d)) || FAILED(pD3DDevice->UpdateSurface(s.stage[p.stage], &r, d, &at))) s.fail = "no se pudo subir una textura"; RELEASE(d) }
	QueryPerformanceCounter(&b); double ms = double(b.QuadPart - a.QuadPart) * 1000.0 / double(hz.QuadPart); s.ms += ms; if (ms > s.msMax) s.msMax = ms; s.accessMs += double(m.QuadPart - a.QuadPart) * 1000.0 / double(hz.QuadPart);
	if (s.fail) { SfStoreShut(s.fail); return; }
	static FILE* csv = NULL; static int every = -1; if (every < 0) { const char* p = getenv("SF2HD_STORE_CSV"); const char* e = getenv("SF2HD_STORE_EVERY"); every = e && atoi(e) > 0 ? atoi(e) : 60; if (p && *p) csv = fopen(p, "w");
		if (csv) fputs("cuadro;texturas;listas;mb_tarjeta;mb_pendientes;mb_subidos;ms_total;ms_max;ms_copia;completos;incompletos;esperas;creadas;soltadas;video_mb;tope_mb;reinicios\n", csv); }
	if (csv && s.tick % every == 0) { unsigned ready = 0; for (auto& kv : s.map) ready += kv.second.ready; SfStoreMemory(); const double M = 1048576.0;
		fprintf(csv, "%u;%u;%u;%.1f;%.1f;%.2f;%.3f;%.3f;%.3f;%u;%u;%u;%u;%u;%.1f;%.0f;%d\n", (unsigned)nCurrentFrame, (unsigned)s.map.size(), ready, double(s.bytes) / M, double(s.pending) / M, double(s.upBytes) / M, s.ms, s.msMax, s.accessMs, s.full, s.part, s.waits, s.created, s.released, double(s.usage) / M, double(s.budget) / M, s.lost); if (every > 1) fflush(csv);      // separado por ; (el decimal puede ser una coma)
		s.upBytes = 0; s.ms = s.msMax = s.accessMs = 0; s.full = s.part = s.waits = s.created = s.released = 0; }
}
