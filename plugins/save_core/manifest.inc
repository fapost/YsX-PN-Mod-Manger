// Reserved records use the same checked envelope as the values. No paths
// or scripts from a save are ever opened or evaluated.
namespace packages {
struct Package{
    std::string uuid,label,version,author,map;
    int status=YSX_ACTIVE;
    std::vector<std::string> maps;
    bool replacement=false;
};
using List=std::map<std::string,Package>;
const std::string prefix="@manifest/";
std::string trim(std::string s){
    auto a=s.find_first_not_of(" \t\r");
    return a==s.npos?"":s.substr(a,s.find_last_not_of(" \t\r")-a+1);
}
std::string mapOf(const char* d){
    if(!embedded::start(d,embedded::size))return {};
    size_t p=8;
    for(int i=0;i<31;i++){
        U tag=embedded::word(d+p),n=embedded::word(d+p+4);p+=8;
        if(tag==0x764f2e38&&n>=68&&embedded::word(d+p)==64){
            const char* s=d+p+4;
            return part(std::string(s,strnlen_s(s,64)).c_str());
        }
        p+=n;
    }
    return {};
}
bool clean(const std::string& s){
    return s.size()<=200&&std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32||c==127;})
        &&(s.empty()||MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0)>0);
}
bool validId(const std::string& id){
    return !id.empty()&&id.size()<=96&&part(id.c_str())==id&&id.find(':')==id.npos&&clean(id);
}
// Only a declared model replacement with no content/world registrations.
bool replacementOnly(const fs::path& dir){
    if(!fs::is_regular_file(dir/"character.ini")||fs::exists(dir/"content.ini")||
       fs::exists(dir/"world_patch.ini"))return false;
    std::ifstream meta(dir/"mod.ini");
    bool character=false;
    for(std::string line;getline(meta,line);){
        auto pos=line.find('=');
        if(pos==line.npos||trim(line.substr(0,pos))!="requires")continue;
        if(trim(line.substr(pos+1))!="character_core")return false;
        character=true;
    }
    return character&&meta.eof();
}
List local(){
    List result;
    if(!host||!host->visit_save_packages)return result;
    host->visit_save_packages([](const YsXSavePackage* row,void* ctx){
        auto id=part(row->id);
        if(!validId(id))return;
        auto& x=(*static_cast<List*>(ctx))[id];
        x={row->uuid,row->name,row->version,row->author,"",row->state};
        x.replacement=replacementOnly(fs::u8path(row->directory));
        std::ifstream in(fs::u8path(row->directory)/"world_patch.ini");
        bool section=false;
        for(std::string line;getline(in,line);){
            line=trim(line);
            if(line.rfind("\xef\xbb\xbf",0)==0)line.erase(0,3);
            if(line.empty())continue;
            if(line[0]=='[')section=line.rfind("[map.",0)==0;
            auto sep=line.find('=');
            if(section&&sep!=line.npos&&trim(line.substr(0,sep))=="map_name")
                x.maps.push_back(part(trim(line.substr(sep+1)).c_str()));
        }
    },&result);
    return result;
}
bool owns(const Package& p,const std::string& map){
    return !map.empty()&&std::find(p.maps.begin(),p.maps.end(),map)!=p.maps.end();
}
std::string hex(const std::string& s){
    constexpr char digits[]="0123456789abcdef";
    std::string out;
    for(unsigned char c:s){out+=digits[c>>4];out+=digits[c&15];}
    return out;
}
bool unpack(const Values& state,List& list){
    std::map<std::string,std::string> ids;
    for(auto& kv:state){
        if(kv.first.rfind(prefix,0)!=0)continue;
        auto pos=kv.first.find(':',prefix.size());
        if(kv.second!=1||pos==kv.first.npos||pos+3>kv.first.size()||kv.first[pos+2]!=':')return false;
        auto id=kv.first.substr(prefix.size(),pos-prefix.size());
        if(!validId(id))return false;
        auto& x=list[id];
        std::string v;
        for(size_t i=pos+3;i<kv.first.size();i+=2){
            if(i+2>kv.first.size())return false;
            unsigned c=0;auto a=kv.first.data()+i;
            if(std::from_chars(a,a+2,c,16).ptr!=a+2)return false;
            v+=char(c);
        }
        if(!clean(v)||v.empty())return false;
        std::string* dest=nullptr;
        switch(kv.first[pos+1]){
            case 'u':dest=&x.uuid;break;
            case 'n':dest=&x.label;break;
            case 'v':dest=&x.version;break;
            case 'a':dest=&x.author;break;
            case 'm':dest=&x.map;break;
            default:return false;
        }
        if(!dest->empty())return false;
        *dest=v;
    }
    for(auto& [id,x]:list){
        if(x.label.empty()||(!x.uuid.empty()&&!ids.emplace(x.uuid,id).second))return false;
    }
    return true;
}
// Released character-only packages used to be recorded even without state.
// Match both identities, including when uninstalled. Never discard a map or values.
bool cosmeticOnly(const Values& state,const std::string& id,const Package& x){
    if(!x.map.empty()||!x.maps.empty())return false;
    if(!x.replacement&&!(id=="dana_karja"&&x.uuid=="0e54a834-e2d2-4203-86db-cb37822af906")&&
       !(id=="whitecat_ys9"&&x.uuid=="a57b7767-4ea8-4b13-896b-1c657f030cc8"))return false;
    auto it=state.lower_bound(id+"/");
    return it==state.end()||it->first.rfind(id+"/",0)!=0;
}
void omitCosmetics(const Values& state,List& saved,const List& installed){
    for(auto it=saved.begin();it!=saved.end();){
        auto now=installed.find(it->first);
        auto prior=it->second;
        if(now!=installed.end()&&now->second.uuid==prior.uuid)prior.replacement=now->second.replacement;
        if(cosmeticOnly(state,it->first,prior)&&
           (now==installed.end()||cosmeticOnly(state,now->first,now->second)))
            it=saved.erase(it);
        else ++it;
    }
}
void attach(Values& state,const List& installed,const std::string& map){
    List saved;
    if(!unpack(state,saved))throw std::runtime_error("invalid manifest");
    omitCosmetics(state,saved,installed);
    for(auto& [id,x]:saved)x.map.clear();
    for(auto& [id,x]:installed){
        if(x.status!=YSX_ACTIVE||cosmeticOnly(state,id,x))continue;
        auto it=state.lower_bound(id+"/");
        bool hasValues=it!=state.end()&&it->first.rfind(id+"/",0)==0;
        if(!hasValues&&x.uuid.empty()&&!owns(x,map)&&!saved.count(id))continue;
        if(saved.count(id)&&!saved.at(id).uuid.empty()&&saved.at(id).uuid!=x.uuid)continue;
        saved[id]=x;
        if(owns(x,map))saved[id].map=map;
    }
    for(auto it=state.lower_bound(prefix);it!=state.end()&&it->first.rfind(prefix,0)==0;)it=state.erase(it);
    for(auto& [id,x]:saved){
        auto add=[&](char field,const std::string& value){
            if(!value.empty()&&clean(value))state.emplace(prefix+id+":"+field+":"+hex(value),1);
        };
        add('n',x.label.empty()||!clean(x.label)?id:x.label);
        add('u',x.uuid);add('v',x.version);add('a',x.author);add('m',x.map);
    }
}
struct PromptText {
    const char *error, *cancel, *accept;
    const char *corrupt, *multi_map, *missing_map_pre, *missing_map_suf;
    const char *not_installed, *uuid_mismatch, *disabled, *blocked, *failed, *inactive, *no_map, *req_map, *ver_diff;
    const char *saved_lbl, *undeclared, *local_lbl;
    const char *unsupported, *damaged_ext, *unverified_sidecar, *map_unpublished;
};
const PromptText& promptStrings(){
    static const PromptText kZh{
        "读档有风险 · 取消", "存档 MOD 有差异 · 取消", "继续读取",
        "存档清单损坏或存在重复身份。\n","当前地图由多个包声明，无法确定归属。\n","缺少当前地图 ","。\n",
        "未安装","包身份不一致","已禁用","依赖受阻","初始化失败","尚未生效","未提供当前地图","，当前地图必需","版本不同",
        "存档 ","未声明"," · 本地 ",
        "无法识别存档布局或扩展格式。","扩展数据损坏或缺少匹配的独立副本。","无法核实此槽位的独立副本。"," 当前地图尚未成功发布。"
    };
    static const PromptText kEn{
        "Risky load · Cancel", "MOD mismatch · Cancel", "Continue loading",
        "Save manifest is damaged or contains duplicate package UUIDs.\n",
        "Current map is claimed by multiple packages; ownership is ambiguous.\n","Missing current map ",".\n",
        "Not installed","Package UUID mismatch","Disabled","Dependency blocked","Init failed","Not active yet",
        "Does not provide current map",", required by current map","Version mismatch",
        "Saved ","unspecified"," · Local ",
        "Unrecognized save layout or extension format.","Extension data is damaged or missing its matching backup.",
        "Cannot verify the sidecar backup for this slot."," Current map failed to publish."
    };
    static const PromptText kJa{
        "ロードに危険あり・キャンセル", "MODの相違・キャンセル", "ロードを続ける",
        "セーブのマニフェストが破損しているか重複UUIDがあります。\n",
        "現在のマップが複数MODに宣言されており所有者を特定できません。\n","現在のマップが見つかりません: ","。\n",
        "未インストール","パッケージUUID不一致","無効化","依存ブロック","初期化失敗","未反映",
        "現在のマップを含みません","（現在マップに必須）","バージョン差異",
        "セーブ ","未宣言"," · ローカル ",
        "セーブ構造または拡張形式を認識できません。","拡張データが破損しているか対応するバックアップがありません。",
        "このスロットの独立バックアップを検証できません。"," 現在のマップがまだ公開されていません。"
    };
    if(!host||!host->get_active_game_language)return kZh;
    if(host->api_version>=11&&host->get_active_language_provider){
        char prov[64]{};
        if(host->get_active_language_provider(prov,sizeof(prov))&&_strnicmp(prov,"zh",2)==0)return kZh;
    }
    int32_t lang=host->get_active_game_language();
    if(lang==5)return kJa;
    if(lang>=0&&lang<=6)return kEn;
    return kZh;
}
struct Check {bool blocked=false;std::string report;};
Check compare(const Values& state,const List& installed,const std::string& map){
    const auto& t=promptStrings();
    List saved;
    if(!unpack(state,saved))return {true,t.corrupt};
    omitCosmetics(state,saved,installed);
    Check result;
    int providers=0;
    for(auto& [id,x]:installed)if(owns(x,map)){
        ++providers;
        if(!saved.count(id)){saved[id]=x;saved[id].map=map;}
    }
    if(providers>1)return {true,t.multi_map};
    if(!providers&&map.rfind("mp_mod_",0)==0){
        result.blocked=true;result.report=std::string(t.missing_map_pre)+map+t.missing_map_suf;
    }
    for(auto& [id,x]:saved){
        auto i=installed.find(id);
        auto y=i==installed.end()?nullptr:&i->second;
        const bool required=!map.empty()&&(x.map==map||(y&&owns(*y,map)));
        std::string why;
        if(!y)why=t.not_installed;
        else if(!x.uuid.empty()&&x.uuid!=y->uuid){why=t.uuid_mismatch;result.blocked=true;}
        else if(y->status==YSX_DISABLED)why=t.disabled;
        else if(y->status==YSX_BLOCKED)why=t.blocked;
        else if(y->status==YSX_FAILED)why=t.failed;
        else if(y->status!=YSX_ACTIVE)why=t.inactive;
        else if(required&&!owns(*y,map))why=t.no_map;
        if(required&&!why.empty()){why+=t.req_map;result.blocked=true;}
        if(why.empty()&&x.version!=y->version)why=t.ver_diff;
        if(why.empty())continue;
        result.report+=x.label+" ("+id+")"+(x.author.empty()?"":" · "+x.author)+"\n"+t.saved_lbl+
            (x.version.empty()?t.undeclared:x.version)+t.local_lbl+(y&&!y->version.empty()?y->version:"—")+" · "+why+"\n\n";
    }
    return result;
}
bool preflight(const char* data,const Snapshot& file,bool itemRisk=false){
    const auto& t=promptStrings();
    Values state;
    auto status=embedded::read(data,embedded::size,state);
    using R=embedded::Result;
    Check result;
    if(status==R::Unsupported)result={true,t.unsupported};
    else if(status!=R::Valid&&status!=R::Absent&&(!file.valid||!file.hasBackup||
        (status==R::External&&embedded::fingerprint(file.values)!=std::string(data+embedded::start(data,embedded::size)+12,64))))
        result={true,t.damaged_ext};
    else if(status==R::Absent&&!file.valid&&file.ticket)result={true,t.unverified_sidecar};
    else {
        auto map=mapOf(data);
        auto installed=local();
        result=compare(status==R::Valid?state:file.values,installed,map);
        if(!result.blocked&&host->get_service)for(auto& kv:installed)if(owns(kv.second,map)){
            auto reg=static_cast<const YsXRegistrationV1*>(host->get_service("ysx.registration",1,nullptr));
            if(!reg||reg->size<offsetof(YsXRegistrationV1,map_ready)+sizeof(reg->map_ready)||!reg->map_ready||!reg->map_ready(kv.first.c_str(),map.c_str())){
                result.report+=kv.second.label+" ("+kv.first+") "+kv.second.version+t.map_unpublished;
                result.blocked=true;
            }
        }
    }
    if(itemRisk){
        result.blocked=true;
        result.report+=std::string(t.accept)=="继续读取" ? "道具编号无法安全匹配。继续将使用原编号，可能出现错物。请勿覆盖原档。\n" :
            std::string(t.accept)=="ロードを続ける" ? "アイテムIDを変換できません。元のIDで続行します。上書きしないでください。\n" :
            "Item IDs cannot be matched. Continuing uses original IDs and may change items. Keep the original slot.\n";
    }
    if (result.report.empty()) return true;
    auto detail = file.slot + "\n" + result.report;
    log(result.blocked ? "DEPENDENCY_RISK" : "DEPENDENCY_WARN", detail, true);
    const auto ui = host->get_service
        ? static_cast<const YsXUiServiceV1*>(host->get_service(YSX_UI_SERVICE_NAME, 1, nullptr)) : nullptr;
    if (ui && ui->version == 1 &&
        ui->struct_size >= offsetof(YsXUiServiceV1, confirm_load) + sizeof(ui->confirm_load) && ui->confirm_load) {
        const int decision = ui->confirm_load(detail.c_str(), result.blocked ? t.error : t.cancel, t.accept);
        if (decision != -1) return decision == 1;
    }
    return host->confirm_save_load(detail.c_str(), 0) == 1;
}
}
