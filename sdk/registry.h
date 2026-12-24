#pragma once
#include <string>
#include <map>
#include <set>
#include <sstream>
#include <charconv>
namespace ysx_ids {
using Entries=std::map<std::string,uint32_t>;
struct Registry {
    Entries content,events,areas;
    std::string encode() const {
        std::string out="# ysx registry v1\n";
        auto append=[&](const char* section,const Entries& values){
            out+="["+std::string(section)+"]\n";
            for(const auto& kv:values)out+=kv.first+"="+std::to_string(kv.second)+"\n";
        };
        append("content",content);append("event",events);append("area",areas);
        return out+"# end\n";
    }
    bool decode(const std::string& data){
        Registry next;
        std::set<std::pair<std::string,uint32_t>> used;
        std::istringstream in(data);
        std::string line;
        int section=0;
        while(std::getline(in,line)){
            if(line=="[content]"){section=1;continue;}
            if(line=="[event]"){section=2;continue;}
            if(line=="[area]"){section=3;continue;}
            if(line.empty()||line[0]=='#')continue;
            auto eq=line.find('='),slash=line.find('/'),dot=line.find('.',slash+1);
            if(!section||eq==line.npos||!slash||slash>=dot||dot>=eq||dot+1>=eq)return false;
            auto key=line.substr(0,eq),kind=key.substr(slash+1,dot-slash-1);
            if((section==2&&kind!="event")||(section==3&&kind!="map")||
               (section==1&&kind!="action"&&kind!="item"&&kind!="character"&&kind!="model"&&kind!="icon"&&kind!="bgm"&&kind!="sfx"))return false;
            uint32_t id=0;
            auto end=line.data()+line.size();auto r=std::from_chars(line.data()+eq+1,end,id);
            auto& dest=section==1?next.content:section==2?next.events:next.areas;
            if(r.ec!=std::errc{}||r.ptr!=end||!id||id>=0xfffffffe||
               !used.emplace(kind,id).second||!dest.emplace(key,id).second)return false;
        }
        if(next.encode()!=data)return false;
        *this=std::move(next);
        return true;
    }
};
}
