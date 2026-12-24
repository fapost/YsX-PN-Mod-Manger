#include "plugins/core_ui/plugin.cpp"
#include <cassert>
using Microsoft::WRL::ComPtr;
int main(int argc,char** argv){
    assert(argc==2);
    YsXMediaV1 media{sizeof(media),1,nullptr,[](uint32_t id,char* p,size_t cap){
        return id==1800&&strcpy_s(p,cap,"bell.png")==0?1u:0u;
    }};
    static auto svc=&media;
    YsXModHostAPI test{};
    test.get_service=[](const char*,uint32_t,uint32_t*)->const void*{return svc;};
    g_api=&test;
    std::filesystem::current_path(argv[1]);
    assert(!image::prepare(1801)&&!image::show(1801,2000));
    if(!image::prepare(1800)){puts("FAIL WIC");return 2;}
    assert(image::show(1800,2000)&&!image::show(1800,60000));
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    assert(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&dev,nullptr,&ctx)));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=320;desc.Height=180;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> dst,cpu;
    ComPtr<ID3D11RenderTargetView> rtv;
    assert(SUCCEEDED(dev->CreateTexture2D(&desc,nullptr,&dst)));
    assert(SUCCEEDED(dev->CreateRenderTargetView(dst.Get(),nullptr,&rtv)));
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    assert(SUCCEEDED(dev->CreateTexture2D(&desc,nullptr,&cpu)));
    YsXUiRenderContext frame{sizeof(frame),320,180,0,0,320,180,nullptr,dev.Get(),ctx.Get()};
    g_present_tid=GetCurrentThreadId();
    assert(EnsureSharedRenderer(dev.Get()));
    g_renderer.frame_rtv=rtv.Get();
    auto render=[&](){
        float clear[]={1,0,1,1};
        ctx->ClearRenderTargetView(rtv.Get(),clear);
        image::overlay(frame);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ctx->CopyResource(cpu.Get(),dst.Get());
        D3D11_MAPPED_SUBRESOURCE read{};
        assert(SUCCEEDED(ctx->Map(cpu.Get(),0,D3D11_MAP_READ,0,&read)));
        unsigned count=0;
        for(unsigned y=0;y<180;y++)for(unsigned x=0;x<320;x++)
            if(reinterpret_cast<unsigned*>((char*)read.pData+read.RowPitch*y)[x]!=0xffff00ff){
                ++count;assert(x>=262&&x<290&&y>=34&&y<62);
            }
        ctx->Unmap(cpu.Get(),0);return count;
    };
    image::show(1800,5000);
    auto n=render();if(!n){puts("FAIL empty image");return 3;}
    image::hide(1800);assert(!render());
    image::shutdown();ReleaseSharedRenderer();
    printf("PASS WIC decode, D3D11 WARP readback %u pixels and removal\n",n);
}
