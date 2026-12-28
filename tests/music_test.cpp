#include "plugins/core_content/plugin.cpp"
#include <cassert>
struct Fake {
    bool failed=false;
    bool open(const std::wstring& file,bool){return file!=L"bad";}
    bool transport(bool){return true;}
    bool level(float v){return v>=0&&v<=1;}
    int ready(){return failed?-1:1;}
};
int main(int argc,char** argv){
    const auto first=music::mix.add("first",L"a",false,1,0);
    const auto other=music::mix.add("other",L"b",false,1,0);
    music::release("FIRST");
    music::release("first");
    assert(music::state(first)==4 && music::state(other)==1);
    music::release("other");
    music::mix.tick(1);
    assert(!music::state(first) && !music::state(other));
    music::Mixer<Fake> m;
    auto a=m.add("a",L"a",true,1,100);
    assert(a&&m.status(a)==1);
    m.tick(10);m.tick(60);
    assert(m.tracks[a].level==.5f&&m.status(a)==2);
    m.tracks[a].paused=true;m.tick(75);assert(m.status(a)==3);
    m.tracks[a].paused=false;m.tick(125);assert(m.tracks[a].level==1);
    auto b=m.add("b",L"b",false,1,0);m.tick(130);
    assert(m.status(a)==3&&m.status(b)==2);
    assert(m.change(b,0,100,true));m.tick(180);
    assert(m.tracks[b].level==.5f&&m.status(b)==4);
    m.tick(230);assert(!m.status(b)&&m.status(a)==2);
    auto bad=m.add("a",L"bad",false,1,0);m.tick(235);
    assert(!m.status(bad)&&m.status(a)==2);
    b=m.add("b",L"b",false,1,0);m.tick(240);
    assert(m.change(a,0,0,true));m.tick(250);assert(!m.status(a));
    m.tracks[b].player->failed=true;m.tick(260);
    assert(m.tracks.empty()&&!m.change(b,1,1,false)&&!m.add("x",L"x",false,2,0));
    puts("PASS audio ramp, pause, owner stacking, release order, failed load and natural end");
    if(argc==2){
        assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)));
        {
            music::Player player;
            if(!player.open(fs::absolute(argv[1]).wstring(),true)){puts("OPEN FAILED");return 2;}
            int state=0;
            for(int i=0;i<200&&!state;i++){state=player.ready();Sleep(15);}
            if(state<1||!player.level(0)||!player.transport(true)){puts("PLAY FAILED");return 3;}
            Sleep(120);
            assert(player.transport(false)&&player.transport(true));
            printf("PASS muted Media Foundation play/pause/resume loop=%d time=%.3f\n",
                   player.engine->GetLoop(),player.engine->GetCurrentTime());
        }
        music::platform.close();CoUninitialize();
    }
}
