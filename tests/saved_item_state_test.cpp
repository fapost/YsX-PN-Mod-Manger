#include "ysx_saved_item.h"
#include <cassert>
#include <map>
#include <string>
#include <cstdio>
static std::map<std::string,int64_t> state;
static int unread=-1,usable=-1,writes=0;
static bool writable=true;
int main(){
    YsXSaveServiceV1 s{};
    s.size=sizeof(s);s.version=1;
    s.get=[](const char* o,const char* k,int64_t* v){
        auto it=state.find(std::string(o)+"/"+k);
        if(it==state.end())return 0;
        *v=it->second;return 1;
    };
    s.set=[](const char* o,const char* k,int64_t v){
        if(!writable)return 0;
        ++writes;state[std::string(o)+"/"+k]=v;return 1;
    };
    s.script_grant=[](const char*,const char*)->uint64_t{return 13;};
    YsXUiServiceV1 u{};
    u.struct_size=sizeof(u);u.version=1;
    u.set_item_new=[](const char*,uint32_t,int v){unread=v;return 1;};
    u.set_item_usable=[](const char*,uint32_t,int v){usable=v;return 1;};
    ysx::SavedItem item{&s,&u,"sample","owned","read"};
    assert(!item.owned()&&!item.confirm(3)&&writes==0);
    state["sample/owned"]=1;
    assert(item.syncNew(3)&&unread==1&&writes==0);
    assert(item.setUsable(3,false)&&usable==0);
    assert(item.setUsable(3,true)&&usable==1);
    writable=false;
    assert(!item.confirm(3)&&unread==1);
    writable=true;
    assert(item.confirm(3)&&unread==0&&writes==1);
    assert(item.confirm(3)&&writes==1);
    auto slot=state;
    state.clear();assert(!item.owned()&&!item.confirm(3));
    state=slot;assert(item.syncNew(3)&&unread==0);
    auto other=item;other.owner="other";
    assert(!other.owned());
    state["other/owned"]=0;
    assert(!other.confirm(3));
    state["other/owned"]=1;
    assert(other.syncNew(4) && unread==1);
    assert(item.syncNew(5) && unread==0);
    auto invalid=item;
    invalid.readKey="OWNED";
    assert(!invalid.syncNew(5) && !invalid.confirm(5) && writes==1);
    invalid.readKey=invalid.ownedKey;
    assert(!invalid.confirm(5) && writes==1);
    u.struct_size=offsetof(YsXUiServiceV1,set_item_usable);
    assert(!item.setUsable(3,true)&&item.supportsNew());
    u.struct_size=offsetof(YsXUiServiceV1,set_item_new);
    assert(!item.syncNew(3)&&!item.confirm(3));
    ysx::GrantCursor cursor;
    assert(!cursor.consume(0)&&cursor.consume(item.grantSerial()));
    assert(!cursor.consume(13)&&cursor.consume(14)&&!cursor.consume(0)&&cursor.consume(13));
    s.size=offsetof(YsXSaveServiceV1,script_grant);
    assert(!item.grantSerial());
    puts("PASS saved item: ownership, read state, optional API, use, slots, grant serial");
}
