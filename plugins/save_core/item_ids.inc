// Save only persistent names and numbers. Never import an installation registry.
namespace item_ids {
constexpr char prefix[]="@itemids/";
bool custom(U id){
    return id>=1800 && id<=1999 && !(id>=1850&&id<=1853) && id!=1860 && id!=1861 &&
        id!=1862 && id!=1863 && id!=1864 && !(id>=1901&&id<=1904);
}

const YsXContentServiceV1* content(){
    if(!host || !host->get_service)return nullptr;
    auto api=static_cast<const YsXContentServiceV1*>(host->get_service("ysx.content",1,nullptr));
    return api && api->version==1 && api->size>=sizeof(*api) && api->lookup ? api : nullptr;
}

void snapshot(Values& state,const packages::List& installed){
    auto api=content();
    if(!api)return;
    ysx_ids::Registry ids;
    if(!ids.decode(readBytes(root.parent_path()/"config"/"registration.ini")))return;
    packages::List saved;
    if(!packages::unpack(state,saved))return;
    Values next;
    for(auto& [full,id]:ids.content){
        auto slash=full.find('/');
        if(!custom(id)||full.compare(slash+1,5,"item."))continue;
        auto owner=full.substr(0,slash),key=full.substr(slash+1);
        auto p=installed.find(owner);
        if(p==installed.end()||p->second.status!=YSX_ACTIVE||p->second.uuid.empty()||
           !saved.count(owner)||saved.at(owner).uuid!=p->second.uuid||
           api->lookup(owner.c_str(),key.c_str())!=id)continue;
        auto field=name("@itemids",(owner+":"+key).c_str());
        if(!field.empty())next.emplace(field,id);
    }
    for(auto it=state.lower_bound(prefix);it!=state.end()&&it->first.rfind(prefix,0)==0;)it=state.erase(it);
    state.insert(next.begin(),next.end());
}

// v5 inventory is a sorted list of 12-byte records. Keep quantities and status bytes together.
struct Item { U id,count,flags; };
static_assert(sizeof(Item)==12);
bool translate(const char* data,const Values& state,const packages::List& installed,
               const YsXContentServiceV1* api,std::string& copy){
    if(!data||embedded::word(data)!=5||!embedded::start(data,embedded::size))return false;
    size_t p=8;
    for(int i=0;i<4;++i)p+=8+embedded::word(data+p+4);
    U n=embedded::word(data+p+4);
    if(embedded::word(data+p)!=0x13aae44e||n<16)return false;
    p+=8;
    if(embedded::word(data+p)!=n-4||embedded::word(data+p+4)!=0xd11d204a||
       embedded::word(data+p+8)!=0x40000000)return false;
    U count=embedded::word(data+p+12);
    if(n!=16+sizeof(Item)*size_t(count))return false;
    p+=16;
    std::map<U,std::string> keysById;
    for(auto& [k,id]:state){
        if(k.rfind(prefix,0)!=0)continue;
        if(id<0||id>1999||!custom(U(id))||!keysById.emplace(U(id),k.substr(sizeof(prefix)-1)).second)return false;
    }
    packages::List saved;
    if(!packages::unpack(state,saved))return false;
    std::vector<Item> items(count);
    if(count)std::memcpy(items.data(),data+p,n-16);
    bool changed=false;
    U last=0;
    for(auto& row:items){
        if(row.id<=last)return false;
        last=row.id;
        if(!custom(row.id))continue;
        auto it=keysById.find(row.id);
        if(!api||it==keysById.end())return false;
        const auto& full=it->second;
        auto split=full.find(':');
        if(split==full.npos||full.compare(split+1,5,"item.")||full.find('/')!=full.npos)return false;
        auto owner=full.substr(0,split),key=full.substr(split+1);
        auto local=installed.find(owner);
        if(local==installed.end()||local->second.status!=YSX_ACTIVE||local->second.uuid.empty()||
           !saved.count(owner)||saved.at(owner).uuid!=local->second.uuid)return false;
        U target=api->lookup(owner.c_str(),key.c_str());
        if(!custom(target))return false;
        changed|=target!=row.id;
        row.id=target;
    }
    if(changed){
        std::sort(items.begin(),items.end(),[](auto a,auto b){return a.id<b.id;});
        for(size_t i=1;i<items.size();++i)if(items[i-1].id==items[i].id)return false;
        copy.assign(data,embedded::size);
        std::memcpy(copy.data()+p,items.data(),n-16);
    }
    return true;
}
}
