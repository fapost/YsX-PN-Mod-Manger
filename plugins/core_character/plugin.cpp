#include "ysx_registration.h"
#include "ysx_content_service.h"
#include "ysx_asset_index.h"
#include "ysx_character_service.h"
#include <fstream>
#include <mutex>
#include <memory>
#include <vector>
#include <atomic>
#include <set>
namespace {
using namespace ysx_assets;
// Match the host's rooted and relative paths. Never match an unrelated
// directory by filename alone. Collapse harmless game-generated ./ and //.
std::string keyOf(const char* input){
    auto k=norm(input);
    if(k.find(':')!=k.npos || k.find("..")!=k.npos)return {};
    std::string result;
    for(size_t p=0;p<k.size();){
        auto q=k.find('\\',p);
        if(q==k.npos)q=k.size();
        if(q>p&&!(q==p+1&&k[p]=='.')){
            if(!result.empty())result+='\\';
            result.append(k,p,q-p);
        }
        p=q+1;
    }
    return result;
}
const YsXModHostAPI* host;
std::mutex traceGuard;
std::set<std::string> seen;
void trace(const std::string& key,const std::string& value){
    {std::lock_guard guard(traceGuard);if(seen.size()>=192||!seen.insert(key).second)return;}
    host->log_info("CORE_CHARACTER","ASSET",value.c_str());
}
struct Route{std::string owner,file;bool needsPlan=false;};
struct Registry{uint64_t revision=0;std::unordered_map<std::string,Route> routes;};
std::shared_ptr<const Registry> current;
std::mutex publish;

struct Pack{std::string id,dir;int32_t priority;};
void collect(const YsXEffectiveModInfo* m,void* data){
    if(m && m->struct_size>=offsetof(YsXEffectiveModInfo,provides_lang) && !m->is_service && !m->index_override && m->mod_id && m->mod_dir)
        static_cast<std::vector<Pack>*>(data)->push_back({m->mod_id,m->mod_dir,m->priority});
}
void refresh(uint64_t){
 try{
    std::vector<Pack> packs;auto result=std::make_shared<Registry>();
    result->revision=host->enumerate_effective_mods_snapshot(collect,&packs);
    std::sort(packs.begin(),packs.end(),[](auto& a,auto& b){
        return a.priority==b.priority?norm(a.id)<norm(b.id):a.priority>b.priority;
    });
    auto stage=static_cast<const YsXContentStageV1*>(host->get_service("ysx.content.stage",1,nullptr));
    auto stageQuarantined=[&](const std::string& modId)->bool{
        return stage && stage->size>=offsetof(YsXContentStageV1,is_quarantined)+sizeof(stage->is_quarantined) &&
               stage->is_quarantined && stage->is_quarantined(modId.c_str())!=0;
    };
    for(const auto& p:packs){
        if(stageQuarantined(p.id))continue;
        auto dir=fs::u8path(p.dir);std::ifstream in(dir/"character.ini");
        if(!in)continue;
        std::string standalone,line,model;std::vector<std::string> slots,required;
        std::vector<std::pair<std::string,std::string>> aliases;
        while(std::getline(in,line)){
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            if(line.rfind("\xef\xbb\xbf",0)==0)line.erase(0,3);
            if(line.rfind("model_key=",0)==0)model=line.substr(10);
            if(line.rfind("standalone=",0)==0)standalone=norm(line.substr(11));
            if(line.rfind("alias=",0)==0){
                auto split=line.find('|',6);
                if(split==line.npos)continue;
                auto from=keyOf(line.substr(6,split-6).c_str()),to=keyOf(line.c_str()+split+1);
                if(from.rfind("asset\\common\\model\\",0)==0&&fs::path(from).extension()==".mdl"&&!to.empty())
                    aliases.emplace_back(from,to);
            }
            if(line.rfind("slot=",0)==0)slots.push_back(norm(line.substr(5)));
            if(line.rfind("required=",0)==0)required.push_back(norm(line.substr(9)));
        }
        std::string alias=standalone;
        if(!model.empty()){
            if(!stage||stage->size<offsetof(YsXContentStageV1,lookup)+sizeof(stage->lookup)||!stage->lookup)continue;
            auto id=stage->lookup(p.id.c_str(),model.c_str());
            if(!id||standalone.empty())continue;
            alias="c"+std::to_string(id);
        }
        Index files;index(files,dir/"override","YsX PN Mod\\mods\\"+p.id+"\\override\\");
        auto missing=[&](const auto& k){return !files.count(k);};
        if(required.empty() || std::any_of(required.begin(),required.end(),missing)){
            host->log_warn("CORE_CHARACTER","MISSING",p.id.c_str());continue;
        }
        bool take=!slots.empty() && std::none_of(slots.begin(),slots.end(),[&](const auto& k){
            return missing(k)||result->routes.count(k);
        });
        if(!take && !slots.empty()){
            host->log_warn("CORE_CHARACTER","SLOT_UNAVAILABLE",p.id.c_str());
            continue;
        }
        for(const auto& kv:files){
            auto path=kv.first;
            if(!standalone.empty()){
                const auto k=base(kv.first);
                const auto name=fs::u8path(k).stem().u8string();
                // Never expose another character's body, animation, AI or model info through this pack.
                if(k.rfind("asset\\common\\model",0)==0 || k.rfind("script\\ani\\",0)==0 || k.rfind("ai\\monster\\",0)==0){
                    if(name!=standalone && name.rfind(standalone+"_",0)!=0 &&
                       name!="w_"+standalone && name.rfind("w_"+standalone+"_",0)!=0)continue;
                    auto at=path.rfind(standalone);
                    if(at!=std::string::npos)path.replace(at,standalone.size(),alias);
                }
            }
            result->routes.emplace(path,Route{p.id,kv.second,!standalone.empty()});
        }
        if(take&&standalone.empty()){
            for(const auto& [dst,src]:aliases){
                if(std::find(slots.begin(),slots.end(),src)==slots.end()||!files.count(src)||
                   !result->routes.emplace(dst,Route{p.id,files.at(src)}).second)
                    host->log_warn("CORE_CHARACTER","ALIAS_SKIPPED",dst.c_str());
            }
        }
        host->log_info("CORE_CHARACTER",take?"SLOT_OWNER":"STANDALONE",p.id.c_str());
    }
    std::lock_guard lock(publish);
    auto prev=std::atomic_load(&current);
    if(!prev || result->revision>=prev->revision)
        std::atomic_store(&current,std::shared_ptr<const Registry>(result));
 }catch(...){host->log_warn("CORE_CHARACTER","INDEX_FAIL","Previous registry retained.");}
}
int query(const char* path,char* out,size_t cap,bool owner){
    if(!path)return 0;
    auto r=std::atomic_load(&current);if(!r)return 0;
    auto k=norm(path);
    if(!k.empty()&&(k.front()=='\\'||k.front()=='.'||k.find("\\\\")!=k.npos||k.find("\\.\\")!=k.npos))
        k=keyOf(path);
    auto i=r->routes.find(k);if(i==r->routes.end())i=r->routes.find(base(k));
    if(i==r->routes.end())return 0;
    if(i->second.needsPlan){
        auto service=static_cast<const YsXRegistrationV1*>(host->get_service("ysx.registration",1,nullptr));
        if(!service||service->size<offsetof(YsXRegistrationV1,content_ready)+sizeof(service->content_ready)||!service->content_ready||
           !service->content_ready(i->second.owner.c_str()))return 0;
    }
    int ok=copy(owner?i->second.owner:i->second.file,out,cap);
    if(ok&&!owner&&(k.rfind("asset\\common\\model\\",0)==0||k.find("dana_")!=k.npos))
        trace(k,std::string(path)+" -> "+i->second.owner+" : "+i->second.file);
    return ok;
}
int resolve(const char* p,int mode,char* o,size_t n){return mode!=1 && query(p,o,n,false);}
int owner(const char* p,char* o,size_t n){return query(p,o,n,true);}
YsXCharacterServiceV1 svc{sizeof(svc),1,owner};
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api){
    if(!YsXHasDiscoveryHost(api) || !api->get_service ||
       !api->register_effective_mods_changed_callback || !api->register_vfs_resolver)return 0;
    host=api;
    if(!api->register_service(api->mod_id,"ysx.character",1,&svc))return 0;
    api->register_effective_mods_changed_callback(api->mod_id,refresh);refresh(0);
    api->register_vfs_resolver(api->mod_id,resolve);return 1;
}
extern "C" __declspec(dllexport) void YsXMod_Shutdown(){
    if(!host)return;
    host->register_effective_mods_changed_callback(host->mod_id,nullptr);
    host->register_vfs_resolver(host->mod_id,nullptr);
    host->unregister_services_by_mod(host->mod_id);
}
