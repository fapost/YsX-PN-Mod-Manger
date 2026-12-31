#include "plugins/core_ui/plugin.cpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace item_use;
    namespace t = title_mods;
    static Byte game[0x1d168+96]{}, title[0x300]{}, thread[0x100]{}, stack[20]{};
    static Byte group[6][0x280]{}, nodes[6][3][0x100]{}, items[6][0x50]{};
    static Byte* gamePtr = game;
    static Byte* entries[]{title};
    static Byte* children[6][3];
    static Byte* list[6];
    static int waits, adds, cue;
    static bool betaOn = true;
    t::playSE = [](Byte* owner,int channel,int id,void* params) {
        assert(owner==game && !channel && at<unsigned>(params,0x50)==3);
        cue = id;
    };
    static std::string toggled;
    static std::map<void*,std::string> labels;
    static TitleModsV1 bridge{
        [](int tab,TitleModsV1::Emit emit,void* data) {
            if (emit) for (auto id : {"alpha","beta","gamma","delta","epsilon"}) emit(data,id,tab?"diagnostic":id,"desc",std::string(id)!="beta" || betaOn,false,false);
            return true;
        },
        [](const char* id){ toggled = id; if (toggled=="beta") betaOn=!betaOn; }
    };
    static Byte mouseState[0x3ad]{};
    t::originalMouseUpdate=[](Byte* s){at<Byte>(s,0x3ac)=0;};
    t::mouseUpdate(mouseState);
    assert(!mouseState[0x3ac]);
    t::bridge = &bridge;
    static YsXModHostAPI host{};
    static int language=7;
    host.api_version=11;
    host.get_active_game_language=[](){return language;};
    host.get_active_language_provider=[](char* out,size_t cap){strcpy_s(out,cap,"zh_cn");return 1;};
    host.get_service=[](const char*,uint32_t,uint32_t*) -> const void* {return nullptr;};
    g_api=&host;
    api.game = &gamePtr;
    at<GameDynArray>(manager(),0) = {entries,1,1};
    at<Byte**>(title,0x20) = list;
    at<Byte*>(thread,0x58) = stack;
    at<int>(thread,0x64) = 20;
    at<int>(thread,0x70) = 5;
    at<int>(stack,16) = 0x40000000;
    at<int>(stack,12) = 0x40000004;
    t::originalAdd = [](void*,Byte*){++adds;};
    t::originalWait = [](void*,Byte*){++waits;};
    g_fn_set_ui_text = [](void* n, const char* text) { labels[n] = text; };
    for (int i=0;i<6;++i) {
        list[i]=items[i];
        at<Byte*>(items[i],0x30)=group[i];
        at<int>(items[i],0x10)=i;
        at<GameDynArray>(group[i],0x258)={children[i],3,3};
        for (int j=0;j<3;++j) {
            children[i][j]=nodes[i][j];
            strcpy_s(reinterpret_cast<char*>(nodes[i][j]+0x78), 32, j==0?"btn":j==1?"mods_heading":"mods_hit");
        }
    }
    api.add = [](void* menu,int id,ScriptHandler*,int,const char* label,const char* desc,void*) {
        assert(!*label && std::string(desc)=="<c996>管理已安装的模组。</c>");
        at<int>(items[3],0x10)=id;
        at<size_t>(menu,0x28)++;
    };
    char out[128];
    t::labelInstalled=true;
    assert(!t::resolve("asset/dx11/image/ui_title.dds",0,out,sizeof out));
    assert(!t::resolve("asset/dx11/image/ui_mod_label.dds",1,out,sizeof out));
    assert(t::resolve("asset/dx11/image/ui_mod_label.dds",0,out,sizeof out) && t::labelRequested);
    for (auto folder : {"eng","fre","ger","ita","spa"}) {
        auto file=std::string("asset/dx11/image_")+folder+"/ui_mod_label.dds";
        assert(t::resolve(file.c_str(),0,out,sizeof out));
    }
    assert(!t::resolve("asset/dx11/image_mod/ui_mod_label.dds",0,out,sizeof out));
    assert(t::resolve("ui_eng/title_menu_list.lay",0,out,sizeof out));
    for (auto path : {"ui_fre/title_menu_list.lay","ui_ger/title_menu_list.lay","ui_spa/title_menu_list.lay"})
        assert(t::resolve(path,0,out,sizeof out));
    language=-1;
    t::loadLanguage();
    assert(t::language==6 && !t::zh);
    for (int id : {5,1,2,3,4,6,7}) {
        language=id;
        t::loadLanguage();
        assert(t::language==id && t::zh==(id==7));
    }
    assert(!t::resolve("ui_eng/title_menu.lay",0,out,sizeof out));
    assert(!t::resolve("ui/title_menu_list.lay",1,out,sizeof out));
    t::add(nullptr,thread);
    assert(adds==1 && !t::parent);
    static Byte layout[0x100]{},root[0x280]{},panel[0x280]{},section[0x100]{};
    static Byte* rootNodes[]{panel};
    static Byte* panelNodes[]{section};
    at<Byte*>(title,0x278)=layout;
    at<Byte*>(layout,0xa0)=root;
    at<GameDynArray>(root,0x258)={rootNodes,1,1};
    at<GameDynArray>(panel,0x258)={panelNodes,1,1};
    strcpy_s(reinterpret_cast<char*>(panel+0x78),32,"mods_panel");
    strcpy_s(reinterpret_cast<char*>(section+0x78),32,"category");
    at<Byte*>(title,0x280)=group[3];
    at<size_t>(title,0x28)=3;
    at<unsigned>(nodes[3][2],0xbc)=1;
    t::add(nullptr,thread);
    assert(adds==2 && t::parent==title && labels[nodes[3][1]]=="模组");
    at<size_t>(title,0x28)=6;
    at<int>(items[4],0x10)=12;
    at<int>(items[5],0x10)=6;
    at<unsigned>(stack,0)=0x7fffffff;
    at<unsigned>(stack,4)=0x40000004;
    at<unsigned>(stack,8)=0x40000001;
    at<unsigned>(stack,12)=0x40000008;
    t::originalFlag=[](void*,Byte*) {assert(at<unsigned>(stack,4)==0x40000005);};
    t::flag(nullptr,thread);
    assert(at<unsigned>(stack,4)==0x40000004);
    at<int>(thread,0x70)=3;
    at<int>(title,0x3c)=3;
    at<int>(title,0x210)=2;
    t::wait(nullptr,thread);
    assert(at<int>(nodes[3][1],0xbc)&1);
    assert(!(at<int>(nodes[3][2],0xbc)&1));
    at<unsigned>(title,0x258)=0x100;
    assert(!t::pump() && !(at<int>(nodes[3][1],0xbc)&1));
    at<unsigned>(title,0x258)=0;
    at<int>(title,0x210)=3;
    t::wait(nullptr,thread);
    assert(waits==1 && t::active && labels[section]=="模组   1 / 5");
    auto press=[](unsigned key, POINT p=POINT{-1,-1}) {
        t::previous=0;
        t::panelInput(panel,key,p,GetTickCount64());
    };
    t::mouseUpdate(mouseState);
    assert(mouseState[0x3ac]==1);
    press(t::Click,{550,145});
    assert(t::tab==4 && cue==t::Move);
    press(t::Click,{1500,145});
    assert(t::tab==0);
    press(t::Click,{418,1027});
    assert(t::tab==1);
    press(t::Click,{360,1027});
    assert(!t::tab);
    press(t::Down);
    press(t::Accept);
    assert(toggled=="beta" && cue==t::Confirm);
    toggled.clear();
    for (int i=1;i<=4;i++) {
        press(t::Next);
        press(t::Accept);
        assert(t::tab==i && t::rows[0].text=="diagnostic" && toggled.empty());
    }
    TitleWheelV1 wheel;
    t::wheel=&wheel;
    t::captureWheel(true);
    t::rows.resize(18);
    t::index=1;
    wheel.delta=-60;
    press(0);
    assert(t::index==1);
    wheel.delta=-60;
    press(0);
    assert(t::index==9);
    wheel.delta=-120;
    press(0);
    assert(t::index==17);
    wheel.delta=-120;
    press(0);
    assert(t::index==17);
    wheel.delta=240;
    press(0);
    assert(t::index==1);
    assert(!t::stickPage(10000));
    press(t::stickPage(-25000));
    assert(t::index==9 && t::stickPage(-12000)==t::PgDown);
    t::panelInput(panel,t::PgDown,{-1,-1},t::repeatAt-1);
    assert(t::index==9);
    t::panelInput(panel,t::PgDown,{-1,-1},t::repeatAt);
    assert(t::index==17);
    press(t::stickPage(23000));
    assert(t::index==9);
    t::captureWheel(false);
    assert(!wheel.enabled);
    t::wheel=nullptr;
    t::rows.resize(1);
    t::index=0;
    t::rows[0].id="@share";
    press(t::Accept);
    assert(toggled=="@share" && cue==t::Confirm);
    toggled.clear();
    press(t::Click,{400,281});
    assert(toggled=="@share");
    toggled.clear();
    for (int i=0;i<5;i++) {
        press(t::Click,{622+i*168,150});
        assert(t::tab==i);
        press(t::Click,{789+i*168,150});
        assert(t::tab==i);
    }
    press(t::Click,{706,150});
    assert(!t::tab);
    press(t::Click,{1320,281});
    assert(toggled=="alpha" && cue==t::Denied);
    toggled.clear();
    t::panelInput(panel,t::Click,{1320,281},GetTickCount64());
    assert(toggled.empty());
    press(t::Click,{400,360});
    assert(t::index==1 && toggled.empty());
    press(t::Click,{1510,360});
    assert(toggled=="beta" && betaOn);
    press(t::Click,{1750,1027});
    t::mouseUpdate(mouseState);
    assert(!mouseState[0x3ac] && cue==t::Cancel);
    assert(!t::active && at<int>(title,0x210)==2 && (at<int>(panel,0xbc)&1));
    static Byte outClip[0x30]{}, inClip[0x30]{};
    static Byte* players[]{outClip,inClip};
    static GameDynArray clips{players,2,2};
    at<GameDynArray*>(layout,0xc8)=&clips;
    at<const char*>(outClip,0)="change_out";
    at<const char*>(inClip,0)="change_in";
    at<int>(title,0x210)=3;
    t::wait(nullptr,thread);
    for (bool entering : {true,false}) {
        if (!entering) press(t::Back);
        assert(t::active && t::transition.playing==outClip && at<float>(outClip,0x24)==1.f);
        assert(t::pump() && bool(at<int>(panel,0xbc)&1)==entering);
        at<unsigned>(outClip,0x28)=0;
        assert(t::pump() && t::transition.playing==inClip);
        assert(bool(at<int>(panel,0xbc)&1)!=entering);
        at<unsigned>(inClip,0x28)=0;
        assert(t::pump()==entering && !t::transition.playing);
    }
    assert(at<int>(title,0x210)==2);
    for(int i:{2,4}) {
        at<int>(title,0x3c)=i;
        at<int>(title,0x210)=3;
        t::wait(nullptr,thread);
        assert(at<int>(title,0x210)==3 && !t::active);
    }
    assert(waits==3);
    t::tab=0;
    t::rows.clear();
    t::collect(nullptr,"bad","Sample","",false,true,false);
    assert(t::rows[0].text=="Sample  [Error]");
    t::catalogue["mod.sub.name"]="Localized Child";
    t::collect(nullptr,"sub","  \xE2\x94\x94\xE2\x94\x80 Raw Child","",true,false,false);
    assert(t::rows[1].text=="  \xE2\x94\x94\xE2\x94\x80 Localized Child");
    t::catalogue.erase("mod.sub.name");

    // In-game Camp Menu MOD entry, dynamic hardware icon binding, raw devices, and transitions
    t::campInstalled = false;
    assert(!t::resolve("ui_eng/menu_camp_root.lay", 0, out, sizeof out));
    t::campInstalled = true;
    assert(t::resolve("ui_eng/menu_camp_root.lay", 0, out, sizeof out));
    assert(std::string(out) == "YsX PN Mod\\core_mod\\ui_core\\camp\\ui_eng.lay");
    assert(t::resolve("ui/menu_camp_root.lay", 0, out, sizeof out));
    assert(std::string(out) == "YsX PN Mod\\core_mod\\ui_core\\camp\\ui.lay");
    assert(!t::resolve("ui_eng/menu_camp_root.lay", 1, out, sizeof out));

    static int fwdIcon = 0;
    t::originalResolveBindings = [](Byte* buf, int32_t ico, uint8_t) -> Byte* {
        fwdIcon = ico;
        std::memset(buf, 0xAB, 16);
        return buf;
    };
    Byte pair[16]{};
    t::resolveBindings(pair, t::campPromptIconNo, 0);
    assert(at<uint32_t>(pair, 0) == 1u && at<uint8_t>(pair, 4) == 3u);   // Mouse::Middle
    assert(at<uint32_t>(pair, 8) == 10u && at<uint8_t>(pair, 12) == 2u); // Gamepad::L3
    assert(fwdIcon == 0);
    t::resolveBindings(pair, 4097, 0);
    assert(fwdIcon == 4097 && pair[0] == 0xAB);

    // Raw device polling (Mouse::Middle + Gamepad::L3 + SDL/PS/Switch buttons)
    static Byte rawMgr[0x40]{}, rawMouse[0x30]{}, rawPad[0x60]{};
    static Byte* rawPads[]{rawPad};
    static Byte* rawMgrPtr = rawMgr;
    at<Byte*>(rawMgr, 0x08) = rawMouse;
    at<Byte**>(rawMgr, 0x10) = rawPads;
    at<Byte**>(rawMgr, 0x18) = rawPads + 1;
    t::rawInputSlot = &rawMgrPtr;
    unsigned rawBtns = 0;
    bool rawTrig = false;
    t::sampleRawDevices(false, rawBtns, rawTrig);
    assert(rawBtns == 0 && !rawTrig);
    rawMouse[0x09] = 1;
    t::sampleRawDevices(false, rawBtns, rawTrig);
    assert(rawTrig);
    rawMouse[0x09] = 0; rawTrig = false;
    rawPad[0x12] = 1; rawPad[0x08] = 1; rawPad[0x10] = 1; rawPad[0x25] = 1;
    t::sampleRawDevices(false, rawBtns, rawTrig);
    assert(rawTrig && (rawBtns & t::Accept) && (rawBtns & t::Prev) && (rawBtns & t::PgUp));
    rawPad[0x12] = rawPad[0x08] = rawPad[0x10] = rawPad[0x25] = 0;
    t::rawInputSlot = nullptr;

    // Camp transition state machine: CampOut -> ModsIn -> Open -> ModsOut -> CampIn -> None
    static Byte campObj[0x280]{}, campMgr[0x100]{}, campLayout[0x100]{}, campRootNode[0x280]{};
    static Byte campPanel[0x280]{}, campGroups[6][0x280]{}, campPromptLbl[0x100]{}, campPromptCap[0x100]{}, campPromptLogo[0x100]{};
    static Byte campTitlePart[0x30]{}, campTitleLay[0x100]{}, campTitleRoot[0x100]{};
    static Byte campHpPart[0x30]{}, campHpLay[0x100]{}, campHpRoot[0x100]{};
    static Byte campClipsBuf[4][0x30]{};
    static Byte* campClipPtrs[]{campClipsBuf[0], campClipsBuf[1], campClipsBuf[2], campClipsBuf[3]};
    static GameDynArray campClipArr{campClipPtrs, 4, 4};
    static Byte* campRootKids[]{campGroups[0], campGroups[1], campGroups[2], campGroups[3], campGroups[4], campGroups[5], campPanel};
    static Byte* campPromptKids[]{campPromptCap, campPromptLogo, campPromptLbl};
    static const char* kCampGroupNames[6] = {"TopRight", "Center", "OutSide", "CurrencyParent", "HpLvStatusAnchor", "mods_camp_prompt"};
    for (int i = 0; i < 6; ++i) strcpy_s(reinterpret_cast<char*>(campGroups[i] + 0x78), 32, kCampGroupNames[i]);
    strcpy_s(reinterpret_cast<char*>(campPanel + 0x78), 32, "mods_panel");
    strcpy_s(reinterpret_cast<char*>(campPromptCap + 0x78), 32, "mods_camp_caption");
    strcpy_s(reinterpret_cast<char*>(campPromptLogo + 0x78), 32, "mods_camp_logo");
    strcpy_s(reinterpret_cast<char*>(campPromptLbl + 0x78), 32, "mods_camp_label");
    at<GameDynArray>(campGroups[5], 0x258) = {campPromptKids, 3, 3};
    at<GameDynArray>(campRootNode, 0x258) = {campRootKids, 7, 7};
    at<GameDynArray>(campPanel, 0x258) = {panelNodes, 1, 1};
    at<unsigned>(campPanel, 0xbc) = 1;
    at<Byte*>(campObj, 0x08) = campMgr;
    at<Byte*>(campObj, 0x18) = campLayout;
    at<Byte*>(campObj, 0x208) = campHpPart;
    at<Byte*>(campMgr, 0xE0) = campTitlePart;
    at<Byte*>(campTitlePart, 0x08) = campTitleLay;
    at<Byte*>(campTitleLay, 0xA0) = campTitleRoot;
    at<float>(campTitleRoot, 0xDC) = 1.f;
    at<Byte*>(campHpPart, 0x08) = campHpLay;
    at<Byte*>(campHpLay, 0xA0) = campHpRoot;
    at<float>(campHpRoot, 0xDC) = 1.f;
    at<Byte*>(campLayout, 0xA0) = campRootNode;
    at<GameDynArray*>(campLayout, 0xC8) = &campClipArr;
    at<const char*>(campClipsBuf[0], 0) = "Out";
    at<const char*>(campClipsBuf[1], 0) = "In";
    at<const char*>(campClipsBuf[2], 0) = "mods_in";
    at<const char*>(campClipsBuf[3], 0) = "mods_out";
    static int campOrigUpdates = 0, campOrigDtors = 0, vfxOutCalls = 0, vfxInCalls = 0;
    static float lastVfxOutDur = -1.f, lastVfxInDur = -1.f;
    t::originalCampUpdate = [](Byte*, float) { ++campOrigUpdates; };
    t::originalCampDtor = [](Byte* s, uint32_t) -> Byte* { ++campOrigDtors; return s; };
    t::campFadeOutVfx = [](Byte*, float d) { ++vfxOutCalls; lastVfxOutDur = d; };
    t::campFadeInVfx  = [](Byte*, float d) { ++vfxInCalls; lastVfxInDur = d; };

    language = 1;
    t::labelInstalled = true;
    t::labelRequested = true;
    t::campReset();
    t::campUpdate(campObj, 0.016f); // Initial resume frame (EN -> ui_mod_label logo)
    assert(campOrigUpdates == 1 && !t::campActive);
    assert((at<unsigned>(campPromptCap, 0xbc) & 1) && !(at<unsigned>(campPromptLogo, 0xbc) & 1) && (at<unsigned>(campPromptLbl, 0xbc) & 1));
    language = 7;
    t::campReset();
    t::campUpdate(campObj, 0.016f); // ZH without exe_dir -> live text fallback ("模组")
    assert(campOrigUpdates == 2 && labels[campPromptLbl] == "模组");
    assert((at<unsigned>(campPromptCap, 0xbc) & 1) && (at<unsigned>(campPromptLogo, 0xbc) & 1) && !(at<unsigned>(campPromptLbl, 0xbc) & 1));
    assert(t::campCanOpen(campObj, campLayout));
    at<int>(campObj, 0x1F0) = 2; // tutorial state blocks open
    assert(!t::campCanOpen(campObj, campLayout));
    at<int>(campObj, 0x1F0) = 0;

    // Simulate opening Camp MOD panel and stepping through full animation + VFX fade cycle
    t::campActive = true;
    t::campPhase = t::CampPhase::CampOut;
    t::campPlayClip(campLayout, "Out", GetTickCount64());
    t::mouseUpdate(mouseState);
    assert(mouseState[0x3ac] == 1);
    at<unsigned>(campClipsBuf[0], 0x28) = 0; // Out finished
    t::campUpdate(campObj, 0.016f);
    assert(campOrigUpdates == 2 && t::campPhase == t::CampPhase::ModsIn);
    assert(vfxOutCalls == 1 && lastVfxOutDur == 0.0f);
    assert(!(at<unsigned>(campPanel, 0xbc) & 1));
    assert((at<unsigned>(campGroups[0], 0xbc) & 1) && (at<unsigned>(campTitleRoot, 0xbc) & 1) && (at<unsigned>(campHpRoot, 0xbc) & 1));
    assert(t::campPlaying == campClipsBuf[2]); // mods_in started
    at<unsigned>(campClipsBuf[2], 0x28) = 0; // mods_in finished
    t::campUpdate(campObj, 0.016f);
    assert(t::campPhase == t::CampPhase::Open);

    // Pressing Back inside Camp MOD panel plays Cancel SE and starts mods_out
    cue = 0;
    t::previous = 0;
    t::panelInput(campPanel, t::Back, {-1, -1}, GetTickCount64());
    assert(cue == t::Cancel && t::campPhase == t::CampPhase::ModsOut && t::campPlaying == campClipsBuf[3]);
    at<unsigned>(campClipsBuf[3], 0x28) = 0; // mods_out finished
    t::campUpdate(campObj, 0.016f);
    assert(t::campPhase == t::CampPhase::CampIn && t::campPlaying == campClipsBuf[1]);
    assert(vfxInCalls == 1 && lastVfxInDur == 0.2f);
    assert((at<unsigned>(campPanel, 0xbc) & 1) && !(at<unsigned>(campGroups[0], 0xbc) & 1) && !(at<unsigned>(campTitleRoot, 0xbc) & 1));
    at<unsigned>(campClipsBuf[1], 0x28) = 0; // In finished
    t::campUpdate(campObj, 0.016f);
    assert(!t::campActive && t::campPhase == t::CampPhase::None && at<float>(campTitleRoot, 0xDC) == 1.f && at<float>(campHpRoot, 0xDC) == 1.f);
    t::mouseUpdate(mouseState);
    assert(!mouseState[0x3ac]);

    // Destructor clears active camp pointer safely
    t::campActive = true;
    t::camp = campObj;
    t::campDtor(campObj, 0);
    assert(campOrigDtors == 1 && !t::campActive && !t::camp);
    t::campFadeOutVfx = nullptr;
    t::campFadeInVfx = nullptr;

    // General-purpose ListMenu hook registry (used by mana_seed_shop on menu_id=5)
    static Byte shopMenu[0x300]{}, shopLayout[0x100]{}, shopRoot[0x280]{};
    static Byte shopItems[5][0x50]{};
    static Byte* shopList[5]{};
    static Byte* twoEntries[]{title, shopMenu};
    at<GameDynArray>(manager(), 0) = {twoEntries, 2, 2};
    at<int>(shopMenu, 0x2C8) = 5;
    at<Byte**>(shopMenu, 0x20) = shopList;
    at<size_t>(shopMenu, 0x28) = 3;
    at<Byte*>(shopMenu, 0x278) = shopLayout;
    at<Byte*>(shopLayout, 0xA0) = shopRoot;
    at<unsigned>(shopRoot, 0xBC) = 0;
    for (int i = 0; i < 5; ++i) { shopList[i] = shopItems[i]; at<int>(shopItems[i], 0x10) = i; }
    static std::string injectedLabel;
    api.add = [](void* menu, int id, ScriptHandler*, int, const char* label, const char*, void*) {
        size_t idx = at<size_t>(menu, 0x28);
        at<int>(shopItems[idx], 0x10) = id;
        at<size_t>(menu, 0x28) = idx + 1;
        injectedLabel = label ? label : "";
    };
    static int hookAdds = 0, hookConfirms = 0, hookTicks = 0;
    static bool holdShopOpen = true;
    YsXUiListMenuHookDesc hdesc{};
    hdesc.struct_size = sizeof(hdesc);
    hdesc.mod_id = "test_shop_mod";
    hdesc.target_menu_id = 5;
    hdesc.on_add_item = [](int32_t mid, int32_t aid, const uint32_t* sw, size_t sc,
                           YsXUiListMenuInjectDesc* out, void*) -> int {
        ++hookAdds;
        if (mid == 5 && aid == 2 && sc >= 3 && sw[0] == 0x40000481u) {
            out->item_id = 99;
            out->label_utf8 = "Buy Mana Seeds";
            return 1;
        }
        return 0;
    };
    hdesc.on_confirm = [](int32_t mid, int32_t iid, void*) -> int {
        assert(mid == 5 && iid == 99);
        ++hookConfirms;
        return 1;
    };
    hdesc.on_wait_tick = [](int32_t mid, int32_t iid, void*) -> int {
        assert(mid == 5 && iid == 99);
        ++hookTicks;
        return holdShopOpen ? 1 : 0;
    };
    uint32_t hid = t::registerListMenuHook(&hdesc);
    assert(hid != 0);
    static uint32_t shopStack[6]{0x40000481u, 0x400003FCu, 0, 0, 0x40000002u, 0x40000005u};
    at<Byte*>(thread, 0x58) = reinterpret_cast<Byte*>(shopStack);
    at<int>(thread, 0x64) = sizeof(shopStack);
    at<int>(thread, 0x70) = 4;
    t::add(nullptr, thread);
    assert(hookAdds == 1 && at<size_t>(shopMenu, 0x28) == 4 && at<int>(shopItems[3], 0x10) == 99 && injectedLabel == "Buy Mana Seeds");
    // Confirming injected item 99 via ListMenuWait (SYS 0x0F, 0x11) hides shopMenu and holds wait until tick returns 0
    static int simpleWaits = 0;
    t::originalWaitSimple = [](void*, Byte*) { ++simpleWaits; };
    at<int>(shopMenu, 0x3C) = 3;
    at<int>(shopMenu, 0x210) = 3;
    at<unsigned>(shopMenu, 0x258) = 0;
    at<int>(thread, 0x70) = 1;
    at<unsigned>(thread, 0x74) = 0;
    t::waitSimple(nullptr, thread);
    assert(simpleWaits == 0 && hookConfirms == 1 && (at<unsigned>(shopRoot, 0xBC) & 1u) && (at<unsigned>(thread, 0x74) & 4u));
    t::waitSimple(nullptr, thread);
    assert(simpleWaits == 0 && hookTicks == 1 && (at<unsigned>(shopRoot, 0xBC) & 1u));
    holdShopOpen = false;
    t::waitSimple(nullptr, thread);
    assert(simpleWaits == 0 && hookTicks == 2 && !(at<unsigned>(shopRoot, 0xBC) & 1u) && at<int>(shopMenu, 0x210) == 2);
    // Once restored to state=2, subsequent waitSimple delegates cleanly to originalWaitSimple
    t::waitSimple(nullptr, thread);
    assert(simpleWaits == 1);
    t::unregisterListMenuHooksByMod("test_shop_mod");
    assert(t::listHookCount.load() == 0);

    // Verify Debug hidden-index adjustment also works when Time Attack + New Game+ expand the Title Menu to 8 items
    static Byte bigItems[8][0x50]{};
    static Byte* bigList[8]{};
    const int bigIds[8] = {0, 5, 1, 2, 3, 13, 4, 12};
    for (int i = 0; i < 8; ++i) { bigList[i] = bigItems[i]; at<int>(bigItems[i], 0x10) = bigIds[i]; }
    static Byte bigDebug[0x50]{};
    at<int>(bigDebug, 0x10) = 6;
    static Byte* bigList9[9]{bigItems[0], bigItems[1], bigItems[2], bigItems[3], bigItems[4], bigItems[5], bigItems[6], bigItems[7], bigDebug};
    at<Byte**>(title, 0x20) = bigList9;
    at<size_t>(title, 0x28) = 9;
    at<int>(thread, 0x70) = 5;
    at<Byte*>(thread, 0x58) = stack;
    at<int>(thread, 0x64) = 20;
    at<unsigned>(stack, 0) = 0x7fffffff;
    at<unsigned>(stack, 4) = 0x40000007; // original row 7 before Mods insertion
    at<unsigned>(stack, 8) = 0x40000001;
    at<unsigned>(stack, 12) = 0x40000008;
    at<unsigned>(stack, 16) = 0x40000000;
    t::originalFlag = [](void*, Byte*) { assert(at<unsigned>(stack, 4) == 0x40000008); };
    t::flag(nullptr, thread);
    assert(at<unsigned>(stack, 4) == 0x40000007);
    at<Byte**>(title, 0x20) = list;

    // Verify SehPushAnnounce defaults non-positive/NaN duration to kDefaultAnnounceSec
    {
        static Byte fakeApp[0x25000]{};
        static Byte* fakeAppPtr = fakeApp;
        static float seenDur = -1.f;
        static auto fakeAdd = [](void*, const ui_queries::NativeAnnounceEntry* e) {
            seenDur = e ? e->duration : -2.f;
        };
        assert(ui_queries::SehPushAnnounce(reinterpret_cast<uintptr_t>(&fakeAppPtr), fakeAdd, "hi", 0.0f, 0) == 1);
        assert(seenDur == ui_queries::kDefaultAnnounceSec);
        assert(ui_queries::SehPushAnnounce(reinterpret_cast<uintptr_t>(&fakeAppPtr), fakeAdd, "hi", 5.0f, 0) == 1);
        assert(seenDur == 5.0f);
    }

    // Verify SehCloseTalkWindows mirrors MesClose(0xFFFF, 0) on primary, secondary, and popup talk windows
    {
        static Byte fakeApp[0x25000]{};
        static Byte popA[0x20]{}, popB[0x20]{};
        static void* arrA[]{popA};
        static void* arrB[]{popB};
        static int closedCount = 0;
        static uint8_t primAlreadyClosed = 0;
        static void* vt[12]{};
        vt[8]  = reinterpret_cast<void*>(+[](void*, uint8_t imm) { assert(imm == 1u); ++closedCount; });
        vt[10] = reinterpret_cast<void*>(+[](void*) -> uint8_t { return primAlreadyClosed; });
        *reinterpret_cast<void***>(popA) = vt;
        *reinterpret_cast<void***>(popB) = vt;
        *reinterpret_cast<void***>(fakeApp + ui_queries::kOffTalkWinSecondary) = vt;
        *reinterpret_cast<void***>(fakeApp + ui_queries::kOffTalkWinPrimary)   = vt;
        *reinterpret_cast<void***>(fakeApp + ui_queries::kOffTalkWinListA)     = arrA;
        *reinterpret_cast<uint64_t*>(fakeApp + ui_queries::kOffTalkWinListA + 8) = 1u;
        *reinterpret_cast<void***>(fakeApp + ui_queries::kOffTalkWinListB)     = arrB;
        *reinterpret_cast<uint64_t*>(fakeApp + ui_queries::kOffTalkWinListB + 8) = 1u;
        fakeApp[ui_queries::kOffTalkMesActiveByte] = 1u;

        ui_queries::SehCloseTalkWindows(reinterpret_cast<uintptr_t>(fakeApp));
        assert(fakeApp[ui_queries::kOffTalkMesActiveByte] == 0u && closedCount == 4);

        closedCount = 0;
        primAlreadyClosed = 1u;
        ui_queries::SehCloseTalkWindows(reinterpret_cast<uintptr_t>(fakeApp));
        assert(closedCount == 3); // primary skipped when IsClosed() != 0
    }

    // Verify Title Screen VFX (TitleLogoVfx) fade-out on MOD panel open & restore on return
    {
        static Byte fakeApp[0x1000]{};
        static Byte* fakeAppPtr = fakeApp;
        static Byte sentinel[0x20]{}, nodeA[0x150]{}, nodeB[0x150]{}, nodeHidden[0x150]{};
        static Byte fxA[0x140]{}, fxB[0x140]{}, fxHidden[0x140]{};
        // Doubly-linked sentinel -> nodeA -> nodeB -> nodeHidden -> sentinel
        at<Byte*>(sentinel, 0) = nodeA;
        at<Byte*>(nodeA, 0) = nodeB;
        at<Byte*>(nodeB, 0) = nodeHidden;
        at<Byte*>(nodeHidden, 0) = sentinel;
        at<uint32_t>(nodeA, 0x10) = 101u; at<Byte*>(nodeA, 0x138) = fxA;
        at<uint32_t>(nodeB, 0x10) = 202u; at<Byte*>(nodeB, 0x138) = fxB;
        at<uint32_t>(nodeHidden, 0x10) = 303u; at<Byte*>(nodeHidden, 0x138) = fxHidden;
        // fxA steady at alpha 1.0; fxB mid-fade-in (0.3 -> 0.85); fxHidden already 0.0
        at<float>(fxA, 0x124) = 1.0f;
        at<float>(fxB, 0x124) = 0.3f; at<float>(fxB, 0x120) = 0.85f; at<float>(fxB, 0x128) = 0.5f;
        at<float>(fxHidden, 0x124) = 0.0f;
        at<Byte*>(fakeApp + 0x2E0, 0x08) = sentinel;

        static int lockCalls = 0, unlockCalls = 0;
        t::effectMtxLock = [](void*) -> int { ++lockCalls; return 0; };
        t::effectMtxUnlock = [](void*) -> int { ++unlockCalls; return 0; };
        t::effectFind = [](Byte*, uint32_t h) -> Byte* {
            if (h == 101u) return fxA;
            if (h == 202u) return fxB;
            return nullptr;
        };
        auto* savedGame = api.game;
        api.game = &fakeAppPtr;

        t::titleVfx.clear();
        t::titleFadeOutVfx(0.2f);
        assert(lockCalls == 1 && unlockCalls == 1 && t::titleVfx.size() == 2);
        assert(at<float>(fxA, 0x120) == 0.0f && at<float>(fxA, 0x128) == 0.2f && at<float>(fxA, 0x124) == 1.0f);
        assert(at<float>(fxB, 0x120) == 0.0f && at<float>(fxB, 0x128) == 0.2f);

        // Instant zero when panel swaps in; must not overwrite saved alphas
        t::titleFadeOutVfx(0.0f);
        assert(lockCalls == 1 && at<float>(fxA, 0x124) == 0.0f && at<float>(fxB, 0x124) == 0.0f);

        // Fade back in on close, then snap & clear
        t::titleFadeInVfx(0.2f, false);
        assert(at<float>(fxA, 0x120) == 1.0f && at<float>(fxA, 0x128) == 0.2f);
        assert(at<float>(fxB, 0x120) == 0.85f && at<float>(fxB, 0x128) == 0.2f);
        assert(!t::titleVfx.empty());

        t::titleFadeInVfx(0.0f, true);
        assert(at<float>(fxA, 0x124) == 1.0f && at<float>(fxB, 0x124) == 0.85f && t::titleVfx.empty());

        api.game = savedGame;
        t::effectFind = nullptr;
        t::effectMtxLock = nullptr;
        t::effectMtxUnlock = nullptr;
    }

    std::cout<<"PASS hit target, tab clicks, audio, native change_out/in, fallback, title hover, debug offset, five tabs, read-only diagnostics, mouse, back, System, Exit, child tree prefix, camp mods entry & dynamic icon, list menu hooks, announce default duration, talk window close, title VFX fade/restore\n";
}
