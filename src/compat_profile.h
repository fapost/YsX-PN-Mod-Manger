#pragma once
#include "compat_rules.h"
#include <array>
#include <string>
#include <utility>
#include <windows.h>

namespace ysx_compat {
// A supplemental policy can only disable an existing rule. It cannot provide
// locations, replacement bytes, filenames, executable expressions or exceptions.
struct Profile {
    enum class Source { Builtin, External, Invalid } source=Source::Builtin;
    std::array<bool,std::size(rules)> denied{};
    bool Parse(const std::string& raw) {
        source=Source::Invalid;
        if(raw.size()>16384)return false;
        std::string bytes;
        for(size_t i=0;i<raw.size();++i) {
            if(raw[i]=='\r' && i+1<raw.size() && raw[i+1]=='\n')continue;
            bytes+=raw[i];
        }
        denied.fill(false);
        std::array<bool,std::size(rules)> next{};
        const std::string header=std::string("YSX-COMPAT 1 1 ")+sample+" "+rulesHash+"\n";
        if(bytes.size()>16384 || bytes.compare(0,header.size(),header))return false;
        size_t pos=header.size();
        for(size_t i=0;i<next.size();++i) {
            const std::string id=std::string(rules[i].module)+"."+rules[i].name+" ";
            if(bytes.compare(pos,id.size(),id))return false;
            pos+=id.size();
            if(!bytes.compare(pos,5,"deny\n"))next[i]=true;
            else if(bytes.compare(pos,5,"test\n"))return false;
            pos+=5;
        }
        if(pos!=bytes.size())return false;
        denied=next;
        source=Source::External;
        return true;
    }
    void Read(const std::wstring& path) {
        *this=Profile{};
        HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE) {
            DWORD err=GetLastError();
            if(err!=ERROR_FILE_NOT_FOUND && err!=ERROR_PATH_NOT_FOUND)source=Source::Invalid;
            return;
        }
        std::array<char,16385> buf{};
        LARGE_INTEGER size{};
        DWORD got=0;
        bool ok=GetFileSizeEx(h,&size) && size.QuadPart>0 && size.QuadPart<16385 &&
                ReadFile(h,buf.data(),DWORD(buf.size()),&got,nullptr) && got==size.QuadPart;
        CloseHandle(h);
        if(!ok || !Parse(std::string(buf.data(),got)))source=Source::Invalid;
    }
};
} // namespace ysx_compat
