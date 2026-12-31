#include "plugins/core_lang/plugin.cpp"
#include <cassert>
#include <iostream>

int main(int argc,char** argv) {
    assert(argc==3);
    static auto base=fs::absolute(argv[1]).u8string();
    static auto extra=fs::absolute(argv[2]).u8string();
    assert(!fs::exists(extra));
    YsXModHostAPI api{};
    host=&api;
    api.enumerate_effective_mods_snapshot=[](YsXMod_EnumMod_Fn visit,void* ctx)->uint64_t {
        YsXEffectiveModInfo info{};
        info.mod_id="ui_core";
        info.mod_dir=base.c_str();
        info.is_service=1;
        visit(&info,ctx);
        info.mod_id="test_pack";
        info.mod_dir=extra.c_str();
        info.is_service=0;
        visit(&info,ctx);
        return 1;
    };
    words::Dict values;
    auto read=[&](int id,const char* provider="") {
        values.clear();
        return words::catalogue("ui_core",id,provider,[](const char* k,const char* v,void* user) {
            return int(static_cast<words::Dict*>(user)->emplace(k,v).second);
        },&values);
    };
    const char* hints[]{"","Manage","Gérer","Installierte","Gestisci","インストール","Gestiona"};
    for (int i=1;i<=6;i++) {
        assert(read(i) && values.size()>=60 && values.at("hint").find(hints[i])==0);
        assert(values.at("entry")=="MOD");
        assert(values.at("diag.access").find("%llu")!=std::string::npos);
    }
    assert(read(7,"zh_cn") && values.at("entry")=="模组");
    assert(read(8,"unknown") && values.at("entry")=="MOD");
    fs::create_directories(fs::path(extra)/"locales");
    std::ofstream(fs::path(extra)/"translation.ini")<<"target=ui_core\nlocale=test_pack\n";
    auto pack=fs::path(extra)/"locales/test_pack.ini";
    std::ofstream(pack)<<"entry=Custom\nhint=Custom hint\nmod.test.name=Demo\n";
    assert(read(8,"test_pack") && values.at("entry")=="Custom" && values.at("mod.test.name")=="Demo");
    assert(read(5) && values.at("entry")=="MOD" && !values.count("mod.test.name"));
    std::ofstream(pack)<<"diag.access=%n\n";
    assert(!read(8,"test_pack") && values.empty());
    fs::remove(pack);
    fs::remove(fs::path(extra)/"translation.ini");
    fs::remove(fs::path(extra)/"locales");
    fs::remove(extra);
    std::cout<<"PASS native locales, zh_cn, external overrides, isolation and invalid markers\n";
}
