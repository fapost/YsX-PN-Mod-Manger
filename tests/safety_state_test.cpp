#include "ysx_patch_transaction.h"
#include "ysx_ui_service.h"
#include <cassert>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <future>
static int warnings=0;
static void LogWarn(const char*,const char*) { ++warnings; }
#include "plugins/core_ui/hud_layers.inc"

int main(){
    auto buf=static_cast<uint8_t*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    assert(buf && !ysx_patch::IsReadable(buf,SIZE_MAX));
    auto addr=reinterpret_cast<uintptr_t>(buf);
    ysx_patch::PatchTransaction tx;
    const uint8_t bytes[]={1,2};
    assert(!tx.StageBytes("bad",1,bytes,2));
    assert(tx.StageBytes("first",addr,bytes,2));
    assert(!tx.StageBytes("overlap",addr+1,bytes,2));
    assert(tx.StageBytes("second",addr+2,bytes,2));
    buf[2]=9;
    assert(!tx.ApplyAll() && !buf[0] && !buf[1] && buf[2]==9);
    buf[2]=0;
    assert(tx.ApplyAll() && buf[3]==2);
    assert(!tx.StageBytes("late",addr+4,bytes,2));
    buf[0]=7; // a different owner changed the committed range
    assert(!tx.Rollback() && tx.RollbackFailed() && buf[0]==7 && !buf[3]);
    assert(!tx.Begin() && !tx.ApplyAll() && !tx.StageBytes("late",addr+4,bytes,2));
    buf[0]=1;
    assert(tx.Rollback() && !tx.RollbackFailed() && !buf[0] && !buf[1]);
    assert(tx.Begin());
    VirtualFree(buf,0,MEM_RELEASE);

    YsXUiHudLayerDesc d{};
    d.struct_size=sizeof(d);
    d.mod_id="Probe";
    d.on_render=[](const YsXUiRenderContext*,void*){Svc_UnregisterHudLayersByMod("probe");};
    assert(Svc_RegisterHudLayer(&d));
    d.on_render=[](const YsXUiRenderContext*,void*){throw 1;};
    assert(Svc_RegisterHudLayer(&d));
    for(auto& layer:HudSnapshot())DispatchHudLayer(layer,nullptr);
    assert(HudSnapshot().empty() && !warnings);
    assert(Svc_RegisterHudLayer(&d));
    for(int i=0;i<2;++i)DispatchHudLayer(HudSnapshot().front(),nullptr);
    assert(warnings==1);
    Svc_UnregisterHudLayersByMod("probe");
    static std::promise<void> started,release;
    d.on_render=[](const YsXUiRenderContext*,void*){started.set_value();release.get_future().wait();};
    auto id=Svc_RegisterHudLayer(&d);
    auto worker=std::async(std::launch::async,[]{DispatchHudLayer(HudSnapshot().front(),nullptr);});
    started.get_future().wait();
    auto removing=std::async(std::launch::async,[=]{return Svc_UnregisterHudLayer(id);});
    while(!HudSnapshot().empty())std::this_thread::yield();
    assert(removing.wait_for(std::chrono::milliseconds(220))==std::future_status::timeout);
    release.set_value();
    worker.get();
    assert(removing.get());
    puts("PASS patch rollback and HUD callback lifetime");
}
