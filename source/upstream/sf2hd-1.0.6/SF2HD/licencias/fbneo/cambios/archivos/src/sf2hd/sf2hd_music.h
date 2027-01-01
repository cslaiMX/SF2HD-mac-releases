// Local presentation only. No field in this API is scanned or written to emulated RAM.
#ifndef SF2HD_MUSIC_H
#define SF2HD_MUSIC_H
#ifdef __cplusplus
extern "C" {
#endif
extern unsigned int sf2music_fm_mute, sf2music_oki_mute;
void Sf2MusicInit(const unsigned char* rom, int len, const unsigned char* ram, const char* driver);
void Sf2MusicExit(void);
void Sf2MusicReset(void);
void Sf2MusicRestore(void);
int Sf2MusicDelivery(void);
void Sf2MusicPermit(int permit);
void Sf2MusicStore(unsigned short address, unsigned char value);
void Sf2MusicYM(int reg, int data);
void Sf2MusicOKIStart(int chip, int voice);
void Sf2MusicContext(const unsigned char* ram); // 0040 read-only presentation context
void Sf2MusicPrepare(int samples);
void Sf2MusicMix(short* pcm, int samples);
void Sf2MusicConfigure(int online,int runahead);
void Sf2MusicBeginFrame(void);
void Sf2MusicEndFrame(void);
void Sf2MusicResim(int value);
void Sf2MusicNetSave(const void* buffer,int frame,int length);
void Sf2MusicNetLoadBegin(const void* buffer);
void Sf2MusicNetLoadEnd(void);
void Sf2MusicNetFree(const void* buffer);
#ifdef __cplusplus
}
#endif
#endif
