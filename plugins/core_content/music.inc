namespace music {
using Id=uint64_t;
using Microsoft::WRL::ComPtr;
struct Notification final:IMFMediaEngineNotify {
    LONG refs=1;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=__uuidof(IUnknown)&&id!=__uuidof(IMFMediaEngineNotify))return E_NOINTERFACE;
        *out=static_cast<IMFMediaEngineNotify*>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return InterlockedIncrement(&refs);}
    ULONG STDMETHODCALLTYPE Release() override {auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE EventNotify(DWORD,DWORD_PTR,DWORD) override {return S_OK;}
};
// Lazy loading keeps machines without Media Foundation able to use content_core.
struct Platform {
    HMODULE dll=nullptr;
    decltype(&MFCreateAttributes) attributes=nullptr;
    decltype(&MFShutdown) finish=nullptr;
    bool start(){
        if(finish)return true;
        if(!dll)dll=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!dll)return false;
        auto init=reinterpret_cast<decltype(&MFStartup)>(GetProcAddress(dll,"MFStartup"));
        auto done=reinterpret_cast<decltype(&MFShutdown)>(GetProcAddress(dll,"MFShutdown"));
        attributes=reinterpret_cast<decltype(attributes)>(GetProcAddress(dll,"MFCreateAttributes"));
        if(!init||!done||!attributes||FAILED(init(MF_VERSION,MFSTARTUP_FULL)))return false;
        finish=done;return true;
    }
    void close(){if(finish)finish();finish=nullptr;if(dll)FreeLibrary(dll);dll=nullptr;}
} platform;
struct Player {
    ComPtr<IMFMediaEngine> engine;
    bool open(const std::wstring& file,bool loop){
        if(!platform.start())return false;
        ComPtr<IMFMediaEngineClassFactory> factory;
        ComPtr<IMFAttributes> attr;
        ComPtr<IMFMediaEngineNotify> sink;sink.Attach(new Notification);
        if(FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
           FAILED(platform.attributes(&attr,2))||FAILED(attr->SetUnknown(MF_MEDIA_ENGINE_CALLBACK,sink.Get()))||
           FAILED(factory->CreateInstance(MF_MEDIA_ENGINE_AUDIOONLY,attr.Get(),&engine)))return false;
        std::wstring url(8192,L'\0');DWORD count=static_cast<DWORD>(url.size());
        if(FAILED(UrlCreateFromPathW(file.c_str(),url.data(),&count,0)))return false;
        BSTR src=SysAllocString(url.c_str());if(!src)return false;
        HRESULT hr=engine->SetSource(src);SysFreeString(src);
        return SUCCEEDED(hr)&&SUCCEEDED(engine->SetLoop(loop))&&SUCCEEDED(engine->Load());
    }
    int ready(){
        ComPtr<IMFMediaError> error;
        if(FAILED(engine->GetError(&error))||error||engine->IsEnded())return -1;
        return engine->GetReadyState()>=MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA;
    }
    bool level(float v){return SUCCEEDED(engine->SetVolume(v));}
    bool transport(bool run){return SUCCEEDED(run?engine->Play():engine->Pause());}
    ~Player(){if(engine)engine->Shutdown();}
};
template<class Backend> struct Mixer {
    struct Track {
        std::string owner;
        std::wstring file;
        bool loop=false,paused=false,ending=false,playing=false,loaded=false;
        float level=0,target=0;
        U left=0;
        Id opened=0;
        std::unique_ptr<Backend> player;
    };
    Id serial=0,last=0;
    std::map<Id,Track> tracks;
    static bool valid(float v,U ms){return v>=0&&v<=1&&ms<=60000;}
    Id add(std::string owner,std::wstring file,bool loop,float v,U fade){
        if(owner.empty()||!valid(v,fade)||tracks.size()>=8)return 0;
        auto& t=tracks[++serial];t.owner=std::move(owner);t.file=std::move(file);
        t.loop=loop;t.target=v;t.left=fade;return serial;
    }
    int status(Id id){
        auto it=tracks.find(id);if(it==tracks.end())return 0;
        auto& t=it->second;
        return t.ending?4:t.paused?3:!t.loaded?1:t.playing?2:3;
    }
    int change(Id id,float v,U ms,bool end){
        auto it=tracks.find(id);
        if(it==tracks.end()||it->second.ending||!valid(v,ms))return 0;
        auto& t=it->second;t.ending=end;t.left=ms;t.target=v;
        return 1;
    }
    void tick(Id now){
        auto elapsed=last&&now>=last?now-last:0;last=now;
        while(!tracks.empty()){
            auto it=std::prev(tracks.end());
            for(auto i=tracks.begin();i!=it;){
                auto& t=i->second;
                if(t.ending){i=tracks.erase(i);continue;}
                ++i;
            }
            auto& t=it->second;
            if(t.ending&&(!t.playing||!t.left||t.paused)){tracks.erase(it);continue;}
            if(!t.player){
                t.player=std::make_unique<Backend>();t.opened=now;
                if(!t.player->open(t.file,t.loop)){tracks.erase(it);continue;}
            }
            int ready=t.player->ready();
            if(ready<0||(!ready&&!t.loaded&&now-t.opened>15000)){tracks.erase(it);continue;}
            if(!ready&&!t.loaded)break;
            if(!t.loaded){t.loaded=true;elapsed=0;}
            if(!t.paused){
                auto step=std::min<Id>(elapsed,t.left);
                t.level=t.left?t.level+(t.target-t.level)*float(step)/t.left:t.target;
                t.left-=U(step);
            }
            if(t.ending&&!t.left){tracks.erase(it);continue;}
            if(!t.player->level(t.level)||(t.playing==t.paused&&!t.player->transport(!t.paused))){
                tracks.erase(it);continue;
            }
            t.playing=!t.paused;
            for(auto i=tracks.begin();i!=it;){
                auto& prior=i->second;
                if(prior.playing&&!prior.player->transport(false)){i=tracks.erase(i);continue;}
                prior.playing=false;++i;
            }
            break;
        }
    }
};
std::mutex guard;
Mixer<Player> mix;
Id play(const char* owner,const char* key,int loop,float level,U ms){
    try{
        if(!owner||!*owner||!key||!api->register_present_callback)return 0;
        auto sym=lower(key);auto pos=sym.find('/');
        if(sym.compare(pos==sym.npos?0:pos+1,4,"bgm.")!=0)return 0;
        char path[4096]{};
        if(!media::resolve(owner,key,path,sizeof(path)))return 0;
        std::lock_guard l(guard);
        return mix.add(lower(owner),fs::u8path(path).wstring(),loop!=0,level,ms);
    }catch(...){return 0;}
}
int pause(Id id,int value){
    std::lock_guard l(guard);auto i=mix.tracks.find(id);
    if(i==mix.tracks.end()||i->second.ending)return 0;
    i->second.paused=value!=0;return 1;
}
int volume(Id id,float v,U ms){std::lock_guard l(guard);return mix.change(id,v,ms,false);}
int stop(Id id,U ms){std::lock_guard l(guard);return mix.change(id,0,ms,true);}
void release(const char* owner){
    if(!owner)return;
    std::lock_guard l(guard);
    for(auto& kv:mix.tracks)if(!_stricmp(owner,kv.second.owner.c_str())){kv.second.ending=true;kv.second.left=0;}
}
int state(Id id){std::lock_guard l(guard);return mix.status(id);}
void frame(void*,void*,void*,int,int){
    std::lock_guard l(guard);
    if(mix.tracks.empty())return;
    auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    auto before=mix.tracks.size();
    try{mix.tick(GetTickCount64());}catch(...){mix.tracks.clear();}
    if(SUCCEEDED(com))CoUninitialize();
    if(mix.tracks.size()<before)api->log_info("CONTENT","MUSIC_END","Track closed, stopped or unavailable.");
}
void shutdown(){
    std::lock_guard l(guard);mix.tracks.clear();platform.close();
}
YsXMusicV1 service{sizeof(service),1,play,pause,volume,stop,release,state};
}
