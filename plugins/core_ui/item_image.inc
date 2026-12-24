namespace image {
using Microsoft::WRL::ComPtr;
using U=uint32_t;
struct Pixels {
    U w=0,h=0;
    std::vector<U> data;
};
bool decode(const wchar_t* path,Pixels& pixels){
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    U w=0,h=0;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
       FAILED(factory->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder))||
       FAILED(decoder->GetFrame(0,&frame))||FAILED(frame->GetSize(&w,&h))||!w||!h||w>4096||h>4096)return false;
    ComPtr<IWICBitmapScaler> scaled;
    IWICBitmapSource* source=frame.Get();
    if(std::max(w,h)>512){
        auto extent=std::max(w,h);
        w=std::max(1u,w*512/extent);h=std::max(1u,h*512/extent);
        if(FAILED(factory->CreateBitmapScaler(&scaled))||
           FAILED(scaled->Initialize(source,w,h,WICBitmapInterpolationModeFant)))return false;
        source=scaled.Get();
    }
    if(FAILED(factory->CreateFormatConverter(&converter))||
       FAILED(converter->Initialize(source,GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,
                                    nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    Pixels result{w,h};result.data.resize(w*h);
    if(FAILED(converter->CopyPixels(nullptr,w*4,w*h*4,reinterpret_cast<BYTE*>(result.data.data()))))return false;
    pixels=std::move(result);return true;
}
struct Entry {Pixels pixels;YsXUiSurface* surface=nullptr;};
std::mutex guard;
std::map<U,Entry> icons;
U visible=0;
std::atomic<uint64_t> until{0};
int prepare(U id){
    if(!id||!g_api||!g_api->get_service)return 0;
    try{
        {std::lock_guard l(guard);if(icons.count(id))return 1;}
        auto media=static_cast<const YsXMediaV1*>(g_api->get_service("ysx.media",1,nullptr));
        char filename[4096]{};
        if(!media||media->size<sizeof(*media)||!media->item_icon||
           !media->item_icon(id,filename,sizeof(filename)))return 0;
        auto path=std::filesystem::u8path(filename);
        Pixels pixels;
        struct Com { HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            ~Com(){if(SUCCEEDED(hr))CoUninitialize();} } com;
        if(!decode(path.c_str(),pixels)){LogWarn("ICON_FORMAT","Cannot decode custom item icon.");return 0;}
        std::lock_guard l(guard);
        if(icons.size()>=64)return 0;
        icons.emplace(id,Entry{std::move(pixels)});
        LogInfo("ICON_READY",filename);return 1;
    }catch(...){return 0;}
}
int show(U id,U duration){
    std::lock_guard l(guard);
    if(!duration||duration>10000||!icons.count(id))return 0;
    visible=id;until=GetTickCount64()+duration;return 1;
}
void hide(U id){
    std::lock_guard l(guard);
    if(id==visible){visible=0;until=0;}
}
int render(const YsXUiRenderContext* ctx,U id,float x,float y,float box){
    if(!ctx||!g_renderer.frame_rtv||GetCurrentThreadId()!=g_present_tid.load()||
       !std::isfinite(x)||!std::isfinite(y)||!(box>0&&box<=8192))return 0;
    auto it=icons.find(id);if(it==icons.end())return 0;
    auto& e=it->second;
    auto& p=e.pixels;
    if(!e.surface){
        e.surface=Svc_CreateSurface(p.w,p.h);
        if(!e.surface)return 0;
        std::memcpy(e.surface->bits,p.data.data(),p.w*p.h*4);
        p.data.clear();
    }
    float scale=box/std::max(p.w,p.h);
    float w=scale*p.w,h=scale*p.h;
    x+=(box-w)*.5f;y+=(box-h)*.5f;
    return Svc_SurfacePresent(ctx,e.surface,x,y,x+w,y+h,0);
}
int draw(const YsXUiRenderContext* ctx,U id,float x,float y,float box){
    try{std::lock_guard l(guard);return render(ctx,id,x,y,box);}catch(...){return 0;}
}
void overlay(const YsXUiRenderContext& ctx){
    try{
        std::lock_guard l(guard);
        if(GetTickCount64()>=until.load())return;
        float box=ctx.safe_height*.145f;
        render(&ctx,visible,ctx.safe_left+ctx.safe_width*.82f,ctx.safe_top+ctx.safe_height*.19f,box);
    }catch(...){}
}
void shutdown(){
    std::lock_guard l(guard);
    for(auto& kv:icons)if(kv.second.surface)Svc_DestroySurface(kv.second.surface);
    icons.clear();visible=0;until=0;
}
YsXItemImageV1 service{sizeof(service),1,prepare,show,hide,draw};
}
