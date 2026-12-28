#include "plugins/core_ui/plugin.cpp"
#include <cassert>
#include <future>
#include <iostream>

int main() {
    using namespace item_use;
    using save_prompt::pump;
    static Byte game[0x1D168 + 0x60]{}, menu[0x300]{};
    static Byte* ptr = game;
    static Byte* entries[] = {menu};
    static std::vector<std::string> labels;
    api.game = &ptr;
    api.create = [](void* mgr,int id,int,int,int,int,int,float,int,int) {
        labels.clear();
        at<GameDynArray>(mgr,0) = {entries,1,1};
        at<int>(menu,0x2C8) = id;
        at<int>(menu,0x210) = 2;
        at<unsigned>(menu,0x258) = 0;
        return menu;
    };
    api.add = [](void*,int,ScriptHandler*,int,const char* label,const char*,void*) { labels.emplace_back(label); };
    api.open = [](void*,int,int,const char*) {};
    api.close = [](void*,bool,const char*) { at<GameDynArray>(manager(),0) = {}; };
    auto ask = [] { return save_prompt::confirm("save001\n<bad>\nmissing", "Cancel", "Continue"); };
    save_prompt::mainThread = GetCurrentThreadId();
    g_item_tab_installed = true;
    pump();
    assert(ask() == -1);
    assert(std::async(std::launch::async, ask).get() == -1); // no pump
    auto open = [&] {
        auto job = std::async(std::launch::async, ask);
        auto until = GetTickCount64() + 2000;
        while (GetTickCount64() < until) {
            pump();
            if (save_prompt::current.menu) break;
            Sleep(1);
        }
        assert(save_prompt::current.menu && labels.size() == 5 && labels.front() == "Cancel");
        assert(labels.back() == "Continue" && labels[2] == " bad ");
        return job;
    };
    auto choose = [](int row) {
        at<int>(menu,0x210) = 3;
        at<int>(menu,0x3c) = row;
        at<uint64_t>(menu,0x28) = 2;
        save_prompt::pump();
    };
    auto job = open();
    assert(std::async(std::launch::async, ask).get() == 0);
    choose(4);
    assert(job.get() == 1);
    job = open();
    choose(0);
    assert(job.get() == 0);
    job = open();
    at<unsigned>(menu,0x258) |= 0x100;
    choose(4);
    assert(job.get() == 0);
    job = open();
    {
        std::lock_guard<std::mutex> guard(save_prompt::lock);
        save_prompt::current.expires = 0;
    }
    choose(4);
    assert(job.get() == 0);
    job = open();
    save_prompt::stop();
    assert(job.get() == 0);
    std::cout << "PASS same-call native confirmation, cancellation, concurrency, expiry, fallback and shutdown\n";
}
