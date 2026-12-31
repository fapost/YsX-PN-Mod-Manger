#include "src/photo_input.h"
#include "plugins/photo_mode/plugin.cpp"
#include <cassert>
static PhotoInput capture;
static void apply() {
    assert(ProcessPhotoCommands());
}
static void tap(unsigned k) {
    assert(capture.consume(WM_KEYDOWN,k,0));
    for(int i=0;i<10;++i) assert(capture.consume(WM_KEYDOWN,k,1L<<30));
    assert(capture.consume(WM_KEYUP,k,0));
}
static int matrixCount=0;
static void inspectView(void* data) {
    auto camera=static_cast<unsigned char*>(data);
    auto look=reinterpret_cast<float*>(camera+kCamOffLookAt);
    auto up=reinterpret_cast<float*>(camera+kCamOffUp);
    auto eye=reinterpret_cast<float*>(camera+kCamOffEye);
    float dot=0,norm=0;
    for(int k=0;k<3;++k){dot+=(look[k]-eye[k])*up[k];norm+=up[k]*up[k];}
    assert(std::abs(dot)<1e-4f && std::abs(norm-1)<1e-4f);
    ++matrixCount;
}
static unsigned draws=0;
int main() {
    YsXModHostAPI api{};
    g_api=&api;
    api.struct_size=offsetof(YsXModHostAPI,set_photo_capture);
    assert(!HasPhotoInput());
    api.struct_size=sizeof(api);
    api.set_photo_capture=[](int on){capture.set(on!=0);};
    api.take_photo_command=[]()->uint32_t{return capture.take();};
    api.photo_panel_open=[](){return 0;};
    assert(HasPhotoInput());
    assert(!capture.consume(WM_KEYDOWN,'P',0));
    assert(!capture.consume(WM_KEYDOWN,VK_F7,0));
    YsXMod_OnToggle(1);
    for(int i=0;i<100;++i){
        TogglePhotoModeFromTrigger();
        assert(TravelMultiplier(false,false)==1.f);
        for(float rate:{5.f,10.f,20.f,1.f,5.f}){
            tap(VK_F7); apply();
            assert(TravelMultiplier(false,false)==rate);
            assert(TravelMultiplier(true,false)==rate*3);
            assert(TravelMultiplier(false,true)==rate*.25f);
            assert(TravelMultiplier(false,false)==rate);
            assert(g_disp_move_multiplier.load()==rate);
            assert(g_time_scale_val==0 && g_cam.scale_idx==0 && g_hide_hud_flag);
        }
        assert(capture.active() && g_time_override_flag && g_time_scale_val==0 && g_hide_hud_flag);
        tap('P');tap('H');apply();
        assert(!g_time_override_flag && !g_hide_hud_flag && g_time_scale_val==1);
        tap('P');tap('H');apply();
        assert(g_time_override_flag && g_time_scale_val==0 && g_hide_hud_flag);
        tap('P');tap('P');tap('H');tap('H');apply();
        assert(g_time_override_flag && g_time_scale_val==0 && g_hide_hud_flag);
        tap(VK_OEM_PERIOD);apply();
        assert(g_time_scale_val==.1f);
        tap('P');apply();assert(g_time_scale_val==0);
        tap('P');tap(VK_OEM_COMMA);apply();assert(g_time_scale_val==.5f);
        tap(VK_TAB);apply();assert(!g_show_overlay.load());
        tap('P');capture.consume(WM_KILLFOCUS,0,0);assert(!capture.take());
        assert(capture.consume(WM_KEYDOWN,'W',0) && !capture.take());
        assert(capture.consume(WM_LBUTTONDOWN,0,0));
        assert(capture.active());
        assert(capture.consume(WM_KEYDOWN,VK_F6,1L<<30));
        assert(!capture.consume(WM_SYSKEYDOWN,VK_F4,0));
        for (int j=0;j<40;++j) tap('H');
        const unsigned exits[]={VK_F6,VK_INSERT,VK_ESCAPE};
        tap(exits[i%3]);
        UpdateFreeCameraInput(0);
        assert(!g_photo_active.load());
        assert(!capture.active() && !capture.take() && !g_time_override_flag && !g_hide_hud_flag);
        assert(!capture.consume(WM_KEYDOWN,'W',0));
    }
    TogglePhotoModeFromTrigger();
    YsXMod_OnToggle(0);
    assert(!capture.active() && !g_time_override_flag && !g_hide_hud_flag);
    YsXMod_OnToggle(1);
    TogglePhotoModeFromTrigger();
    g_cam.captured=true;
    alignas(16) unsigned char camera[0x240]{};
    void* methods[]={nullptr,nullptr,reinterpret_cast<void*>(&inspectView)};
    *reinterpret_cast<void***>(camera)=methods;
    *reinterpret_cast<float*>(camera+kCamOffEye)=125.f;
    YsXCameraCallbackContext null_ctx{};
    assert(OnCameraServiceExclusive(&null_ctx, nullptr) == 0);
    g_draw_ui_fx=[](void*,unsigned,void*,void*,void*,void*){++draws;};
    for(unsigned layer=0;layer<=64;++layer)
        RenderPhotoUiFx(nullptr,layer,nullptr,nullptr,nullptr,nullptr);
    assert(draws==62 && g_hidden_fx.load()==0x10018);
    draws=0;
    g_draw_layer=[](void*,void*,uint32_t){++draws;};
    for(unsigned layer=0;layer<16;++layer) RenderPhotoLayer(nullptr,nullptr,layer);
    assert(draws==10 && g_hidden_layers==0x8817);
    tap('H');apply();
    for(unsigned layer=0;layer<16;++layer) RenderPhotoLayer(nullptr,nullptr,layer);
    assert(draws==26);
    for(unsigned layer=0;layer<=64;++layer)
        RenderPhotoUiFx(nullptr,layer,nullptr,nullptr,nullptr,nullptr);
    assert(draws==91);
    puts("PASS: HUD effects hidden/shown, other passes forwarded");
    YsXCameraCallbackContext cam_ctx{};
    cam_ctx.struct_size=sizeof(cam_ctx);
    cam_ctx.world_camera=camera;
    for(int j=0;j<2000;++j){
        RotatePhoto(18.f,12.f);
        if (j==1) g_cam.pitch=kPi/2;
        if (j==2) g_cam.pitch=-kPi/2;
        assert(OnCameraServiceExclusive(&cam_ctx, nullptr) == 1);
        assert(*reinterpret_cast<float*>(camera+kCamOffEye)==125.f);
    }
    assert(matrixCount==2000);
    unsigned pending=7;
    auto raw=[&](PRAWINPUT data,PUINT size,UINT header)->UINT{
        assert(data && *size>=sizeof(RAWINPUT) && header==sizeof(RAWINPUTHEADER));
        *size=0;
        if (!pending) return 0;
        --pending;
        return 1;
    };
    assert(PhotoInput::drain(raw,sizeof(RAWINPUTHEADER))==7 && !pending);
    assert(capture.consume(WM_KEYDOWN,'W',0));
    capture.set(false);
    assert(capture.blockingRaw());
    for (int i=0;i<3;++i)capture.frame();
    assert(!capture.blockingRaw());
    assert(capture.consume(WM_KEYDOWN,'W',1L<<30));
    assert(capture.consume(WM_KEYUP,'W',0));
    assert(!capture.consume(WM_KEYDOWN,'W',0));
    puts("PASS: UI passes, auxiliary camera, world pose, raw queue, held-key release");
    assert(std::abs(g_cam.yaw)<kPi && std::abs(g_cam.pitch)<kPi);
    YsXMod_OnToggle(0);
    puts("PASS: 2000 camera updates including both poles");
    puts("PASS: F7 movement rates, Shift, Alt, re-entry and independent time");
    puts("PASS: 100 photo cycles, press/repeat, time, HUD, focus, input release, disable");
}
