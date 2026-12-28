#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sstream>
#include "ysx_word_service.h"
#include <map>
#include <fstream>
#include <vector>
#include <stdexcept>
#include "ysx_asset_index.h"
#include "ysx_lang_service.h"
#include <mutex>
#include <shared_mutex>
namespace {
using namespace ysx_assets;
const YsXModHostAPI* host;
std::shared_mutex guard;
std::unordered_map<std::string,Index> packs;
std::map<std::string,std::pair<std::string,int>> registered;
// Keep language option keys visible while another custom language is selected.
std::vector<std::string> menuNames;
std::string menuFile(const YsXCustomLanguageDesc& desc){
    if(menuNames.size()<2)return desc.message_yaml_rel;
    auto exe=fs::u8path(host->exe_dir);
    std::ifstream in(exe/fs::u8path(desc.message_yaml_rel),std::ios::binary);
    if(!in)return desc.message_yaml_rel;
    std::string text(std::istreambuf_iterator<char>{in},{});
    for(auto& name:menuNames)for(auto prefix:{"MESS_SETTINGS_OPTION_text_language_","MESS_SETTINGS_DESCRIPTION_text_language_"}){
        std::string key=prefix+name+":";
        if(text.find(key)==text.npos)text+="\n"+key+" \""+name+"\"\n";
    }
    auto rel=fs::path("YsX PN Mod/cache/core_lang")/(std::string(desc.lang_name)+".yaml");
    fs::create_directories((exe/rel).parent_path());
    std::ofstream out(exe/rel,std::ios::binary|std::ios::trunc);
    out<<text;out.close();
    return out.good()?rel.u8string():desc.message_yaml_rel;
}
int32_t add(const YsXModHostAPI* api,const YsXCustomLanguageDesc* d){
    if(!api || !api->mod_id || !api->mod_dir || !api->mod_rel_dir || !d || d->struct_size<sizeof(*d) || !d->mod_id ||
       _stricmp(api->mod_id,d->mod_id) || !api->register_custom_language)return -1;
    try{
        if(!d->lang_name||!d->message_yaml_rel)return -1;
        auto key=norm(api->mod_id);
        std::string identity=norm(d->lang_name)+"|"+norm(d->message_yaml_rel);
        {
            std::shared_lock lock(guard);auto it=registered.find(key);
            if(it!=registered.end())return it->second.first==identity?it->second.second:-1;
        }
        Index files;
        index(files,fs::u8path(api->mod_dir)/"override",std::string(api->mod_rel_dir)+"override\\");
        if(key=="zh_cn")index(files,fs::u8path(api->exe_dir)/"YsX PN Mod"/"override","YsX PN Mod\\override\\");
        auto desc=*d;
        std::string merged=d->message_yaml_rel;
        if(std::find(menuNames.begin(),menuNames.end(),d->lang_name)!=menuNames.end())merged=menuFile(*d);
        desc.message_yaml_rel=merged.c_str();
        std::unique_lock lock(guard);
        if(!packs.emplace(key,std::move(files)).second)return -1;
        lock.unlock();
        int id=api->register_custom_language(&desc);
        if(id<0){lock.lock();packs.erase(key);}
        else {
            lock.lock();registered.emplace(key,std::make_pair(identity,id));lock.unlock();
            host->log_info("CORE_LANG","PACK",api->mod_id);
        }
        return id;
    }catch(...){return -1;}
}
int lookup(const char* owner,const char* path,char* out,size_t cap){
    if(!owner || !path)return 0;
    std::shared_lock lock(guard);auto it=packs.find(norm(owner));if(it==packs.end())return 0;
    auto k=norm(path);auto f=it->second.find(k);
    if(f==it->second.end())f=it->second.find(base(k));
    return f!=it->second.end() && copy(f->second,out,cap);
}
int publish(const YsXModHostAPI* mod,const char* owner,const char* path,const char* expected,const char* patch){
    if(!mod || !mod->mod_dir || !mod->mod_rel_dir || !owner || !path || !expected || !patch)return 0;
    try {
        auto file=norm(patch);
        if(file.rfind("patches\\",0)!=0 || file.find("..")!=std::string::npos || file.find(':')!=std::string::npos)return 0;
        if(!fs::is_regular_file(fs::u8path(mod->mod_dir)/fs::u8path(file)))return 0;
        std::unique_lock lock(guard);
        auto it=packs.find(norm(owner));if(it==packs.end())return 0;
        auto f=it->second.find(norm(path));
        if(f==it->second.end() || f->second!=expected)return 0;
        f->second=std::string(mod->mod_rel_dir)+file;
        return 1;
    }catch(...){return 0;}
}
struct Pack {std::string owner,path;};
void enumerate(const YsXEffectiveModInfo* m,void* user){
    if(!m||m->struct_size<offsetof(YsXEffectiveModInfo,provides_lang)||!m->mod_id||!m->mod_dir||m->is_service||m->index_override)return;
    static_cast<std::vector<Pack>*>(user)->push_back({m->mod_id,m->mod_dir});
}
void discover(){
    std::vector<Pack> list;
    host->enumerate_effective_mods_snapshot(enumerate,&list);
    std::sort(list.begin(),list.end(),[](auto& a,auto& b){
        const auto left=norm(a.owner),right=norm(b.owner);
        if((left=="zh_cn")!=(right=="zh_cn"))return left=="zh_cn";
        return left<right;
    });
    struct Candidate {Pack p;std::string name,msg;};
    std::vector<Candidate> valid;
    for(const auto& p:list)try{
        auto dir=fs::u8path(p.path);
        std::ifstream in(dir/"lang.ini");if(!in)continue;
        std::string line;std::map<std::string,std::string> fields;
        while(getline(in,line)){
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            if(line.rfind("\xef\xbb\xbf",0)==0)line.erase(0,3);
            if(line.empty()||line[0]=='#'||line[0]==';')continue;
            auto eq=line.find('=');
            if(eq==line.npos||!fields.emplace(line.substr(0,eq),line.substr(eq+1)).second)throw std::runtime_error("syntax");
        }
        auto name=fields.at("name"),msg=norm(fields.at("message"));
        if(name.empty()||msg.rfind("multilanguage\\",0)!=0||msg.find("..")!=msg.npos||msg.find(':')!=msg.npos||
            msg.size()<6||msg.substr(msg.size()-5)!=".yaml"||!fs::is_regular_file(dir/fs::u8path(msg)))throw std::runtime_error("yaml");
        if(name.size()<2||name.size()>48||name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=name.npos)
            throw std::runtime_error("identifier");
        for(auto& n:menuNames)if(norm(name)==norm(n))throw std::runtime_error("duplicate");
        menuNames.push_back(name);
        valid.push_back({p,name,msg});
    }catch(...){host->log_warn("CORE_LANG","PACK_REJECTED",p.owner.c_str());}
    for(const auto& entry:valid){
        const auto& p=entry.p;const auto& name=entry.name;const auto& msg=entry.msg;
        std::string rel="YsX PN Mod\\mods\\"+p.owner+"\\",yaml=rel+msg;
        YsXModHostAPI api{};
        std::memcpy(&api,host,(std::min)(sizeof(api),size_t(host->struct_size)));
        api.mod_id=p.owner.c_str();api.mod_dir=p.path.c_str();api.mod_rel_dir=rel.c_str();
        YsXCustomLanguageDesc desc{sizeof(desc),api.mod_id,name.c_str(),yaml.c_str(),"multilanguage/message_en.yaml",1};
        if(add(&api,&desc)<0)host->log_warn("CORE_LANG","PACK_REJECTED",p.owner.c_str());
    }
}
int resolve(const char* path,int mode,char* out,size_t cap){
    if(!path||mode==1||!host->get_active_game_language)return 0;
    const int id=host->get_active_game_language();
    std::string owner;
    {
        std::shared_lock lock(guard);
        for(auto& e:registered)if(e.second.second==id){owner=e.first;break;}
    }
    if(owner.empty()||owner=="zh_cn")return 0;
    return lookup(owner.c_str(),path,out,cap);
}


#include "words.inc"
YsXLangServiceV1 svc{sizeof(svc),1,add,lookup,publish};
}
extern "C" __declspec(dllexport) int YsXMod_EarlyInit(const YsXModHostAPI* api){
    if(!YsXHasDiscoveryHost(api))return 0;
    host=api;
    if(!api->register_service(api->mod_id,"ysx.lang",1,&svc))return 0;
    if(!api->register_service(api->mod_id,"ysx.word",1,&words::service)){
        if(api->unregister_services_by_mod)api->unregister_services_by_mod(api->mod_id);
        return 0;
    }
    if(api->enumerate_effective_mods_snapshot&&api->register_custom_language)discover();
    if(api->register_vfs_resolver)api->register_vfs_resolver(api->mod_id,resolve);
    return 1;
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api){return YsXMod_EarlyInit(api);}
extern "C" __declspec(dllexport) void YsXMod_Shutdown(){
    if(host&&host->register_vfs_resolver)host->register_vfs_resolver(host->mod_id,nullptr);
    if(host)host->unregister_services_by_mod(host->mod_id);
    std::unique_lock lock(guard);packs.clear();registered.clear();menuNames.clear();
}
