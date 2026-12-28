#include "ysx_save_service.h"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mutex>
#include <memory>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <wrl/client.h>
#include <shlwapi.h>
#include "ysx_motion_service.h"
#include "ysx_music_service.h"
#pragma comment(lib,"mfuuid.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"oleaut32.lib")
#pragma comment(lib,"shlwapi.lib")
#include "ysx_asset_index.h"
#include "ysx_system_service.h"
#include "ysx_registration.h"
#include "registry.h"
#include "ysx_media_service.h"
#include "ysx_content_service.h"
#include "ysx_lang_service.h"
#include "ysx_word_service.h"
#include <map>
#include <set>
#include <fstream>
#include <sstream>
#include <vector>
#include <stdexcept>
namespace {
using namespace ysx_assets;
using U=uint32_t;
using Dict=std::map<std::string,U>;
using Bytes=std::string;
const YsXModHostAPI* api;
fs::path home;
std::map<std::string,fs::path> mods;
std::map<std::string,int32_t> modPriorities;
std::map<std::string,std::vector<std::string>> modRequires;
std::map<std::string,std::string> quarantined; // mod_id -> reason
std::map<std::string,std::string> declarations;
Dict ids,active;
std::set<std::string> worldExcluded;
bool finalized=false;
int finalizeStage(const char* const*,size_t);
void finishStage(int);
std::map<std::string,std::set<U>> occupied;
std::map<std::string,Bytes> routes;
std::string stagedIds;
std::set<std::string> contributors;
void check(bool b,const std::string& why){if(!b)throw std::runtime_error(why);}
Bytes read(const fs::path& p){
    std::ifstream in(p,std::ios::binary);
    check(bool(in),p.u8string());
    return Bytes(std::istreambuf_iterator<char>(in),{});
}
std::string lower(std::string s){for(auto& c:s)if(c>='A'&&c<='Z')c+=32;return s;}
std::string kind(std::string key){
    auto p=key.find('/'),q=key.find('.',p+1);
    check(p>0&&p!=key.npos&&q!=key.npos&&q+1<key.size(),"bad key "+key);
    return key.substr(p+1,q-p-1);
}
void collect(const YsXEffectiveModInfo* m,void*){
    if(m&&m->mod_id&&m->mod_dir&&!m->is_service){
        auto id=lower(m->mod_id);
        mods.emplace(id,fs::u8path(m->mod_dir));
        modPriorities[id]=m->priority;
    }
}
template<class F> void pairs(const fs::path& path,F cb){
    if(!fs::exists(path))return;
    std::istringstream in(read(path));std::string line;
    while(getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.rfind("\xef\xbb\xbf",0)==0)line.erase(0,3);
        if(line.empty()||line[0]=='#')continue;
        auto eq=line.find('=');check(eq!=line.npos,"invalid line "+line);
        cb(lower(line.substr(0,eq)),line.substr(eq+1));
    }
}
std::string canonicalCoreId(std::string s){
    s=lower(s);
    if(s=="core_ui")return "ui_core";
    if(s=="core_lang")return "lang_core";
    if(s=="core_content")return "content_core";
    if(s=="core_character")return "character_core";
    if(s=="core_world")return "world_core";
    if(s=="core_system")return "system_core";
    return s;
}
std::vector<std::string> readRequires(const fs::path& dir){
    std::vector<std::string> reqs;
    if(!fs::exists(dir/"mod.ini"))return reqs;
    try{
        pairs(dir/"mod.ini",[&](std::string key,std::string value){
            if(key!="requires")return;
            std::istringstream ss(value);std::string item;
            while(getline(ss,item,',')){
                size_t a=item.find_first_not_of(" \t"),b=item.find_last_not_of(" \t");
                if(a!=item.npos)reqs.push_back(canonicalCoreId(item.substr(a,b-a+1)));
            }
        });
    }catch(...){}
    return reqs;
}
int isQuarantined(const char* mod_id){
    return mod_id && (quarantined.count(lower(mod_id)) || (finalized && worldExcluded.count(lower(mod_id)))) ? 1 : 0;
}
void visitQuarantined(YsXQuarantineVisitor visitor,void* ctx){
    if(!visitor)return;
    for(const auto& kv:quarantined)visitor(kv.first.c_str(),"content",kv.second.c_str(),ctx);
}
U lookup(const char* owner,const char* key){
    if(!owner||!key)return 0;
    auto s=lower(key);if(s.find('/')==s.npos)s=lower(owner)+"/"+s;
    auto i=active.find(s);return i==active.end()?0:i->second;
}
U publishedLookup(const char* owner,const char* key){
    if(!finalized)return 0;
    auto id=lookup(owner,key);
    if(!id)return 0;
    auto registry=static_cast<const YsXRegistrationV1*>(api->get_service("ysx.registration",1,nullptr));
    if(!registry||registry->size<offsetof(YsXRegistrationV1,content_ready)+sizeof(registry->content_ready)||!registry->content_ready)return 0;
    auto full=lower(key);
    auto package=full.find('/')==std::string::npos?lower(owner):full.substr(0,full.find('/'));
    return registry->content_ready(package.c_str())?id:0;
}
#include "media.inc"
#include "music.inc"
U motionLookup(const char* owner,const char* symbol,char* clip,size_t capacity){
    if(!clip||!capacity)return 0;
    *clip=0;
    if(!owner||!symbol)return 0;
    try{
        auto full=lower(symbol);
        if(full.find('/')==full.npos)full=lower(owner)+"/"+full;
        auto row=declarations.find(full);
        if(row==declarations.end()||kind(full)!="action"||row->second.size()>=capacity)return 0;
        auto id=publishedLookup(owner,symbol);
        if(!id)return 0;
        std::memcpy(clip,row->second.c_str(),row->second.size()+1);
        return id;
    }catch(...){return 0;}
}
YsXMotionV1 motion{sizeof(motion),1,motionLookup};
YsXContentServiceV1 svc{sizeof(svc),1,publishedLookup};
U word(const Bytes& b,size_t pos){U n;check(pos+4<=b.size(),"short table");memcpy(&n,&b[pos],4);return n;}
void put(Bytes& b,size_t p,U n){check(p+4<=b.size(),"short row");memcpy(&b[p],&n,4);}
struct Table {
    Bytes data,rows;
    U stride;
    Table(fs::path path,U size,const char* name):data(read(path)),stride(size){
        check(data.substr(0,4)=="#TBL"&&word(data,4)==1&&data.compare(8,strlen(name),name)==0&&word(data,80)==size,"bad "+path.u8string());
        size_t off=word(data,76),len=size_t(size)*word(data,84);
        check(off+len<=data.size(),"truncated table");rows=data.substr(off,len);
    }
    U add(std::string s){U p=U(data.size());data+=s;data+='\0';return p;}
    Bytes finish(){
        while(data.size()%8)data+='\0';
        put(data,76,U(data.size()));put(data,84,U(rows.size()/stride));return data+rows;
    }
};
// Character IDs and model stems occupy different columns. Invisible cutscene
// actors in particular have a real mesh and script but no combat status row.
void reserveStem(const Bytes& name){
    if(name.size()<5 || (name[0]!='C'&&name[0]!='c'))return;
    if(name.size()>5 && name[5]!='_' && name[5]!='.')return;
    U id=0;
    for(size_t i=1;i<5;++i){
        if(name[i]<'0'||name[i]>'9')return;
        id=10*id+U(name[i]-'0');
    }
    occupied["model"].insert(id);
}
void reserveArchive(const fs::path& file){
    if(!fs::exists(file))return;
    std::ifstream in(file,std::ios::binary);
    Bytes hdr(48,'\0');
    check(in.read(hdr.data(),48)&&hdr.compare(0,7,"PH3ARCV")==0&&word(hdr,12)==1200,
        "unsupported archive index "+file.u8string());
    const U count=word(hdr,16),ext=word(hdr,40),stride=word(hdr,44);
    check(!word(hdr,20)&&count<500000&&stride>=288&&stride<=1024&&ext>=16&&ext<=4096,
          "bad archive index "+file.u8string());
    in.seekg(32+ext);
    Bytes row(stride,'\0');
    for(U i=0;i<count;++i){
        check(bool(in.read(row.data(),stride)),"short index "+file.u8string());
        auto end=row.find('\0');
        if(end>255)continue;
        auto path=norm(row.substr(0,end));
        auto filename=path.substr(path.rfind('\\')+1);
        if(filename.rfind("w_c",0)==0)filename.erase(0,2);
        reserveStem(filename);
    }
}


struct Locale {
    std::string name;
    Table names,items,status;
    size_t anon=Bytes::npos,dummy=Bytes::npos,boss=Bytes::npos;
    Locale(std::string lang,fs::path n,fs::path i,fs::path st):name(lang),names(n,96,"SNameTable"),items(i,176,"ItemTableData"),status(st,392,"Status"){
        for(size_t p=0;p<names.rows.size();p+=96){
            auto id=word(names.rows,p);occupied["character"].insert(id);
            occupied["model"].insert(id);
            for(auto column:{32u,40u}){
                U offset=word(names.rows,p+column);
                if(offset && offset<names.data.size())reserveStem(names.data.substr(offset,6).c_str());
            }
            auto s=word(names.rows,p+8);
            if(anon==Bytes::npos&&(names.data.compare(s,10,u8"？？？",10)==0||names.data.compare(s,4,"???",4)==0))anon=p;
        }
        for(size_t p=0;p<status.rows.size();p+=392){
            occupied["character"].insert(word(status.rows,p+8));
            auto key=word(status.rows,p);
            if(key+6<=status.data.size()&&status.data[key]=='C'&&status.data[key+5]==0){
                auto digits=status.data.substr(key+1,4);
                if(digits.find_first_not_of("0123456789")==digits.npos)occupied["model"].insert(std::stoul(digits));
            }
            if(status.data.compare(word(status.rows,p),6,"B0000",6)==0)boss=p;
        }
        for(size_t p=0;p<items.rows.size();p+=176){
            if(items.data.compare(word(items.rows,p+72),24,"TEST_MENU_ITEM_WITH_MES",24)==0)dummy=p;
            else occupied["item"].insert(word(items.rows,p));
        }
        check(anon!=Bytes::npos&&boss!=Bytes::npos&&dummy!=Bytes::npos,"missing template "+lang);
    }
};
void output(std::string locale,std::string key,const Bytes& data){
    check(!key.empty()&&key.find("..")==key.npos&&key.find(':')==key.npos,"invalid resource");
    check(routes.emplace(locale+"/"+norm(key),data).second,"duplicate output "+key);
}
// Retain immutable base tables. A failed publication never changes the live routes.
std::vector<Locale> templates;
using Labels=std::map<std::string,std::string>;
void generate(Locale t,std::map<std::string,Bytes>& staged){
    std::map<std::string,Labels> catalogues;
    auto label=[&](const std::string& full,const char* field,const std::string& fallback){
        auto slash=full.find('/');
        auto owner=full.substr(0,slash);
        auto entry=catalogues.try_emplace(owner);
        auto& labels=entry.first->second;
        if(entry.second&&fs::is_regular_file(mods.at(owner)/"dialogue.ini")){
            static const std::map<std::string,int> native={{"table",5},{"table_eng",1},{"table_fre",2},{"table_ger",3},{"table_spa",6}};
            auto it=native.find(t.name);
            auto words=static_cast<const YsXWordV1*>(api->get_service("ysx.word",1,nullptr));
            check(words&&words->size>=sizeof(*words)&&words->catalogue&&
                words->catalogue(owner.c_str(),it==native.end()?-1:it->second,
                    it==native.end()?t.name.c_str():"",[](const char* k,const char* v,void* ctx){
                        return int(static_cast<Labels*>(ctx)->emplace(k,v).second);
                    },&labels),"invalid table labels "+owner+"/"+t.name);
        }
        auto found=labels.find(full.substr(slash+1)+field);
        return found==labels.end()?fallback:found->second;
    };
    auto tableOutput=[&](const std::string& file,Bytes data){
        check(staged.emplace(t.name+"/"+norm(file),std::move(data)).second,"duplicate table "+file);
    };
    auto& n=t.names;auto& i=t.items;auto& st=t.status;
    const auto original=i.rows.substr(t.dummy,176);
    bool changed=false,added=false;
    for(const auto& kv:active){
        auto id=kv.second;auto k=kind(kv.first);const auto& val=declarations.at(kv.first);
        if(k=="character"){
            auto r=n.rows.substr(t.anon,96);put(r,0,id);
            if(val[0]=='@'){
                auto owner=kv.first.substr(0,kv.first.find('/'));
                U mid=lookup(owner.c_str(),val.c_str()+1);
                check(mid!=0,"unbound model "+val);
                auto model="c"+std::to_string(mid);for(auto& c:model)if(c>='a'&&c<='z')c-=32;
                auto stem=n.add("c"+std::to_string(mid));
                put(r,32,stem);put(r,40,stem);
                auto sr=st.rows.substr(t.boss,392);
                put(sr,0,st.add(model));put(sr,8,id);st.rows+=sr;
            }else put(r,8,n.add(label(kv.first,".name",val)));
            n.rows+=r;changed=true;
        }else if(k=="item"){
            std::istringstream fields(val);std::string icon,title,type,desc;
            check(bool(getline(fields,icon,'|')&&getline(fields,title,'|')&&getline(fields,type,'|')&&getline(fields,desc)),"bad item "+kv.first);
            auto r=original;put(r,0,id);put(r,4,std::stoul(icon));
            put(r,8,i.add(label(kv.first,".name",title)));put(r,16,i.add(label(kv.first,".type",type)));put(r,24,i.add(label(kv.first,".description",desc)));
            if(id==word(original,0))i.rows.replace(t.dummy,176,r);else i.rows+=r;
            added=true;
        }
    }
    if(changed){
        tableOutput("table/t_name.tbl",n.finish());
        tableOutput("table/t_status.tbl",st.finish());
    }
    if(added)tableOutput("table/t_item.tbl",i.rows.size()==word(i.data,84)*176?
        i.data.replace(word(i.data,76),i.rows.size(),i.rows):i.finish());
}
// No files are visible to VFS while tables or world assets are incomplete.
int emit(YsXStageFile fn,void* context){
    if(!fn)return 0;
    std::map<std::string,Bytes> staged;
    try{
        for(const auto& t:templates)generate(t,staged);
    }catch(const std::exception& e){
        api->log_warn("CONTENT","TABLE_REJECTED",e.what());return 0;
    }
    for(const auto& kv:staged)if(!fn(kv.first.c_str(),kv.second.data(),kv.second.size(),context))return 0;
    for(const auto& kv:routes)if(!fn(kv.first.c_str(),kv.second.data(),kv.second.size(),context))return 0;
    return 1;
}
int matchesOwners(){
    try{
        std::set<std::string> owners;
        api->enumerate_effective_mods_snapshot([](const YsXEffectiveModInfo* row,void* p){
            if(!row||row->is_service||!row->mod_id||!row->mod_dir)return;
            auto id=lower(row->mod_id);
            if(quarantined.count(id)||worldExcluded.count(id))return;
            auto dir=fs::u8path(row->mod_dir);
            if(fs::exists(dir/"content.ini")||fs::exists(dir/"bindings.ini")||fs::exists(dir/"animation_bindings.ini"))
                static_cast<std::set<std::string>*>(p)->insert(id);
        },&owners);
        return owners==contributors;
    }catch(...){return 0;}
}
YsXContentStageV1 stage{sizeof(stage),1,[](){return stagedIds.c_str();},emit,matchesOwners,lookup,isQuarantined,visitQuarantined,finalizeStage,finishStage,
    [](const char* owner){return owner && contributors.count(lower(owner))?1:0;}};

// Only rewrite typed operands in the generated script. Retail callback names stay intact.
void bindScripts(const std::string& owner,const fs::path& dir){
    std::map<std::string,Bytes> files;
    for(auto manifest:{"bindings.ini","animation_bindings.ini"})pairs(dir/manifest,[&](std::string file,std::string ref){
        check(file.find("..")==file.npos&&file.find(':')==file.npos&&file.find('\\')==file.npos&&file[0]!='/',"bad path");
        auto& data=files[file];
        if(data.empty())data=read(dir/(fs::exists(dir/"patches"/fs::u8path(file))?"patches":"override")/fs::u8path(file));
        auto pos=ref.find('|');auto key=ref.substr(0,pos);auto id=lookup(owner.c_str(),key.c_str());
        check(id!=0,"missing "+key);
        size_t changes=0;
        if(file.find("scene/")==0){
            std::string token="\"@id:"+key+"\"";
            for(size_t p;(p=data.find(token))!=Bytes::npos;){auto v=std::to_string(id);
                if(kind(key.find('/')==key.npos?owner+"/"+key:key)=="model")v="\"c"+v+"\"";
                data.replace(p,token.size(),v);++changes;}
        }else{
            check(data.substr(0,4)=="#scp"&&pos!=ref.npos,"bad script "+file);
            auto alias=ref.substr(pos+1);
            if(key.rfind("flag.",0)==0||key.rfind("system.",0)==0){
                // The builder supplies exact instruction offsets, guarded by a reserved marker.
                std::istringstream csv(alias);std::string offset;
                while(getline(csv,offset,',')){
                    size_t used=0,p=std::stoul(offset,&used);
                    check(used==offset.size()&&p<=data.size()&&data.size()-p>=4,"invalid relocation offset");
                    check(p>=2&&data.substr(p-2,2)==Bytes("\0\4",2)&&word(data,p)==0x7ffffffe,"flag relocation");
                    put(data,p,0x40000000|id);++changes;
                }
            }else{
                check(key.rfind("action.",0)==0&&!alias.empty(),"invalid action");
                size_t end=data.size();
                for(size_t p=0;(p=data.find(Bytes("\0\4",2),p))!=Bytes::npos&&p+6<=end;++p){
                    U v=word(data,p+2);auto addr=v&0x3fffffff;
                    if((v>>30)!=3||addr>=end||data.compare(addr,alias.size()+1,alias.c_str(),alias.size()+1))continue;
                    put(data,p+2,0xc0000000|U(end));
                    if(!changes++)data+="mx"+std::to_string(id)+'\0';
                }
            }
        }
        check(changes>0,"unused binding "+ref);
    });
    for(auto& kv:files){
        auto file=kv.first;
        for(const auto& entry:active){
            if(entry.first.rfind(owner+"/model.",0)!=0)continue;
            const auto& src=declarations.at(entry.first);
            auto dst="c"+std::to_string(entry.second);
            auto at=file.find("/"+src+".dat");
            if(at!=file.npos && file.find("/ani/")!=file.npos){
                file.replace(at+1,src.size(),dst);
                auto& script=kv.second;
                auto original=src+"_motion";
                for(size_t p=0;(p=script.find(original,p))!=script.npos;p+=original.size())
                    if(p+original.size()<script.size()&&!script[p+original.size()])script.replace(p,src.size(),dst);
            }
        }
        check(!routes.count("common/"+norm(file)),"two full replacements "+file);
        output("common",file,kv.second);
    }
}
// The initial pass runs the real binding parser with provisional handles.
struct Batch {
    const YsXSaveServiceV1* save=nullptr;
    const YsXSystemV1* system=nullptr;
    U start=0;
    void begin(const YsXSaveServiceV1* s,const YsXSystemV1* y){
        if(start)return;
        if(!s || s->size<offsetof(YsXSaveServiceV1,finish_handles)+sizeof(s->finish_handles)
              || !s->begin_handles || !s->finish_handles)
            throw std::runtime_error("save_core missing handle transaction");
        if(y)check(y->size>=offsetof(YsXSystemV1,rollback_handles)+sizeof(y->rollback_handles)
              &&y->rollback_handles,"system_core missing handle transaction");
        save=s;system=y;start=s->begin_handles();
        check(start!=0,"busy handle transaction");
    }
    void finish(bool commit){
        if(!start)return;
        if(!commit && system)system->rollback_handles(start);
        save->finish_handles(commit?1:0);
        start=0;
    }
} batch;
void init(bool real=false){
    templates.clear();declarations.clear();media::files.clear();contributors.clear();
    ids.clear();active.clear();routes.clear();stagedIds.clear();
    home=fs::u8path(api->mod_dir);
    mods.clear();modPriorities.clear();modRequires.clear();
    if(!real){quarantined.clear();worldExcluded.clear();finalized=false;}
    if(api->api_version>=13&&api->visit_save_packages){
        struct Seen{std::set<std::string> ids;bool duplicate=false;} seen;
        api->visit_save_packages([](const YsXSavePackage* pkg,void* ctx){
            auto& s=*static_cast<Seen*>(ctx);
            if(pkg->state==YSX_ACTIVE&&pkg->uuid&&*pkg->uuid&&!s.ids.insert(lower(pkg->uuid)).second)
                s.duplicate=true;
        },&seen);
        check(!seen.duplicate,"duplicate package UUID");
    }
    api->enumerate_effective_mods_snapshot(collect,nullptr);
    for(const auto& id:worldExcluded)mods.erase(id);
    for(const auto& q:quarantined)mods.erase(q.first);
    for(const auto& m:mods)modRequires[m.first]=readRequires(m.second);

    const auto unified=fs::u8path(api->exe_dir)/"YsX PN Mod"/"config"/"registration.ini";
    ysx_ids::Registry prior;
    if(fs::exists(unified))check(prior.decode(read(unified)),"invalid registration.ini");
    auto registry=fs::u8path(api->exe_dir)/"YsX PN Mod"/"config"/"content_ids.ini";

    // Build immutable retail baseline once so quarantine retries never re-parse P3A/TBLs.
    bool hasAnyCandidate=false;
    for(const auto& m:mods)
        if(fs::exists(m.second/"content.ini")||fs::exists(m.second/"bindings.ini")||fs::exists(m.second/"animation_bindings.ini"))
            hasAnyCandidate=true;
    if(!hasAnyCandidate){
        if(!fs::exists(unified)){
            pairs(registry,[&](std::string key,std::string value){
                if(kind(key)=="flag")return;
                size_t n=0;auto id=std::stoul(value,&n);
                check(n==value.size()&&prior.content.emplace(key,id).second,"invalid prior ID");
            });
        }
        stagedIds.clear();
        for(const auto& kv:prior.content)stagedIds+=kv.first+"="+std::to_string(kv.second)+"\n";
        return;
    }

    occupied.clear();
    std::vector<Locale> baseLocales;
    auto baseRoot=home/"base";
    for(auto l:{"table","table_eng","table_fre","table_spa","table_ger"}){
        auto dir=baseRoot/l;
        baseLocales.emplace_back(l,dir/"t_name.tbl",dir/"t_item.tbl",dir/"t_status.tbl");
    }
    auto lang=static_cast<const YsXLangServiceV1*>(api->get_service("ysx.lang",1,nullptr));
    if(lang)for(auto& m:mods){
        char n[4096]{},i[4096]{},s[4096]{};
        auto path=[&](const char* k,char* p,const char* fallback){
            return lang->lookup(m.first.c_str(),k,p,4096)?fs::u8path(api->exe_dir)/fs::u8path(p):baseRoot/"table_eng"/fallback;
        };
        auto names=path("table/t_name.tbl",n,"t_name.tbl");
        auto items=path("table/t_item.tbl",i,"t_item.tbl");
        auto status=path("table/t_status.tbl",s,"t_status.tbl");
        if(*n||*i||*s)baseLocales.emplace_back(m.first,names,items,status);
    }
    for(auto file:{"asset_common_model.p3a","asset_common_model_info.p3a","script.p3a","misc.p3a"})
        reserveArchive(fs::u8path(api->exe_dir)/file);
    const auto retailOccupied=occupied;
    const auto retailModels=occupied["model"];
    const U dummyItemId=word(baseLocales.front().items.rows,baseLocales.front().dummy);
    const std::map<std::string,std::pair<U,U>> ranges{
        {"character",{5201,8999}},{"model",{9010,9999}},{"action",{1,999999}},
        {"bgm",{1,999999}},{"sfx",{1,999999}},{"icon",{1,999999}},
        {"item",{dummyItemId,1999}}};
    auto saves=static_cast<const YsXSaveServiceV1*>(api->get_service("ysx.save",1,nullptr));

    auto quarantineWithDeps=[&](const std::string& culprit,const std::string& reason){
        auto add=[&](const std::string& id,const std::string& why){
            if(quarantined.emplace(id,why).second){
                mods.erase(id);
                api->log_warn("CONTENT","MOD_QUARANTINED",(id+": "+why).c_str());
                if(api->report_status)api->report_status(id.c_str(),YSX_MOD_STATUS_DEGRADED,why.c_str());
            }
        };
        add(culprit,reason);
        bool changed=true;
        while(changed){
            changed=false;
            for(auto it=mods.begin();it!=mods.end();){
                const auto& reqs=modRequires[it->first];
                std::string droppedDep;
                for(const auto& r:reqs)if(quarantined.count(r)){droppedDep=r;break;}
                if(!droppedDep.empty()){
                    std::string id=it->first;
                    ++it;
                    add(id,"dependency quarantined: "+droppedDep);
                    changed=true;
                }else ++it;
            }
        }
    };

    // Iterative quarantine & clean recalculation over surviving healthy mods.
    const size_t maxRounds=mods.size()+2;
    for(size_t round=0;round<maxRounds;++round){
        batch.finish(false);
        declarations.clear();
        media::files.clear();
        contributors.clear();
        ids.clear();
        active.clear();
        routes.clear();
        stagedIds.clear();
        occupied=retailOccupied;

        // Deterministic priority DESC, mod_id ASC order.
        std::vector<std::string> order;
        order.reserve(mods.size());
        for(const auto& m:mods)order.push_back(m.first);
        std::sort(order.begin(),order.end(),[&](const std::string& a,const std::string& b){
            if(modPriorities[a]!=modPriorities[b])return modPriorities[a]>modPriorities[b];
            return a<b;
        });

        auto reserve=[&](std::string key,U id){
            auto k=kind(key);auto bounds=ranges.at(k);
            check(id>=bounds.first&&id<=bounds.second&&occupied[k].insert(id).second&&ids.emplace(key,id).second,"collision "+key);
        };
        auto previous=[&](std::string key,std::string value){
            if(kind(key)=="flag")return;
            size_t n=0;auto id=std::stoul(value,&n);check(n==value.size(),"invalid ID");
            if(kind(key)=="model"&&retailModels.count(id)){
                api->log_warn("CONTENT","RETIRED_MODEL",(key+" collided with vanilla c"+value).c_str());
                return;
            }
            reserve(key,id);
        };
        if(fs::exists(unified)){
            for(auto& kv:prior.content)previous(kv.first,std::to_string(kv.second));
        }else pairs(registry,previous);

        std::string failedMod,failedReason;
        // Pass 1: parse content.ini and validate media per package.
        for(const auto& mid:order){
            const auto& dir=mods.at(mid);
            try{
                std::vector<std::pair<std::string,std::string>> localDecls;
                pairs(dir/"content.ini",[&](std::string key,std::string value){
                    check(key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.-")==key.npos&&!value.empty(),"invalid key "+key);
                    auto full=mid+"/"+key;
                    auto k=kind(full);
                    check(k=="character"||k=="item"||k=="model"||k=="action"||k=="flag"||k=="system"||media::type(k),"unknown kind "+full);
                    if(k=="item"){
                        std::istringstream fields(value);std::string icon,title,type,desc;
                        check(bool(getline(fields,icon,'|')&&getline(fields,title,'|')&&getline(fields,type,'|')&&getline(fields,desc)),"bad item "+full);
                        size_t idx=0;(void)std::stoul(icon,&idx);check(idx==icon.size(),"bad item icon "+full);
                    }
                    if(k=="model")check(value.size()==5&&value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")==value.npos,"model asset stem "+full);
                    localDecls.emplace_back(full,value);
                });
                std::map<std::string,fs::path> localMedia;
                for(const auto& kv:localDecls){
                    auto k=kind(kv.first);
                    if(media::type(k))localMedia.emplace(kv.first,media::validate(dir,k,kv.second));
                }
                for(const auto& kv:localDecls)check(declarations.emplace(kv.first,kv.second).second,"duplicate "+kv.first);
                for(const auto& kv:localMedia)media::files.emplace(kv.first,kv.second);
            }catch(const std::exception& err){
                failedMod=mid;failedReason=err.what();break;
            }
        }
        if(!failedMod.empty()){quarantineWithDeps(failedMod,failedReason);continue;}

        // Pass 2: validate system/flag/model refs and allocate IDs, flags, and system handles per package.
        // Pre-validate all bindings/declarations before side-effectful define/bind calls so failing mods do not leak handles.
        for(const auto& mid:order){
            try{
                for(const auto& kv:declarations){
                    if(kv.first.rfind(mid+"/",0)!=0)continue;
                    auto k=kind(kv.first);
                    if(k=="system"){
                        auto systemApi=static_cast<const YsXSystemV1*>(api->get_service("ysx.system",1,nullptr));
                        auto sep=kv.second.find('|'),slash=kv.first.find('/');
                        auto owner=kv.first.substr(0,slash);
                        check(systemApi&&systemApi->size>=offsetof(YsXSystemV1,define)+sizeof(systemApi->define)&&systemApi->define&&sep!=kv.second.npos,"missing system service");
                        auto flag=kv.second.substr(0,sep);
                        check(declarations.count(owner+"/"+flag)!=0,"missing unlock flag "+flag);
                    }else if(k=="flag"){
                        check(saves&&saves->size>=offsetof(YsXSaveServiceV1,bind)+sizeof(saves->bind)&&saves->bind&&kv.second=="save","save_core unavailable or invalid flag declaration");
                    }else if(k=="character"&&!kv.second.empty()&&kv.second[0]=='@'){
                        auto ref=lower(kv.second.substr(1));
                        if(ref.find('/')==ref.npos)ref=mid+"/"+ref;
                        check(declarations.count(ref)!=0&&kind(ref)=="model","unbound model "+kv.second);
                    }
                }
                const auto& dir=mods.at(mid);
                for(auto manifest:{"bindings.ini","animation_bindings.ini"})pairs(dir/manifest,[&](std::string file,std::string ref){
                    check(file.find("..")==file.npos&&file.find(':')==file.npos&&file.find('\\')==file.npos&&file[0]!='/',"bad path");
                    auto src=dir/(fs::exists(dir/"patches"/fs::u8path(file))?"patches":"override")/fs::u8path(file);
                    check(fs::is_regular_file(src),"missing binding file "+file);
                    auto pos=ref.find('|');auto key=lower(ref.substr(0,pos));
                    auto full=key.find('/')==key.npos?mid+"/"+key:key;
                    check(declarations.count(full)!=0,"missing "+key);
                });
            }catch(const std::exception& err){
                failedMod=mid;failedReason=err.what();break;
            }
        }
        if(!failedMod.empty()){quarantineWithDeps(failedMod,failedReason);continue;}

        for(const auto& mid:order){
            try{
                for(const auto& kv:declarations){
                    if(kv.first.rfind(mid+"/",0)!=0)continue;
                    auto k=kind(kv.first);
                    if(k=="system"||k=="flag"){
                        if(!real){active.emplace(kv.first,0x11000000u+U(active.size()));continue;}
                        batch.begin(saves,static_cast<const YsXSystemV1*>(api->get_service("ysx.system",1,nullptr)));
                    }
                    if(k=="system"){
                        const auto* systemApi=batch.system;
                        if(!systemApi || !systemApi->define)throw std::runtime_error("system service unavailable during binding");
                        auto sep=kv.second.find('|'),slash=kv.first.find('/');
                        auto owner=kv.first.substr(0,slash),key=kv.first.substr(slash+1);
                        auto flag=kv.second.substr(0,sep);
                        auto id=systemApi->define(owner.c_str(),key.c_str(),kv.second.substr(sep+1).c_str(),flag.c_str());
                        check(id!=0,"invalid system "+kv.first);
                        active.emplace(kv.first,id);
                        continue;
                    }
                    if(k=="flag"){
                        auto slash=kv.first.find('/');
                        U id=saves->bind(kv.first.substr(0,slash).c_str(),kv.first.substr(slash+1).c_str());
                        check(id!=0,"unavailable save key "+kv.first);
                        active.emplace(kv.first,id);
                        continue;
                    }
                    auto range=ranges.at(k);
                    if(!ids.count(kv.first)){
                        U v=range.first;while(v<=range.second&&occupied[k].count(v))++v;
                        reserve(kv.first,v);
                    }
                    active.emplace(kv.first,ids.at(kv.first));
                }
            }catch(const std::exception& err){
                failedMod=mid;failedReason=err.what();break;
            }
        }
        if(!failedMod.empty()){quarantineWithDeps(failedMod,failedReason);continue;}

        // Pass 3: bind scripts and scenes per package.
        for(const auto& mid:order){
            try{
                bindScripts(mid,mods.at(mid));
            }catch(const std::exception& err){
                failedMod=mid;failedReason=err.what();break;
            }
        }
        if(!failedMod.empty()){quarantineWithDeps(failedMod,failedReason);continue;}

        // All surviving mods validated cleanly!
        for(const auto& mid:order){
            const auto& dir=mods.at(mid);
            if(fs::exists(dir/"content.ini")||fs::exists(dir/"bindings.ini")||fs::exists(dir/"animation_bindings.ini"))
                contributors.insert(mid);
        }
        for(const auto& entry:active)if(kind(entry.first)=="model"){
            api->log_info("CONTENT","MODEL_ROUTE",(entry.first+" -> c"+std::to_string(entry.second)).c_str());
        }
        templates=std::move(baseLocales);
        std::ostringstream out;
        for(auto& kv:ids)out<<kv.first<<'='<<kv.second<<'\n';
        stagedIds=out.str();
        return;
    }
    throw std::runtime_error("content quarantine did not converge");
}
int finalizeStage(const char* const* excluded,size_t count){
    if(finalized || batch.start)return 0;
    try{
        worldExcluded.clear();
        for(size_t i=0;i<count;++i)worldExcluded.emplace(excluded[i]);
        init(true);
        return 1;
    }catch(const std::exception& e){
        batch.finish(false);
        api->log_warn("CONTENT","FINALIZE",e.what());
        return 0;
    }
}
void finishStage(int commit){
    batch.finish(commit!=0);
    finalized=commit!=0;
}
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* a){
    if(!YsXHasDiscoveryHost(a)||!a->exe_dir||!a->get_service||!a->register_vfs_resolver)return 0;
    api=a;
    try{
        init();
        if(!api->register_service(api->mod_id,"ysx.content",1,&svc))return 0;
        if(!api->register_service(api->mod_id,"ysx.media",1,&media::service)||
           !api->register_service(api->mod_id,"ysx.motion",1,&motion)||
           !api->register_service(api->mod_id,"ysx.music",1,&music::service)||
           !api->register_service(api->mod_id,"ysx.content.stage",1,&stage)){
            api->unregister_services_by_mod(api->mod_id);return 0;
        }
        if(api->register_present_callback)api->register_present_callback(api->mod_id,music::frame);
        api->log_info("CONTENT","STAGED",std::to_string(active.size()).c_str());return 1;
    }catch(const std::exception& err){api->log_warn("CONTENT","CONFLICT",err.what());return 0;}
}
extern "C" __declspec(dllexport) void YsXMod_Shutdown(){
    if(api&&api->register_present_callback)api->register_present_callback(api->mod_id,nullptr);
    music::shutdown();
    if(api){api->register_vfs_resolver(api->mod_id,nullptr);api->unregister_services_by_mod(api->mod_id);}
}
