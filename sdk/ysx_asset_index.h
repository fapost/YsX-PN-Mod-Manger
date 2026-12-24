#pragma once
#include <filesystem>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <cstring>
namespace ysx_assets {
namespace fs=std::filesystem;
inline std::string norm(std::string s){
    for(auto& c:s) if(c=='/') c='\\'; else if(c>='A' && c<='Z') c+=32;
    return s;
}
inline std::string base(const std::string& s){
    auto i=s.find('\\');if(i==std::string::npos)return s;
    auto prefix=s.substr(0,i);
    for(auto name:{"script","table","ui"}) for(auto loc:{"_eng","_jp","_fre","_ger","_spa"})
        if(prefix==std::string(name)+loc)return name+s.substr(i);
    return s;
}
inline int copy(const std::string& s,char* p,size_t n){
    if(!p || s.empty() || n<=s.size())return 0;
    std::memcpy(p,s.c_str(),s.size()+1);return 1;
}
using Index=std::unordered_map<std::string,std::string>;
inline void index(Index& out,const fs::path& root,const std::string& prefix){
    if(!fs::is_directory(root))return;
    for(const auto& f:fs::recursive_directory_iterator(root,fs::directory_options::skip_permission_denied)){
        if(f.is_symlink() || !f.is_regular_file())continue;
        auto name=f.path().lexically_relative(root).u8string();
        out.emplace(norm(name),prefix+name);
    }
}
}
