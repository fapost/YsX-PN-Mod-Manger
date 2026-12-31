#include "plugins/save_core/plugin.cpp"
#include <cassert>
#include <iostream>
int main(){
    using namespace item_ids;
    std::string data(embedded::size,0);
    auto put=[&](size_t p,U id){std::memcpy(data.data()+p,&id,4);};
    put(0,5);
    size_t p=8,base=0;
    for(U i=0;i<31;i++){
        U n=i==4?52:4;
        put(p,i==4?0x13aae44e:i?i:0x14e40ea3);
        put(p+4,n);
        p+=8;
        if(i==4){
            put(p,n-4);put(p+4,0xd11d204a);put(p+8,0x40000000);put(p+12,3);
            base=p+16;
            Item r[]={{1800,5,7},{1801,9,11},{1850,4,3}};
            std::memcpy(data.data()+base,r,sizeof(r));
        }
        p+=n;
    }
    packages::List list;
    list["alpha"]={"uuid-a","Alpha","1"};
    list["beta"]={"uuid-b","Beta","2"};
    Values state;
    packages::attach(state,list,"");
    static YsXContentServiceV1 sender{sizeof(sender),1,[](const char* owner,const char*)->U{
        return !strcmp(owner,"alpha")?1800:1801;
    }};
    YsXModHostAPI fake{};
    fake.get_service=[](const char*,uint32_t,uint32_t*)->const void*{return &sender;};
    host=&fake;
    root=fs::absolute("testmod/saves");
    ysx_ids::Registry ids;
    ids.content={{"alpha/item.a",1800},{"beta/item.b",1801}};
    assert(durable(root.parent_path()/"config"/"registration.ini",ids.encode()));
    snapshot(state,list);
    assert(state.at("@itemids/alpha:item.a")==1800 && state.at("@itemids/beta:item.b")==1801);
    assert(embedded::write(data.data(),data.size(),state)==embedded::Result::Valid);
    Values decoded;
    assert(embedded::read(data.data(),data.size(),decoded)==embedded::Result::Valid && decoded==state);
    YsXContentServiceV1 receiver{sizeof(receiver),1,[](const char* owner,const char*)->U{
        return !strcmp(owner,"alpha")?1801:1800;
    }};
    std::string converted;
    assert(translate(data.data(),state,list,&sender,converted)&&converted.empty());
    assert(translate(data.data(),state,list,&receiver,converted));
    Item expected[]={{1800,9,11},{1801,5,7},{1850,4,3}};
    assert(!memcmp(converted.data()+base,expected,sizeof(expected)));
    assert(data.substr(base+36)==converted.substr(base+36)&&data.substr(0,base)==converted.substr(0,base));
    static const YsXContentServiceV1* published=&receiver;
    fake.get_service=[](const char* id,uint32_t,uint32_t*)->const void*{
        return !strcmp(id,"ysx.content")?published:nullptr;
    };
    fake.log_info=fake.log_warn=[](const char*,const char*,const char*){};
    fake.visit_save_packages=[](YsXPackageVisitor visit,void* ctx){
        YsXSavePackage a={"alpha","uuid-a","Alpha","1","","testmod/alpha",YSX_ACTIVE};
        YsXSavePackage b={"beta","uuid-b","Beta","2","","testmod/beta",YSX_ACTIVE};
        visit(&a,ctx);
        visit(&b,ctx);
    };
    fake.confirm_save_load=[](const char*,int){assert(false);return 0;};
    static std::string observed;
    nativeDeserialize=[](void*,const char* raw,bool){observed.assign(raw,embedded::size);return true;};
    assert(loadBuffer(nullptr,data.data(),false,true));
    assert(observed==converted);
    assert(current==state);
    converted.clear();
    list["alpha"].uuid="different";
    assert(!translate(data.data(),state,list,&receiver,converted)&&converted.empty());
    list["alpha"].uuid="uuid-a";
    decoded["@itemids/beta:item.b"]=1800;
    assert(!translate(data.data(),decoded,list,&receiver,converted));
    decoded.erase("@itemids/beta:item.b");
    assert(!translate(data.data(),decoded,list,&receiver,converted));
    assert(!translate(data.data(),state,list,nullptr,converted));
    assert(!bindKey("@itemids","alpha:item.a"));
    puts("PASS saved ID snapshot, swap, quantity, flags, retail ID, missing owner, UUID, collision, reserved keys");
}
