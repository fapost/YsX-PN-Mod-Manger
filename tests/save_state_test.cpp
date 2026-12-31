#include "plugins/save_core/plugin.cpp"
#include <cassert>
#include <iostream>
int main(){
    assert(!install() && patches.empty() && saveSites.empty() && !saveAdapters);
    int resets=0;
    setSessionObserver([](uint64_t,int,void* ctx){ ++*static_cast<int*>(ctx); }, &resets);
    notifySessionObserver(1,true);
    setSessionObserver(nullptr,nullptr);
    notifySessionObserver(2,false);
    assert(resets==1);
    static int released=0;
    YsXModHostAPI local{};
    local.mod_id="save_core";
    local.release_code_patches_by_mod=[](const char*){++released;};
    local.log_warn=[](const char*,const char*,const char*){};
    host=&local;
    uintptr_t cell=33;
    patches.push_back({&cell,11,22});
    assert(!rollback() && !released && patches.size()==1 && cell==33);
    cell=22;
    assert(rollback() && released==1 && patches.empty() && cell==11);
    host=nullptr;
    bridgeStopped.store(false); // only the synthetic serializer below, never the test EXE

    root=fs::absolute("isolated/mod");
    auto fixtures=fs::absolute("isolated/game");
    auto path=[&](std::string slot){auto f=fixtures/slot/"user.dat";fs::create_directories(f.parent_path());return f;};
    auto a=path("save008"),b=path("save225"),c=path("save002");
    assert(identify("sdmem000/user.dat",1).slot.empty());
    assert(identify("save002/detail.json",0).slot.empty());
    originalQuery=[](void*,U key){assert(key<first);return key==7;};
    originalChange=[](void*,U key,bool v){assert(key<first);return !v;};
    originalOpen=[](void*,const char*,int){return 0;};
    originalClose=[](void*){return 0;};
    originalWrite=[](void*,const void*,size_t n){return n;};
    originalDestroy=[](void* p,U){return p;};
    originalClear=[](void*){};
    originalEncode=[](void* p){return p;};
    originalDecode=[](void*,const void*){};
    uintptr_t obj=0x3000000;
    image=reinterpret_cast<uintptr_t>(&obj)-0xd2a0e8;
    void* state=reinterpret_cast<void*>(obj+0x24578);
    auto save=[&](fs::path file,std::string data,bool destroy=false){
        encode(state);
        openFile(state,file.string().c_str(),1);
        {std::ofstream out(file,std::ios::binary);out<<data;}
        writeFile(state,data.data(),data.size());
        if(destroy)destroyFile(state,1);else closeFile(state);
    };
    auto load=[&](fs::path file){
        openFile(state,file.string().c_str(),0);clear(state);decode(state,nullptr);
    };
    auto mark=service.begin_handles();
    assert(mark==first && !service.begin_handles());
    assert(bindKey("broken","flag.a")==mark);
    assert(allocRuntimeHandle([](U,int,void*){return 1;},nullptr)==mark+1);
    assert(systems::define("broken","system.a","test","flag.a")==mark+2);
    systems::service.rollback_handles(mark);
    service.finish_handles(0);
    assert(keys.empty() && handles.empty() && runtimeHandles.empty() && systems::abilities.empty());
    assert(service.begin_handles()==mark);
    assert(bindKey("mod_test_arena","flag.bell")==mark);
    service.finish_handles(1);
    assert(service.begin_handles()==mark+1);
    service.finish_handles(0);
    assert(bindKey("mod_test_arena","flag.bell")==mark);
    auto bell=bindKey("mod_test_arena","flag.bell");
    clear(state);change(state,bell,true);save(a,"slot-A");
    load(a);assert(query(state,bell));
    assert(!service.script_grant("mod_test_arena","flag.bell"));
    auto before=revision.load();
    decode(state,nullptr);assert(query(state,bell)&&revision==before);
    save(b,"auto",true);
    clear(state);assert(!query(state,bell));
    load(b);assert(query(state,bell));
    change(state,bell,false);decode(state,nullptr);assert(!query(state,bell));
    save(c,"slot-A");load(a);assert(query(state,bell));
    openFile(state,c.string().c_str(),0);assert(query(state,bell));
    save(b,"auto");decode(state,nullptr);assert(query(state,bell));
    load(c);assert(!query(state,bell));
    clear(state);decode(state,nullptr);save(a,"slot-A");
    load(a);assert(query(state,bell));
    auto f=identify(c.string().c_str(),0);
    std::ofstream(side(identity(f)))<<"invalid";
    load(c);assert(!query(state,bell)&&!writable);
    save(b,"auto");load(b);assert(query(state,bell));
    openFile(state,path("save009").string().c_str(),0);decode(state,nullptr);
    assert(!writable&&!query(state,bell));
    clear(state);save(c,"new");load(c);assert(writable&&!query(state,bell));
    std::cout<<"save transactions passed\n";
    // Model game ordering. A formal load serializes a private undo copy and
    // clears the flags before decoding. Neither callback may steal the ticket.
    nativeDeserialize=[](void* obj,const char*,bool fail){
        encode(obj);clear(obj);decode(obj,nullptr);return !fail;
    };
    nativeSerialize=[](void* obj,char*){encode(obj);};
    auto make=[](){
        std::string data(embedded::size,'\0');
        auto put=[&](size_t pos,U n){std::memcpy(&data[pos],&n,4);};
        put(0,5);
        for(U i=0;i<31;i++){put(8+i*12,i?i:0x14e40ea3);put(12+i*12,4);}
        return data;
    };
    auto original=make();
    auto open=[&](fs::path file){openFile(state,file.string().c_str(),0);};
    open(a);assert(diskLoad(state,original.data(),false)&&query(state,bell));
    nativeStage=[](void* dst,const void* src,size_t n){return std::memcpy(dst,src,n);};
    auto staged=original;
    open(a);stageLoad(staged.data(),original.data(),original.size());
    clear(state);encode(state);
    assert(internalLoad(state,staged.data(),false)&&query(state,bell));
    auto imageA=original;
    set("fixture","var.test",INT64_MIN);
    saveBuffer(state,imageA.data());
    size_t pos=embedded::start(imageA.data(),imageA.size());
    assert(pos==388&&imageA.substr(0,pos)==original.substr(0,pos));
    Values values;
    assert(embedded::read(imageA.data(),imageA.size(),values)==embedded::Result::Valid);
    assert(values.at("fixture/var.test")==INT64_MIN);
    auto fresh=path("save016");
    std::ofstream(fresh,std::ios::binary).write(imageA.data(),imageA.size());
    assert(!fs::exists(root/"save016"));
    clear(state);open(fresh);
    assert(!query(state,bell)&&diskLoad(state,imageA.data(),false)&&query(state,bell));
    auto rev=revision.load();decode(state,nullptr);assert(revision==rev);
    open(c);assert(!diskLoad(state,original.data(),true)&&query(state,bell));
    clear(state);assert(internalLoad(state,imageA.data(),false)&&query(state,bell));
    open(c);assert(diskLoad(state,original.data(),false)&&!query(state,bell)&&writable);
    auto damaged=imageA;damaged[pos+embedded::header]^=1;
    open(fresh);assert(diskLoad(state,damaged.data(),false)&&!writable&&!query(state,bell));
    auto bad=original;bad[14]=char(255);bad[15]=char(255);
    assert(!embedded::start(bad.data(),bad.size()));
    assert(!embedded::start(bad.data(),bad.size()-1));
    bad=original;bad.back()=1;
    assert(embedded::write(bad.data(),bad.size(),values)==embedded::Result::Unsupported);
    Values large;
    for(int i=0;i<5000;++i)large["fixture/var.test"+std::to_string(i)]=i;
    bad=original;assert(embedded::write(bad.data(),bad.size(),large)==embedded::Result::Full&&bad==original);
    assert(embedded::write(bad.data(),bad.size(),{})==embedded::Result::Valid);
    assert(embedded::read(bad.data(),bad.size(),values)==embedded::Result::Valid&&values.empty());
    std::cout<<"PASS embedded roundtrip, loader undo snapshot, isolation, bounds and corruption\n";


    auto slot=path("save100"),next=path("save226");
    int64_t v=0;
    clear(state);open(fresh);assert(diskLoad(state,imageA.data(),false));
    assert(change(state,bell,false));
    assert(diskLoad(state,imageA.data(),false)&&!query(state,bell));
    auto img=original;saveBuffer(state,img.data());
    int handle=0;openFile(&handle,slot.string().c_str(),1);
    change(state,bell,true);
    std::ofstream(slot,std::ios::binary)<<img;
    writeFile(&handle,img.data(),img.size());
    save(next,"newer auto");
    clear(state);set("other","delayed",45);
    closeFile(&handle);assert(get("other","delayed",&v)&&v==45);
    // Session B has no bell and overwrites an awarded slot.
    clear(state);set("other","count",9);
    auto plain=original;saveBuffer(state,plain.data());
    save(fresh,plain);
    open(fresh);assert(diskLoad(state,plain.data(),false)&&!query(state,bell));
    assert(!get("fixture","var.test",&v)&&get("other","count",&v)&&v==9);
    load(slot);assert(!query(state,bell)&&get("fixture","var.test",&v)&&v==INT64_MIN);
    assert(get("mod_test_arena","flag.bell",&v)&&v==0);
    load(next);assert(query(state,bell));
    auto prior=side(identity(identify(next.string().c_str(),0)));
    auto saved=readBytes(prior);
    change(state,bell,false);
    originalWrite=[](void*,const void*,size_t n){return n-1;};
    save(next,"newer auto");
    originalWrite=[](void*,const void*,size_t n){return n;};
    originalClose=[](void*){return 1;};
    save(next,"newer auto");originalClose=[](void*){return 0;};
    openFile(state,next.string().c_str(),1);writeFile(state,"other data",10);closeFile(state);
    assert(readBytes(prior)==saved);
    auto dir=prior.parent_path()/"pending";
    assert(std::distance(fs::directory_iterator(dir),fs::directory_iterator{})==3);
    save(next,"newer auto");
    assert(readBytes(prior)!=saved&&readBytes(fs::directory_iterator(prior.parent_path()/"history")->path())==saved);
    open(next);assert(diskLoad(state,damaged.data(),false)&&writable&&!query(state,bell));
    assert(get("fixture","var.test",&v)&&v==INT64_MIN);
    clear(state);
    for(int i=0;i<5000;++i)assert(set("fixture",("var.test"+std::to_string(i)).c_str(),i));
    img=original;saveBuffer(state,img.data());
    assert(embedded::read(img.data(),img.size(),values)==embedded::Result::External);
    save(slot,img);clear(state);open(slot);
    assert(diskLoad(state,img.data(),false)&&writable&&get("fixture","var.test4999",&v)&&v==4999);
    set("fixture","var.test4999",77);
    assert(diskLoad(state,img.data(),false)&&get("fixture","var.test4999",&v)&&v==77);
    auto missing=path("save101");std::ofstream(missing,std::ios::binary)<<img;
    open(missing);assert(diskLoad(state,img.data(),false)&&!writable&&!set("other","count",0));
    open(next);assert(diskLoad(state,img.data(),false)&&!writable);
    std::cout<<"PASS merge, explicit zero, cross-slot, interrupted writes, recovery and overflow\n";


    using namespace packages;
    {
        auto dir=fixtures/"skin_fixture";
        fs::create_directories(dir);
        std::ofstream(dir/"character.ini")<<"[character]\nslot=asset/common/model/c0010.mdl\n";
        std::ofstream(dir/"mod.ini")<<"requires=character_core\n";
        fs::remove(dir/"content.ini");
        assert(replacementOnly(dir));
        List generic;
        generic["custom"]={"unique","Costume","1"};
        generic["custom"].replacement=replacementOnly(dir);
        Values testSkin;
        attach(testSkin,generic,"mp_s0001");
        assert(testSkin.empty());
        testSkin["custom/value"]=1;
        attach(testSkin,generic,"mp_s0001");
        assert(!compare(testSkin,{},"mp_s0001").report.empty());
        std::ofstream(dir/"content.ini")<<"item.example=1";
        assert(!replacementOnly(dir));
        List skins;
        skins["dana_karja"]={"0e54a834-e2d2-4203-86db-cb37822af906","Dana","1"};
        skins["whitecat_ys9"]={"a57b7767-4ea8-4b13-896b-1c657f030cc8","White Cat","1"};
        Values cleanSlot,old;
        attach(cleanSlot,skins,"mp_s0001");
        assert(cleanSlot.empty());
        for(auto& [id,p]:skins){
            old[prefix+id+":u:"+hex(p.uuid)]=1;
            old[prefix+id+":n:"+hex(p.label)]=1;
            p.status=YSX_DISABLED;
        }
        assert(compare(old,skins,"mp_s0001").report.empty());
        assert(compare(old,{},"mp_s0001").report.empty());
        auto data=old;
        data["whitecat_ys9/test"]=0;
        assert(!compare(data,{},"mp_s0001").report.empty());
        attach(data,{},"mp_s0001");
        List kept;
        assert(unpack(data,kept)&&kept.size()==1&&kept.count("whitecat_ys9"));
        auto mapped=old;
        mapped[prefix+"dana_karja:m:"+hex("mp_s0001")]=1;
        assert(compare(mapped,{},"mp_s0001").blocked);
        skins["dana_karja"].uuid="different";
        assert(compare(old,skins,"mp_s0001").blocked);
        attach(old,{},"mp_s0001");
        assert(old.empty());
    }
    clear(state);
    List installed;
    installed["story"]={"a","异世界竞技场","0.1","test","",YSX_ACTIVE,{"mp_mod_stage"}};
    installed["hero"]={"b","角色","1.0"};
    Values originalValues{{"story/bell",1}};
    attach(originalValues,installed,"mp_mod_stage");
    assert(compare(originalValues,installed,"mp_mod_stage").report.empty());
    assert(compare(originalValues,{},"mp_mod_stage").blocked);
    auto missingOptional=compare(originalValues,{},"mp_s0001");
    assert(!missingOptional.blocked&&missingOptional.report.find("异世界竞技场")!=std::string::npos);
    Values retained=originalValues;attach(retained,{},"mp_s0001");
    Values expected{{"story/bell",1}};attach(expected,installed,"mp_s0001");
    assert(retained==expected);
    auto restored=original;
    assert(embedded::write(restored.data(),restored.size(),retained)==embedded::Result::Valid);
    Values reread;
    assert(embedded::read(restored.data(),restored.size(),reread)==embedded::Result::Valid&&reread==expected);
    assert(compare(reread,installed,"mp_s0001").report.empty());
    assert(!set("@manifest","story:n:ff",1));
    auto changed=installed;
    changed["story"].version="0.2";
    assert(compare(retained,changed,"mp_s0001").report.find("0.2")!=std::string::npos);
    for(int status:{YSX_DISABLED,YSX_FAILED,YSX_BLOCKED,YSX_RESTART}){
        changed["story"].status=status;
        assert(compare(originalValues,changed,"mp_mod_stage").blocked);
        assert(!compare(originalValues,changed,"mp_s0001").blocked);
    }
    changed=installed;changed["story"].uuid="c";
    assert(compare(retained,changed,"mp_t1200").blocked);
    retained["@manifest/story:n:61"]=1;
    assert(compare(retained,installed,"mp_t1200").blocked);
    YsXModHostAPI fixture{};
    fixture.log_warn=fixture.log_info=[](const char*,const char*,const char*){};
    fixture.visit_save_packages=[](YsXPackageVisitor,void*){};
    fixture.confirm_save_load=[](const char*,int){return 0;};
    host=&fixture;
    set("existing","value",42);
    nativeDeserialize=[](void*,const char*,bool){assert(false);return false;};
    open(slot);assert(!diskLoad(state,restored.data(),false));
    assert(get("existing","value",&v)&&v==42);
    static YsXUiServiceV1 ui{};
    ui.struct_size=sizeof(ui);
    ui.version=1;
    static int prompts=0;
    static int decision=0, reads=0;
    ui.confirm_load=[](const char* detail,const char* title,const char* accept){
        assert(detail && *detail && title && *title && accept && !strcmp(accept,"继续读取"));
        ++prompts;
        return decision;
    };
    fixture.get_service=[](const char* name,uint32_t,uint32_t*)->const void*{
        return !strcmp(name,YSX_UI_SERVICE_NAME)?&ui:nullptr;
    };
    fixture.confirm_save_load=[](const char*,int blocked){assert(!blocked);return 1;};
    open(slot);assert(!diskLoad(state,restored.data(),false));
    assert(prompts==1 && get("existing","value",&v) && v==42);
    open(missing);assert(!diskLoad(state,damaged.data(),false));
    assert(prompts==2 && get("existing","value",&v) && v==42);
    decision=1;
    nativeDeserialize=[](void*,const char*,bool){++reads;return true;};
    open(missing);assert(diskLoad(state,damaged.data(),false));
    assert(prompts==3 && reads==1 && !writable);
    nativeDeserialize=[](void*,const char*,bool){++reads;return false;};
    open(slot);assert(!diskLoad(state,restored.data(),false));
    assert(prompts==4 && reads==2);
    nativeDeserialize=[](void*,const char*,bool){++reads;return true;};
    decision=-1;
    open(slot);assert(diskLoad(state,restored.data(),false));
    assert(prompts==5 && reads==3);
    ui.struct_size=offsetof(YsXUiServiceV1,confirm_load);
    open(missing);assert(diskLoad(state,damaged.data(),false) && !writable);
    open(slot);assert(diskLoad(state,restored.data(),false));
    fixture.get_service=nullptr;
    assert(get("story","bell",&v)&&v==1);
    auto resaved=original;saveBuffer(state,resaved.data());
    assert(embedded::read(resaved.data(),resaved.size(),reread)==embedded::Result::Valid&&reread==expected);
    // B4: Verify English and Japanese save-dependency prompts.
    static int32_t mockLang=1;
    fixture.api_version=13;
    fixture.get_active_game_language=[](){return mockLang;};
    fixture.get_active_language_provider=[](char*,size_t){return 0;};
    auto enMiss=compare(originalValues,{},"mp_mod_stage");
    assert(enMiss.blocked&&enMiss.report.find("Not installed")!=std::string::npos&&enMiss.report.find("required by current map")!=std::string::npos);
    mockLang=5;
    auto jaMiss=compare(originalValues,{},"mp_s0001");
    assert(!jaMiss.blocked&&jaMiss.report.find("未インストール")!=std::string::npos);
    fixture.get_active_game_language=nullptr;
    host=nullptr;
    std::cout<<"PASS manifest round trip, cancel before deserialize, missing, disabled, failed, map, version, UUID and trilingual prompts\n";

#ifndef YSX_SAVE_ONLY
    clear(state);
    static YsXRegistrationV1 registration{sizeof(YsXRegistrationV1),1,
        [](const char* id,const char* scene){return !strcmp(id,"puzzle")&&!strcmp(scene,"mp_mod_example")?1:0;},nullptr};
    fixture.get_service=[](const char*,uint32_t,uint32_t*)->const void*{return &registration;};
    host=&fixture;
    auto wall=systems::service.define("mod_test_arena","system.wall_run","movement.vertical","flag.bell");
    assert(wall&&!query(state,wall));
    YsXSystemRule permit{sizeof(permit),YSX_ALLOW_LIST,"mod_test_arena/system.wall_run",nullptr,nullptr,
                         "mod_test_arena/system.wall_run","mod_test_arena/system.wall_run"};
    assert(!systems::enter("puzzle","other",&permit));
    char provider[64]{},category[64]{};
    U baseHandle=0,eligible=0;
    assert(systems::predicates(provider,sizeof(provider),category,sizeof(category),&baseHandle,&eligible));
    assert(baseHandle==wall&&eligible!=wall&&!strcmp(provider,"mod_test_arena")&&!strcmp(category,"movement.vertical"));
    assert(!systems::allowed(eligible)&&query(state,eligible)&&!query(state,wall)&&!query(state,bell));
    assert(!change(state,eligible,true)&&!query(state,bell));
    {LoadScope scope;assert(!query(state,eligible));}
    auto token=systems::enter("puzzle","mp_mod_example",&permit);
    assert(token&&query(state,wall)&&!query(state,bell)&&!change(state,wall,true));
    YsXWallSnapshot view{sizeof(view)};
    assert(systems::snapshot(&view)&&view.ready&&!view.unlocked&&view.explicit_scope&&
           view.explicit_grant&&view.base_allowed&&view.temporary_checks==1&&view.checks==1);
    assert(systems::snapshot(&view)&&view.checks==1);
    auto during=original;saveBuffer(state,during.data());
    assert(embedded::read(during.data(),during.size(),reread)==embedded::Result::Valid&&reread.empty());
    YsXSystemRule deny{sizeof(deny),YSX_DENY_EXTERNAL};
    assert(systems::zone(token,"gate",&deny)&&!query(state,wall));
    assert(systems::snapshot(&view)&&!view.base_allowed&&!view.explicit_grant&&view.checks==2);
    assert(systems::zone(token,"gate",nullptr)&&query(state,wall));
    assert(systems::leave(token)&&!query(state,wall));
    change(state,bell,true);
    auto edge=service.script_grant("mod_test_arena","flag.bell");
    assert(edge&&change(state,bell,true)&&service.script_grant("mod_test_arena","flag.bell")==edge);
    assert(query(state,wall));
    token=systems::enter("puzzle","mp_mod_example",&deny);
    assert(token&&query(state,bell)&&!query(state,wall)&&!query(state,eligible));
    assert(systems::leave(token)&&query(state,wall));
    token=systems::enter("puzzle","mp_mod_example",&permit);
    clear(state);
    assert(!service.script_grant("mod_test_arena","flag.bell"));
    assert(systems::snapshot(&view)&&!view.explicit_scope&&!view.unlocked&&!view.checks&&!view.temporary_checks);
    assert(!systems::leave(token)&&!query(state,wall));
    host=nullptr;
    std::cout<<"PASS virtual ability, registered map only, deny, grant, non-persistence and clear\n";
#endif

    // Verify read-only vanilla FlagStorage & InventoryMap tail queries on synthetic RB-trees
    {
        struct alignas(8) FakeRbNode {
            FakeRbNode* left;
            FakeRbNode* parent;
            FakeRbNode* right;
            uint8_t color;
            uint8_t is_nil;
            uint8_t pad[2];
            uint32_t key;
            uint32_t val;
        };
        static_assert(offsetof(FakeRbNode, is_nil) == 0x19 && offsetof(FakeRbNode, key) == 0x1C && offsetof(FakeRbNode, val) == 0x20);
        std::vector<uint8_t> fake_app(0x27000, 0);
        FakeRbNode flag_head{}, flag_node{};
        flag_head.is_nil = 1; flag_head.parent = &flag_node;
        flag_node.left = &flag_head; flag_node.right = &flag_head; flag_node.parent = &flag_head;
        flag_node.key = 1005u >> 3; // byte index for flag 1005
        flag_node.val = 1u << (1005u & 7u);
        auto* flag_head_ptr = &flag_head;
        std::memcpy(fake_app.data() + 0x24578 + 0x08, &flag_head_ptr, sizeof(flag_head_ptr));

        FakeRbNode inv_head{}, inv_node{};
        inv_head.is_nil = 1; inv_head.parent = &inv_node;
        inv_node.left = &inv_head; inv_node.right = &inv_head; inv_node.parent = &inv_head;
        inv_node.key = 777u;
        inv_node.val = 3u;
        auto* inv_head_ptr = &inv_head;
        std::memcpy(fake_app.data() + 0x26060, &inv_head_ptr, sizeof(inv_head_ptr));

        uintptr_t app_addr = reinterpret_cast<uintptr_t>(fake_app.data());
        image = reinterpret_cast<uintptr_t>(&app_addr) - 0xd2a0e8;
        assert(service.read_vanilla_flag(1005u) == 1);
        assert(service.read_vanilla_flag(1004u) == 0);
        assert(service.read_vanilla_flag(9999u) == 0);
        assert(service.read_vanilla_item_count(777u) == 3u);
        assert(service.read_vanilla_item_count(778u) == 0u);
        bridgeStopped.store(true);
        assert(service.read_vanilla_flag(1005u) == 0 && service.read_vanilla_item_count(777u) == 0u);
        bridgeStopped.store(false);
        std::cout<<"PASS read-only vanilla flag & inventory tail queries\n";
    }
}
