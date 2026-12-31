#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
#include <filesystem>
#include <fstream>
#include <cstring>
#include <sstream>
#include <charconv>
#include <map>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <algorithm>
#include "../../src/compat_image.h"
#include "ysx_registration.h"
#include "ysx_content_service.h"
#include "registry.h"
#include "ysx_system_service.h"
#include "ysx_system_policy.h"
#include "ysx_save_service.h"
#include "ysx_ui_service.h"
#include "ysx_plugin_util.h"
namespace {
namespace fs=std::filesystem;
using U=uint32_t;
using Values=std::map<std::string,int64_t>;
const YsXModHostAPI* host=nullptr;
fs::path root;
std::mutex guard;
// Only a committed load or reset replaces the session base. Target slots
// never contribute keys. An explicit zero overrides a nonzero base value.
Values current,edits;
bool writable=false;
Values merged(){
    auto result=current;
    for(const auto& kv:edits)result.insert_or_assign(kv.first,kv.second);
    return result;
}
const int64_t* valueOf(const std::string& key){
    auto i=edits.find(key);
    if(i!=edits.end())return &i->second;
    auto j=current.find(key);
    return j==current.end()?nullptr:&j->second;
}
std::vector<std::string> keys;
std::map<std::string,U> handles;
std::atomic<uint64_t> revision{1};
constexpr U first=0x11000000u, limit=0x12000000u;
void log(const char* tag,const std::string& msg,bool warn=false){
    if(host)(warn?host->log_warn:host->log_info)("SAVE_CORE",tag,msg.c_str());
}
std::string part(const char* p){
    if(!p||!*p)return {};
    std::string s(p);
    if(s.size()>512)return {};
    for(char& c:s){
        if(c>='A'&&c<='Z')c+=32;
        if(static_cast<unsigned char>(c)<32||c=='='||c=='/'||c=='\\')return {};
    }
    return s;
}
std::string name(const char* owner,const char* key){
    auto a=part(owner),b=part(key);return a.empty()||b.empty()?"":a+"/"+b;
}
DWORD batchThread=0;
U batchStart=0;
bool canAllocate(){return !batchThread || batchThread==GetCurrentThreadId();}
U bindKey(const char* owner,const char* key){
    auto s=name(owner,key);if(s.empty()||(s.rfind("@manifest/",0)==0||s.rfind("@itemids/",0)==0))return 0;
    std::lock_guard l(guard);auto i=handles.find(s);if(i!=handles.end())return i->second;
    if(!canAllocate()||keys.size()>=limit-first)return 0;
    U id=first+U(keys.size());keys.push_back(s);handles.emplace(s,id);return id;
}
int get(const char* owner,const char* key,int64_t* value){
    if(!value)return 0;
    auto s=name(owner,key);if((s.rfind("@manifest/",0)==0||s.rfind("@itemids/",0)==0))return 0;std::lock_guard l(guard);auto v=valueOf(s);
    *value=v?*v:0;return v!=nullptr;
}
int set(const char* owner,const char* key,int64_t v){
    auto s=name(owner,key);if(s.empty()||(s.rfind("@manifest/",0)==0||s.rfind("@itemids/",0)==0))return 0;
    std::lock_guard l(guard);if(!writable)return 0;edits[s]=v;++revision;return 1;
}
std::map<std::string,uint64_t> scriptGrants;
uint64_t lastGrant(const char* owner,const char* key){
    auto k=name(owner,key);
    std::lock_guard l(guard);
    auto it=scriptGrants.find(k);
    return writable&&it!=scriptGrants.end()?it->second:0;
}
std::map<U,std::pair<YsXSaveHandleQueryFn,void*>> runtimeHandles;
YsXSaveSessionResetFn sessionObserver=nullptr;
void* sessionObserverUser=nullptr;
U allocRuntimeHandle(YsXSaveHandleQueryFn fn,void* user){
    if(!fn)return 0;
    std::lock_guard l(guard);
    if(!canAllocate()||keys.size()>=limit-first)return 0;
    U id=first+U(keys.size());
    keys.emplace_back();
    runtimeHandles[id]={fn,user};
    return id;
}
int querySessionState(uint64_t* outSession,int* outWritable,int* outInLoad);
void setSessionObserver(YsXSaveSessionResetFn fn,void* user){
    std::lock_guard l(guard);
    sessionObserver=fn;sessionObserverUser=user;
}
void notifySessionObserver(uint64_t sess,bool writ){
    YsXSaveSessionResetFn fn=nullptr;void* user=nullptr;
    {std::lock_guard l(guard);fn=sessionObserver;user=sessionObserverUser;}
    if(fn)fn(sess,writ?1:0,user);
}
U beginHandles(){
    std::lock_guard l(guard);
    if(batchThread)return 0;
    batchThread=GetCurrentThreadId();
    return batchStart=first+U(keys.size());
}
void finishHandles(int commit){
    std::lock_guard l(guard);
    if(batchThread!=GetCurrentThreadId())return;
    if(!commit){
        while(keys.size()>batchStart-first){
            runtimeHandles.erase(first+U(keys.size()-1));
            if(!keys.back().empty())handles.erase(keys.back());
            keys.pop_back();
        }
    }
    batchThread=batchStart=0;
}
int readVanillaFlag(uint32_t flag_id);
uint32_t readVanillaItemCount(uint32_t item_id);
YsXSaveServiceV1 service{sizeof(service),1,bindKey,get,set,[](){return revision.load();},lastGrant,allocRuntimeHandle,querySessionState,setSessionObserver,beginHandles,finishHandles,readVanillaFlag,readVanillaItemCount};
std::string hash(const std::string& data){
    BCRYPT_ALG_HANDLE h=nullptr;unsigned char buf[32]{};
    if(BCryptOpenAlgorithmProvider(&h,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    auto rc=BCryptHash(h,nullptr,0,(PUCHAR)data.data(),ULONG(data.size()),buf,sizeof(buf));
    BCryptCloseAlgorithmProvider(h,0);if(rc<0)return {};
    std::string s;for(auto x:buf){s+="0123456789abcdef"[x>>4];s+="0123456789abcdef"[x&15];}return s;
}
struct File {
    fs::path path;
    std::string slot;
    bool writing=false,failed=false;
    size_t written=0;
};
File identify(const char* path,int mode){
    if(!path||mode<0||mode>2)return {};
    size_t len=strlen(path);
    if(len<16||_stricmp(path+len-8,"user.dat"))return {};
    std::string s(path);
    auto p=fs::path(s);auto slot=part(p.parent_path().filename().u8string().c_str());
    if(slot.size()!=7||slot.substr(0,4)!="save"||slot.find_first_not_of("0123456789",4)!=slot.npos)return {};
    return {p,slot,mode==1};
}
struct Snapshot {
    std::string slot,digest;
    Values values;
    uint64_t ticket=0;
    bool valid=false,hasBackup=false;
};
Snapshot pending, active;
std::string loadedImage;
uint64_t nextTicket=0, session=0;

Values captured;
bool encoded=false;
Snapshot identity(const File& f){
    std::ifstream in(f.path,std::ios::binary|std::ios::ate);
    auto n=in.tellg();
    if(n<=0||n>32*1024*1024||(f.writing&&size_t(n)!=f.written))return {};
    std::string raw(size_t(n),0);in.seekg(0);if(!in.read(raw.data(),n))return {};
    auto digest=hash(raw);if(digest.empty())return {};
    return {f.slot,digest,{}};
}
fs::path side(const Snapshot& snap){return root/snap.slot/(snap.digest+".modsave");}
// Sidecar transactions are independent of the game's stream lifetime.
// Keep the previous durable pair until an exact write has been verified.
std::mutex ioGuard;
std::atomic<uint64_t> sequence{0};
std::string nonce(){
    FILETIME t{};GetSystemTimeAsFileTime(&t);
    return std::to_string((uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime)+"-"+
        std::to_string(GetCurrentProcessId())+"-"+std::to_string(++sequence);
}
bool durable(const fs::path& path,const std::string& bytes){
    if(bytes.empty()||bytes.size()>32*1024*1024)return false;
    fs::create_directories(path.parent_path());
    auto tmp=path;tmp+=".tmp."+nonce();
    HANDLE h=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    DWORD count=0;
    bool ok=WriteFile(h,bytes.data(),DWORD(bytes.size()),&count,nullptr)&&count==bytes.size()&&FlushFileBuffers(h);
    if(!CloseHandle(h))ok=false;
    if(ok&&MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    DeleteFileW(tmp.c_str());return false;
}
std::string record(const Snapshot& snap){
    if(snap.digest.empty())return {};
    std::string body="YSXMOD1 "+snap.slot+" "+snap.digest+"\n";
    for(const auto& kv:snap.values){
        body+=kv.first+"="+std::to_string(kv.second)+"\n";
        if(body.size()>16777216)return {};
    }
    auto check=hash(body);
    return check.empty()?std::string{}:body+check+"\n";
}
std::string readBytes(const fs::path& file){
    std::ifstream in(file,std::ios::binary|std::ios::ate);
    const auto n=in.tellg();
    if(n<=0||n>32*1024*1024)return {};
    std::string raw(size_t(n),0);in.seekg(0);
    if(!in.read(raw.data(),n))return {};
    return raw;
}
bool store(const Snapshot& snap){
    auto path=side(snap);
    auto bytes=record(snap);
    if(bytes.empty())return false;
    if(fs::exists(path)){
        auto old=readBytes(path);
        if(old==bytes)return true;
        // Identical game bytes can have different sidecar-only values.
        if(old.empty()||!durable(path.parent_path()/"history"/(nonce()+".modsave"),old))return false;
    }
    return durable(path,bytes);
}


bool parseValues(std::istream& in,Values& result){
    std::string line;
    Values loaded;
    while(getline(in,line)){
        auto eq=line.find('='),slash=line.find('/');
        if(eq==line.npos||slash>=eq||line.find_first_of("\0\r",0,2)!=line.npos||name(line.substr(0,slash).c_str(),line.substr(slash+1,eq-slash-1).c_str())!=line.substr(0,eq))return false;
        int64_t v=0;auto end=line.data()+line.size();auto r=std::from_chars(line.data()+eq+1,end,v);
        if(r.ec!=std::errc{}||r.ptr!=end||!loaded.emplace(line.substr(0,eq),v).second)return false;
    }
    result.swap(loaded);return true;
}
bool readValues(Snapshot& s){
    auto path=side(s);
    if(!fs::exists(path))return true;
    if(fs::file_size(path)>16777300)return false;
    std::ifstream f(path,std::ios::binary);
    std::string raw(std::istreambuf_iterator<char>{f},{});
    if(raw.size()<65||raw.back()!='\n')return false;
    auto body=raw.substr(0,raw.size()-65);
    if(hash(body)!=raw.substr(body.size(),64))return false;
    std::istringstream in(body);std::string line;
    if(!getline(in,line)||line!="YSXMOD1 "+s.slot+" "+s.digest)return false;
    if(!parseValues(in,s.values))return false;
    s.hasBackup=true;return true;
}
// A preview may open user.dat. Only decoding the active flag object commits a read.
void opened(const File& f){
    uint64_t ticket;
    {
        std::lock_guard l(guard);
        ticket=++nextTicket;
        pending={}; pending.ticket=ticket; pending.slot=f.slot;
    }
    auto snap=identity(f);
    snap.ticket=ticket;
    snap.slot=f.slot;
    if(snap.digest.empty())log("READ_FAIL",f.slot,true);
    else if(!(snap.valid=readValues(snap)))log("CORRUPT",snap.slot,true);
    std::lock_guard l(guard);
    if(pending.ticket==ticket)pending=std::move(snap);
}
namespace systems { void resetScope(); }
void reset(){
    uint64_t s=0;
    {
        std::lock_guard l(guard);
        // The game may clear between opening the slot and decoding it.
        active={};loadedImage.clear();current.clear();edits.clear();scriptGrants.clear();encoded=false;writable=true;s=++session;systems::resetScope();++revision;
    }
    notifySessionObserver(s,true);
}
void restore(){
    std::string tag,msg;
    uint64_t sess=0;bool writ=false;
    {
        std::lock_guard l(guard);
        if(pending.ticket){
            active=std::move(pending);loadedImage.clear();pending={};
            encoded=false;writable=active.valid;
            edits.clear();scriptGrants.clear();current=std::move(active.values);++session;systems::resetScope();++revision;
            tag=writable?"LOAD":"ISOLATED";
        }else if(active.ticket){
            tag="REPLAY";
        }else{
            current.clear();edits.clear();scriptGrants.clear();encoded=false;writable=false;++revision;
            tag="NO_SLOT";
        }
        sess=session;writ=writable;
        msg=active.slot+" session="+std::to_string(session)+" read="+std::to_string(active.ticket)+
            " digest="+active.digest+" keys="+std::to_string(current.size());
    }
    if(tag!="REPLAY")notifySessionObserver(sess,writ);
    log(tag.c_str(),msg,tag=="ISOLATED"||tag=="NO_SLOT");
}
// Flat v1 records begin after the zero terminator of the current game's fixed buffer.
// The engine still owns its own header, integrity checks, compression and file writes.
namespace embedded {
constexpr size_t size=0x78008, maxBody=64*1024, header=8+4+64;
constexpr char signature[]="YSXPNM01";
enum class Result { Absent, Valid, Unsupported, Damaged, Full, External };

U word(const char* p){U n;std::memcpy(&n,p,4);return n;}
size_t start(const char* data,size_t bytes){
    if(!data||bytes!=size||word(data+8)!=0x14e40ea3)return 0;
    size_t pos=8;
    for(unsigned i=0;i<=31;++i){
        if(bytes-pos<8)return 0;
        const U id=word(data+pos),n=word(data+pos+4);
        pos+=8;
        if(!id)return i==31 && !n ? pos : 0;
        if(n>bytes-pos)return 0;
        pos+=n;
    }
    return 0;
}
bool blank(const char* begin,const char* end){
    return std::all_of(begin,end,[](char c){return c==0;});
}
Result write(char* data,size_t bytes,const Values& state){
    auto pos=start(data,bytes);
    if(!pos||!blank(data+pos,data+bytes))return Result::Unsupported;
    std::string body;
    for(const auto& kv:state){
        body+=kv.first+"="+std::to_string(kv.second)+"\n";
        if(body.size()>maxBody)return Result::Full;
    }
    if(header+body.size()>bytes-pos)return Result::Full;
    auto digest=hash(body);
    if(digest.size()!=64)return Result::Unsupported;
    const U len=static_cast<U>(body.size());
    char* p=data+pos;
    std::memcpy(p,signature,8);std::memcpy(p+8,&len,4);
    std::memcpy(p+12,digest.data(),64);std::memcpy(p+header,body.data(),len);
    return Result::Valid;
}
// A sidecar-only save must not silently become a blank session if moved.
std::string fingerprint(const Values& state){
    std::string body;
    for(const auto& kv:state){
        body+=kv.first+"="+std::to_string(kv.second)+"\n";
        if(body.size()>16777216)return {};
    }
    return hash(body);
}
bool markExternal(char* data,const Values& state){
    auto pos=start(data,size);
    if(!pos||size-pos<header||!blank(data+pos,data+size))return false;
    auto id=fingerprint(state);
    if(id.size()!=64)return false;
    std::memcpy(data+pos,"YSXPNB01",8);
    std::memcpy(data+pos+12,id.data(),64);
    return true;
}
Result read(const char* data,size_t bytes,Values& output){
    auto pos=start(data,bytes);
    if(!pos||word(data)!=5)return Result::Unsupported;
    const char* p=data+pos;
    if(blank(p,data+bytes))return Result::Absent;
    if(bytes-pos>=header&&!std::memcmp(p,"YSXPNB01",8)&&word(p+8)==0&&blank(p+header,data+bytes))
        return Result::External;
    if(bytes-pos<header||std::memcmp(p,signature,8))return Result::Unsupported;
    auto n=word(p+8);
    if(n>maxBody||n>bytes-pos-header||!blank(p+header+n,data+bytes))return Result::Damaged;
    std::string body(p+header,n);
    if((n&&body.back()!='\n')||body.find('\0')!=body.npos||hash(body)!=std::string(p+12,64))
        return Result::Damaged;
    std::istringstream in(body);
    return parseValues(in,output)?Result::Valid:Result::Damaged;
}
}

#include "manifest.inc"
#include "item_ids.inc"
using Serialize=void(*)(void*,char*);
using Deserialize=bool(*)(void*,const char*,bool);
Serialize nativeSerialize=nullptr;
Deserialize nativeDeserialize=nullptr;
// The loader first serializes an undo snapshot, then clears and decodes flags.
// None of those nested callbacks represents another user load or save.
thread_local bool inLoad=false;
int querySessionState(uint64_t* outSession,int* outWritable,int* outInLoad){
    std::lock_guard l(guard);
    if(outSession)*outSession=session;
    if(outWritable)*outWritable=writable?1:0;
    if(outInLoad)*outInLoad=inLoad?1:0;
    return 1;
}
#include "systems.inc"
struct LoadScope {
    bool before=inLoad;
    LoadScope(){inLoad=true;}
    ~LoadScope(){inLoad=before;}
};
std::atomic<bool> bridgeStopped{false};
void saveBuffer(void* manager,char* data){
    if(bridgeStopped.load()){nativeSerialize(manager,data);return;}
    if(!inLoad){std::lock_guard l(guard);encoded=false;}
    nativeSerialize(manager,data);
    if(inLoad)return;
    try{
        Values state;
        {
            std::lock_guard l(guard);
            if(!writable)return;
            if(!encoded){captured=merged();encoded=true;}
            state=captured;
        }
        if(host){
            auto installed=packages::local();
            packages::attach(state,installed,packages::mapOf(data));
            item_ids::snapshot(state,installed);
            std::lock_guard l(guard);
            if(encoded)captured=state;
        }
        const auto result=embedded::write(data,embedded::size,state);
        if(result==embedded::Result::Valid)
            log("EMBED_WRITE","keys="+std::to_string(state.size())+" offset="+std::to_string(embedded::start(data,embedded::size)));
        else if(result==embedded::Result::Full&&embedded::markExternal(data,state))
            log("BACKUP_REQUIRED","Capacity exceeded, matched backup required",true);
        else log("EMBED_SKIPPED",result==embedded::Result::Full?"No room, sidecar only":"Unexpected layout, sidecar only",true);
    }catch(...){log("EMBED_SKIPPED","Encoding failed, sidecar only",true);}
}
void acceptBuffer(const char* data,bool disk,Snapshot file){
    using R=embedded::Result;
    Values values;
    auto status=embedded::read(data,embedded::size,values);
    std::string msg,tag;
    bool ok=false;
    if(status==R::Valid&&file.hasBackup&&values!=file.values)
        log("BACKUP_CONFLICT",file.slot+" embedded data selected",true);
    auto imageId=data&&disk?hash(std::string(data,embedded::size)):std::string{};
    const bool external=status==R::External&&file.hasBackup&&
        embedded::fingerprint(file.values)==std::string(data+embedded::start(data,embedded::size)+12,64);
    uint64_t sess=0;
    {
        std::lock_guard l(guard);
        if(!file.ticket&&active.ticket&&writable&&!imageId.empty()&&imageId==loadedImage)return;
        if(!disk&&status==R::External&&writable&&embedded::fingerprint(merged())==
           std::string(data+embedded::start(data,embedded::size)+12,64))return;
        encoded=false;
        if(status==R::Valid){
            tag="EMBED_LOAD";
            ok=true;
            current=std::move(values);
        }else if(status==R::Absent && !disk){
            // An internal scene reload of a legacy buffer has no extension.
            // It must not manufacture an empty disk transaction.
            return;
        }else if(disk && file.valid && (external || status==R::Absent ||
                  (status==R::Damaged && file.hasBackup))){
            current=std::move(file.values);
            tag=file.hasBackup?"BACKUP_LOAD":"BASE_LOAD";
            ok=true;
        }else{
            current.clear();edits.clear();scriptGrants.clear();tag="EMBED_ISOLATED";
        }
        loadedImage=std::move(imageId);
        if(disk){
            active=std::move(file);
            ++session;
        }
        if(!active.ticket)active.ticket=++nextTicket;
        edits.clear();scriptGrants.clear();writable=ok;systems::resetScope();++revision;
        sess=session;
        msg=active.slot+" source="+(disk?"disk":"internal")+" session="+std::to_string(session)+
            " keys="+std::to_string(current.size());
    }
    notifySessionObserver(sess,ok);
    log(tag.c_str(),msg,!ok);
}
// Some loads copy user.dat into the game's deferred buffer and apply it later.
// Keep the matching source through intervening scene clears and internal encodes.
using StageCopy=void*(*)(void*,const void*,size_t);
StageCopy nativeStage=nullptr;
Snapshot deferred;
const void* deferredAddress=nullptr;
void* stageLoad(void* dst,const void* src,size_t n){
    auto result=nativeStage(dst,src,n);
    if(bridgeStopped.load())return result;
    std::lock_guard l(guard);
    deferred={};deferredAddress=nullptr;
    if(n==embedded::size){
        deferred=std::move(pending);pending={};
        deferredAddress=dst;
    }
    return result;
}
bool loadBuffer(void* manager,const char* data,bool mode,bool disk){
    if(bridgeStopped.load()||inLoad)return nativeDeserialize(manager,data,mode);
    LoadScope scope;
    Snapshot file;
    {
        std::lock_guard l(guard);
        if(disk){
            file=std::move(pending);pending={};
            deferred={};deferredAddress=nullptr;
        }else if(data && deferredAddress==data){
            file=std::move(deferred);deferred={};deferredAddress=nullptr;
            disk=true;
        }
    }
    std::string converted;
    if(disk&&host){
        try{
            bool repeat=false;
            if(!file.ticket&&data){
                auto digest=hash(std::string(data,embedded::size));
                std::lock_guard l(guard);
                repeat=!digest.empty()&&digest==loadedImage;
            }
            Values state;
            auto status=embedded::read(data,embedded::size,state);
            if(status==embedded::Result::External && file.valid && file.hasBackup &&
               embedded::fingerprint(file.values)==std::string(data+embedded::start(data,embedded::size)+12,64))
                state=file.values;
            const bool check=state.lower_bound(item_ids::prefix)!=state.end() &&
                state.lower_bound(item_ids::prefix)->first.rfind(item_ids::prefix,0)==0;
            bool risk=check&&!item_ids::translate(data,state,packages::local(),item_ids::content(),converted);
            if(!repeat&&!packages::preflight(data,file,risk))return false;
            if(!converted.empty())log("ITEM_ID_REMAP",file.slot+" translated inventory using published IDs");
        }catch(...){log("PREFLIGHT_ERROR","Cannot check save dependencies.",true);return false;}
    }
    if(!nativeDeserialize(manager,converted.empty()?data:converted.data(),mode))return false;
    try{acceptBuffer(data,disk,std::move(file));}
    catch(...){
        {std::lock_guard l(guard);writable=false;encoded=false;current.clear();edits.clear();scriptGrants.clear();++revision;}
        log("EMBED_ISOLATED","Load failed, sidecar writes disabled",true);
    }
    return true;
}
bool diskLoad(void* m,const char* data,bool mode){return loadBuffer(m,data,mode,true);}
bool internalLoad(void* m,const char* data,bool mode){return loadBuffer(m,data,mode,false);}


using Query=bool(*)(void*,U);
using Change=bool(*)(void*,U,bool);
using Clear=void(*)(void*);
using Decode=void(*)(void*,const void*);
using Encode=void*(*)(void*);
using Open=int(*)(void*,const char*,int);
using Close=int(*)(void*);
using Destroy=void*(*)(void*,U);
using Write=size_t(*)(void*,const void*,size_t);
Query originalQuery;Change originalChange;Clear originalClear;Decode originalDecode;Encode originalEncode;
Open originalOpen;Close originalClose;Destroy originalDestroy;Write originalWrite;
uintptr_t image;
static int sehReadVanillaFlag(uintptr_t img,uint32_t flag_id){
    if(!img)return 0;
    __try{
        const uintptr_t g_app=*reinterpret_cast<const uintptr_t*>(img+0xd2a0e8);
        if(!ysx_util::IsAlignedUserPtr(g_app))return 0;
        const auto* head=*reinterpret_cast<const uint8_t* const*>(g_app+0x24578+0x08);
        const uint8_t* node=ysx_util::FindMsvcRbTreeNode(head,flag_id>>3);
        if(!node)return 0;
        return (*reinterpret_cast<const uint8_t*>(node+0x20)&static_cast<uint8_t>(1u<<(flag_id&7u)))!=0?1:0;
    }__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
static uint32_t sehReadVanillaItemCount(uintptr_t img,uint32_t item_id){
    if(!img)return 0;
    __try{
        const uintptr_t g_app=*reinterpret_cast<const uintptr_t*>(img+0xd2a0e8);
        if(!ysx_util::IsAlignedUserPtr(g_app))return 0;
        const auto* head=*reinterpret_cast<const uint8_t* const*>(g_app+0x26060);
        const uint8_t* node=ysx_util::FindMsvcRbTreeNode(head,item_id);
        return node?*reinterpret_cast<const uint32_t*>(node+0x20):0u;
    }__except(EXCEPTION_EXECUTE_HANDLER){return 0u;}
}
int readVanillaFlag(uint32_t flag_id){
    if(bridgeStopped.load(std::memory_order_acquire))return 0;
    return sehReadVanillaFlag(image,flag_id);
}
uint32_t readVanillaItemCount(uint32_t item_id){
    if(bridgeStopped.load(std::memory_order_acquire))return 0u;
    return sehReadVanillaItemCount(image,item_id);
}
bool isActive(void* obj){
    return reinterpret_cast<uintptr_t>(obj)==*reinterpret_cast<uintptr_t*>(image+0xd2a0e8)+0x24578;
}
bool query(void* obj,U id){
    if(id<first||id>=limit)return originalQuery(obj,id);
    if(bridgeStopped.load())return false;
    YsXSaveHandleQueryFn extFn=nullptr;void* extUser=nullptr;
    {
        std::lock_guard l(guard);if(id-first>=keys.size())return false;
        if(keys[id-first].empty()){
            auto rh=runtimeHandles.find(id);
            if(rh!=runtimeHandles.end()){extFn=rh->second.first;extUser=rh->second.second;}
            else return systems::check(id,true);
        }else{
            auto v=valueOf(keys[id-first]);return v&&*v!=0;
        }
    }
    return extFn?extFn(id,1,extUser)!=0:false;
}
bool change(void* obj,U id,bool v){
    if(id<first||id>=limit)return originalChange(obj,id,v);
    if(bridgeStopped.load())return false;
    std::lock_guard l(guard);if(id-first>=keys.size())return false;
    if(!writable||keys[id-first].empty())return false;
    auto old=valueOf(keys[id-first]);bool was=old&&*old!=0;auto& key=keys[id-first];
    edits[key]=v;
    if(!v)scriptGrants.erase(key);
    else if(!was&&!inLoad)scriptGrants[key]=revision.load()+1;
    ++revision;return was;
}
void clear(void* obj){
    originalClear(obj);
    if(!bridgeStopped.load()&&!inLoad&&isActive(obj))reset();
}
void decode(void* obj,const void* data){
    originalDecode(obj,data);if(bridgeStopped.load()||inLoad||!isActive(obj))return;
    try{
        restore();
    }catch(...){std::lock_guard l(guard);writable=false;encoded=false;current.clear();edits.clear();scriptGrants.clear();++revision;}
}
void* encode(void* obj){
    auto data=originalEncode(obj);
    if(!bridgeStopped.load()&&!inLoad&&isActive(obj)){
        std::lock_guard l(guard);captured=merged();encoded=writable;
        // Encoding the active game ends any uncommitted preview.
        pending={};
    }
    return data;
}
struct Output {
    File file;
    Values values;
    bool allowed=false;
    uint64_t origin=0;
    std::string bytes;
    fs::path staging;
    bool staged=false;
};
std::map<void*,Output> streams;
std::atomic<bool> tracking{false};

void beginOutput(void* obj,File f){
    Output out;
    out.file=std::move(f);
    {
        std::lock_guard l(guard);
        out.allowed=writable;
        out.origin=session;
        if(out.allowed)out.values=encoded?captured:merged();
        encoded=false;
    }
    if(out.allowed){
        try{
            auto id=nonce();
            out.staging=root/out.file.slot/"pending"/(id+".pending");
            Snapshot snapshot{out.file.slot,"session-"+std::to_string(out.origin)+"-"+id,out.values};
            out.staged=durable(out.staging,record(snapshot));
        }catch(...){out.staged=false;}
        if(!out.staged)log("STAGE_FAIL",out.file.slot+" backup not staged",true);
    }
    std::lock_guard l(guard);
    streams.insert_or_assign(obj,std::move(out));tracking=true;
}
int openFile(void* obj,const char* path,int mode){
    // All native paths still go through the original stream exactly once.
    int result=originalOpen(obj,path,mode);
    if(bridgeStopped.load())return result;
    try{
        File f=identify(path,mode);
        if(!f.slot.empty()){
            if(result){
                if(!f.writing){
                    std::lock_guard l(guard);
                    pending={};pending.ticket=++nextTicket;pending.slot=f.slot;
                }else{
                    std::lock_guard l(guard);encoded=false;
                }
                log("OPEN_FAIL",f.slot,true);
                return result;
            }
            log(f.writing?"OPEN_WRITE":"OPEN_READ",f.slot);
            if(!f.writing)opened(f);
            else beginOutput(obj,std::move(f));
        }
    }catch(...){log("FILE_ERROR","Cannot stage save stream.",true);}
    return result;
}
size_t writeFile(void* obj,const void* data,size_t n){
    auto result=originalWrite(obj,data,n);
    if(!bridgeStopped.load()&&tracking){
        std::lock_guard l(guard);
        auto i=streams.find(obj);
        if(i!=streams.end()){
            auto& out=i->second;
            if(result!=n||n>32*1024*1024-out.bytes.size())out.file.failed=true;
            if(n&&!out.file.failed){
                try{out.bytes.append(static_cast<const char*>(data),n);out.file.written+=n;}
                catch(...){out.file.failed=true;}
            }
        }
    }
    return result;
}
void finish(void* obj,bool closed){
    if(bridgeStopped.load()||!tracking)return;
    try{
        Output out;
        {
            std::lock_guard l(guard);auto i=streams.find(obj);if(i==streams.end())return;
            out=std::move(i->second);streams.erase(i);tracking=!streams.empty();
        }
        auto& f=out.file;
        auto msg=f.slot+" session="+std::to_string(out.origin)+" keys="+std::to_string(out.values.size());
        if(!out.allowed){log("SAVE_BLOCKED",msg,true);return;}
        if(!closed||f.failed||!f.written){
            log("SAVE_ABORT",msg+" incomplete write or close failed",true);return;
        }
        std::lock_guard io(ioGuard);
        if(readBytes(f.path)!=out.bytes){
            log("SAVE_ABORT",msg+" disk content mismatch",true);return;
        }
        Snapshot s{f.slot,hash(out.bytes),std::move(out.values)};
        if(!store(s)){
            log("SAVE_FAIL",msg+" backup publication failed",true);return;
        }
        if(out.staged&&!DeleteFileW(out.staging.c_str()))log("STAGE_RETAINED",msg,true);
        log("SAVE",msg+" digest="+s.digest);
    }catch(...){log("SAVE_FAIL","Backup not committed. Check pending records.",true);}
}
int closeFile(void* obj){auto r=originalClose(obj);finish(obj,r==0);return r;}
void* destroyFile(void* obj,U mode){auto p=originalDestroy(obj,mode);finish(obj,true);return p;}

struct Patch{uintptr_t* where;uintptr_t before,after;};
std::vector<Patch> patches;
bool swap(Patch p){
    DWORD old=0;
    if(!VirtualProtect(p.where,sizeof(uintptr_t),PAGE_READWRITE,&old))return false;
    auto result=InterlockedCompareExchange64((volatile LONG64*)p.where,p.after,p.before);
    DWORD ignored;VirtualProtect(p.where,sizeof(uintptr_t),old,&ignored);
    return uintptr_t(result)==p.before;
}
// Restrict the extension to this build's full-size save buffers. Do not touch
// the loader's temporary undo serializer, checksum, compression or validation.
struct SaveSite { U rva; int32_t original,installed; };
std::vector<SaveSite> saveSites;
void* saveAdapters=nullptr;
bool replaceSite(U rva,int32_t expected,int32_t next){
    auto p=reinterpret_cast<unsigned char*>(image+rva);
    if(*p!=0xe8 || std::memcmp(p+1,&expected,4))return false;
    DWORD old,ignore;
    if(!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&old))return false;
    std::memcpy(p+1,&next,4);
    VirtualProtect(p,5,old,&ignore);
    FlushInstructionCache(GetCurrentProcess(),p,5);
    return true;
}
bool connectSaveBuffers(){
    if(!host->alloc_near_exec)return false;
    constexpr U writer=0x3e64e0,reader=0x3e6650;
    nativeSerialize=reinterpret_cast<Serialize>(image+writer);
    nativeDeserialize=reinterpret_cast<Deserialize>(image+reader);
    nativeStage=reinterpret_cast<StageCopy>(image+0x960f5c);
    saveSites.reserve(10);
    saveAdapters=host->alloc_near_exec(image+writer,64);
    if(!saveAdapters)return false;
    const uintptr_t callbacks[]={uintptr_t(&saveBuffer),uintptr_t(&diskLoad),uintptr_t(&internalLoad),uintptr_t(&stageLoad)};
    auto code=static_cast<unsigned char*>(saveAdapters);
    std::memset(code,0xCC,64); // Fill jump padding before flushing the entire block.
    for(int i=0;i<4;++i){
        const unsigned char jump[]={0xff,0x25,0,0,0,0};
        std::memcpy(code+i*16,jump,6);
        std::memcpy(code+i*16+6,&callbacks[i],8);
    }
    FlushInstructionCache(GetCurrentProcess(),code,64);
    auto connect=[&](U rva,int index){
        auto delta=intptr_t(code+index*16)-intptr_t(image+rva+5);
        if(delta<INT32_MIN||delta>INT32_MAX)return false;
        SaveSite site{rva,int32_t((index==3?0x960f5cu:(index?reader:writer))-rva-5),int32_t(delta)};
        if(!host->claim_code_patch(host->mod_id,image+rva,5,"save_core.buffer")||
           !replaceSite(rva,site.original,site.installed))return false;
        saveSites.push_back(site);
        return true;
    };
    for(U p:{0x1c084eu,0x3e530du,0x3e54ebu,0x3f21e1u,0x3f36aau,0x4c00b2u})
        if(!connect(p,0))return false;
    return connect(0x3f619d,3)&&connect(0x3f61d1,1)&&connect(0x3e2ab3,2)&&connect(0x4bfee7,2);
}
bool rollback(){
    bridgeStopped.store(true);
    for(size_t n=saveSites.size();n;--n){
        auto& s=saveSites[n-1];
        if(replaceSite(s.rva,s.installed,s.original))saveSites.erase(saveSites.begin()+n-1);
    }
    if(saveSites.empty() && saveAdapters && VirtualFree(saveAdapters,0,MEM_RELEASE))saveAdapters=nullptr;
    for(size_t n=patches.size();n;--n){
        auto& p=patches[n-1];
        if(swap({p.where,p.after,p.before}))patches.erase(patches.begin()+n-1);
    }
    if(!saveSites.empty() || !patches.empty() || saveAdapters){
        log("ROLLBACK_FAILED","Save bridge restore incomplete. Stop and restart before saving.",true);
        return false;
    }
    host->release_code_patches_by_mod(host->mod_id);
    return true;
}
template<class T>bool link(U where,U original,T& target,T replacement){
    target=reinterpret_cast<T>(image+original);
    Patch p{reinterpret_cast<uintptr_t*>(image+where),image+original,reinterpret_cast<uintptr_t>(replacement)};
    if(*p.where!=p.before||!host->claim_code_patch(host->mod_id,image+where,8,"save_core")||!swap(p))return false;
    patches.push_back(p);return true;
}
bool install(){
    if(!saveSites.empty() || !patches.empty() || saveAdapters)return false;
    bridgeStopped.store(true);
    image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x6a1fcd81||nt->OptionalHeader.SizeOfImage!=0xf06000)return false;
    // Retain the legacy PE gate even with a new host. Old v13 hosts have no query tail.
    if(ysx_compat::CurrentDigest()!=ysx_compat::sample ||
       !ysx_compat::SaveReady(image,nt->OptionalHeader.SizeOfImage))return false;
    patches.reserve(9);
    constexpr U f=0xb7a9d8,s=0xb497b8;
    return link(f+16,0x830df0,originalOpen,openFile)&&link(f+48,0x831170,originalWrite,writeFile)&&
        link(f+24,0x831030,originalClose,closeFile)&&link(f,0x830d70,originalDestroy,destroyFile)&&
        link(s+32,0x25c6a0,originalClear,clear)&&link(s+56,0x25c180,originalEncode,encode)&&
        link(s+64,0x25c340,originalDecode,decode)&&link(s+8,0x25bd40,originalQuery,query)&&
        link(s+24,0x32d840,originalChange,change)&&connectSaveBuffers();
}
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* a){
    if(!a || a->struct_size<offsetof(YsXModHostAPI,confirm_save_load)+sizeof(a->confirm_save_load) ||
       !YsXHasDiscoveryHost(a) || !a->exe_dir || !a->alloc_near_exec ||
       a->api_version<13||!a->visit_save_packages||!a->confirm_save_load||!a->claim_code_patch||!a->release_code_patches_by_mod||!a->register_service)return 0;
    host=a;root=fs::u8path(a->exe_dir)/"YsX PN Mod"/"saves";
    const int status=YsXQueryCompat(a,"save_core");
    if(status!=YSX_COMPAT_UNKNOWN && status!=YSX_COMPAT_MATCH)return 0;
    bool hasSystemCore=false;
    if(host->enumerate_effective_mods_snapshot){
        host->enumerate_effective_mods_snapshot([](const YsXEffectiveModInfo* m,void* p){
            if(m&&m->mod_id&&(!_stricmp(m->mod_id,"system_core")||!_stricmp(m->mod_id,"core_system")))
                *static_cast<bool*>(p)=true;
        },&hasSystemCore);
    }
    bool ok=false;
    try { ok=install() && host->register_service(host->mod_id,"ysx.save",1,&service) &&
       (hasSystemCore||host->register_service(host->mod_id,"ysx.system",1,&systems::service)); }
    catch(...){ok=false;}
    if(!ok){
        if(a->unregister_services_by_mod)a->unregister_services_by_mod(a->mod_id);
        if(rollback())log("UNSUPPORTED","Build or dispatch table mismatch. No save bridge installed.",true);
        return 0;
    }
    bridgeStopped.store(false);
    log("READY","P0.5.14 manifest + P1 registration + P2 ability predicates active.");return 1;
}
extern "C" __declspec(dllexport) void YsXMod_Shutdown(){
    if(host){host->unregister_services_by_mod(host->mod_id);rollback();}
}
