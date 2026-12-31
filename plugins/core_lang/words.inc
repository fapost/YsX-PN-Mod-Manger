namespace words {
using Dict=std::map<std::string,std::string>;
using Packages=std::map<std::string,fs::path>;
void require(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
std::string trim(std::string s){
    auto i=s.find_first_not_of(" \t\r");
    return i==s.npos?"":s.substr(i,s.find_last_not_of(" \t\r")-i+1);
}
bool token(const std::string& s){
    return !s.empty()&&s.size()<=128&&s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-")==s.npos&&s!="."&&s!="..";
}
Dict read(const fs::path& p,bool original=false){
    std::ifstream in(p,std::ios::binary);
    require(in&&fs::file_size(p)<=4*1024*1024,"missing or oversized "+p.u8string());
    std::string text(std::istreambuf_iterator<char>{in},{});
    require(!text.empty()&&text.find('\0')==text.npos&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)>0,"invalid UTF-8 "+p.u8string());
    if(text.rfind("\xef\xbb\xbf",0)==0)text.erase(0,3);
    std::istringstream stream(text);
    Dict out;bool header=false;
    for(std::string line;getline(stream,line);){
        line=trim(line);
        if(line.empty()||line[0]=='#'||line[0]==';')continue;
        if(original&&line=="[default]"&&!header){header=true;continue;}
        auto eq=line.find('=');
        auto key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
        size_t pos=0;
        while((pos=value.find("\\n",pos))!=value.npos)value.replace(pos++,2,"\n");
        require(eq!=line.npos&&token(key)&&!value.empty()&&value.size()<=4096&&
                out.emplace(key,value).second,"invalid word "+p.u8string()+" "+key);
    }
    require(!out.empty(),"empty catalogue "+p.u8string());return out;
}
std::vector<std::string> markers(const std::string& s){
    std::vector<std::string> out;
    for(size_t i=0;i<s.size();++i){
        if(s[i]=='{'){
            auto j=s.find('}',i+1);require(j!=s.npos,"unfinished placeholder");
            out.push_back(s.substr(i,j-i+1));i=j;
        }else if(s[i]=='#'||s[i]=='%'){
            auto j=i+1;
            while(j<s.size()&&((s[j]>='0'&&s[j]<='9')||s[j]=='.'))++j;
            if(j<s.size()&&std::isalpha(static_cast<unsigned char>(s[j])))out.push_back(s.substr(i,j-i+1));
        }else if(s[i]=='\n')out.emplace_back("\\n");
    }
    return out;
}
int catalogue(const char* owner,int32_t language,const char* provider,YsXWordSink sink,void* user){
    try{
        if(!owner||!sink||!host||!host->enumerate_effective_mods_snapshot)return 0;
        Packages packages;
        host->enumerate_effective_mods_snapshot([](const YsXEffectiveModInfo* m,void* data){
            if(m && m->mod_id && m->mod_dir && (!m->is_service || norm(m->mod_id)=="ui_core"))
                static_cast<Packages*>(data)->emplace(norm(m->mod_id),fs::u8path(m->mod_dir));
        },&packages);
        auto target=norm(owner);auto base=packages.at(target);
        auto source=read(base/"dialogue.ini",true);
        auto result=source;
        Dict opts;
        if(fs::exists(base/"words.ini"))opts=read(base/"words.ini");
        auto locale=norm(provider?provider:"");
        if(locale.empty())locale=opts["language."+std::to_string(language)];
        if(!locale.empty())require(token(locale),"invalid locale");
        auto apply=[&](const Dict& values){
            for(auto& kv:values){
                auto it=source.find(kv.first);
                // A translation pack may describe a third-party mod absent at build time.
                if(target=="ui_core" && kv.first.rfind("mod.",0)==0 && it==source.end()){
                    auto field=kv.first.substr(kv.first.rfind('.')+1);
                    require((field=="name"||field=="desc") && markers(kv.second).empty(),"invalid mod text");
                    result[kv.first]=kv.second;
                    continue;
                }
                require(it!=source.end()&&markers(it->second)==markers(kv.second),"unknown key or changed controls "+kv.first);
                result[kv.first]=kv.second;
            }
        };
        auto fallback=opts["default"];
        if(!fallback.empty()){
            require(token(fallback),"invalid default");
            apply(read(base/"locales"/(fallback+".ini")));
        }
        if(!locale.empty()){
            auto p=base/"locales"/(locale+".ini");
            if(fs::exists(p))apply(read(p));
            Dict extra,owners;
            auto preferred=opts["prefer."+locale];
            bool found=preferred.empty();
            for(auto& item:packages){
                auto ini=item.second/"translation.ini";
                if(!fs::exists(ini))continue;
                auto meta=read(ini);
                if(meta["target"]!=target||meta["locale"]!=locale)continue;
                if(!preferred.empty()&&item.first!=preferred)continue;
                found=true;
                for(auto& kv:read(item.second/"locales"/(locale+".ini"))){
                    auto old=extra.emplace(kv);
                    require(old.second||old.first->second==kv.second,"conflict "+owners[kv.first]+" / "+item.first+" "+kv.first);
                    owners[kv.first]=item.first;
                }
            }
            require(found,"missing selected translation "+preferred);
            apply(extra);
        }
        for(auto& kv:result)if(!sink(kv.first.c_str(),kv.second.c_str(),user))return 0;
        return 1;
    }catch(const std::exception& e){if(host->log_warn)host->log_warn("CORE_LANG","WORD_REJECTED",e.what());return 0;}
}
YsXWordV1 service{sizeof(service),1,catalogue};
}
