#include "plugins/core_character/plugin.cpp"
#include <cassert>
static std::string dana;
static uint64_t generation=1;
static bool enabled=true;
int main(int argc,char** argv){
    auto r=std::make_shared<Registry>();
    r->routes["asset\\common\\model\\c0010.mdl"]={"dana_karja","dana.mdl"};
    r->routes["asset\\common\\model\\c9011.mdl"]={"whitecat_ys9","cat.mdl"};
    current=r;
    char buf[100]{};
    assert(owner("/ASSET//common/./model/C0010.mdl",buf,sizeof buf)&&!strcmp(buf,"dana_karja"));
    assert(owner("asset/common/model/c9011.mdl",buf,sizeof buf)&&!strcmp(buf,"whitecat_ys9"));
    assert(!owner("scene/c0010.mdl",buf,sizeof buf));
    assert(!owner("asset/common/model/c9010.mdl",buf,sizeof buf));
    assert(!resolve("asset/common/model/c0010.mdl",1,buf,sizeof buf));
    YsXModHostAPI fake{};
    fake.get_service=[](const char*,uint32_t,uint32_t*)->const void*{return nullptr;};
    fake.log_info=[](const char*,const char*,const char*){};host=&fake;
    r->routes.at("asset\\common\\model\\c9011.mdl").needsPlan=true;
    assert(!resolve("asset/common/model/c9011.mdl",0,buf,sizeof buf));
    assert(resolve("asset/common/model/c0010.mdl",0,buf,sizeof buf));
    YsXModHostAPI shortApi{};
    shortApi.api_version=11;
    assert(!YsXMod_Init(&shortApi));
    fake.log_warn=fake.log_info;
    fake.enumerate_effective_mods_snapshot=[](YsXMod_EnumMod_Fn cb,void* ctx){
        YsXEffectiveModInfo info{};
        info.struct_size=sizeof(info);
        for(auto name:{"low","high"}){
            info.priority=!strcmp(name,"high")?10:1;
            info.mod_id=info.mod_dir=name;
            cb(&info,ctx);
        }
        return generation;
    };
    for(auto name:{"low","high"}){
        auto dir=fs::path(name);
        fs::create_directories(dir/"override");
        std::ofstream(dir/"character.ini")<<"required=body.mdl\nslot=body.mdl\n";
        std::ofstream(dir/"override/body.mdl")<<name;
        std::ofstream(dir/"override"/(std::string(name)+".dds"))<<name;
    }
    refresh(1);
    assert(owner("body.mdl",buf,sizeof buf)&&!strcmp(buf,"high"));
    assert(owner("high.dds",buf,sizeof buf));
    assert(!owner("low.dds",buf,sizeof buf));
    if(argc==2){
        auto game=fs::absolute(argv[1]);
        dana=(game/"YsX PN Mod/mods/dana_karja").u8string();
        fake.log_warn=fake.log_info;
        fake.enumerate_effective_mods_snapshot=[](YsXMod_EnumMod_Fn cb,void* ctx){
            YsXEffectiveModInfo info{};
            info.struct_size=sizeof(info);
            info.mod_id="dana_karja";info.mod_dir=dana.c_str();
            if(enabled)cb(&info,ctx);
            return generation;
        };
        for(bool on:{true,false,true}){
            enabled=on;
            refresh(++generation);
            for(auto name:{"0010","0011","0012","0013","0110","0111","0112","0210","0211","0212","0310","0311"}){
                const auto path=std::string("asset/common/model/c")+name+".mdl";
                char route[1024]{};
                assert(bool(resolve(path.c_str(),0,route,sizeof route))==on);
                if(on){
                    assert(owner(path.c_str(),buf,sizeof buf)&&!strcmp(buf,"dana_karja"));
                    const auto file=game/fs::u8path(route);
                    assert(fs::file_size(file)>0);
                    const auto target=std::string(name).substr(0,2)=="00"?name:"0010";
                    assert(file.filename()==std::string("c")+target+".mdl");
                }
            }
            assert(bool(resolve("asset/dx11/image/dana_p0050.dds",0,buf,sizeof buf))==on);
            for(auto path:{"asset/common/model/c0000.mdl","asset/common/model/c9010.mdl","asset/common/model/c9011.mdl"})
                assert(!owner(path,buf,sizeof buf));
        }
        puts("PASS Dana 12 routes, texture, toggle and unrelated character isolation");
    }
    puts("PASS character aliases and unpublished standalone isolation");
}
