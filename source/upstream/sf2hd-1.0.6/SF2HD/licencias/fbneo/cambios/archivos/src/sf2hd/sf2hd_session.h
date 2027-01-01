// 0041: diagnostico y politica LOCAL de presentacion; nunca configura GGPO.
#ifndef SF2HD_SESSION_H
#define SF2HD_SESSION_H
#include <string>
#include <vector>
#include <cstdlib>
#include <cerrno>
#include <climits>
#include <cctype>
namespace sf2hd_session {
inline std::string trim(std::string s) {
    const char* ws=" \t\r\n\"'";
    size_t a=s.find_first_not_of(ws),b=s.find_last_not_of(ws);
    return a==std::string::npos ? "" : s.substr(a,b-a+1);
}
inline std::string lower(std::string s) {
    for(size_t i=0;i<s.size();++i)s[i]=char(std::tolower((unsigned char)s[i]));
    return s;
}
inline bool number(std::string s,const char* key,int& out) {
    s=trim(s);
    if(!s.compare(0,std::string(key).size()+1,std::string(key)+"="))s=trim(s.substr(std::string(key).size()+1));
    if(s.empty())return false;
    char* end=NULL;errno=0;long n=std::strtol(s.c_str(),&end,10);
    if(errno || !end || *end || n<INT_MIN || n>INT_MAX)return false;
    out=int(n);return true;
}
struct Session {
    std::string mode="test/local",game="n/a",reason="sin quark";
    int port=-1,remote_port=-1,delay=-1,ranked=-1,fields=0,read=0;
    bool valid=true,refuse=false;
};
// Los indices corresponden al sscanf upstream, sin contar el modo. Campos
// adicionales se conservan en fields y no desplazan el ranked posicional.
inline Session parse(const std::string& cmd) {
    Session s;std::string lc=lower(cmd);size_t p=lc.find("quark:");
    if(p==std::string::npos) {
        // Test game se lanza con el nombre del driver, sin URI de red.
        if(lc.find(" sf2ce")!=std::string::npos)s.game="sf2ce";
        return s;
    }
    size_t end=p;
    // Fightcade entrega el URI como un argumento. Aceptamos espacios alrededor
    // de comas y comillas exteriores; las banderas posteriores quedan fuera.
    bool quoted=p>0 && (cmd[p-1]=='\"' || cmd[p-1]=='\'');char quote=quoted?cmd[p-1]:0;
    while(end<cmd.size()) {
        if((quoted && cmd[end]==quote) || (!quoted && (cmd[end]=='\"' || cmd[end]=='\'')))break;
        if(!quoted && std::isspace((unsigned char)cmd[end])) {
            size_t next=cmd.find_first_not_of(" \t\r\n",end);
            size_t prev=cmd.find_last_not_of(" \t\r\n",end-1);
            if(next==std::string::npos || (cmd[next]!=',' && (prev==std::string::npos || cmd[prev]!=',')))break;
        }
        ++end;
    }
    std::string uri=cmd.substr(p+6,end-p-6);std::vector<std::string> f;
    for(size_t a=0;;) {
        size_t b=uri.find(',',a);f.push_back(trim(uri.substr(a,b==std::string::npos?b:b-a)));
        if(b==std::string::npos)break;a=b+1;
    }
    s.mode=lower(f[0]);s.fields=int(f.size())-1;s.reason="formato valido";
    if(f.size()>1 && !f[1].empty()){s.game=f[1];s.read=1;}
    auto text=[&](size_t i)->bool {if(i>=f.size() || f[i].empty())return false;++s.read;return true;};
    auto num=[&](size_t i,const char* key,int& n)->bool {if(i>=f.size() || !number(f[i],key,n))return false;++s.read;return true;};
    if(s.mode=="served") {
        bool g=s.read==1,id=text(2),p0=num(3,"port",s.port),d=num(4,"delay",s.delay),r=num(5,"ranked",s.ranked);
        s.valid=g && id && p0 && d && r && s.port>0 && s.port<=65535 && s.delay>=0;
        s.refuse=!s.valid || s.ranked!=0;
    } else if(s.mode=="direct") {
        int player=-1;
        bool g=s.read==1,p0=num(2,"localPort",s.port),host=text(3),p1=num(4,"remotePort",s.remote_port),pl=num(5,"player",player),d=num(6,"delay",s.delay),r=num(7,"ranked",s.ranked);
        s.valid=g && p0 && host && p1 && pl && d && r && s.port>0 && s.port<=65535 && s.remote_port>0 && s.remote_port<=65535 && (player==1 || player==2) && s.delay>=0;
        s.refuse=!s.valid || s.ranked!=0;
    } else if(s.mode=="training") {
        bool g=s.read==1,id=text(2),p0=num(3,"port",s.port),d=num(4,"delay",s.delay);
        s.valid=g && id && p0 && d;s.ranked=0; // GGPO fuerza iRanked=0.
    } else if(s.mode=="stream") {
        bool g=s.read==1,id=text(2),p0=num(3,"port",s.port);
        s.valid=g && id && p0;s.ranked=0;
    } else if(s.mode=="replay") {
        // El payload es una ruta/URL opaca, no necesariamente un nombre de juego.
        s.valid=s.read==1;s.game="n/a (payload replay)";s.ranked=0;
    } else if(s.mode=="debugdetector") {
        s.valid=s.read==1;s.ranked=0; // Herramienta local, no partida competitiva.
    } else {s.valid=false;s.refuse=true;}
    // Dos URI son ambiguos: nunca inferir casual por el primero.
    if(lc.find("quark:",end)!=std::string::npos){s.valid=false;s.refuse=true;}
    if(!s.valid)s.reason="ilegible/ambiguo";
    else if(s.refuse)s.reason="ranked no cero";
    return s;
}
inline bool allow(const std::string& value) {return trim(value)=="1";}
}
#endif
