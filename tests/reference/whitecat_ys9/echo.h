#pragma once
#include "ysx_media_service.h"
#include "ysx_overlay_quad.h"
#include <DirectXMath.h>
#include <xaudio2.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <deque>
#include <vector>
#pragma comment(lib,"d3dcompiler.lib")
#pragma comment(lib,"xaudio2.lib")
#pragma comment(lib,"ole32.lib")
namespace flash {
namespace echo {
using namespace DirectX;
using V=XMFLOAT3;
using M=XMFLOAT4X4;
namespace fs=std::filesystem;
fs::path dir;
struct Audio {
    IXAudio2* xa=nullptr;
    IXAudio2MasteringVoice* master=nullptr;
    IXAudio2SourceVoice* voice=nullptr;
    std::vector<BYTE> pcm[2];
    struct ComScope {
        HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        ~ComScope(){if(SUCCEEDED(hr))CoUninitialize();}
    };
    void load(){
        ComScope com;
        auto media=host->get_service?static_cast<const YsXMediaV1*>(host->get_service("ysx.media",1,nullptr)):nullptr;
        for(int i=0;i<2;i++){
            const char* key=i?"sfx.crush":"sfx.flash";
            char path[4096]{};
            if(!media||media->size<sizeof(*media)||!media->resolve||
               !media->resolve(host->mod_id,key,path,sizeof(path))){info("MEDIA_MISSING",key);continue;}
            std::ifstream f(fs::u8path(path),std::ios::binary);
            char h[44]{};
            uint32_t bytes=0;
            if(f.read(h,44)&&!memcmp(h+36,"data",4)&&!memcmp(h+20,"\1\0\1\0\x80\xbb\0\0\0\x77\1\0\2\0\x10\0",16))
                memcpy(&bytes,h+40,4);
            if(!bytes||bytes%2||bytes>32*1024*1024){info("MEDIA_FORMAT",key);continue;}
            pcm[i].resize(bytes);
            if(!f.read(reinterpret_cast<char*>(pcm[i].data()),bytes)){pcm[i].clear();info("MEDIA_FORMAT",key);continue;}
            info("MEDIA_READY",key);
        }
        if(FAILED(XAudio2Create(&xa))||FAILED(xa->CreateMasteringVoice(&master)))return;
        WAVEFORMATEX format{WAVE_FORMAT_PCM,1,48000,96000,2,16,0};
        if(SUCCEEDED(xa->CreateSourceVoice(&voice,&format)))voice->SetVolume(.65f);
    }
    void play(int i){
        ComScope com;
        if(!voice||pcm[i].empty()){info("AUDIO_FAIL","No audio device or PCM.");return;}
        voice->Stop();voice->FlushSourceBuffers();
        XAUDIO2_BUFFER x{};x.Flags=XAUDIO2_END_OF_STREAM;
        x.AudioBytes=UINT32(pcm[i].size());x.pAudioData=pcm[i].data();
        bool ok=SUCCEEDED(voice->SubmitSourceBuffer(&x))&&SUCCEEDED(voice->Start());
        info(ok?"AUDIO":"AUDIO_FAIL",i?"Guard crush fallback":"Ys IX SE_Y860");
    }
    void stop(){
        ComScope com;
        if(voice)voice->DestroyVoice();
        if(master)master->DestroyVoice();
        if(xa)xa->Release();
        voice=nullptr;master=nullptr;xa=nullptr;
    }
} audio;
struct Bone {char name[64];M inv;};
struct Vertex {V pos;uint16_t bone[4];float weight[4];U shade;};
struct Face {U a,b,c;};
static_assert(sizeof(Vertex)==40&&sizeof(Bone)==128);
struct Mesh {
    std::vector<Bone> bones;
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    bool load(const char* name){
        std::ifstream in(dir/name,std::ios::binary);
        U n[3]={};
        if(!in.read((char*)n,12)||!n[0]||!n[1]||!n[2]||n[0]>512||n[1]>50000||n[2]>80000)return false;
        bones.resize(n[0]);vertices.resize(n[1]);faces.resize(n[2]);
        if(!in.read((char*)bones.data(),128*n[0])||!in.read((char*)vertices.data(),40*n[1])||!in.read((char*)faces.data(),12*n[2]))return false;
        for(auto& b:bones)if(b.name[63])return false;
        for(auto& v:vertices)for(auto j:v.bone)if(j>=n[0])return false;
        for(auto& f:faces)if(std::max({f.a,f.b,f.c})>=n[1])return false;
        return true;
    }
} meshes[2];
bool loaded[2]{};
struct Pose {float born;V root;std::vector<V> points;};
std::mutex lock;
std::deque<Pose> poses;
float timeLeft=0,next=0;
Mesh* mesh=nullptr;
Ptr lastRoot=0; V current{};
std::vector<Ptr> nodes;
bool first=true,drawn=false;
float distance(V a,V b){return XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&a),XMLoadFloat3(&b))));}
void reset(){
    std::lock_guard<std::mutex> g(lock);poses.clear();mesh=nullptr;timeLeft=next=0;lastRoot=0;first=true;drawn=false;
}
void sample(Ptr actor,float remaining){
    std::lock_guard<std::mutex> g(lock);
    timeLeft=remaining;
    while(!poses.empty()&&poses.front().born-remaining>.38f)poses.pop_front();
    if(next>0&&remaining>next)return;
    next=remaining-.078f;
    const Ptr model=at<Ptr>(actor,0x1b0);
    const Ptr root=model?at<Ptr>(model,0x48):0;
    if(!root){if(first)info("NO_MODEL","Player model not ready.");first=false;return;}
    auto find=fn<Ptr(*)(Ptr,const char*)>(0x75dc10);
    if(root!=lastRoot){
        lastRoot=root;poses.clear();nodes.clear();
        const bool karja=find(root,"Braid01")||at<U>(actor,0x790)==10;
        mesh=loaded[karja]?&meshes[karja]:nullptr;
        if(!mesh){info("NO_MESH","Missing player mesh.");return;}
        for(const auto& b:mesh->bones)nodes.push_back(find(root,b.name));
        char msg[144];sprintf_s(msg,"id=%u body=%d joints=%zu/%zu",at<U>(actor,0x790),int(karja),
          nodes.size()-std::count(nodes.begin(),nodes.end(),Ptr(0)),nodes.size());info("MODEL",msg);
    }
    if(!mesh)return;
    auto pelvis=find(root,"Hips");if(!pelvis)pelvis=find(root,"Root");
    if(!pelvis){if(first)info("NO_BONES","No Hips/Root.");first=false;return;}
    V center=at<V>(pelvis,0xa8);current=center;
    if(!poses.empty()){
        float moved=distance(center,poses.back().root);
        if(moved<.12f)return;
        if(moved>4)poses.clear();
    }
    std::vector<XMMATRIX> matrices;
    for(size_t i=0;i<nodes.size();++i){
        if(!nodes[i])matrices.push_back(XMMatrixTranslation(center.x,center.y-1.f,center.z));
        else matrices.push_back(XMLoadFloat4x4(&mesh->bones[i].inv)*XMLoadFloat4x4(&at<M>(nodes[i],0x78)));
    }
    Pose p{remaining,center};p.points.reserve(mesh->vertices.size());
    unsigned bad=0;
    for(const auto& v:mesh->vertices){
        XMVECTOR q=XMVectorZero();
        for(int j=0;j<4;j++)if(v.weight[j]>0)
            q=XMVectorMultiplyAdd(XMVector3Transform(XMLoadFloat3(&v.pos),matrices[v.bone[j]]),XMVectorReplicate(v.weight[j]),q);
        V pt;XMStoreFloat3(&pt,q);
        if(!(distance(pt,center)<3.5f)){pt=center;++bad;}
        p.points.push_back(pt);
    }
    if(first){char msg[128];sprintf_s(msg,"hips=%.2f %.2f %.2f invalid=%u",center.x,center.y,center.z,bad);info("POSE",msg);first=false;}
    if(bad>p.points.size()/6)return;
    if(poses.size()>=5)poses.pop_front();
    poses.push_back(std::move(p));
}
constexpr int H=540;
int W=0;
std::vector<U> pixels;
std::vector<float> depths;
std::vector<V> projected;
void raster(const Pose& pose,FXMMATRIX vp,float opacity){
    projected.resize(pose.points.size());
    for(size_t j=0;j<pose.points.size();++j){
        auto q=XMVector3Transform(XMLoadFloat3(&pose.points[j]),vp);
        float w=XMVectorGetW(q);
        projected[j]={W*.5f*(1+XMVectorGetX(q)/w),H*.5f*(1-XMVectorGetY(q)/w),w};
    }
    for(auto& f:mesh->faces){
        auto a=projected[f.a],b=projected[f.b],c=projected[f.c];
        if(!(a.z>.15f&&b.z>.15f&&c.z>.15f))continue;
        float ex=b.x-a.x,ey=b.y-a.y,fx=c.x-a.x,fy=c.y-a.y;
        float area=ex*fy-ey*fx;
        if(!(fabsf(area)>.01f&&fabsf(area)<30000))continue;
        int x0=int(std::max(0.f,std::min({a.x,b.x,c.x}))),x1=int(std::min(float(W-1),std::max({a.x,b.x,c.x})));
        int y0=int(std::max(0.f,std::min({a.y,b.y,c.y}))),y1=int(std::min(float(H-1),std::max({a.y,b.y,c.y})));
        if(x0>x1||y0>y1||x1-x0>240||y1-y0>240)continue;
        static const U color[]={0x238cde,0xc6faff,0x8beaff,0xe0ffff,0x355abb};
        U rgb=color[mesh->vertices[f.a].shade%5];
        for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){
            float dx=x+.5f-a.x,dy=y+.5f-a.y;
            float u=(dx*fy-dy*fx)/area,v=(dy*ex-dx*ey)/area;
            if(u<0||v<0||u+v>1)continue;
            float depth=a.z+u*(b.z-a.z)+v*(c.z-a.z);
            int i=y*W+x;
            if(depth<depths[i]){depths[i]=depth;pixels[i]=(U(255*opacity)<<24)|rgb;}
        }
    }
}
ysx_overlay::QuadPipeline quad;
ID3D11Texture2D* tex=nullptr;
ID3D11ShaderResourceView* srv=nullptr;
void release(){
    if(tex)tex->Release();if(srv)srv->Release();tex=nullptr;srv=nullptr;quad.Release();W=0;
}
void present(void* swap,void* device,void* context,int w,int h){
    std::lock_guard<std::mutex> g(lock);
    if(!mesh||!timeLeft||poses.size()<2||h<1||w<1)return;
    auto dev=(ID3D11Device*)device;auto ctx=(ID3D11DeviceContext*)context;
    int width=std::clamp(int(float(w)/h*H),320,2400);
    if(width!=W){
        release();
        if(!quad.Init(dev,D3D11_FILTER_MIN_MAG_MIP_LINEAR,D3D11_BLEND_SRC_ALPHA)||
        !ysx_overlay::CreateDynamicBgraTexture(dev,width,H,&tex,&srv)){release();return;}
        W=width;pixels.resize(W*H);depths.resize(W*H);
    }
    auto cam=image+0xd2a980;
    auto eye=XMLoadFloat3(&at<V>(cam,8)),target=XMLoadFloat3(&at<V>(cam,0x18));
    XMMATRIX vp=XMLoadFloat4x4(&at<M>(cam,0xe8));
    auto q=XMVector3Transform(target,vp);
    if(!(fabsf(XMVectorGetW(XMVector3Transform(eye,vp)))<.02f&&XMVectorGetW(q)>.02f)){
        float fov=at<float>(cam,0x1b8);if(fov>4)fov=XMConvertToRadians(fov);
        if(!(fov>.1f&&fov<3)||XMVectorGetX(XMVector3Length(XMVectorSubtract(target,eye)))<.01f)return;
        vp=XMMatrixLookAtLH(eye,target,XMVectorSet(0,1,0,0))*XMMatrixPerspectiveFovLH(fov,float(w)/h,.05f,500);
    }
    std::fill(pixels.begin(),pixels.end(),0);std::fill(depths.begin(),depths.end(),1e6f);
    bool any=false;
    for(auto& p:poses){
        float age=p.born-timeLeft;
        if(age<.055f||age>=.38f||distance(p.root,current)<.10f)continue;
        raster(p,vp,.54f*(1-age/.38f)*std::min(1.f,timeLeft*10));any=true;
    }
    if(!any)return;
    if(!drawn){
        size_t count=pixels.size()-std::count(pixels.begin(),pixels.end(),0u);
        if(count){char msg[96];sprintf_s(msg,"First silhouette pixels=%zu",count);info("DRAW",msg);drawn=true;}
    }
    ID3D11Texture2D* back=nullptr;
    if(FAILED(((IDXGISwapChain*)swap)->GetBuffer(0,IID_PPV_ARGS(&back))))return;
    ID3D11RenderTargetView* view=nullptr;
    dev->CreateRenderTargetView(back,nullptr,&view);back->Release();
    if(!view)return;
    if(ysx_overlay::UploadBgraTexture(ctx,tex,pixels.data(),W,H)){
        quad.UpdateRectNdc(ctx,-1,1,1,-1);quad.Draw(ctx,view,srv,w,h);
    }
    view->Release();
}
void init(){
    dir=fs::u8path(host->mod_dir)/"feedback";
    bool dana=false;
    if(host->enumerate_effective_mods)host->enumerate_effective_mods([](const YsXEffectiveModInfo* i,void* u){
        if(i&&i->mod_id&&!strcmp(i->mod_id,"dana_karja"))*(bool*)u=true;
    },&dana);
    loaded[0]=meshes[0].load("c0000.mesh");loaded[1]=meshes[1].load(dana?"dana.mesh":"c0010.mesh");
    audio.load();
    if(host->register_present_callback)host->register_present_callback(host->mod_id,present);
    char msg[140];sprintf_s(msg,"adol=%d partner=%d dana=%d audio=%d",int(loaded[0]),int(loaded[1]),int(dana),int(audio.voice!=nullptr));info("ASSETS",msg);
}
void stop(){
    if(host->register_present_callback)host->register_present_callback(host->mod_id,nullptr);
    reset();release();audio.stop();
}
}
}
