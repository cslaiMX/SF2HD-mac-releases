// DirectSound module
#include "burner.h"
#include "aud_dsp.h"
#include <math.h>

#include <InitGuid.h>
#define DIRECTSOUND_VERSION  0x0300			// Only need version from DirectX 3
#include <dsound.h>

#include "dsound_core.h"

// Sound is split into a series of 'segs', one seg for each frame
// The Loop buffer is a multiple of this seg length.
static IDirectSound* pDS = NULL;			// DirectSound interface
static IDirectSoundBuffer* pdsbPrim = NULL;	// Primary buffer
static IDirectSoundBuffer* pdsbLoop = NULL;	// (Secondary) Loop buffer

static int nAudBufferCount = 10;
static int nAudBufferLen = 0;
static int nAudBufferRead = 0;
static int nAudBufferWrite = 0;

static int nDSoundFps;								// Application fps * 100
static long nDSoundVol = 0;

// SF2HD (solo diagnostico): SF2HD_AUD_TRACE=<csv> anota cada entrega de audio a DirectSound y SF2HD_AUD_PCM=<raw> los trozos entregados.
static FILE* pAudTrace = NULL; static FILE* pAudPcm = NULL; static int nAudTraceOn = -1;
void Sf2hdAudMark(char kind, int a, int b, int c, int d)
{
	if (nAudTraceOn < 0) {
		const char* p = getenv("SF2HD_AUD_TRACE"); nAudTraceOn = 0;
		if (p && *p) { pAudTrace = fopen(p, "w"); if (pAudTrace) { nAudTraceOn = 1; setvbuf(pAudTrace, NULL, _IOFBF, 24 << 20); fprintf(pAudTrace, "kind,t_us,frame,a,b,c,d\n"); } }
		p = getenv("SF2HD_AUD_PCM"); if (nAudTraceOn && p && *p) { pAudPcm = fopen(p, "wb"); if (pAudPcm) setvbuf(pAudPcm, NULL, _IOFBF, 1 << 20); }
	}
	if (nAudTraceOn != 1) return;
	LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
	fprintf(pAudTrace, "%c,%lld,%u,%d,%d,%d,%d\n", kind, (long long)(q.QuadPart / (f.QuadPart / 1000000.0)), (unsigned)nCurrentFrame, a, b, c, d);
	if (pAudPcm && (kind == 'F' || kind == 'C')) fwrite(nAudNextSound, 1, nAudAllocSegLen, pAudPcm);
}

// SF2HD_AUD_HEARD=<raw>: copia lo que el cursor de reproduccion acaba de recorrer = lo que suena, antes de que se pise (solo diagnostico).
static void Sf2hdAudHeard(IDirectSoundBuffer* pBuf, DWORD nFrom, long long nBytes, int nLen)
{
	static FILE* f = NULL; static int on = -1; if (on < 0) { const char* p = getenv("SF2HD_AUD_HEARD"); on = 0; if (p && *p) { f = fopen(p, "wb"); if (f) { on = 1; setvbuf(f, NULL, _IOFBF, 48 << 20); } } }
	if (on != 1 || nBytes > (long long)nLen * 100) return;
	while (nBytes > 0) { int n = (int)(nBytes < nLen - (int)nFrom ? nBytes : nLen - (int)nFrom); void *p1 = NULL, *p2 = NULL; DWORD n1 = 0, n2 = 0;
		if (SUCCEEDED(pBuf->Lock(nFrom, n, &p1, &n1, &p2, &n2, 0))) { fwrite(p1, 1, n1, f); pBuf->Unlock(p1, 0, p2, 0); }
		nFrom = (nFrom + n) % nLen; nBytes -= n; }
}

static int DxSoundBufferDiff(int write, int read, int len)
{
	if (write >= read) {
		return (write - read) > (len/2) ? read + len - write : write - read;
	}
	else {
		return (read - write) > (len/2) ? write + len - read : read - write;
	}
}

int DxBlankSound();
// ---- SF2HD: ENTREGA CONTINUA DEL AUDIO (solo mientras el modulo de musica MP3 esta activo: Sf2MusicDelivery()). Solo presentacion:
// no toca la emulacion, la RAM ni el estado guardado; las muestras que produce el juego son las mismas, cambia COMO llegan a DirectSound.
// La entrega de FBNeo (DxSoundCheck / DxSoundFrame, mas abajo, sin cambios) cruje cuando el compositor HD se atasca:
//  a) el audio de los cuadros saltados se calculaba y se tiraba (run.cpp solo entregaba el del cuadro dibujado);
//  b) con menos de 4 trozos en cola se REPETIA el ultimo trozo (17 ms) aunque quedaran 50 ms por sonar;
//  c) si la cola se vaciaba, el buffer circular volvia a sonar desde atras, en bucle;
//  d) la emulacion produce 740 muestras por cuadro y la tarjeta consume 739,56: cada ~28 s se tiraba un trozo entero.
// Aqui: buffer de 4 s (el retardo es el de siempre: lo marca la cola, no el tamano), se entregan todos los cuadros, la cola se mantiene en su
// sitio ajustando 0-4 muestras por cuadro (remuestreo de 16 puntos) y, si se vacia, fundido corto a silencio y vuelta con fundido.
// En red es igual: solo se entregan los cuadros nuevos (RunFrame con bInput 1); los que el rollback repite no llegan aqui. No cambia el ritmo de GGPO.
// SF2HD_AUD_CONT=0 = entrega de siempre.
extern "C" int Sf2MusicDelivery(void); double Sf2hdAudPending();
static IDirectSoundBuffer* pdsbCont = NULL;
static bool bCont = false, bContBlank = true, bContGap = true; static int nContMid = 0;
static int nContLen = 0; static long long nContPlay = 0, nContWrite = 0, nContClear = 0; static DWORD nContLast = 0;
static double fContTime = 0, fContErr = 0, fContAcc = 0; static short nContPrev[2] = { 0, 0 };
#define CONT_HIST 16
#define CONT_PHASES 256
static short nContHist[CONT_HIST * 2]; static float fContTab[(CONT_PHASES + 1) * CONT_HIST];
#define CONT_TARGET 3500				// muestras en cola antes de entregar (79 ms), igual que la media medida de la entrega de siempre
#define CONT_FADE 128					// 3 ms

static double ContNow() { LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); return (double)q.QuadPart / (double)f.QuadPart; }

static void ContPut(long long nAt, const short* pSrc, int nCount)			// pSrc NULL = silencio
{
	if (nCount <= 0) return;
	void *p1 = NULL, *p2 = NULL; DWORD n1 = 0, n2 = 0;
	if (FAILED(pdsbCont->Lock((DWORD)(nAt % nContLen) * 4, nCount * 4, &p1, &n1, &p2, &n2, 0))) return;
	if (pSrc) { memcpy(p1, pSrc, n1); if (p2) memcpy(p2, (const char*)pSrc + n1, n2); }
	else { memset(p1, 0, n1); if (p2) memset(p2, 0, n2); }
	pdsbCont->Unlock(p1, n1, p2, n2);
}

static void ContBlank()
{
	if (!bContBlank) ContPut(0, NULL, nContLen);
	bContBlank = true; bContGap = true; fContErr = fContAcc = 0; nContPrev[0] = nContPrev[1] = 0; memset(nContHist, 0, sizeof(nContHist));
	DWORD nP = 0, nW = 0; pdsbCont->GetCurrentPosition(&nP, &nW);
	nContLast = nP / 4; nContPlay = nContLast; nContClear = nContPlay; nContWrite = nContPlay + CONT_TARGET; fContTime = ContNow();
}

// Cursor de reproduccion sin vueltas (el reloj resuelve las vueltas completas durante un atasco largo). Devuelve el margen ya comprometido.
static int ContUpdate()
{
	DWORD nP = 0, nW = 0; if (FAILED(pdsbCont->GetCurrentPosition(&nP, &nW))) return CONT_FADE;
	double now = ContNow(); int cur = nP / 4, d = (cur - (int)nContLast + nContLen) % nContLen;
	double turns = ((now - fContTime) * nAudSampleRate[0] - d) / nContLen; long long adv = d + (turns > 0.5 ? (long long)(turns + 0.5) : 0) * (long long)nContLen;
	if (adv) Sf2hdAudHeard(pdsbCont, nContLast * 4, (long long)adv * 4, nContLen * 4);
	nContPlay += adv; nContLast = cur; fContTime = now;
	return ((int)(nW / 4) - cur + nContLen) % nContLen + 64;
}

static bool ContStart()
{
	static int nOn = -1; if (nOn < 0) { const char* p = getenv("SF2HD_AUD_CONT"); nOn = (p && *p) ? atoi(p) : 1; }
	if (!nOn) return false;
	if (!pdsbCont) {
		WAVEFORMATEX wfx; memset(&wfx, 0, sizeof(wfx)); wfx.wFormatTag = WAVE_FORMAT_PCM; wfx.nChannels = 2; wfx.nSamplesPerSec = nAudSampleRate[0];
		wfx.wBitsPerSample = 16; wfx.nBlockAlign = 4; wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * 4;
		nContLen = nAudSampleRate[0] * 4;
		DSBUFFERDESC d; memset(&d, 0, sizeof(d)); d.dwSize = sizeof(d); d.dwFlags = DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS | DSBCAPS_CTRLVOLUME;
		d.dwBufferBytes = nContLen * 4; d.lpwfxFormat = &wfx;
		if (FAILED(pDS->CreateSoundBuffer(&d, &pdsbCont, NULL))) { pdsbCont = NULL; nOn = 0; return false; }
	}
	for (int k = 0; k <= CONT_PHASES; k++) { double t = (double)k / CONT_PHASES, sum = 0, w[CONT_HIST];
		for (int z = 0; z < CONT_HIST; z++) { double x = z - (CONT_HIST / 2 - 1) - t, p = 3.14159265358979 * x, h = p / (CONT_HIST / 2); w[z] = fabs(x) >= CONT_HIST / 2 ? 0 : (fabs(x) < 1e-9 ? 1 : sin(p) / p) * (0.42 + 0.5 * cos(h) + 0.08 * cos(2 * h)); sum += w[z]; }
		for (int z = 0; z < CONT_HIST; z++) fContTab[k * CONT_HIST + z] = (float)(w[z] / sum); }
	bContBlank = false; ContPut(0, NULL, nContLen); bContBlank = true;
	pdsbCont->SetVolume(nDSoundVol); pdsbCont->SetCurrentPosition(0);
	if (FAILED(pdsbCont->Play(0, 0, DSBPLAY_LOOPING))) { nOn = 0; return false; }
	DxBlankSound(); pdsbLoop->Stop(); bCont = true; ContBlank(); Sf2hdAudMark('K', 1, CONT_TARGET, nContLen, 0);
	return true;
}

static void ContStop(bool bResume)
{
	if (!bCont) return;
	pdsbCont->Stop(); bCont = false; Sf2hdAudMark('K', 0, 0, 0, 0);
	if (bResume) { DxBlankSound(); pdsbLoop->SetVolume(nDSoundVol); pdsbLoop->Play(0, 0, DSBPLAY_LOOPING); }
}

static bool ContActive()
{
	if (Sf2MusicDelivery()) return bCont || ContStart();
	ContStop(true); return false;
}

static void ContFrame()
{
	static short nOut[(8192 + 8) * 2], nIn[(8192 + CONT_HIST) * 2]; const int n = nAudSegLen; if (n < 2 * CONT_FADE || n > 8000) return;
	int nMin = ContUpdate(); long long nLead = nContWrite - nContPlay;
	if (nLead > CONT_TARGET + 2 * n) { Sf2hdAudMark('D', (int)nLead, nMin, 0, 0); memcpy(nContHist, nAudNextSound + (n - CONT_HIST) * 2, sizeof(nContHist)); bContGap = true; return; }		// avance rapido: sobra audio
	// Con un hueco en marcha (atasco mas largo que la cola, o cuadros que la red no dejo emular) se aprovecha ese mismo silencio para rehacer la cola
	// de una vez; si no, quedaria al limite y cada pequeno retraso daria otro microcorte. Se descuentan los cuadros que run.cpp aun va a recuperar.
	int c = 0;
	if (bContGap || nLead < nMin) {
		double dPend = Sf2hdAudPending() * n - 0.35 * n; long long nEnd = nLead + (long long)dPend;			// cola que habra cuando el juego se ponga al dia
		if (nEnd < CONT_TARGET - n / 2) { Sf2hdAudMark('X', (int)nLead, nMin, (int)dPend, (int)(CONT_TARGET - nEnd)); nContWrite += CONT_TARGET - nEnd; nLead = nContWrite - nContPlay; bContGap = true; nContPrev[0] = nContPrev[1] = 0; fContErr = 0; }
	}
	else if (!nContMid) {
		double e = (double)(nLead - CONT_TARGET); fContErr += (e - fContErr) / 32.0; if (fContErr > 1024) fContErr = 1024; if (fContErr < -1024) fContErr = -1024;
		fContAcc -= fContErr / 256.0; c = (int)floor(fContAcc + 0.5); fContAcc -= c;
	}
	const int m = n + c;
	memcpy(nIn, nContHist, sizeof(nContHist)); memcpy(nIn + 2 * CONT_HIST, nAudNextSound, n * 4); memcpy(nContHist, nAudNextSound + (n - CONT_HIST) * 2, sizeof(nContHist));
	if (c == 0) memcpy(nOut, nIn + CONT_HIST, n * 4);			// sin ajuste: las muestras tal cual, 8 muestras (0,2 ms) despues
	else for (int j = 0; j < m; j++) {			// n muestras -> n + c con un filtro de 16 puntos (seno cardinal con ventana)
		double x = CONT_HIST / 2 + (double)j * n / m; int i = (int)x; double t = (x - i) * CONT_PHASES; int k = (int)t; float u = (float)(t - k);
		const float *a = &fContTab[k * CONT_HIST], *b = a + CONT_HIST; const short* q = nIn + 2 * (i - (CONT_HIST / 2 - 1)); float v[2] = { 0, 0 };
		for (int z = 0; z < CONT_HIST; z++) { float w = a[z] + (b[z] - a[z]) * u; v[0] += w * q[2 * z]; v[1] += w * q[2 * z + 1]; }
		for (int ch = 0; ch < 2; ch++) nOut[j * 2 + ch] = (short)(v[ch] > 32767.f ? 32767 : v[ch] < -32768.f ? -32768 : floor(v[ch] + 0.5f));
	}
	int nSkip = nLead < nMin ? (int)(nMin - nLead) : 0;			// parte que ya no llega a tiempo (atasco mas largo que la cola)
	if (nSkip && nSkip < CONT_FADE) nSkip = CONT_FADE;			// no pisar la cola en fundido del trozo anterior
	if (nSkip > m) nSkip = m;
	if (nSkip) { Sf2hdAudMark('G', (int)nLead, nMin, nSkip, m); bContGap = true; nContPrev[0] = nContPrev[1] = 0; }
	if (nSkip < m) {
		if (bContGap) {
			int f = m - nSkip < CONT_FADE ? m - nSkip : CONT_FADE;
			for (int j = 0; j < f; j++) for (int ch = 0; ch < 2; ch++) {
				int nTail = nContPrev[ch] * (CONT_FADE - 1 - j) / CONT_FADE;			// tras un trozo tirado: cruzar con la cola en fundido del anterior
				nOut[(nSkip + j) * 2 + ch] = (short)(nOut[(nSkip + j) * 2 + ch] * j / CONT_FADE + nTail);
			}
			bContGap = false;
		}
		ContPut(nContWrite + nSkip, nOut + nSkip * 2, m - nSkip);
		nContPrev[0] = nOut[(m - 1) * 2]; nContPrev[1] = nOut[(m - 1) * 2 + 1];
		short tail[CONT_FADE * 2];			// si nadie escribe detras, acaba en fundido y silencio (el siguiente trozo lo pisa)
		for (int j = 0; j < CONT_FADE; j++) for (int ch = 0; ch < 2; ch++) tail[j * 2 + ch] = (short)(nContPrev[ch] * (CONT_FADE - 1 - j) / CONT_FADE);
		ContPut(nContWrite + m, tail, CONT_FADE); bContBlank = false;
	}
	nContWrite += m;
	long long nOld = nContPlay - n; if (nOld - nContClear > nContLen / 2) nContClear = nOld - nContLen / 2;
	if (nOld > nContClear) { ContPut(nContClear, NULL, (int)(nOld - nContClear)); nContClear = nOld; }			// lo ya sonado queda en silencio
	Sf2hdAudMark(nContMid ? 'M' : 'W', (int)nLead, nMin, nSkip, c);
}

// run.cpp: audio de un cuadro emulado sin dibujar (el juego se pone al dia tras un atasco)
void Sf2hdAudMidFrame() { if (bAudOkay && bAudPlaying && pdsbLoop && bCont && Sf2MusicDelivery()) { nContMid = 1; ContFrame(); nContMid = 0; } }

int DxBlankSound()
{
	if (bCont) { if (nAudNextSound) AudWriteSilence(); ContUpdate(); ContBlank(); return 0; }
	void *pData1 = NULL, *pData2 = NULL;
	DWORD nLen1 = 0, nLen2 = 0;

	// Blank the whole loop buffer
	if (FAILED(pdsbLoop->Lock(0, nAudBufferLen, &pData1, &nLen1, &pData2, &nLen2, 0))) {
		return 1;
	}
	memset(pData1, 0, nLen1);
	pdsbLoop->Unlock(pData1, nLen1, pData2, nLen2);

	// Blank the current frame buffer
	if (nAudNextSound) {
		AudWriteSilence();
	}

	pdsbLoop->SetCurrentPosition(0);
	nAudBufferRead = 0;
	nAudBufferWrite = 0;

	return 0;
}

static int DxSoundInit()
{
	if (nAudSampleRate[0] <= 0) {
		return 1;
	}

	nDSoundFps = nAppVirtualFps;

	// Calculate the Seg Length and Loop length (round to nearest sample)
	nAudSegLen = (nAudSampleRate[0] * 100 + (nDSoundFps >> 1)) / nDSoundFps;
	nAudAllocSegLen = nAudSegLen << 2; // 16 bit, 2 channels
	nAudBufferLen = nAudBufferCount * nAudAllocSegLen;

	// Make the format of the sound
	WAVEFORMATEX wfx;
	memset(&wfx, 0, sizeof(wfx));
	wfx.cbSize = sizeof(wfx);
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;										  // stereo
	wfx.nSamplesPerSec = nAudSampleRate[0];	// sample rate
	wfx.wBitsPerSample = 16;								// 16-bit
	wfx.nBlockAlign = 4;									  // bytes per sample
	wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

	// Create the DirectSound interface
	if (FAILED(_DirectSoundCreate(NULL, &pDS, NULL))) {
		return 1;
	}

	// Set the coop level
	pDS->SetCooperativeLevel(hScrnWnd, DSSCL_PRIORITY);

	// Make the primary sound buffer
	DSBUFFERDESC dsbd;
	memset(&dsbd, 0, sizeof(dsbd));
	dsbd.dwSize = sizeof(dsbd);
	dsbd.dwFlags = DSBCAPS_PRIMARYBUFFER;
	if (FAILED(pDS->CreateSoundBuffer(&dsbd, &pdsbPrim, NULL))) {
		AudSoundExit();
		return 1;
	}

	// Set the format of the primary sound buffer (not critical if it fails)
	if (nAudSampleRate[0] < 44100) {
		wfx.nSamplesPerSec = 44100;
	}
	pdsbPrim->SetFormat(&wfx);
	wfx.nSamplesPerSec = nAudSampleRate[0];

	// Make the loop sound buffer
	memset(&dsbd, 0, sizeof(dsbd));
	dsbd.dwSize = sizeof(dsbd);
	dsbd.dwFlags = DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS | DSBCAPS_CTRLVOLUME;
	dsbd.dwBufferBytes = nAudBufferLen;
	dsbd.lpwfxFormat = &wfx;								// Same format as the primary buffer
	if (FAILED(pDS->CreateSoundBuffer(&dsbd, &pdsbLoop, NULL))) {
		AudSoundExit();
		return 1;
	}

	// The next sound block to put in the stream
	nAudNextSound = (short*)malloc(nAudAllocSegLen);
	if (nAudNextSound == NULL) {
		AudSoundExit();
		return 1;
	}

	DspInit();

	return 0;
}

static int DxSoundExit()
{
	DspExit();
	if (pAudTrace) fflush(pAudTrace);

	if (nAudNextSound) {
		free(nAudNextSound);
		nAudNextSound = NULL;
	}

	bCont = false; RELEASE(pdsbCont);
	// Release the (Secondary) Loop Sound Buffer
	RELEASE(pdsbLoop);
	// Release the Primary Sound Buffer
	RELEASE(pdsbPrim);
	// Release the DirectSound interface
	RELEASE(pDS);

	return 0;
}

static void HeardLoop(DWORD nPlay)
{
	static DWORD nPrev = 0; static double t = 0; double now = ContNow(); int d = ((int)nPlay - (int)nPrev + nAudBufferLen) % nAudBufferLen;
	double turns = ((now - t) * nAudSampleRate[0] * 4 - d) / nAudBufferLen; if (t > 0 && now - t < 60) Sf2hdAudHeard(pdsbLoop, nPrev, d + (turns > 0.5 ? (long long)(turns + 0.5) : 0) * (long long)nAudBufferLen, nAudBufferLen);
	nPrev = nPlay; t = now;
}

static int DxSoundCheck()
{
	if (ContActive()) { ContUpdate(); return 0; }
	DWORD nPlay = 0, nWrite = 0;
	pdsbLoop->GetCurrentPosition(&nPlay, &nWrite);
	nAudBufferRead = nPlay / nAudAllocSegLen;

	int nDiff = DxSoundBufferDiff(nAudBufferWrite, nAudBufferRead, nAudBufferCount);
	{ static DWORD nLastPlay = ~0U; if (nPlay != nLastPlay) { nLastPlay = nPlay; HeardLoop(nPlay); Sf2hdAudMark('P', nPlay, nWrite, nAudBufferWrite, nDiff); } }
	if (nDiff < 0) {
		//VidDebug("Dry Buffers", nDiff, nAudBufferRead);
		nAudBufferWrite = nAudBufferRead;
	}

	if (nDiff < 4) {
		//VidDebug("Close to Dry Buffers", nDiff, 0);
		
		// Lock and fill next write buffer segment
		void *pData1 = NULL, *pData2 = NULL;
		DWORD nLen1 = 0, nLen2 = 0;
		if (SUCCEEDED(pdsbLoop->Lock(nAudBufferWrite * nAudAllocSegLen, nAudAllocSegLen, &pData1, &nLen1, &pData2, &nLen2, 0))) {
			Sf2hdAudMark('C', nPlay, nWrite, nAudBufferWrite, nDiff);
			memcpy(pData1, nAudNextSound, nLen1);
			pdsbLoop->Unlock(pData1, nLen1, pData2, nLen2);
			nAudBufferWrite = (nAudBufferWrite + 1) % nAudBufferCount;
		}
	}

	return 0;
}

static int DxSoundFrame()
{
	if (ContActive()) { if (nAudDSPModule[0]) DspDo(nAudNextSound, nAudSegLen); ContFrame(); return 0; }
	DWORD nPlay = 0, nWrite = 0;
	pdsbLoop->GetCurrentPosition(&nPlay, &nWrite);
	nAudBufferRead = nPlay / nAudAllocSegLen;

	int nDiff = DxSoundBufferDiff(nAudBufferWrite, nAudBufferRead, nAudBufferCount);
	if (nDiff > (nAudSegCount[0] - 1)) {
		//VidDebug("Writing too fast", nDiff, 0);
		Sf2hdAudMark('D', nPlay, nWrite, nAudBufferWrite, nDiff);
		return 0;
	}

	// apply DSP to recent frame
	if (nAudDSPModule[0])	{
		DspDo(nAudNextSound, nAudSegLen);
	}

	// Lock and fill next write buffer segment
	void *pData1 = NULL, *pData2 = NULL;
	DWORD nLen1 = 0, nLen2 = 0;
	if (SUCCEEDED(pdsbLoop->Lock(nAudBufferWrite * nAudAllocSegLen, nAudAllocSegLen, &pData1, &nLen1, &pData2, &nLen2, 0))) {
		Sf2hdAudMark('F', nPlay, nWrite, nAudBufferWrite, nDiff);
		memcpy(pData1, nAudNextSound, nLen1);
		pdsbLoop->Unlock(pData1, nLen1, pData2, nLen2);
		nAudBufferWrite = (nAudBufferWrite + 1) % nAudBufferCount;
	}

	return 0;
}

static int DxSoundPlay()
{
	ContStop(false);			// se vuelve a decidir en el siguiente cuadro
	pdsbLoop->SetVolume(nDSoundVol);
	if (FAILED(pdsbLoop->Play(0, 0, DSBPLAY_LOOPING))) {
		return 1;
	}
	bAudPlaying = 1;
	Sf2hdAudMark('I', nAudSegLen, nAudBufferCount, nAudSegCount[0], nDSoundFps);

	return 0;
}

static int DxSoundStop()
{
	bAudPlaying = 0;

	if (bAudOkay == 0) {
		return 1;
	}

	ContStop(false);
	pdsbLoop->Stop();

	return 0;
}

static int DxSoundSetVolume()
{
	if (nAudVolume == 10000) {
		nDSoundVol = DSBVOLUME_MAX;
	} else {
		if (nAudVolume == 0) {
			nDSoundVol = DSBVOLUME_MIN;
		} else {
			nDSoundVol = DSBVOLUME_MAX - (long)(10000.0 * pow(10.0, nAudVolume / -5000.0)) + 100;
		}
	}

	if (nDSoundVol < DSBVOLUME_MIN) {
		nDSoundVol = DSBVOLUME_MIN;
	}

	if (pdsbCont) pdsbCont->SetVolume(nDSoundVol);
	if (FAILED(pdsbLoop->SetVolume(nDSoundVol))) {
		return 0;
	}

	return 1;
}

static int DxGetSettings(InterfaceInfo* pInfo)
{
	TCHAR szString[MAX_PATH] = _T("");

	_sntprintf(szString, MAX_PATH, _T("Audio is delayed by approx. %ims"), int(100000.0 / (nDSoundFps / (nAudSegCount[0] - 1.0))));
	IntInfoAddStringModule(pInfo, szString);

	return 0;
}

struct AudOut AudOutDx = { DxBlankSound, DxSoundInit, DxSoundExit, DxSoundCheck, DxSoundFrame, DxSoundPlay, DxSoundStop, DxSoundSetVolume, DxGetSettings, _T("DirectSound3 audio output") };
