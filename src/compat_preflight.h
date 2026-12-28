#pragma once
#include "compat_image.h"
#include "ysx_mod_plugin.h"
#include "chs_mod_core.h"
#include <atomic>
#include "compat_profile.h"

namespace ysx_compat {
// Published once before discovery. Never expose addresses through the public API.
struct Snapshot {
    std::string digest;
    Profile profile;
    std::array<int,std::size(rules)> state{};
    template<class Scan>
    void Probe(std::string identity,uintptr_t base,size_t size,Scan scan) {
        digest=std::move(identity);
        for(size_t i=0;i<state.size();++i) {
            const auto& rule=rules[i];
            int status=YSX_COMPAT_LAYOUT;
            if(profile.source==Profile::Source::Invalid)status=YSX_COMPAT_INVALID_RULE;
            else if(profile.denied[i])status=YSX_COMPAT_DENIED;
            else if(digest==sample) {
                if(rule.pattern) {
                    auto hit=scan(rule.name,rule.pattern);
                    if(!hit.match_count)status=YSX_COMPAT_MISSING;
                    else if(hit.match_count>1)status=YSX_COMPAT_AMBIGUOUS;
                    else if(rule.rva<size && hit.address==base+rule.rva)status=YSX_COMPAT_MATCH;
                } else if(CheckSaveSite(rule,base,size))status=YSX_COMPAT_MATCH;
            }
            state[i]=status;
        }
    }
    int Query(const char* module,const char* name=nullptr) const {
        if(!module || !*module)return YSX_COMPAT_UNKNOWN;
        int result=YSX_COMPAT_UNLISTED;
        for(size_t i=0;i<state.size();++i) {
            if(_stricmp(module,rules[i].module) || (name && strcmp(name,rules[i].name)))continue;
            if(state[i]!=YSX_COMPAT_MATCH)return state[i];
            result=YSX_COMPAT_MATCH;
        }
        return result;
    }
};
inline Snapshot startup;
inline std::atomic<bool> published{false};
inline int Query(const char* module,const char* name) {
    if(!published.load(std::memory_order_acquire))return YSX_COMPAT_UNKNOWN;
    return startup.Query(module,name);
}
inline bool Failed(const char* module) {
    const int status=Query(module,nullptr);
    return status==YSX_COMPAT_LAYOUT || status==YSX_COMPAT_MISSING || status==YSX_COMPAT_AMBIGUOUS ||
           status==YSX_COMPAT_INVALID_RULE || status==YSX_COMPAT_DENIED;
}
inline void Initialize() {
    auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    startup.profile.Read(chs_mod::Utf8ToWide(chs_mod::GetExeDir()+"YsX PN Mod\\config\\compat.rules"));
    startup.Probe(CurrentDigest(),base,nt->OptionalHeader.SizeOfImage,chs_mod::ScanTextSection);
    published.store(true,std::memory_order_release);
    if(startup.digest!=sample)
        chs_mod::LogWarn("COMPAT","UNKNOWN_EXE","Native extensions disabled. Saving with the base game may lose MOD data. Use a separate slot.");
    for(size_t i=0;i<startup.state.size();++i)if(startup.state[i]!=YSX_COMPAT_MATCH)
        chs_mod::LogWarn("COMPAT","PRECHECK",std::string(rules[i].module)+"."+rules[i].name+
                         " status="+std::to_string(startup.state[i]));
}
} // namespace ysx_compat
