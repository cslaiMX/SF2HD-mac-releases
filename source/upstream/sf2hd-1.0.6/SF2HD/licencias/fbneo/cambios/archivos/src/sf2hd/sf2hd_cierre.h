// ---- SF2HD: NOTA DE CIERRE. Se incluye una sola vez, desde burner/win32/systeminfo.cpp.
// Si el juego se cae, deja sf2hd\cierre.txt con lo justo para encontrar el fallo: que compilacion era, en que punto del programa fue (relativo al
// programa: Windows lo carga cada vez en un sitio distinto y la direccion sola no sirve), los registros, por donde venia y cuanta memoria usaba.
// Sin rutas, nombres ni datos de la persona. No pide memoria nueva: puede que el fallo sea justo ese.
static void Sf2hdCierre(const _EXCEPTION_POINTERS* e)
{
	static char s[8192]; int n = 0; const EXCEPTION_RECORD* r = e->ExceptionRecord; const CONTEXT* c = e->ContextRecord;
	const HMODULE exe = GetModuleHandleA(NULL); const DWORD base = (DWORD)(DWORD_PTR)exe, eip = (DWORD)(DWORD_PTR)r->ExceptionAddress;
	const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(DWORD_PTR)(base + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew); const DWORD fin = base + nt->OptionalHeader.SizeOfImage, cod = base + nt->OptionalHeader.BaseOfCode, codFin = cod + nt->OptionalHeader.SizeOfCode;
	SYSTEMTIME t; GetLocalTime(&t); char mod[MAX_PATH] = ""; const char* nombre = "?"; DWORD mb = base; HMODULE m = NULL;
	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)r->ExceptionAddress, &m) && GetModuleFileNameA(m, mod, MAX_PATH - 1)) { const char* b = strrchr(mod, '\\'); nombre = b ? b + 1 : mod; mb = (DWORD)(DWORD_PTR)m; }
	n += wsprintfA(s + n, "SF2HD cierre %04d-%02d-%02d %02d:%02d:%02d, compilacion %08X\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, nt->FileHeader.TimeDateStamp);
	n += wsprintfA(s + n, "codigo %08X en %s+%08X\r\n", r->ExceptionCode, nombre, eip - mb);
	if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) n += wsprintfA(s + n, "%s %08X\r\n", r->ExceptionInformation[0] == 0 ? "leyendo" : r->ExceptionInformation[0] == 1 ? "escribiendo" : "ejecutando", (DWORD)r->ExceptionInformation[1]);
	n += wsprintfA(s + n, "eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X esp %08X\r\n", c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
	MEMORYSTATUSEX g; g.dwLength = sizeof(g); PROCESS_MEMORY_COUNTERS p; memset(&p, 0, sizeof(p)); p.cb = sizeof(p);
	if (GlobalMemoryStatusEx(&g) && GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p))) n += wsprintfA(s + n, "memoria: juego %u MB (maximo %u), direcciones libres %u MB, PC libre %u de %u MB\r\n", (unsigned)(p.PagefileUsage >> 20), (unsigned)(p.PeakPagefileUsage >> 20), (unsigned)(g.ullAvailVirtual >> 20), (unsigned)(g.ullAvailPhys >> 20), (unsigned)(g.ullTotalPhys >> 20));
	n += wsprintfA(s + n, "camino (dentro del programa):");
	MEMORY_BASIC_INFORMATION q; if (VirtualQuery((LPCVOID)(DWORD_PTR)c->Esp, &q, sizeof(q)) && q.State == MEM_COMMIT) {
		const DWORD* a = (const DWORD*)(DWORD_PTR)(c->Esp & ~3), *z = (const DWORD*)((const BYTE*)q.BaseAddress + q.RegionSize); int k = 0;
		for (int i = 0; i < 8192 && a < z && k < 96; i++, a++) if (*a >= cod && *a < codFin && *a < fin) { n += wsprintfA(s + n, "%s%08X", k % 8 ? " " : "\r\n", *a - base); k++; } }
	n += wsprintfA(s + n, "\r\n\r\n");
	char f[MAX_PATH + 32]; if (!GetModuleFileNameA(NULL, f, MAX_PATH)) return; char* b = strrchr(f, '\\'); if (!b) return; strcpy(b + 1, "sf2hd\\cierre.txt");
	HANDLE h = CreateFileA(f, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL); if (h == INVALID_HANDLE_VALUE) return;
	DWORD w; if (GetFileSize(h, NULL) < 65536) WriteFile(h, s, n, &w, NULL); CloseHandle(h);
}
