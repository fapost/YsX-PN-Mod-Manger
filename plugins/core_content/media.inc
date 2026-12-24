namespace media {
std::map<std::string,fs::path> files;
bool type(const std::string& k){return k=="bgm"||k=="sfx"||k=="icon";}
fs::path validate(const fs::path& dir,const std::string& k,const std::string& rel){
    check(!rel.empty()&&rel.size()<241&&rel.find_first_of("\\:\r\n") == rel.npos&&
          rel.find('\0')==rel.npos&&rel.front()!='/'&&rel.find("//")==rel.npos,"invalid media path");
    const auto base=fs::canonical(dir);
    auto p=base;
    for(auto& part:fs::u8path(rel)){
        auto s=part.u8string();
        check(!s.empty()&&s.back()!='.'&&s.back()!=' ',"invalid media path component");
        p/=part;
        auto attr=GetFileAttributesW(p.c_str());
        check(attr!=INVALID_FILE_ATTRIBUTES&&!(attr&FILE_ATTRIBUTE_REPARSE_POINT),"missing or linked media "+rel);
    }
    check(fs::is_regular_file(p),"invalid media file");
    auto n=fs::file_size(p);
    check(n>=32&&n<=(k=="bgm"?512ull:32ull)*1024*1024,"media size "+rel);
    char h[128]{};
    std::ifstream in(p,std::ios::binary);
    auto size=std::min<uint64_t>(sizeof(h),n);
    check(bool(in.read(h,size)),"media header "+rel);
    auto ext=lower(p.extension().u8string());
    auto u32=[&](size_t at){U x;std::memcpy(&x,h+at,4);return x;};
    if(k=="icon"){
        bool png=ext==".png"&&!std::memcmp(h,"\x89PNG\r\n\x1a\n\0\0\0\rIHDR",16);
        bool dds=ext==".dds"&&n>128&&!std::memcmp(h,"DDS ",4)&&u32(4)==124&&u32(76)==32;
        auto w=png?_byteswap_ulong(u32(16)):u32(16);
        auto height=png?_byteswap_ulong(u32(20)):u32(12);
        check((png||dds)&&w&&height&&w<=4096&&height<=4096,"invalid icon "+rel);
    }else{
        bool wav=ext==".wav"&&n>44&&!std::memcmp(h,"RIFF",4)&&!std::memcmp(h+8,"WAVEfmt ",8)
            &&u32(4)+8ull==n&&u32(16)>=16&&u32(16)+28ull<=n;
        bool ogg=ext==".ogg"&&n>35&&!std::memcmp(h,"OggS\0",5)&&h[26]==1&&
            !std::memcmp(h+28,"\x01vorbis",7);
        check(wav||ogg,"invalid audio "+rel);
    }
    return p;
}
U resolve(const char* owner,const char* key,char* path,size_t cap){
    if(!path||!cap)return 0;
    path[0]=0;
    try{
        if(!key||!owner)return 0;
        auto full=lower(key);
        if(full.find('/')==full.npos)full=lower(owner)+"/"+full;
        auto f=files.find(full);
        if(f==files.end())return 0;
        auto id=publishedLookup(owner,key);
        if(!id)return 0;
        auto name=f->second.u8string();
        if(name.size()>=cap||!fs::is_regular_file(f->second))return 0;
        std::memcpy(path,name.c_str(),name.size()+1);return id;
    }catch(...){return 0;}
}
U icon(U item,char* path,size_t cap){
    if(path&&cap)path[0]=0;
    try{
        for(auto& kv:active)if(kv.second==item&&kind(kv.first)=="item"){
            auto dot=kv.first.find("/item.");
            auto key=kv.first.substr(0,dot)+"/icon."+kv.first.substr(dot+6);
            return resolve("",key.c_str(),path,cap);
        }
    }catch(...){}
    return 0;
}
YsXMediaV1 service{sizeof(service),1,resolve,icon};
}
