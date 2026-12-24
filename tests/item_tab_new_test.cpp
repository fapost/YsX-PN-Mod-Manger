#include "../plugins/core_ui/plugin.cpp"
#include <cassert>
struct Node { uint8_t pad[0xbc]; uint32_t flags; };
struct Tab { uint8_t pad[0x70]; GameDynArray marks; };
struct Menu { uint8_t pad[0x70]; Tab* tab; };
static Node node[6]{};
static unsigned mask, calls;
static void refresh(void*) {
    ++calls;
    for (unsigned i=0;i<5;i++)
        node[4-i].flags=(node[4-i].flags & ~1u) | ((mask>>i & 1)^1);
}
int main() {
    uint8_t* ptr[6]{};
    for(unsigned i=0;i<6;i++){
        ptr[i]=reinterpret_cast<uint8_t*>(&node[i]);
        node[i].flags=0xF0000000u+2*i;
    }
    Tab tab{{},{ptr,6,6}};
    Menu menu{{},&tab};
    g_orig_refresh_item_new=refresh;
    for(unsigned repeat=0;repeat<100;repeat++) for(mask=0;mask<32;mask++){
        Hook_MenuItem_RefreshNew(&menu);
        for(unsigned i=0;i<6;i++){
            unsigned hidden=i==0 || !(mask & (1u<<(5-i)));
            assert(node[i].flags==0xF0000000u+2*i+hidden);
            assert(ptr[i]==reinterpret_cast<uint8_t*>(&node[i]));
        }
    }
    assert(calls==3200);
    g_item_tab_installed.store(true);
    YsXModItemDesc desc{};
    desc.struct_size=sizeof(desc);
    desc.mod_id="mod_test_arena";
    auto id=Svc_RegisterModItem(&desc);
    assert(id && !Svc_SetItemNew("other",id,1));
    assert(Svc_SetItemNew(desc.mod_id,id,1));
    assert(Svc_UpdateModItem(id,&desc));
    for(mask=0;mask<32;mask++){
        Hook_MenuItem_RefreshNew(&menu);
        assert(!(node[0].flags&1));
        for(unsigned i=1;i<6;++i) assert((node[i].flags&1)==!(mask&(1u<<(5-i))));
    }
    struct Slot { uint8_t pad[0x50]; Node* mark; } slot{};
    Node mark{}; mark.flags=3; slot.mark=&mark;
    ApplyItemIconAndCount(&slot,g_mod_items.front());assert(mark.flags==2);
    auto second=Svc_RegisterModItem(&desc);
    assert(Svc_SetItemNew(desc.mod_id,second,1));
    assert(Svc_SetItemNew(desc.mod_id,id,0)&&AnyNewModItem());
    ApplyItemIconAndCount(&slot,g_mod_items.front());assert(mark.flags==3);
    assert(Svc_UnregisterModItem(second)&&!AnyNewModItem());
    using namespace item_use;
    static Byte page[0x340]{},gameBytes[0x1D200]{},menuBytes[0x300]{};
    static Byte* game=gameBytes;
    static Byte* entries[]={menuBytes};
    static int hits=0,choices=0,closes=0;
    at<int>(page,0x338)=kTabIdMod;
    at<uint32_t>(page,0x320)=id;
    assert(!CanUse(page)&&!Svc_SetItemUsable(desc.mod_id,id,1));
    desc.count=1;desc.on_confirm=[](uint32_t,void*){++hits;};
    assert(Svc_UpdateModItem(id,&desc));
    assert(!Svc_SetItemUsable("other",id,1));
    assert(Svc_SetItemUsable(desc.mod_id,id,0)&&!CanUse(page));
    assert(Svc_UpdateModItem(id,&desc)&&!CanUse(page));
    assert(Svc_SetItemUsable(desc.mod_id,id,1)&&CanUse(page)&&NoTarget(page));
    api.game=&game;
    api.create=[](void* mgr,int n,int,int,int,int,int,float,int,int){
        at<int>(menuBytes,0x2c8)=n;
        at<GameDynArray>(mgr,0x18)={entries,1,1};
        at<uint64_t>(menuBytes,0x28)=2;
        return menuBytes;
    };
    api.add=[](void*,int index,ScriptHandler* h,int,const char* text,const char*,void*){
        assert(h->kind==1&&!strcmp(text,index?"取消":"使用"));++choices;
    };
    api.open=[](void* p,int,int,const char*){at<int>(p,0x210)=2;};
    api.close=[](void*,bool,const char*){++closes;at<GameDynArray>(manager(),0x18)={};};
    Hook_MenuItem_OnConfirm(page);Hook_MenuItem_OnConfirm(page);Input(page,0);
    assert(choices==2&&hits==0&&!closes);
    at<int>(menuBytes,0x210)=3;at<int>(menuBytes,0x3c)=1;Input(page,0);
    assert(!hits&&closes==1);
    Hook_MenuItem_OnConfirm(page);at<int>(menuBytes,0x210)=4;Input(page,0);
    assert(!hits&&closes==2);
    Hook_MenuItem_OnConfirm(page);at<int>(menuBytes,0x210)=3;at<int>(menuBytes,0x3c)=0;Input(page,0);
    assert(hits==1&&closes==3);
    Hook_MenuItem_OnConfirm(page);at<int>(menuBytes,0x210)=3;
    assert(Svc_SetItemUsable(desc.mod_id,id,0));Input(page,0);
    assert(hits==1&&closes==4);
    puts("PASS use policy / duplicate / cancel / back / use / stale");
    mask=1;
    auto unchanged=[&]{
        node[5].flags=1;
        Hook_MenuItem_RefreshNew(&menu);
        assert(node[5].flags==1 && !(node[4].flags&1));
    };
    tab.marks.size=5; unchanged();
    tab.marks.size=6; tab.marks.cap=5; unchanged();
    tab.marks.cap=6; ptr[2]=nullptr; unchanged();
    ptr[2]=ptr[3]; unchanged();
    tab.marks.data=nullptr; unchanged();
    menu.tab=nullptr; unchanged();
    puts("PASS 3200 refreshes / 32 masks / 6 fallback cases");
}
