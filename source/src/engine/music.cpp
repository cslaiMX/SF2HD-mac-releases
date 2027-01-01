// Port of SF2HD 1.0.6 src/sf2hd/sf2hd_music.cpp (local streamed replacement for SF2CE).
// Game logic (observer, gates, continuity, critical policy, fades, volume) follows the
// Windows file line by line. Replaced parts:
//   Media Foundation -> AudioToolbox (AudioFile + ExtAudioFile), BCrypt -> CommonCrypto,
//   GetModuleFileNameW/_strtod_l -> configured assets folder / strtod_l.
// Additions (marked "port:"): runtime new/arcade switch, deterministic wait for headless runs.
// Network rollback (NetSave/NetLoad/...) keeps its interface but is never enabled.
#include "music.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CommonCrypto/CommonDigest.h>
#include <pthread.h>
#include <xlocale.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "burnint.h"
#include "z80_intf.h"
#include "sf2hd_music.h"

unsigned int sf2music_fm_mute = 0, sf2music_oki_mute = 0;

// Hooks referenced by the author's driver files whose features are not part of this port.
void Sf2hdVersusLog(const char* text) { fprintf(stderr, "%s\n", text); }
int Sf2hdTrainingAsked() { return 0; }                 // training mode: not ported yet

// ---------------------------------------------------------------------------------------------
// AudioToolbox decoder
namespace game::music {
struct Decoder::Impl {
    std::vector<uint8_t> bytes;
    AudioFileID file = nullptr;
    ExtAudioFileRef ext = nullptr;
    double fileRate = 0;
    static OSStatus readProc(void* self, SInt64 position, UInt32 request, void* buffer, UInt32* actual) {
        auto& b = static_cast<Impl*>(self)->bytes;
        if (position < 0 || position > (SInt64)b.size()) { *actual = 0; return kAudioFileInvalidPacketOffsetError; }
        UInt32 n = (UInt32)std::min<SInt64>(request, (SInt64)b.size() - position);
        memcpy(buffer, b.data() + position, n);
        *actual = n;
        return noErr;
    }
    static SInt64 sizeProc(void* self) { return (SInt64)static_cast<Impl*>(self)->bytes.size(); }
};

Decoder::Decoder() : impl(new Impl) {}
Decoder::~Decoder() { close(); delete impl; }
bool Decoder::isOpen() const { return impl->ext != nullptr; }

void Decoder::close() {
    if (impl->ext) ExtAudioFileDispose(impl->ext);
    if (impl->file) AudioFileClose(impl->file);
    impl->ext = nullptr;
    impl->file = nullptr;
    std::vector<uint8_t>().swap(impl->bytes);
}

bool Decoder::open(const std::string& path, std::vector<uint8_t> bytes, int rate) {
    close();
    OSStatus status = -1;
    if (!bytes.empty()) {
        impl->bytes = std::move(bytes);
        status = AudioFileOpenWithCallbacks(impl, Impl::readProc, nullptr, Impl::sizeProc, nullptr,
                                            kAudioFileMP3Type, &impl->file);
        if (status == noErr) status = ExtAudioFileWrapAudioFileID(impl->file, false, &impl->ext);
        if (status != noErr) close();
    }
    if (status != noErr && !path.empty()) {     // same as MFCreateSourceReaderFromURL fallback
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path.data(), (CFIndex)path.size(), false);
        if (url) {
            status = ExtAudioFileOpenURL(url, &impl->ext);
            CFRelease(url);
        }
        if (status != noErr) { impl->ext = nullptr; close(); }
    }
    if (status != noErr) return false;
    AudioStreamBasicDescription source{}, client{};
    UInt32 size = sizeof(source);
    status = ExtAudioFileGetProperty(impl->ext, kExtAudioFileProperty_FileDataFormat, &size, &source);
    impl->fileRate = source.mSampleRate;
    client.mSampleRate = rate;
    client.mFormatID = kAudioFormatLinearPCM;
    client.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    client.mChannelsPerFrame = 2;
    client.mBitsPerChannel = 16;
    client.mBytesPerFrame = 4;
    client.mFramesPerPacket = 1;
    client.mBytesPerPacket = 4;
    if (status == noErr)
        status = ExtAudioFileSetProperty(impl->ext, kExtAudioFileProperty_ClientDataFormat, sizeof(client), &client);
    // Same check as Windows: actual output must be 2 channels, `rate` Hz, 16 bit.
    AudioStreamBasicDescription actual{};
    size = sizeof(actual);
    if (status == noErr)
        status = ExtAudioFileGetProperty(impl->ext, kExtAudioFileProperty_ClientDataFormat, &size, &actual);
    if (status != noErr || actual.mChannelsPerFrame != 2 || actual.mSampleRate != rate ||
        actual.mBitsPerChannel != 16 || impl->fileRate <= 0) {
        close();
        return false;
    }
    return true;
}

long Decoder::read(int16_t* out, long frames) {
    if (!impl->ext) return -1;
    AudioBufferList list;
    list.mNumberBuffers = 1;
    list.mBuffers[0].mNumberChannels = 2;
    list.mBuffers[0].mDataByteSize = (UInt32)(frames * 4);
    list.mBuffers[0].mData = out;
    UInt32 count = (UInt32)frames;
    if (ExtAudioFileRead(impl->ext, &count, &list) != noErr) return -1;
    return (long)count;
}

bool Decoder::seek(double seconds) {
    // ExtAudioFileSeek takes frames in the file's own sample rate.
    return impl->ext && ExtAudioFileSeek(impl->ext, (SInt64)std::llround(seconds * impl->fileRate)) == noErr;
}

bool readWhole(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    std::streamoff size = file.tellg();
    if (size <= 0 || size >= (64LL << 20)) return false;
    out.resize((size_t)size);
    file.seekg(0);
    return (bool)file.read(reinterpret_cast<char*>(out.data()), size);
}

std::string sha256(const std::vector<uint8_t>& b) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(b.data(), (CC_LONG)b.size(), digest);
    char text[2 * CC_SHA256_DIGEST_LENGTH + 1];
    for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++) snprintf(text + 2 * i, 3, "%02x", digest[i]);
    return text;
}
}

// ---------------------------------------------------------------------------------------------
namespace {
using game::music::Config;
Config config;
std::atomic<bool> wantNew{true};   // port: requested by the user (any thread)
bool playNew = true;               // port: applied on the emulation thread
bool available = false;

struct Track {int id,header; const char* file; bool loop;};
const Track tracks[]={
#include "sf2hd_music_tracks.inc"
};
const unsigned char *zrom=nullptr,*zram=nullptr;
bool enabled=false,permitted=true,uncertain=false;
// 0042: local timeline only; no payload/checksum/RAM/net input is changed.
// port: online play is not part of the Mac build; onlineAllowed stays false.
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
std::string root;
std::mutex mutex;
std::condition_variable wake;
std::condition_variable filled;   // port: decoder progress, used by the deterministic wait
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
int endedBattle=-1; // v28: battle song already faded at match end; the sound program keeps playing it until the victory music
double gains[3]={0,0,0},fromGains[3]={0,0,0},toGains[3]={0,0,0};
int rampLeft=0,rampTotal=1;bool retainedBlock=false;
std::vector<short> prepared;
int normalOf(int id) {static const int map[]={1,2,3,5,4,6,7,8,9,10,11,12};if(id>=1&&id<=12)return id;if(id>=0x79&&id<=0x84)return map[id-0x79];return -1;}
bool criticalOf(int id) {return id>=0x79&&id<=0x84;}
int criticalFor(int normal) {for(int id=0x79;id<=0x84;id++)if(normalOf(id)==normal)return id;return -1;}

unsigned long long underruns=0,blocks=0,starts=0,clipped=0;
FILE* trace=nullptr; FILE* wav=nullptr; unsigned long wavBytes=0;
const Track* find(int id) {for(const auto& t:tracks)if(t.id==id)return &t;return nullptr;}
bool isMusic(int id) {return find(id)!=nullptr;}
int word(int a) {return zram[a&0x7ff]|(zram[(a+1)&0x7ff]<<8);}
bool live(int bank) {
 if(!zram)return false;
 for(int c=0;c<8;c++)if(word(bank+32*c))return true;
 for(int c=0;c<4;c++)if(word((bank==0x300?0x480:0x400)+16*c))return true;
 return false;
}
void event(const char* name,int a,int b=0) {if(trace){fprintf(trace,"%s,%d,%d,%llu\n",name,a,b,blocks);fflush(trace);}}
void request(int slot,int id,bool restart=false) {
 std::lock_guard<std::mutex> guard(mutex);auto& q=streams[slot];
 if(restart||q.wanted!=id){q.wanted=id;++q.generation;q.available=q.readAt=q.writeAt=0;q.status=0;q.id=-1;q.cursor=0;gains[slot]=fromGains[slot]=toGains[slot]=0;wake.notify_one();}
}
// 1.0.5: only the official songs play. A changed/edited/added MP3 is not opened and the
// arcade music stays, exactly as when the file is missing.
struct Official {const char *file,*sha;};
const Official official[]={
#include "sf2hd_music_hashes.inc"
};
bool isOfficial(const char* file,const std::vector<uint8_t>& b){
 std::string s=game::music::sha256(b);if(s.empty())return true;
 for(const auto& o:official)if(!strcmp(o.file,file)&&s==o.sha)return true;
 return false;
}
struct DecoderSlot {
 unsigned long generation=~0UL;int id=-1,emptyEnds=0;double loopStart=0;
 const Track* track=nullptr;game::music::Decoder reader;std::vector<short> pending;size_t pos=0;
};
void decodeWorker() {
 pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED,0);   // Windows: THREAD_PRIORITY_ABOVE_NORMAL
 DecoderSlot dec[3];int turn=0;
 std::vector<short> chunk(4096*2);
 while(true){
  int slot=-1;
  {std::unique_lock<std::mutex> lock(mutex);
   wake.wait(lock,[&]{if(quit)return true;for(int k=0;k<3;k++)if(streams[k].generation!=dec[k].generation||(dec[k].reader.isOpen()&&streams[k].available<streams[k].ring.size()/2))return true;return false;});
   if(quit)break;
   for(int k=0;k<3;k++){int j=(turn+k)%3;if(streams[j].generation!=dec[j].generation||(dec[j].reader.isOpen()&&streams[j].available<streams[j].ring.size()/2)){slot=j;turn=(j+1)%3;break;}}
  }
  if(slot<0)continue;auto& d=dec[slot];auto& q=streams[slot];
  unsigned long gen;int id;
  {std::lock_guard<std::mutex> lock(mutex);gen=q.generation;id=q.wanted;}
  if(gen!=d.generation){
   d.generation=gen;d.id=id;d.reader.close();d.pending.clear();d.pos=0;d.track=find(id);d.loopStart=0;d.emptyEnds=0;
   if(d.track){
    std::string file=root+d.track->file;
    std::ifstream side(file+".loop.txt");bool valid=true;
    if(side.is_open()&&(!(side>>d.loopStart)||!std::isfinite(d.loopStart)||d.loopStart<0))valid=false;
    if(valid){std::vector<uint8_t> bytes;bool good=false;
     if(game::music::readWhole(file,bytes)){
      event("file_bytes",id,(int)bytes.size());
      good=isOfficial(d.track->file,bytes);
      if(!good){event("file_changed",id,(int)bytes.size());Sf2hdVersusLog((std::string("musica: ")+d.track->file+" no es la original del juego; suena la del arcade").c_str());}
      if(good)d.reader.open(file,std::move(bytes),rate);
     }
    }
   }
   {std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen){q.status=d.reader.isOpen()?0:-1;q.id=id;}}
   filled.notify_all();
  }
  if(!d.reader.isOpen())continue;
  if(d.pos>=d.pending.size()){
   d.pending.clear();d.pos=0;
   long got=d.reader.read(chunk.data(),4096);
   if(got<0){d.reader.close();{std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen)q.status=-1;}filled.notify_all();continue;}
   if(got>0){d.pending.assign(chunk.begin(),chunk.begin()+got*2);d.emptyEnds=0;}
   else {   // end of stream
    if(d.track->loop){if(++d.emptyEnds>2||!d.reader.seek(d.loopStart)){d.reader.close();{std::lock_guard<std::mutex> lock(mutex);if(q.generation==gen)q.status=-1;}filled.notify_all();}}
    else d.pending.assign(rate,0);
   }
  }
  {std::lock_guard<std::mutex> lock(mutex);if(q.generation!=gen)continue;
   size_t n=std::min(d.pending.size()-d.pos,q.ring.size()-q.available);
   for(size_t i=0;i<n;i++){q.ring[q.writeAt]=d.pending[d.pos++];q.writeAt=(q.writeAt+1)%q.ring.size();}
   q.available+=n;if(q.available>=(size_t)rate/2)q.status=1;
  }
  filled.notify_all();
 }
 for(auto& d:dec)d.reader.close();
}
void startWorker(){if(enabled&&playNew&&!worker.joinable()){std::lock_guard<std::mutex> lock(mutex);quit=false;worker=std::thread(decodeWorker);}}
void target(int slot,double seconds){
 double next[3]={0,0,0};if(slot>=0)next[slot]=1;
 if(std::equal(next,next+3,toGains))return;
 std::copy(gains,gains+3,fromGains);
 // v28: the critical song starts on its first hit, so it enters at full level and the normal one leaves in 0.1 s.
 if(slot==2&&toGains[2]<=0&&gains[2]<=0){fromGains[2]=gains[2]=1;seconds=0.10;}
 std::copy(next,next+3,toGains);
 rampTotal=std::max(1,int(rate*seconds));rampLeft=rampTotal;event("transition",slot,rampTotal);
}
void endBattle(){if(battleNormal>=0){ending=true;criticalWanted=false;event("match_end",battleNormal);}}
void wavWrite(short* pcm,int samples) {if(wav){fwrite(pcm,4,samples,wav);wavBytes+=samples*4;}}
// port: apply a user switch on the emulation thread. Going to arcade drops the replacement at once
// (FM/ADPCM music is unmuted in the same block); streams keep their cursors, so coming back to the
// new music resumes the retained battle song where it stopped.
void applyMode(){
 bool want=wantNew.load();if(want==playNew)return;
 playNew=want;
 {std::lock_guard<std::mutex> lock(mutex);for(int k=0;k<3;k++)gains[k]=fromGains[k]=toGains[k]=0;rampLeft=0;}
 event("mode",playNew?1:0);
 startWorker();
}
}

namespace game::music {
void configure(const Config& c){config=c;wantNew=c.mode==Mode::New;}
void setMode(Mode m){wantNew=m==Mode::New;}
Mode mode(){return wantNew.load()?Mode::New:Mode::Arcade;}
bool available(){return ::available;}
}

void Sf2MusicInit(const unsigned char* rom,int len,const unsigned char* ram,const char* driver) {
 Sf2MusicExit();
 static bool registered=false;if(!registered){atexit(Sf2MusicExit);registered=true;}
 zrom=rom;zram=ram;rate=nBurnSoundRate;volume=1.0;continuity=criticalContinue=true;cursorTrace=getenv("SF2HD_MUSIC_CURSOR")!=nullptr;blocks=underruns=starts=clipped=0;
 onlineAllowed=false;commitFrames=12;onlineFault=false;rollbackLoads=cancelledEvents=committedEvents=0;
 // The observer offsets are specific to the reviewed sound ROM.
 unsigned int crc=~0U;
 if(len==65536)for(int i=0;i<len;i++){crc^=rom[i];for(int b=0;b<8;b++)crc=(crc>>1)^((0U-(crc&1U))&0xedb88320U);}
 enabled=driver&&strcmp(driver,"sf2ce")==0&&len==65536&&(~crc)==0x08f6b60eU&&rate>0&&!config.assets.empty();
 root=config.assets;if(!root.empty()&&root.back()!='/')root+='/';
 std::ifstream ini(root+"sf2hd/sf2hd.ini");std::string line;
 while(std::getline(ini,line)){size_t p=line.find('=');if(p==std::string::npos)continue;
  std::string key=line.substr(0,p);key.erase(std::remove_if(key.begin(),key.end(),[](char c){return c==' '||c=='\t'||c=='\r';}),key.end());
  // v24z: independent of the system locale; also accepts a decimal comma.
  if(key=="music_volume"){std::string t=line.substr(p+1);std::replace(t.begin(),t.end(),',','.');char* end=nullptr;
   double v=strtod_l(t.c_str(),&end,LC_C_LOCALE);if(end!=t.c_str()&&std::isfinite(v))volume=std::max(0.0,std::min(2.0,v));}
  if(key=="music_commit_frames")commitFrames=std::max(12,std::min(120,atoi(line.c_str()+p+1)));
  if(key=="music_continuity")continuity=atoi(line.c_str()+p+1)!=0;
  if(key=="music_critical_policy"){std::string value=line.substr(p+1);value.erase(std::remove_if(value.begin(),value.end(),[](char c){return c==' '||c=='\t'||c=='\r';}),value.end());criticalContinue=value!="original";}
  if(key=="music_enabled"&&atoi(line.c_str()+p+1)==0)enabled=false;
 }
 const char* off=getenv("SF2HD_MUSIC_ENABLED");if(off&&atoi(off)==0)enabled=false;
 std::string log=config.trace;if(log.empty()&&getenv("SF2HD_MUSIC_TRACE"))log=getenv("SF2HD_MUSIC_TRACE");
 if(!log.empty())trace=fopen(log.c_str(),"w");
 if(!config.wav.empty()){wav=fopen(config.wav.c_str(),"wb");if(wav){char header[44]={0};fwrite(header,1,44,wav);}}
 root+="sf2hd/musica/";Sf2MusicReset();
 available=enabled;playNew=wantNew.load();
 startWorker();event("init",enabled,~crc);event("volume_x1000",(int)(volume*1000+0.5));event("mode",playNew?1:0);
}
void Sf2MusicExit() {
 {std::lock_guard<std::mutex> guard(mutex);quit=true;wake.notify_all();}
 if(worker.joinable())worker.join();
 event("exit_underruns",(int)underruns);event("exit_clipped",(int)clipped);event("exit_starts",(int)starts);
 if(wav){unsigned int h[11]={0x46464952,(unsigned int)wavBytes+36,0x45564157,0x20746d66,16,0x20001,(unsigned int)rate,(unsigned int)rate*4,0x100004,0x61746164,(unsigned int)wavBytes};fseek(wav,0,SEEK_SET);fwrite(h,1,44,wav);fclose(wav);wav=nullptr;wavBytes=0;}
 if(trace){fclose(trace);trace=nullptr;}
 enabled=false;available=false;zram=zrom=nullptr;sf2music_fm_mute=sf2music_oki_mute=0;
}
void Sf2MusicReset(){
 pendingEvents.clear();snapshots.clear();nextFrame=0;activeFrame=frontier=committed=-1;observedMain=observedAux=-1;
 mainID=auxID=mainOwner=auxOwner=-1;uncertain=false;fade=0;preparedID=-1;
 std::fill(fmOwner,fmOwner+8,-1);std::fill(okiOwner,okiOwner+4,-1);
 sf2music_fm_mute=sf2music_oki_mute=0;
 for(int i=0;i<3;i++){request(i,-1,true);gains[i]=fromGains[i]=toGains[i]=0;}
 rampLeft=0;combatWindow=normalEngaged=ending=criticalWanted=false;battleNormal=lastPhase=lastRound=endedBattle=-1;event("reset",0);
}
// Training mode: deduce the song from the Z80 RAM after a state load. Presentation only.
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
int Sf2MusicDelivery(void){return enabled&&permitted&&playNew?1:0;}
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
   // v28: with music_critical_policy=continue the critical song is decided by applyContext only.
   if(!criticalContinue){criticalWanted=criticalOf(id);if(criticalWanted)request(2,id);}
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
 // v28: last stretch of the match: fight running (phase 0x0A, no result), someone at a third of
 // the life or less (0x30) and the rival already has one round: if that player falls, the match ends.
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
  int id=criticalFor(battleNormal);criticalWanted=true;request(2,id,true);event("last_round_critical",id,round);
 }
 combatWindow=region;lastPhase=p;lastRound=round;
}
}

void Sf2MusicPrepare(int samples){
 sf2music_fm_mute=sf2music_oki_mute=0;preparedID=-1;preparedSamples=0;retainedBlock=false;
 if(enabled)applyMode();
 if(!enabled||!permitted||resim||onlineFault||!playNew)return;
 commitEvents();if(uncertain)return;
 if(!online){if(!live(0x300))mainID=-1;if(!live(0x200))auxID=-1;}
 int id=isMusic(auxID)?auxID:mainID;
 if(endedBattle>=0&&battleNormal<0&&id==endedBattle){ // silence after the fade: neither restart the MP3 nor let the FM show
  request(0,-1);for(int c=0;c<8;c++)if(isMusic(fmOwner[c]))sf2music_fm_mute|=1U<<c;for(int c=0;c<4;c++)if(isMusic(okiOwner[c]))sf2music_oki_mute|=1U<<c;return;
 }
 bool retain=battleNormal>=0&&(continuity||criticalContinue);
 if(retain&&!continuity&&(online?mainID<0:!live(0x300))&&lastPhase!=0x0a){
  request(1,-1);request(2,-1);battleNormal=-1;
  normalEngaged=ending=criticalWanted=false;retain=false;
 }
 request(0,retain&&(!ending||normalOf(id)>=0)?-1:id);
 std::unique_lock<std::mutex> lock(mutex);
 if(config.deterministic){
  // port: headless runs wait for the decoder so that every stream decision is reproducible.
  // The window build never waits (Windows behaviour: silence while a song opens).
  auto settled=[&](int k){const auto& q=streams[k];return q.status==-1||(q.status==1&&q.available>=(size_t)samples*2);};
  wake.notify_one();
  filled.wait(lock,[&]{return settled(0)&&settled(1)&&settled(2);});
 }
 auto ready=[&](int k){return streams[k].id>=0&&streams[k].status==1&&streams[k].available>=(size_t)samples*2;};
 int selected=-1;
 if(retain&&!ending){
  if(ready(1)){normalEngaged=true;selected=1;}
  if(criticalWanted&&normalEngaged){
   if(ready(2))selected=2;
   else if(!criticalContinue)selected=-1;
  }
 }else if(ready(0)&&!(isMusic(auxID)&&mainID>=0&&mainID!=auxID))selected=0;
 if(retain&&ending)target(selected,0.65);
 else target(selected,(selected==1||selected==2)&&(gains[1]>0||gains[2]>0)?0.65:0.015);
 // v25d: while the requested MP3 opens (status 0) or briefly lacks data: silence with the FM music
 // muted. Only if the MP3 fails (status -1) does the original FM stay.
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
   if(gain<=0)continue;   // Freeze saved normal immediately after its fade reaches zero.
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
  fprintf(trace,"gate,%d,%u,%u,%llu,%u\n",preparedID,sf2music_fm_mute,sf2music_oki_mute,blocks,(unsigned)nCurrentFrame);
  lastID=preparedID;lastFM=sf2music_fm_mute;lastOKI=sf2music_oki_mute;
 }
 if(preparedID>=0&&samples==preparedSamples){
  double driverGain=!retainedBlock&&(preparedID==mainID||normalOf(preparedID)>=0)?pow(10.0,-(double)zram[0x3e]*0.75/20.0):1.0;
  for(int i=0;i<samples;i++){
   fade=1.0; // envelope already applied sample-by-sample in Prepare
   for(int ch=0;ch<2;ch++){int music=(int)(prepared[2*i+ch]*volume*fade*driverGain);int v=pcm[2*i+ch]+music;
    if(v>32767||v< -32768)++clipped;pcm[2*i+ch]=(short)std::max(-32768,std::min(32767,v));}
  }
 }else fade=0;
 wavWrite(pcm,samples);
}

// Network play is not part of the Mac build. The calls are kept so the driver files compile
// unchanged; Sf2MusicConfigure is never called, so `online` stays false.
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
void Sf2MusicNetSave(const void* buffer,int frame,int){
 if(!enabled||!online||!onlineAllowed)return;
 nextFrame=frame;ObserverSnapshot q={};q.frame=frame;q.main=observedMain;q.aux=observedAux;q.mainTag=mainOwner;q.auxTag=auxOwner;
 std::copy(fmOwner,fmOwner+8,q.fm);std::copy(okiOwner,okiOwner+4,q.oki);snapshots[buffer]=q;
}
void Sf2MusicNetLoadBegin(const void* buffer){
 managedLoad=enabled&&online&&onlineAllowed;if(!managedLoad)return;
 ++rollbackLoads;auto it=snapshots.find(buffer);
 if(it==snapshots.end()||it->second.frame<=committed){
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
