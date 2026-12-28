// File-only S1 comparison. No loader, executable mapping or game process.
#include "src/mod_manager.cpp"
#include <cassert>
#include <fstream>
#include <filesystem>
using namespace chs_mod;

int wmain(int argc,wchar_t** argv) {
    using namespace ysx_compat;
    assert((argc==2 || argc==3) && Digest(argv[1])==sample);
    std::ifstream file(std::filesystem::path(argv[1]),std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    assert(file.read((char*)&dos,sizeof dos));
    file.seekg(dos.e_lfanew);
    assert(file.read((char*)&nt,sizeof nt) && nt.OptionalHeader.SizeOfImage==0xf06000);
    std::vector<IMAGE_SECTION_HEADER> sections(nt.FileHeader.NumberOfSections);
    assert(file.read((char*)sections.data(),sections.size()*sizeof(sections[0])));
    std::vector<uint8_t> image(nt.OptionalHeader.SizeOfImage);
    auto base=reinterpret_cast<uintptr_t>(image.data());
    const uint8_t* text=nullptr;
    size_t length=0;
    for(const auto& s:sections){
        if(!s.SizeOfRawData)continue;
        assert(size_t(s.VirtualAddress)+s.SizeOfRawData<=image.size());
        file.seekg(s.PointerToRawData);
        assert(file.read((char*)&image[s.VirtualAddress],s.SizeOfRawData));
        if(!memcmp(s.Name,".text\0",6)){
            text=&image[s.VirtualAddress];
            length=std::min(s.SizeOfRawData,s.Misc.VirtualSize);
        }
    }
    assert(text && length);
    for(const auto& r:rules)if(r.slot){
        uintptr_t value;
        memcpy(&value,&image[r.rva],8);
        value=value-nt.OptionalHeader.ImageBase+base;
        memcpy(&image[r.rva],&value,8);
    }
    assert(SaveReady(base,image.size()));
    auto scan=[&](const char*,const char* pat){return ScanBytes(text,length,pat);};
    startup.Probe(sample,base,image.size(),scan);
    for(auto status:startup.state)assert(status==YSX_COMPAT_MATCH);
    published.store(true);
    const std::string header=std::string("YSX-COMPAT 1 1 ")+sample+" "+rulesHash+"\n";
    std::string baseline=header;
    for(const auto& r:rules)baseline+=std::string(r.module)+"."+r.name+" test\n";
    Profile policy;
    assert(policy.Parse(baseline));
    auto upgrade=baseline;
    upgrade.replace(upgrade.find(" test\n")+1,4,"deny");
    assert(policy.Parse(upgrade) && policy.denied[0] && !policy.denied[1]);
    assert(!policy.Parse(upgrade+"write\n") && policy.source==Profile::Source::Invalid);
    assert(!policy.Parse(baseline.substr(1)) && !policy.Parse(baseline+baseline));
    assert(policy.Parse(baseline) && !policy.denied[0]);
    for(const char* module:{"ui_core","photo_mode","exp_hud","dana_karja","god_mode","one_hit_999999"}) {
        ModEntry m;
        m.id=module;
        for(int pass=0;pass<2;++pass) {
            m.enabled=false;
            assert(!IsModSessionEffective(m));
            m.enabled=true;
            assert(IsModSessionEffective(m));
            m.plugin_failed=true;
            assert(!IsModSessionEffective(m));
            m.plugin_failed=false;
            assert(Host_ClaimCodePatch(module,0x10000,8,"test"));
            assert(!Host_ClaimCodePatch("conflict",0x10007,1,"test"));
            CleanupModHostResources(module);
            assert(g_code_patches.empty());
        }
    }
    if(argc==3){
        policy.Read(argv[2]);
        assert(policy.source==Profile::Source::External);
    }
    YsXModHostAPI api{};
    api.api_version=13;
    api.query_compat=&ysx_compat::Query;
    api.struct_size=offsetof(YsXModHostAPI,query_compat);
    assert(YsXQueryCompat(&api,"save_core")==YSX_COMPAT_UNKNOWN);
    api.struct_size=sizeof(api);
    assert(YsXQueryCompat(&api,"save_core")==YSX_COMPAT_MATCH);
    assert(YsXQueryCompat(&api,"ui_core","absent")==YSX_COMPAT_UNLISTED);
    Snapshot unknown;
    unknown.Probe("unknown",base,image.size(),[](const char*,const char*)->AobResult{assert(false);return {};});
    assert(unknown.Query("save_core")==YSX_COMPAT_LAYOUT);
    assert(unknown.Query("character_core")==YSX_COMPAT_UNLISTED);
    for(const auto& r:rules)if(!r.pattern){
        image[r.rva]^=1;
        assert(!SaveReady(base,image.size()));
        assert(!CanReleaseSaveRange(base,image.size(),base+r.rva));
        image[r.rva]^=1;
        assert(CanReleaseSaveRange(base,image.size(),base+r.rva));
    }
    const uint8_t identical[]={1,1,1,1};
    assert(ScanBytes(identical,4,"01 01 01").match_count==2);
    assert(!ScanBytes(identical,4,"02").address);
    auto add=[](const char* id,std::vector<std::string> deps){
        ModEntry m{};m.id=id;m.requires_ids=deps;m.session_active=true;g_mods.push_back(m);
    };
    add("save_core",{});add("system_core",{"save_core"});add("content_core",{"system_core"});
    add("world_core",{"content_core"});add("character_core",{});add("ui_core",{});
    add("exp_hud",{"ui_core"});add("photo_mode",{"ui_core"});add("god_mode",{});
    for(int status:{YSX_COMPAT_AMBIGUOUS,YSX_COMPAT_MISSING,YSX_COMPAT_LAYOUT,YSX_COMPAT_INVALID_RULE,YSX_COMPAT_DENIED}){
        startup.state[0]=status;
        ValidateModsLocked();
        assert(g_mods[0].compat_failed && g_mods[1].blocked && g_mods[2].blocked && g_mods[3].blocked);
        assert(!g_mods[4].blocked && !g_mods[5].blocked && !g_mods[8].blocked);
        auto lines=BuildDiagLines(4,g_mods,ResolvedLang::En);
        auto has=[&](const wchar_t* s){for(auto& l:lines)if(l.text.find(s)!=std::wstring::npos)return true;return false;};
        assert(has(L"save_core  failed") && has(L"world_core  blocked") && has(L"character_core  no direct rule"));
    }
    startup.state.fill(YSX_COMPAT_MATCH);
    for(size_t i=0;i<std::size(rules);++i)if(!strcmp(rules[i].module,"ui_core")){
        startup.state[i]=YSX_COMPAT_MISSING;
        ValidateModsLocked();
        assert(g_mods[5].compat_failed && g_mods[6].blocked && g_mods[7].blocked && !g_mods[8].blocked);
        startup.state[i]=YSX_COMPAT_MATCH;
    }
    ValidateModsLocked();
    for(const auto& m:g_mods)assert(!m.blocked);
    // Simulate mid-initialization failure with live host resources and private scratch state.
    static int iface=1;
    assert(Host_RegisterService("healthy","fixture.healthy",1,&iface));
    g_mod_active_for_vfs["healthy"]=true;
    for(int pass=0;pass<2;++pass){
        const char* id="broken";
        assert(Host_RegisterService(id,"fixture.pending",1,&iface));
        assert(Host_RegisterHotkey(id,VK_F6,0,[](uint32_t,uint32_t,void*){},nullptr));
        Host_RegisterVfsResolver(id,[](const char*,int,char*,size_t){return 0;});
        Host_RegisterPresentCallback(id,[](void*,void*,void*,int,int){});
        uint8_t old=3,changed=6;
        auto p=reinterpret_cast<uintptr_t>(&old);
        assert(Host_ClaimCodePatch(id,p,1,"fixture"));
        assert(!Host_ClaimCodePatch("healthy",p,1,"overlap"));
        ysx_patch::PatchTransaction tx;
        assert(tx.StageBytes("fixture",p,&changed,1) && tx.ApplyAll() && old==6);
        assert(!Host_RegisterService(id,"fixture.healthy",1,&iface));
        assert(tx.Rollback() && old==3);
        CleanupModHostResources(id);
        CleanupModHostResources(id);
        assert(g_services.size()==1 && Host_GetService("fixture.healthy",1,nullptr)==&iface);
        assert(g_hotkeys.empty() && g_present_cbs.empty() && g_code_patches.empty());
        assert(g_vfs_cb_count.load()==0);
    }
    puts("PASS native S1 49/49, 19 save mutations, dependency isolation, F8, v13 prefix, failure cleanup and retry");
}
