#pragma once
#include "compat_rules.h"
#include "ysx_patch_transaction.h"
#include <bcrypt.h>
#include <array>
#pragma comment(lib,"bcrypt.lib")

namespace ysx_compat {
// Hash the executable as data. No loader calls, temporary files or probing other paths.
inline std::string Digest(const wchar_t* file) {
    HANDLE input=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(input==INVALID_HANDLE_VALUE)return {};
    LARGE_INTEGER size{};
    BCRYPT_ALG_HANDLE alg=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    bool ok=GetFileSizeEx(input,&size) && size.QuadPart>0 && size.QuadPart<=256LL*1024*1024 &&
        BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0 &&
        BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0;
    std::array<unsigned char,32768> buf{};
    DWORD n=0;
    LONGLONG count=0;
    while(ok && count<size.QuadPart) {
        ok=ReadFile(input,buf.data(),DWORD(buf.size()),&n,nullptr) && n &&
           BCryptHashData(hash,buf.data(),n,0)>=0;
        if(ok)count+=n;
    }
    unsigned char sum[32]{};
    ok=ok && count==size.QuadPart && BCryptFinishHash(hash,sum,sizeof sum,0)>=0;
    if(hash)BCryptDestroyHash(hash);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    CloseHandle(input);
    if(!ok)return {};
    constexpr char hex[]="0123456789abcdef";
    std::string result;
    for(auto x:sum){result+=hex[x>>4];result+=hex[x&15];}
    return result;
}
inline std::string CurrentDigest() {
    std::wstring file(32768,L'\0');
    DWORD n=GetModuleFileNameW(nullptr,file.data(),DWORD(file.size()));
    return n && n<file.size() ? Digest(file.c_str()) : std::string{};
}
inline bool CheckSaveSite(const Rule& r,uintptr_t base,size_t size) {
    const size_t width=r.slot?8:5;
    if(!base || r.pattern || r.rva>=size || width>size-r.rva || r.target>=size)return false;
    auto* p=reinterpret_cast<const unsigned char*>(base+r.rva);
    if(!ysx_patch::IsReadable(p,width))return false;
    if(r.slot) {
        uintptr_t value=0;
        std::memcpy(&value,p,sizeof value);
        return value==base+r.target;
    }
    int32_t delta=0;
    std::memcpy(&delta,p+1,4);
    return *p==0xe8 && int64_t(r.rva)+5+delta==r.target;
}
// Keep unresolved host claims quarantined until restoration is verifiable.
inline bool CanReleaseSaveRange(uintptr_t base,size_t size,uintptr_t address) {
    for(const auto& r:rules)
        if(!r.pattern && address==base+r.rva)return CheckSaveSite(r,base,size);
    return false;
}
inline bool SaveReady(uintptr_t base,size_t size) {
    unsigned checked=0;
    for(const auto& r:rules)if(!r.pattern) {
        if(!CheckSaveSite(r,base,size))return false;
        ++checked;
    }
    return checked==19;
}
} // namespace ysx_compat
