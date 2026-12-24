#include <cassert>
#include <iostream>
#include <filesystem>
#include <fstream>
#include "plugins/core_lang/plugin.cpp"
namespace {
std::vector<std::string> dirs,names;
using Dict=std::map<std::string,std::string>;
int readWords(Dict& dict,int n,const char* provider){
    dict.clear();
    return words::catalogue("mod_test_arena",n,provider,[](const char* k,const char* v,void* dest){
        return int(static_cast<Dict*>(dest)->emplace(k,v).second);
    },&dict);
}
}
int main(int argc,char** argv){
    assert(argc==2);
    auto d=fs::absolute(argv[1]);
    assert(fs::exists(d/"fixture.only")&&!fs::exists(d/"ysx_pn.exe"));
    YsXModHostAPI api{};
    api.enumerate_effective_mods_snapshot=[](YsXMod_EnumMod_Fn fn,void* ctx)->uint64_t{
        for(size_t i=0;i<dirs.size();i++){
            YsXEffectiveModInfo row{};row.mod_id=names[i].c_str();row.mod_dir=dirs[i].c_str();
            fn(&row,ctx);
        }
        return 1;
    };
    host=&api;
    auto base=d/"words"/"main";
    fs::create_directories(base);
    fs::copy(d/"YsX PN Mod/mods/mod_test_arena/locales",base/"locales",fs::copy_options::recursive|fs::copy_options::overwrite_existing);
    for(auto file:{"words.ini","dialogue.ini"})fs::copy_file(d/"YsX PN Mod/mods/mod_test_arena"/file,base/file,fs::copy_options::overwrite_existing);
    dirs.push_back(base.u8string());names.push_back("mod_test_arena");
    Dict en,cn,result;
    assert(readWords(en,1,"")&&en.size()==32&&en.at("door.accept")=="Answer the call"&&en.at("item.bell.subtitle")=="Memento of the Lighthouse Duel");
    assert(readWords(cn,7,"zh_cn")&&cn.size()==32&&en!=cn);
    assert(readWords(result,8,"ru_ru")&&result==cn);
    for(auto id:{"a","b"}){
        auto dir=d/"words"/id;
        fs::create_directories(dir/"locales");
        std::ofstream(dir/"translation.ini")<<"target=mod_test_arena\nlocale=en\n";
        std::ofstream(dir/"locales/en.ini")<<"door.accept=Enter\n";
        names.push_back(id);dirs.push_back(dir.u8string());
    }
    en["door.accept"]="Enter";
    assert(readWords(result,1,"")&&result==en);
    std::reverse(names.begin(),names.end());std::reverse(dirs.begin(),dirs.end());
    assert(readWords(result,1,"")&&result==en);
    auto b=d/"words/b/locales/en.ini";
    std::ofstream(b)<<"door.accept=Different\n";
    assert(!readWords(result,1,"")&&result.empty());
    std::ofstream(base/"words.ini",std::ios::app)<<"\nprefer.en=a\n";
    assert(readWords(result,1,"")&&result==en);
    std::ofstream(d/"words/a/locales/en.ini")<<"door.prompt=Missing line break\n";
    assert(!readWords(result,1,"")&&result.empty());
    assert(readWords(result,7,"zh_cn")&&result==cn);
    puts("PASS word fallback, translation order, conflict, preferred pack, controls, switch");
}
