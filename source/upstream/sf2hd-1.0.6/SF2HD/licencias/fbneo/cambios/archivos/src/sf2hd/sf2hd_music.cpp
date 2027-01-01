// 0039: SF2CE local streamed replacement. Windows decoder; portable observer/gates API.
#define NOMINMAX
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#undef WINVER
#define WINVER 0x0602
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <shlwapi.h>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <atomic>
#include <fstream>
#include <string>
#include <cmath>
#include <algorithm>
#include <map>
#include <deque>
#include <bcrypt.h>
#include "burnint.h"
#include "z80_intf.h"
#include "sf2hd_music.h"
#pragma comment(lib,"mfplat.lib")
#pragma comment(lib,"mfreadwrite.lib")
#pragma comment(lib,"mfuuid.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"shlwapi.lib")
#pragma comment(lib,"bcrypt.lib")
using Microsoft::WRL::ComPtr;
unsigned int sf2music_fm_mute=0, sf2music_oki_mute=0;
void Sf2hdVersusLog(const char* text);		// sf2hd_fbneo.cpp: una linea en sf2hd/sf2hd.log
namespace {
struct Track {int id,header; const char* file; bool loop;};
const Track tracks[]={
#include "sf2hd_music_tracks.inc"
};
const unsigned char *zrom=nullptr,*zram=nullptr;
bool enabled=false,permitted=true,uncertain=false;
// 0042: local timeline only; no payload/checksum/RAM/net input is changed.
bool onlineAllowed=false,online=false,resim=false,managedLoad=false,onlineFault=false;
int commitFrames=12,nextFrame=0,activeFrame=-1,frontier=-1,committed=-1;
int observedMain=-1,observedAux=-1;
unsigned long long rollbackLoads=0,cancelledEvents=0,committedEvents=0;
struct MusicEvent {int type,a,b,c;}; // accepted, context, final driver-live
struct FrameEvents {int frame;std::vector<MusicEvent> events;};
std::deque<FrameEvents> pendingEvents;
struct ObserverSnapshot {int frame,main,aux,mainTag,auxTag,fm[8],oki[4];};
std::map<const void*,ObserverSnapshot> snapshots;
void event(const char*,int,int);
void applyAccepted(int,int);
void applyContext(bool,bool,int,int);
void queueEvent(int type,int a,int b=0,int c=0) {
 if(pendingEvents.empty()||pendingEvents.back().frame!=activeFrame)return;
 pendingEvents.back().events.push_back({type,a,b,c});
}
void commitEvents();

int mainID=-1,auxID=-1,mainOwner=-1,auxOwner=-1;
int fmOwner[8],okiOwner[4]; // -1 unknown/keep, 0x20..24 effects, otherwise canonical music ID
int preparedID=-1,preparedSamples=0;
void commitEvents() {
 if(!online||resim||onlineFault)return;
 int horizon=activeFrame-commitFrames;
 // A state still retained by GGPO may still be loaded. Never commit events
 // at/after ANY retained state, even when a DLL has a larger prediction window.
 if(snapshots.empty())return;
 for(const auto& saved:snapshots)horizon=std::min(horizon,saved.second.frame-1);
 while(!pendingEvents.empty()&&pendingEvents.front().frame<=horizon) {
  FrameEvents f=std::move(pendingEvents.front());pendingEvents.pop_front();
  for(const auto& e:f.events) {
   if(e.type==0){applyAccepted(e.a,e.b);event("confirmed_track",f.frame,e.a);}
   else if(e.type==1)applyContext((e.a&1)!=0,(e.a&2)!=0,e.b,e.c);
   else {mainID=e.a;auxID=e.b;}
   ++committedEvents;event("commit",f.frame,e.type);
  }
  committed=f.frame;
 }
}

double volume=1.0,fade=0;
std::wstring root;
std::mutex mutex;
std::condition_variable wake;
std::thread worker;
bool quit=false;
// 0040: presentation-only cursors; never scanned/serialized or written to game RAM.
int rate=0;
struct Stream {
 int wanted=-1,id=-1,status=0;unsigned long generation=0;
 std::vector<short> ring=std::vector<short>(524288),pcm;
 size_t readAt=0,writeAt=0,available=0;
 unsigned long long cursor=0;
};
Stream streams[3]; // generic, retained normal, critical
bool continuity=true,criticalContinue=true,combatWindow=false,normalEngaged=false;
bool ending=false,criticalWanted=false,cursorTrace=false;
int battleNormal=-1,lastPhase=-1,lastRound=-1;
int endedBattle=-1; // v28: cancion de pelea ya apagada al acabar el match; el programa de sonido la sigue tocando hasta la musica de victoria
double gains[3]={0,0,0},fromGains[3]={0,0,0},toGains[3]={0,0,0};
int rampLeft=0,rampTotal=1;bool retainedBlock=false;
std::vector<short> prepared;
int normalOf(int id) {static const int map[]={1,2,3,5,4,6,7,8,9,10,11,12};if(id>=1&&id<=12)return id;if(id>=0x79&&id<=0x84)return map[id-0x79];return -1;}
bool criticalOf(int id) {return id>=0x79&&id<=0x84;}
int criticalFor(int normal) {for(int id=0x79;id<=0x84;id++)if(normalOf(id)==normal)return id;return -1;}

unsigned long long underruns=0,blocks=0,starts=0,clipped=0;
FILE* trace=nullptr; FILE* fxRaw=nullptr;FILE* mp3Raw=nullptr; FILE* wav=nullptr; unsigned long wavBytes=0;
const Track* find(int id) {for(const auto& t:tracks)if(t.id==id)return &t;return nullptr;}
bool isMusic(int id) {return find(id)!=nullptr;}
int word(int a) {return zram[a&0x7ff]|(zram[(a+1)&0x7ff]<<8);}
bool live(int bank) {
 if(!zram)return false;
 for(int c=0;c<8;c++)if(word(bank+32*c))return true;
 for(int c=0;c<4;c++)if(word((bank==0x300?0x480:0x400)+16*c))return true;
 return false;
}
void event(const char* name,int a,int b=0) {if(trace){fprintf(trace,"%s,%d,%d,%llu\n",name,a,b,blocks);static const bool memory=getenv("SF2HD_AUD_TRACE")!=nullptr;if(!memory)fflush(trace);}}
void request(int slot,int id,bool restart=false) {
 std::lock_guard<std::mutex> guard(mutex);auto& q=streams[slot];
 if(restart||q.wanted!=id){q.wanted=id;++q.generation;q.available=q.readAt=q.writeAt=0;q.status=0;q.id=-1;q.cursor=0;gains[slot]=fromGains[slot]=toGains[slot]=0;wake.notify_one();}
}
bool seek(IMFSourceReader* reader,double seconds) {
 PROPVARIANT p;PropVariantInit(&p);p.vt=VT_I8;p.hVal.QuadPart=(LONGLONG)(seconds*10000000.0);
 return SUCCEEDED(reader->SetCurrentPosition(GUID_NULL,p));
}
struct Decoder {
 unsigned long generation=~0UL;int id=-1,emptyEnds=0;double loopStart=0;
 const Track* track=nullptr;ComPtr<IMFSourceReader> reader;std::vector<short> pending;size_t pos=0;
};
// v25d: el MP3 entero se lee de una vez a memoria (lectura secuencial de ~5 MB) y se decodifica desde ahi: con el disco duro ocupado
// (carga del arte, otra aplicacion) la musica ya no se queda sin datos a mitad de pista. Solo las pistas de los lectores abiertos (como mucho 3) quedan en memoria. El hilo va por encima de la prioridad normal: decodificar cuesta poco y no debe esperar a los hilos de carga.
bool readWhole(const std::wstring& file,std::vector<BYTE>& out){
 HANDLE h=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);if(h==INVALID_HANDLE_VALUE)return false;
 LARGE_INTEGER sz;bool ok=GetFileSizeEx(h,&sz)&&sz.QuadPart>0&&sz.QuadPart<(64LL<<20);
 if(ok){out.resize((size_t)sz.QuadPart);size_t got=0;while(ok&&got<out.size()){DWORD n=0;ok=ReadFile(h,out.data()+got,(DWORD)std::min<size_t>(out.size()-got,1<<20),&n,nullptr)&&n>0;got+=n;}}
 CloseHandle(h);return ok;
}
// 1.0.5 (29-dic): solo suenan las canciones oficiales del juego. Si el MP3 no es el de fabrica (cambiado, editado o anadido) no se abre y queda la
// musica original del arcade, igual que cuando falta el archivo. Tabla: herramientas/huellas_musica.py (rehacerla al cambiar una cancion).
struct Official {const char *file,*sha;};
const Official official[]={
#include "sf2hd_music_hashes.inc"
};
std::string sha256(const std::vector<BYTE>& b){
 BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;unsigned char digest[32];std::string out;
 if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)!=0)return out;
 if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)==0){
  if(BCryptHashData(hash,(PUCHAR)b.data(),(ULONG)b.size(),0)==0&&BCryptFinishHash(hash,digest,32,0)==0)for(int i=0;i<32;i++){char h[3];sprintf(h,"%02x",digest[i]);out+=h;}
  BCryptDestroyHash(hash);
 }
 BCryptCloseAlgorithmProvider(alg,0);return out;
}
// Vacio = Windows no pudo calcular la huella: no es culpa del archivo, se deja sonar.
bool isOfficial(const char* file,const std::vector<BYTE>& b){
 std::string s=sha256(b);if(s.empty())return true;
 for(const auto& o:official)if(!strcmp(o.file,file)&&s==o.sha)return true;
 return false;
}
// v25d: sin cache entre pistas (memoria): el flujo en memoria de cada lector abierto ya guarda su copia del archivo.
bool trackBytes(int id,const std::wstring& file,std::vector<BYTE>& b){
 if(!readWhole(file,b))return false;event("file_bytes",id,(int)b.size());return true;      // traza: que archivo suena
}
void decodeWorker() {
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
 HRESULT co=CoInitializeEx(nullptr,COINIT_MULTITHREADED),mf=MFStartup(MF_VERSION,MFSTARTUP_LITE);
 Decoder dec[3];int turn=0;
 while(true){
  int slot=-1;
  {std::unique_lock<std::mutex> lock(mutex);
   wake.wait(lock,[&]{if(quit)return true;for(int k=0;k<3;k++)if(streams[k].generation!=dec[k].generation||(dec[k].reader&&streams[k].available<streams[k].ring.size()/2))return true;return false;});
   if(quit)break;
   for(int k=0;k<3;k++){int j=(turn+k)%3;if(streams[j].generation!=dec[j].generation||(dec[j].reader&&streams[j].available<streams[j].ring.size()/2)){slot=j;turn=(j+1)%3;break;}}
  }
  if(slot<0)continue;auto& d=dec[slot];auto& q=streams[slot];
  unsigned long gen;int id;
  {std::lock_guard<std::mutex> lock(mutex);gen=q.generation;id=q.wanted;}
  if(gen!=d.generation){
   d.generation=gen;d.id=id;d.reader.Reset();d.pending.clear();d.pos=0;d.track=find(id);d.loopStart=0;d.emptyEnds=0;
   if(d.track&&SUCCEEDED(mf)){
    std::wstring file=root+std::wstring(d.track->file,d.track->file+strlen(d.track->file));
    std::ifstream side((file+L".loop.txt").c_str());bool valid=true;
    if(side.is_open()&&(!(side>>d.loopStart)||!std::isfinite(d.loopStart)||d.loopStart<0))valid=false;
    ComPtr<IMFAttributes> attr;MFCreateAttributes(&attr,2);attr->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS,FALSE);
    HRESULT hr=E_INVALIDARG;
    if(valid){std::vector<BYTE> bytes;bool good=false;
     if(trackBytes(id,file,bytes)){
      good=isOfficial(d.track->file,bytes);
      if(!good){event("file_changed",id,(int)bytes.size());Sf2hdVersusLog((std::string("musica: ")+d.track->file+" no es la original del juego; suena la del arcade").c_str());}
      ComPtr<IStream> mem;if(good)mem.Attach(SHCreateMemStream(bytes.data(),(UINT)bytes.size()));std::vector<BYTE>().swap(bytes);ComPtr<IMFByteStream> bs;
      if(mem&&SUCCEEDED(MFCreateMFByteStreamOnStream(mem.Get(),&bs))){ComPtr<IMFAttributes> ba;if(SUCCEEDED(bs.As(&ba)))ba->SetString(MF_BYTESTREAM_CONTENT_TYPE,L"audio/mpeg");
       hr=MFCreateSourceReaderFromByteStream(bs.Get(),attr.Get(),&d.reader);}}
     if(FAILED(hr)&&good)hr=MFCreateSourceReaderFromURL(file.c_str(),attr.Get(),&d.reader);}
    if(SUCCEEDED(hr)){
     d.reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE);d.reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM,TRUE);
     ComPtr<IMFMediaType> type;MFCreateMediaType(&type);type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio);type->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_PCM);
     type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2);type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,rate);type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16);
     type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4);type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,rate*4);
     hr=d.reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM,nullptr,type.Get());
     ComPtr<IMFMediaType> actual;if(SUCCEEDED(hr))hr=d.reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM,&actual);
     UINT32 ch=0,hz=0,bits=0;if(actual){actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS,&ch);actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,&hz);actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,&bits);}
     if(ch!=2||hz!=(UINT32)rate||bits!=16)hr=E_INVALIDARG;
    }
    if(FAILED(hr))d.reader.Reset();
   }
   {std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen){q.status=d.reader?0:-1;q.id=id;}}
  }
  if(!d.reader)continue;
  if(d.pos>=d.pending.size()){
   d.pending.clear();d.pos=0;DWORD flags=0;LONGLONG stamp=0;ComPtr<IMFSample> sample;
   HRESULT hr=d.reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM,0,nullptr,&flags,&stamp,&sample);
   if(FAILED(hr)||(flags&MF_SOURCE_READERF_ERROR)){d.reader.Reset();std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen)q.status=-1;continue;}
   if(sample){ComPtr<IMFMediaBuffer> buffer;hr=sample->ConvertToContiguousBuffer(&buffer);BYTE* data=nullptr;DWORD bytes=0;
    if(SUCCEEDED(hr))hr=buffer->Lock(&data,nullptr,&bytes);
    if(SUCCEEDED(hr)){d.pending.assign((short*)data,(short*)data+(bytes/4)*2);buffer->Unlock();d.emptyEnds=0;}
    else {d.reader.Reset();std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen)q.status=-1;continue;}
   }
   if(flags&MF_SOURCE_READERF_ENDOFSTREAM){
    if(d.track->loop){if(++d.emptyEnds>2||!seek(d.reader.Get(),d.loopStart)){d.reader.Reset();std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen)q.status=-1;}}
    else if(d.pending.empty())d.pending.assign(rate,0);
   }
  }
  {std::lock_guard<std::mutex> lock(mutex);if(q.generation!=gen)continue;
   size_t n=std::min(d.pending.size()-d.pos,q.ring.size()-q.available);
   for(size_t i=0;i<n;i++){q.ring[q.writeAt]=d.pending[d.pos++];q.writeAt=(q.writeAt+1)%q.ring.size();}
   q.available+=n;if(q.available>=(size_t)rate/2)q.status=1;
  }
 }
 for(auto& d:dec)d.reader.Reset();if(SUCCEEDED(mf))MFShutdown();if(SUCCEEDED(co))CoUninitialize();
}
void target(int slot,double seconds){
 double next[3]={0,0,0};if(slot>=0)next[slot]=1;
 if(std::equal(next,next+3,toGains))return;
 std::copy(gains,gains+3,fromGains);
 // v28: la rapida empieza en su primer golpe, asi que entra de lleno y la normal se va en 0,1 s (antes las dos se fundian 0,65 s y ese golpe no se oia).
 if(slot==2&&toGains[2]<=0&&gains[2]<=0){fromGains[2]=gains[2]=1;seconds=0.10;}
 std::copy(next,next+3,toGains);
 rampTotal=std::max(1,int(rate*seconds));rampLeft=rampTotal;event("transition",slot,rampTotal);
}
void endBattle(){if(battleNormal>=0){ending=true;criticalWanted=false;event("match_end",battleNormal);}}
void wavWrite(short* pcm,int samples) {if(wav){fwrite(pcm,4,samples,wav);wavBytes+=samples*4;}}
}
void Sf2MusicInit(const unsigned char* rom,int len,const unsigned char* ram,const char* driver) {
 Sf2MusicExit();
 static bool registered=false;if(!registered){atexit(Sf2MusicExit);registered=true;}
 zrom=rom;zram=ram;rate=nBurnSoundRate;volume=1.0;continuity=criticalContinue=true;cursorTrace=getenv("SF2HD_MUSIC_CURSOR")!=nullptr;blocks=underruns=starts=clipped=0;
 onlineAllowed=false;commitFrames=12;onlineFault=false;rollbackLoads=cancelledEvents=committedEvents=0;
 // The observer offsets are specific to the reviewed sound ROM (SHA256 in LEER).
 unsigned int crc=~0U;
 if(len==65536)for(int i=0;i<len;i++){crc^=rom[i];for(int b=0;b<8;b++)crc=(crc>>1)^((0U-(crc&1U))&0xedb88320U);}
 // Expected CRC emitted by the preparation script from the locally reviewed ROM identity.
 enabled=driver&&strcmp(driver,"sf2ce")==0&&len==65536&&(~crc)==0x08f6b60eU&&rate>0;
 wchar_t path[32768];GetModuleFileNameW(nullptr,path,32768);root=path;root=root.substr(0,root.find_last_of(L"\\/")+1);
 std::ifstream ini((root+L"sf2hd\\sf2hd.ini").c_str());std::string line;
 while(std::getline(ini,line)){size_t p=line.find('=');if(p==std::string::npos)continue;
  std::string key=line.substr(0,p);key.erase(std::remove_if(key.begin(),key.end(),[](char c){return c==' '||c=='\t'||c=='\r';}),key.end());
  // v24z: SIN depender del idioma de Windows. La configuracion de FBNeo (cona.cpp) hace setlocale(LC_ALL, "") antes de iniciar el driver;
  // con el separador decimal "," de Windows en espanol strtod leia "0.5" como 0 y la musica MP3 salia con volumen 0 (muda). Se lee con la
  // configuracion regional "C" y se acepta tambien la coma.
  if(key=="music_volume"){std::string t=line.substr(p+1);std::replace(t.begin(),t.end(),',','.');_locale_t c=_create_locale(LC_NUMERIC,"C");char* end=nullptr;
   double v=c?_strtod_l(t.c_str(),&end,c):strtod(t.c_str(),&end);if(c)_free_locale(c);if(end!=t.c_str()&&std::isfinite(v))volume=std::max(0.0,std::min(2.0,v));}
  if(key=="music_online")onlineAllowed=atoi(line.c_str()+p+1)==1;
  if(key=="music_commit_frames")commitFrames=std::max(12,std::min(120,atoi(line.c_str()+p+1)));
  if(key=="music_continuity")continuity=atoi(line.c_str()+p+1)!=0;
  if(key=="music_critical_policy"){std::string value=line.substr(p+1);value.erase(std::remove_if(value.begin(),value.end(),[](char c){return c==' '||c=='\t'||c=='\r';}),value.end());criticalContinue=value!="original";}
  if(key=="music_enabled"&&atoi(line.c_str()+p+1)==0)enabled=false;
 }
 const char* net=getenv("SF2HD_MUSIC_ONLINE");if(net&&*net)onlineAllowed=atoi(net)==1;
 const char* delay=getenv("SF2HD_MUSIC_COMMIT_FRAMES");if(delay&&*delay)commitFrames=std::max(12,std::min(120,atoi(delay)));
 const char* off=getenv("SF2HD_MUSIC_ENABLED");if(off&&atoi(off)==0)enabled=false;
 const char* log=getenv("SF2HD_MUSIC_TRACE");if(log)trace=fopen(log,"w");
 const char* w=getenv("SF2HD_MUSIC_WAV");if(w){wav=fopen(w,"wb");if(wav){if(getenv("SF2HD_AUD_TRACE"))setvbuf(wav,nullptr,_IOFBF,48<<20);char header[44]={0};fwrite(header,1,44,wav);}}
 if(wav&&getenv("SF2HD_MUSIC_CAPTURE_STEMS")){std::string a=w;fxRaw=fopen((a+".effects.raw").c_str(),"wb");mp3Raw=fopen((a+".external.raw").c_str(),"wb");}
 root+=L"sf2hd\\musica\\";Sf2MusicReset();
 if(enabled){quit=false;worker=std::thread(decodeWorker);}event("init",enabled,~crc);event("volume_x1000",(int)(volume*1000+0.5));
}
void Sf2MusicExit() {
 {std::lock_guard<std::mutex> guard(mutex);quit=true;wake.notify_all();}
 if(worker.joinable())worker.join();
 event("exit_rollbacks",(int)rollbackLoads);event("exit_cancelled_events",(int)cancelledEvents);event("exit_committed_events",(int)committedEvents);event("exit_online_fault",onlineFault);
 event("exit_underruns",(int)underruns);event("exit_clipped",(int)clipped);event("exit_starts",(int)starts);
 if(wav){unsigned int h[11]={0x46464952,wavBytes+36,0x45564157,0x20746d66,16,0x20001,(unsigned int)rate,(unsigned int)rate*4,0x100004,0x61746164,wavBytes};fseek(wav,0,SEEK_SET);fwrite(h,1,44,wav);fclose(wav);wav=nullptr;wavBytes=0;}
 if(fxRaw){fclose(fxRaw);fxRaw=nullptr;}if(mp3Raw){fclose(mp3Raw);mp3Raw=nullptr;}
 if(trace){fclose(trace);trace=nullptr;}
 enabled=false;zram=zrom=nullptr;sf2music_fm_mute=sf2music_oki_mute=0;
}
void Sf2MusicReset(){
 pendingEvents.clear();snapshots.clear();nextFrame=0;activeFrame=frontier=committed=-1;observedMain=observedAux=-1;
 mainID=auxID=mainOwner=auxOwner=-1;uncertain=false;fade=0;preparedID=-1;
 std::fill(fmOwner,fmOwner+8,-1);std::fill(okiOwner,okiOwner+4,-1);
 sf2music_fm_mute=sf2music_oki_mute=0;
 for(int i=0;i<3;i++){request(i,-1,true);gains[i]=fromGains[i]=toGains[i]=0;}
 rampLeft=0;combatWindow=normalEngaged=ending=criticalWanted=false;battleNormal=lastPhase=lastRound=endedBattle=-1;event("reset",0);
}
// MODO ENTRENAMIENTO: los guiones cargan estados guardados a mitad de pelea y el juego no vuelve a pedir su cancion. Se deduce de lo que el
// programa de sonido esta tocando (punteros de los canales del banco principal en la RAM del Z80, ya restaurada): si es la misma que suena, sigue
// sin corte; si es otra, se pide. Sin una respuesta clara, lo de siempre. Solo presentacion.
int Sf2hdTrainingAsked();
namespace {
int songInRam(){
 int best=-1,votes=0;
 for(int c=0;c<8;c++){int p=word(0x300+32*c);if(!p)continue;const Track* t=nullptr;for(const auto& q:tracks)if(q.header<=p&&(!t||q.header>t->header))t=&q;
  event("restore_channel",c,p);if(!t)continue;if(best<0||best==t->id){best=t->id;++votes;}else return -1;}
 return votes>=2?best:-1;
}
bool trainingRestore(){
 int id=songInRam();event("restore_song",id,mainID);if(id<0)return false;
 if(id!=mainID||uncertain){
  Sf2MusicReset();if(normalOf(id)>=0){combatWindow=true;lastPhase=lastRound=-1;}
  mainOwner=observedMain=id;applyAccepted(id,0xd300);
 }
 mainOwner=id;auxID=auxOwner=-1;std::fill(fmOwner,fmOwner+8,id);std::fill(okiOwner,okiOwner+4,-1);
 return true;
}
}
void Sf2MusicRestore(){if(managedLoad)return;if(enabled){if(!online&&Sf2hdTrainingAsked()&&trainingRestore())return;Sf2MusicReset();uncertain=true;event("restore_fallback",0);}}
// 1 = la musica MP3 sustituye a la del juego en esta partida (local, o en red con music_online=1): aud_dsound3.cpp usa la entrega continua.
int Sf2MusicDelivery(void){return enabled&&permitted?1:0;}
void Sf2MusicPermit(int permit){permitted=permit!=0;if(!permitted){sf2music_fm_mute=sf2music_oki_mute=0;}}
void Sf2MusicStore(unsigned short address,unsigned char data) {
 if(enabled&&permitted&&address==0xd005)event("command",data,ActiveZ80GetPC());

 if(!enabled||!permitted||address!=0xd020||ActiveZ80GetPC()!=0x02b1)return;
 int header=ActiveZ80GetHL()-1,id=-1;
 for(const auto& t:tracks)if(t.header==header){id=t.id;break;}
 if(id<0)for(int i=0x20;i<=0x24;i++){int p=0x1106+2*i;if(((zrom[p]<<8)|zrom[p+1])==header){id=i;break;}}
 int ix=ActiveZ80GetIX();
 if(ix==0xd300){mainOwner=observedMain=id;}else if(ix==0xd200){auxOwner=observedAux=id;}
 if(online){queueEvent(0,id,ix);return;}
 applyAccepted(id,ix);
}
namespace {
void applyAccepted(int id,int ix) {
 if(ix==0xd300){mainID=id;uncertain=false;endedBattle=-1;
  int normal=normalOf(id);
  if(normal>=0&&combatWindow&&!ending&&(continuity||criticalContinue)){
   if(battleNormal!=normal){battleNormal=normal;normalEngaged=false;request(1,normal,true);request(2,-1,true);event("match_track",normal);}
   // v28: el juego pide la musica rapida en cualquier round; con music_critical_policy=continue la decide applyContext (solo si ese KO
   // termina la partida) y la orden del juego no cambia nada.
   if(!criticalContinue){criticalWanted=criticalOf(id);if(criticalWanted)request(2,id);} // same accepted command does not reset a cursor
   if(!criticalOf(id))event("normal_requested",normal);
  }else if(normal<0&&isMusic(id))endBattle();
 }
 else if(ix==0xd200){auxID=id;}
 event("accepted",id,ix);++starts;
}
}

void Sf2MusicYM(int reg,int data){
 if(!enabled||!permitted||reg!=8||!(data&0x78))return;
 // Cleaning key-on at 065B is not a new owner. Keep its previous tail tag.
 int sp=ActiveZ80GetSP();int ret=ZetReadByte(sp)|(ZetReadByte(sp+1)<<8);
 if(ret==0x067b)return;
 int ix=ActiveZ80GetIX();int c=data&7;
 if(ix>=0xd300&&ix<0xd400)fmOwner[c]=mainOwner;
 else if(ix>=0xd200&&ix<0xd300)fmOwner[c]=auxOwner;
 else fmOwner[c]=-1;
}
void Sf2MusicOKIStart(int chip,int voice){
 if(!enabled||!permitted||chip!=0)return;
 int iy=ActiveZ80GetIY();
 // Only actual starts accepted by the chip arrive here. Busy replays do not.
 if(iy>=0xd480&&iy<0xd4c0)okiOwner[voice]=mainOwner;
 else if(iy>=0xd400&&iy<0xd440)okiOwner[voice]=auxOwner;
 else okiOwner[voice]=-1; // Immediate/uncertain: preserve the effect.
}
// Read-only snapshot once per emulated frame, independent of HD rendering.
void Sf2MusicContext(const unsigned char* ram){
 if(!enabled||!permitted||!ram)return;
 auto b=[&](int a)->int{
#ifdef LSB_FIRST
  return ram[(a&0xffff)^1];
#else
  return ram[a&0xffff];
#endif
 };
 auto w=[&](int a){return (b(a)<<8)|b(a+1);};
 int p=w(0x8008),round=b(0x8a40);
 bool region=b(0x82d6)==0&&b(0x80)!=0&&w(0x8000)==2&&w(0x8004)==4&&p>=6&&p<=16&&b(0x89d4)==0;
 // v28: ultimo tramo de la partida = pelea en curso (fase 0x0A, sin resultado), alguien con un tercio de la vida o menos (0x30, el mismo
 // umbral que usa el juego) y su rival con un round ganado: si cae, se acaba el match. FF83E8/FF86E8 vida, FF864E/FF894E rounds ganados.
 // El round 4 (FF8A40=3) llega con los dos a 1. Tras el KO el juego ya sumo el round, por eso se exige que no haya resultado (FF8AC2=0).
 int h1=w(0x83e8),h2=w(0x86e8);
 bool last=region&&p==0x0a&&b(0x8ac2)==0&&h1<0x8000&&h2<0x8000&&((h1<=0x30&&b(0x894e)==1)||(h2<=0x30&&b(0x864e)==1));
 if(online){queueEvent(1,(region?1:0)|(last?2:0),p,round);return;}
 applyContext(region,last,p,round);
}
namespace {
void applyContext(bool region,bool last,int p,int round){
 if(combatWindow&&!region)endBattle();
 if(region&&!combatWindow){
  // Entered from selection/map/VS, never the 0x10->0x06 inter-round path.
  if(ending||battleNormal>=0){request(1,-1,true);request(2,-1,true);gains[1]=gains[2]=toGains[1]=toGains[2]=0;}
  battleNormal=-1;normalEngaged=ending=criticalWanted=false;event("match_new",round,p);
 }
 if(region&&(p!=lastPhase||round!=lastRound)){
  event("phase",p,round);
  if(p==6&&lastPhase!=6&&battleNormal>=0){criticalWanted=false;event("round_restore",battleNormal);}
 }
 if(last&&criticalContinue&&!criticalWanted&&!ending&&battleNormal>=0){
  int id=criticalFor(battleNormal);criticalWanted=true;request(2,id,true);event("last_round_critical",id,round); // siempre desde el corte
 }
 combatWindow=region;lastPhase=p;lastRound=round;
}
}

void Sf2MusicPrepare(int samples){
 sf2music_fm_mute=sf2music_oki_mute=0;preparedID=-1;preparedSamples=0;retainedBlock=false;
 if(!enabled||!permitted||resim||onlineFault)return;
 commitEvents();if(uncertain)return;
 if(!online){if(!live(0x300))mainID=-1;if(!live(0x200))auxID=-1;}
 int id=isMusic(auxID)?auxID:mainID;
 if(endedBattle>=0&&battleNormal<0&&id==endedBattle){ // silencio tras el apagado: ni vuelve a empezar la MP3 ni asoma la FM original
  request(0,-1);for(int c=0;c<8;c++)if(isMusic(fmOwner[c]))sf2music_fm_mute|=1U<<c;for(int c=0;c<4;c++)if(isMusic(okiOwner[c]))sf2music_oki_mute|=1U<<c;return;
 }
 bool retain=battleNormal>=0&&(continuity||criticalContinue);
 if(retain&&!continuity&&(online?mainID<0:!live(0x300))&&lastPhase!=0x0a){
  // Legacy round stops are immediate. Do not lose the next accepted normal
  // command inside a pending final-fade transaction.
  request(1,-1);request(2,-1);battleNormal=-1;
  normalEngaged=ending=criticalWanted=false;retain=false;
 }
 // Generic songs preserve previous native fallback and auxiliary overlap policy.
 // During final fade the driver's last stage command is not a new generic song.
 request(0,retain&&(!ending||normalOf(id)>=0)?-1:id);
 std::unique_lock<std::mutex> lock(mutex);
 auto ready=[&](int k){return streams[k].id>=0&&streams[k].status==1&&streams[k].available>=(size_t)samples*2;};
 int selected=-1;
 if(retain&&!ending){
  if(ready(1)){normalEngaged=true;selected=1;}
  if(criticalWanted&&normalEngaged){
   if(ready(2))selected=2;
   else if(!criticalContinue)selected=-1;
  }
 }else if(ready(0)&&!(isMusic(auxID)&&mainID>=0&&mainID!=auxID))selected=0;
 // Never fade original fallback into/out of a nonexistent replacement.
 if(retain&&ending)target(selected,0.65);
 else target(selected,(selected==1||selected==2)&&(gains[1]>0||gains[2]>0)?0.65:0.015);
 // v25d: mientras la MP3 pedida se esta abriendo (estado 0) o le faltan datos un instante, silencio con la musica FM apagada: antes
 // sonaba la FM original ese rato y la MP3 entraba "a golpes" (o se mezclaban las dos = distorsion). Solo si la MP3 falla (estado -1)
 // queda la FM de siempre. Solo presentacion (mascaras de audio), sin estado de juego.
 auto hold=[&](){for(int c=0;c<8;c++)if(isMusic(fmOwner[c]))sf2music_fm_mute|=1U<<c;for(int c=0;c<4;c++)if(isMusic(okiOwner[c]))sf2music_oki_mute|=1U<<c;};
 bool loading=false;for(int k=0;k<3;k++){auto& q=streams[k];if(q.wanted>=0&&isMusic(q.wanted)&&q.status==0&&(k!=0||!retain))loading=true;}
 bool active=false;
 for(int k=0;k<3;k++)if(gains[k]>0||toGains[k]>0){
  if(!ready(k)){++underruns;if(streams[k].status!=-1){lock.unlock();hold();}return;}active=true;
 }
 if(!active){if(loading){lock.unlock();hold();}return;}
 prepared.assign(samples*2,0);std::vector<double> mixed(samples*2,0);
 for(int k=0;k<3;k++){
  auto& q=streams[k];if(gains[k]<=0&&toGains[k]<=0)continue;
  auto begin=q.cursor;double first=gains[k],last=first;
  for(int i=0;i<samples;i++){
   double t=rampLeft>0?std::min(1.0,double(rampTotal-rampLeft+i+1)/rampTotal):1.0;
   double gain=rampLeft>0?fromGains[k]+(toGains[k]-fromGains[k])*t:toGains[k];last=gain;
   // Freeze saved normal immediately after its fade reaches zero.
   if(gain<=0)continue;
   for(int ch=0;ch<2;ch++){mixed[i*2+ch]+=q.ring[q.readAt]*gain;q.readAt=(q.readAt+1)%q.ring.size();q.available--;}
   q.cursor++;
  }
  gains[k]=last;
  if(cursorTrace&&trace&&q.cursor!=begin)fprintf(trace,"flow,%d,%d,%llu,%llu,%d,%d,%llu\n",k,q.id,begin,q.cursor,int(first*1000000),int(last*1000000),blocks);
 }
 rampLeft=std::max(0,rampLeft-samples);
 for(int i=0;i<samples*2;i++)prepared[i]=(short)std::max(-32768.0,std::min(32767.0,mixed[i]));
 wake.notify_one();preparedID=selected>=0?streams[selected].id:battleNormal;preparedSamples=samples;retainedBlock=retain&&continuity;
 bool clearCritical=!criticalWanted&&gains[2]==0&&toGains[2]==0&&streams[2].wanted>=0;
 bool clearBattle=ending&&gains[1]==0&&gains[2]==0;
 lock.unlock();
 if(clearCritical)request(2,-1);
 if(clearBattle){request(1,-1);request(2,-1);endedBattle=normalOf(mainID)>=0?mainID:-1;battleNormal=-1;normalEngaged=ending=criticalWanted=false;}
 for(int c=0;c<8;c++)if(isMusic(fmOwner[c]))sf2music_fm_mute|=1U<<c;
 for(int c=0;c<4;c++)if(isMusic(okiOwner[c]))sf2music_oki_mute|=1U<<c;
}
void Sf2MusicMix(short* pcm,int samples){
 if(resim)return;
 ++blocks; if(cursorTrace&&trace)fprintf(trace,"pcm,%d,%llu,%u\n",samples,blocks,(unsigned)nCurrentFrame);
 static int lastID=-2,lastFM=-1,lastOKI=-1;
 if(trace&&(lastID!=preparedID||lastFM!=(int)sf2music_fm_mute||lastOKI!=(int)sf2music_oki_mute)){
  fprintf(trace,"gate,%d,%u,%u,%llu\n",preparedID,sf2music_fm_mute,sf2music_oki_mute,blocks);
  lastID=preparedID;lastFM=sf2music_fm_mute;lastOKI=sf2music_oki_mute;
 }
 if(fxRaw)fwrite(pcm,4,samples,fxRaw);
 std::vector<short> external;if(mp3Raw)external.resize(samples*2,0);
 if(preparedID>=0&&samples==preparedSamples){
  double driverGain=!retainedBlock&&(preparedID==mainID||normalOf(preparedID)>=0)?pow(10.0,-(double)zram[0x3e]*0.75/20.0):1.0;
  for(int i=0;i<samples;i++){
   fade=1.0; // envelope already applied sample-by-sample in Prepare
   for(int ch=0;ch<2;ch++){int music=(int)(prepared[2*i+ch]*volume*fade*driverGain);if(mp3Raw)external[2*i+ch]=(short)music;int v=pcm[2*i+ch]+music;
    if(v>32767||v< -32768)++clipped;pcm[2*i+ch]=(short)std::max(-32768,std::min(32767,v));}
  }
 }else fade=0;
 if(mp3Raw)fwrite(external.data(),4,samples,mp3Raw);
 wavWrite(pcm,samples);
}

// Called after GGPO input synchronization, before the actual driver frame.
void Sf2MusicConfigure(int net,int runahead){
 online=net!=0;Sf2MusicPermit(!runahead&&(!online||onlineAllowed)&&!onlineFault);
}
void Sf2MusicBeginFrame(){
 if(!enabled||!permitted||!online)return;
 if(pendingEvents.size()>=512){onlineFault=true;pendingEvents.clear();for(int k=0;k<3;k++)request(k,-1,true);event("online_fault_capacity",512);return;}
 activeFrame=nextFrame++;
 while(!pendingEvents.empty()&&pendingEvents.back().frame>=activeFrame){cancelledEvents+=pendingEvents.back().events.size();pendingEvents.pop_back();}
 pendingEvents.push_back({activeFrame,{}});frontier=std::max(frontier,activeFrame);
}
void Sf2MusicEndFrame(){
 if(!enabled||!permitted||!online)return;
 queueEvent(2,live(0x300)?observedMain:-1,live(0x200)?observedAux:-1);
}
void Sf2MusicResim(int value){resim=value!=0;}
void Sf2MusicNetSave(const void* buffer,int frame,int length){
 // Optional read-only hash of the exact GGPO simulation payload, no new scan.
 static FILE* hashes=nullptr;static bool checked=false;
 if(!checked){checked=true;const char* path=getenv("SF2HD_NET_STATE_TRACE");if(path)hashes=fopen(path,"w");}
 if(hashes&&frame%30==0&&length>24){
  unsigned long long h=14695981039346656037ULL;const unsigned char* p=(const unsigned char*)buffer;
  for(int i=24;i<length;i++){h^=p[i];h*=1099511628211ULL;}
  fprintf(hashes,"%d,%d,%016llx\n",frame,length-24,h);fflush(hashes);
 }
 if(!enabled||!online||!onlineAllowed)return;
 // GGPO's explicit frame identifies the state BEFORE this emulation frame.
 nextFrame=frame;ObserverSnapshot q={};q.frame=frame;q.main=observedMain;q.aux=observedAux;q.mainTag=mainOwner;q.auxTag=auxOwner;
 std::copy(fmOwner,fmOwner+8,q.fm);std::copy(okiOwner,okiOwner+4,q.oki);snapshots[buffer]=q;
}
void Sf2MusicNetLoadBegin(const void* buffer){
 managedLoad=enabled&&online&&onlineAllowed;if(!managedLoad)return;
 ++rollbackLoads;auto it=snapshots.find(buffer);
 if(it==snapshots.end()||it->second.frame<=committed){
  // An unbounded restore cannot be certified by a fixed delay. Fail closed.
  onlineFault=true;pendingEvents.clear();for(int k=0;k<3;k++)request(k,-1,true);
  sf2music_fm_mute=sf2music_oki_mute=0;event("online_fault_restore",it==snapshots.end()?-1:it->second.frame,committed);return;
 }
 const auto& q=it->second;event("rollback",q.frame,frontier-q.frame+1);
 nextFrame=q.frame;observedMain=q.main;observedAux=q.aux;mainOwner=q.mainTag;auxOwner=q.auxTag;
 std::copy(q.fm,q.fm+8,fmOwner);std::copy(q.oki,q.oki+4,okiOwner);
 while(!pendingEvents.empty()&&pendingEvents.back().frame>=q.frame){cancelledEvents+=pendingEvents.back().events.size();pendingEvents.pop_back();}
}
void Sf2MusicNetLoadEnd(){managedLoad=false;}
void Sf2MusicNetFree(const void* buffer){snapshots.erase(buffer);}
