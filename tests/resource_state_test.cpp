#include "src/vfs_hooks.cpp"
#include <filesystem>
#include <fstream>
#include <cassert>
namespace chs_mod {
int32_t GetActiveGameLanguage(){return 7;}
bool ResolveUnifiedVfsPath(const char* path,int,char* rel,size_t cap,std::string* owner){
    if(!strcmp(path,"native"))return false;
    if(owner)*owner="character_core";
    strcpy_s(rel,cap,"target.bin");return true;
}
}
using namespace chs_mod;
int main(){
    namespace fs=std::filesystem;
    fs::create_directories("YsX PN Mod/config");
    fs::create_directories("YsX PN Mod/logs");
    std::ofstream("YsX PN Mod/config/resource_trace.ini")<<"[trace]\nenabled=1\nmatch=c0010,native\n";
    assert(!TraceResource("unrelated"));
    g_orig_vfs_open=[](void*,const char*,int){return 7;};
    static char buf[16]{};
    g_vec_resize_fn=[](void* vec,uint64_t){*static_cast<char**>(vec)=buf;};
    uintptr_t stream[10]{};
    assert(HookedVfsOpen(stream,"C0010.mdl",0)==7);
    std::ofstream("target.bin")<<"abc";
    char pathBuffer[4]{};
    assert(SafeCopyCString("abc",pathBuffer,4) && !SafeCopyCString("abcd",pathBuffer,4));
    auto resize=g_vec_resize_fn;
    g_vec_resize_fn=[](void*,uint64_t){throw std::bad_alloc{};};
    assert(HookedVfsOpen(stream,"c0010.mdl",0)==7);
    g_vec_resize_fn=resize;
    assert(!HookedVfsOpen(stream,"c0010.mdl",0)&&!strcmp(buf,"abc"));
    std::ofstream("target.bin").close();
    assert(HookedVfsOpen(stream,"c0010.mdl",0)==7);
    assert(HookedVfsOpen(stream,"native",0)==7);
    std::ifstream f("YsX PN Mod/logs/vfs_trace.log");
    std::string logs(std::istreambuf_iterator<char>{f},{});
    for(auto x:{"REQUEST","RESOLVE","character_core","READ_OK","bytes=3","READ_FAIL","MASK","ORIGINAL","NO_ROUTE"})
        assert(logs.find(x)!=std::string::npos);
    puts("PASS resource trace");
}
