// Ys X PN - White Cat blue finisher. Engine callbacks below run on the battle thread.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ysx_mod_plugin.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <array>
namespace flash {
using Ptr=uintptr_t;
using U=uint32_t;
const YsXModHostAPI* host{};
Ptr image{};
template<class T> T& at(Ptr p,size_t offset=0){return *reinterpret_cast<T*>(p+offset);}
template<class F> F fn(Ptr off){return reinterpret_cast<F>(image+off);}
void info(const char* k,const char* s){if(host)host->log_info("WC_FLASH",k,s);}
}
#include "ysx_combat_preview.h"
#include "echo.h"
namespace flash {
constexpr float duration=4.f;
enum class Result { Native,Immune,Miss,Perfect,Break,Hit };
enum Cue : U { None=0,Flash=1,Shield=2,Ground=3,Air=4,Sound=5 };
struct Feedback {
    Ptr source=0,target=0;
    Result outcome=Result::Native;
    bool air=false;
    int polls=0;
    Cue poll(Ptr owner,Ptr hero,bool alive,bool crushing){
        if(!source||owner!=source)return None;
        if(!alive||hero!=target){*this={};return None;}
        ++polls;
        if(outcome==Result::Perfect){*this={};return Flash;}
        if(crushing){
            const auto cue=polls<=2?Shield:None;
            *this={};return cue;
        }
        if(polls==2)return air?Air:Ground;
        if(polls>=4){*this={};return Sound;}
        return None;
    }
};
struct Battle {
    Feedback fx;
    Ptr player=0,source=0,beneficiary=0;
    float watch=0,contact=0,buff=0,age=0,window=0;
    bool rolling=false,used=false;
    void track(Ptr actor,bool manual,float dt,float accept){
        if(actor!=player){player=actor;rolling=false;}
        if(manual&&!rolling){age=0;window=accept;}
        else if(manual)age+=dt;
        rolling=manual;
    }
    void step(float dt){
        watch=std::max(0.f,watch-dt);contact=std::max(0.f,contact-dt);
        if(!contact)source=0;
        buff=std::max(0.f,buff-dt);
        if(buff<1e-5f){buff=0;beneficiary=0;}
    }
    void arm(Ptr owner){fx={};source=owner;contact=.23f;used=false;}
    Result resolve(Ptr target,Ptr owner,bool guarding){
        if(buff>0&&beneficiary==target)return Result::Immune;
        if(!owner||owner!=source||contact<=0||target!=player)return Result::Native;
        if(used)return Result::Miss;
        used=true;
        if(rolling){
            if(age+1e-6f>=window)return Result::Miss;
            beneficiary=target;buff=duration;
            return Result::Perfect;
        }
        return guarding?Result::Break:Result::Hit;
    }
} state;
// P3 observation only. Local ordinals identify script markers, not native hit IDs.
namespace audit {
using namespace ysx::combat;
Preview model;
Id epoch=1,tickId=0,cast=0,arm=0,heroId=0,ownerId=0;
Ptr hero=0,owner=0;
double elapsed=0;
bool frozen=false;
void event(const char* code){
    char line[240];
    sprintf_s(line,"event=%s epoch=%llu tick=%llu time=%.6f cast=%llu arm=%llu owner=%llu hero=%llu",
        code,epoch,tickId,elapsed,cast,arm,ownerId,heroId);
    info("P3",line);
}
void clear(){
    event("reset");model.enter(++epoch);
    hero=owner=0;elapsed=0;frozen=false;
}
void playerChanged(Ptr a){
    if(hero!=a){hero=a;++heroId;event("actor");}
}
void step(Ptr a,float dt){
    ++tickId;elapsed+=dt;playerChanged(a);
    if(frozen!=(dt==0)){frozen=!frozen;event(frozen?"zero_delta":"positive_delta");}
    model.tick(dt,false);
}
void marker(Ptr a,U stage){
    if(stage==2&&owner!=a){owner=a;++ownerId;}
    if(stage==1){++cast;event("warning");}
    if(stage==2){
        if(!cast)++cast;
        if(!arm||!state.buff)model.enter(epoch);
        ++arm;event("arm");
    }
    if(!stage)event("end_marker");
}
void compare(Ptr target,bool blocking,bool parry,Result live) noexcept {
    try{
        playerChanged(target);
        auto expected=model.resolve({epoch,ownerId*2,cast,arm,heroId*2+1,true,state.rolling,blocking,
                                     true,state.age,state.window});
        char line[384];
        sprintf_s(line,"event=contact epoch=%llu tick=%llu time=%.6f cast=%llu arm=%llu owner=%llu hero=%llu manual=%d guard=%d parry=%d age=%.8f window=%.8f live=%d shadow=%d",
            epoch,tickId,elapsed,cast,arm,ownerId,heroId,int(state.rolling),int(blocking),int(parry),
            state.age,state.window,int(live),int(expected));
        info("P3",line);
    }catch(...){info("P3","event=observer_error");}
}
}
Ptr game(){return at<Ptr>(image,0xd2a0e8);}
Ptr player(Ptr gp){return gp?at<Ptr>(gp,0x20140):0;}
const char* animation(Ptr actor){
    auto slots=at<Ptr>(actor,0x1258);
    Ptr slot=slots?at<Ptr>(slots):0;
    auto s=slot?at<const char*>(slot,8):nullptr;
    return s?s:"";
}
bool manual(const char* s){
    return !strcmp(s,"AniDodge")||!strcmp(s,"AniDodge_Solo")||!strcmp(s,"AniDodgeAir")||
           !strncmp(s,"AniDodge_Combi_",15)||!strcmp(s,"AniDodge_Numa");
}
float acceptTime(Ptr gp){
    // Same resolver, selector and parameter keys as the two retail parry entry paths.
    Ptr config=at<Ptr>(image,0xd2a270);
    if(!config)return 0;
    U key=at<int>(gp,0x27078)>0?0x1c88ff9au:0xcd64cc4cu;
    float t=fn<float(*)(Ptr,U)>(0x4da2a0)(config,key);
    return std::isfinite(t)&&t>0&&t<2?t:0;
}
void observe(Ptr gp,Ptr actor,float dt){
    bool rolling=actor&&at<Ptr>(actor)==image+0xb36960&&manual(animation(actor));
    float window=rolling&&(!state.rolling||actor!=state.player)?acceptTime(gp):state.window;
    state.track(actor,rolling,dt,window);
}
float hp(Ptr actor){
    Ptr stats=actor?at<Ptr>(actor,0x15f0):0;
    return stats?at<float>(stats,0x14):0;
}
void crush(Ptr,bool);
struct BreakCheck {Ptr actor;bool air;float elapsed;bool retry;bool confirmed;} broken{};
void watchGuard(Ptr actor,float dt){
    if(!broken.actor)return;
    if(broken.actor!=actor||hp(actor)<=0){broken={};return;}
    broken.elapsed+=dt;
    const char* name=animation(actor);
    if(!strncmp(name,"AniGuard_Crush",14)){
        info("CRUSH_STARTED",name);broken.confirmed=true;broken.actor=0;return;
    }
    if(!broken.retry&&broken.elapsed>=.065f){
        broken.retry=true;crush(actor,broken.air);info("CRUSH_RETRY",name);
    }else if(broken.elapsed>=.155f){
        info("CRUSH_MISSING",name);echo::audio.play(1);broken={};
    }
}
void trace(Ptr actor,Ptr gp){
    static char last[96]{};static float prev=0;
    const char* name=animation(actor);
    if(!strcmp(name,last)&&fabsf(prev-state.buff)<.24f)return;
    strncpy_s(last,name,_TRUNCATE);prev=state.buff;
    char msg[320];sprintf_s(msg,"ani=%.80s hp=%.1f parry=%.3f guard=%.3f dodge=%.3f contact=%.3f buff=%.3f",
       last,hp(actor),at<float>(gp,0x2432c),at<float>(gp,0x24330),state.rolling?state.age:0,state.contact,state.buff);
    info("OBS",msg);
}
void tick(Ptr timer,float delta){
    fn<void(*)(Ptr,float)>(0x3431e0)(timer,delta);
    if(!state.watch&&!state.contact&&!state.buff&&!broken.actor)return;
    auto gp=game();if(!gp||timer!=gp+0x24288||!std::isfinite(delta)||delta<0)return;
    auto a=player(gp);
    if(!a||at<Ptr>(a)!=image+0xb36960){audit::clear();state={};broken={};echo::reset();return;}
    audit::step(a,delta);
    bool active=state.buff>0;
    state.step(delta);
    if(state.watch||state.contact)observe(gp,a,delta);
    else state.rolling=false;
    watchGuard(a,delta);
    trace(a,gp);
    if(active){
        if(state.buff>0&&state.beneficiary==a&&hp(a)>0)echo::sample(a,state.buff);
        else echo::reset();
        if(!state.buff)info("END","Flash Move expired.");
    }
}
float chance(Ptr context,Ptr stats){
    float value=fn<float(*)(Ptr,Ptr)>(0x33c480)(context,stats);
    if(state.buff>0&&stats){
        auto a=player(game());
        if(a&&state.beneficiary==a&&at<Ptr>(a,0x15f0)==stats)return 2.f;
    }
    return value;
}
using Dispatch=bool(*)(Ptr,Ptr,U);
bool dispatch(Ptr cmd,Ptr thread,U op){
    if(op==0x4f&&thread&&at<U>(thread,0x70)==5){
        auto data=at<Ptr>(thread,0x58);int sp=at<int>(thread,0x64);
        if(data&&sp>=24&&at<U>(data+sp-20)==0x40574343u&&at<U>(data+sp-4)==0x4ffffffeu
           &&at<U>(data+sp-24)==0x40000000u){
            const Ptr owner=at<Ptr>(thread,0x2f0);
            if(owner&&owner==state.fx.source){
                const auto hero=player(game());
                const bool same=hero&&hero==state.fx.target;
                const auto stats=same?at<Ptr>(hero,0x15f0):0;
                const bool alive=stats&&at<float>(stats,0x14)>0;
                const bool started=alive&&!strncmp(animation(hero),"AniGuard_Crush",14);
                auto cue=state.fx.poll(owner,hero,alive,started);
                if(cue==Sound)cue=None; // independent timer plays PCM only if the native action never starts
                if((cue==Ground||cue==Air)&&broken.retry)cue=Shield;
                at<U>(data+sp-24)=0x40000000u|U(cue);
                if(cue==Ground||cue==Air)broken.retry=true;
                if(cue==Shield)info("SHIELD","Native guard crush started.");
                if(cue==Ground||cue==Air)info("RETRY","Reapply guard crush after damage.");

            }
            return true;
        }
        if(data&&sp>=20&&at<U>(data+sp-20)==0x40574342u&&at<U>(data+sp-4)==0x4ffffffeu){
            const U stage=at<U>(data+sp-8)==0x40000001?1:(at<U>(data+sp-12)&0x3fffffff);
            const Ptr owner=at<Ptr>(thread,0x2f0);
            if(owner){
                audit::marker(owner,stage);
                if(stage==2){state.arm(owner);info("ARM","AniAtk8 collision live.");}
                else if(stage==1){state.watch=3;info("BLUE","AniAtk8 warning started.");}
                else if(!stage&&owner==state.fx.source)state.fx={};
                if(!stage&&owner==state.source){state.source=0;state.contact=0;}
            }
            return true;
        }
    }
    return fn<Dispatch>(0x461d60)(cmd,thread,op);
}
void slow(Ptr actor){
    // ScpChrSlow, actor-wide channel. The player and global simulation retain normal speed.
    float speeds[]={1.f,.15f,.15f,1.f},times[]={0.f,.04f,3.85f,duration};
    fn<void(*)(Ptr,float*,float*)>(0x256c70)(actor+0xc68,speeds,times);
}
void crush(Ptr target,bool air){
    struct Request {const char* animation;U slot;uint16_t force;uint8_t pad[58];void* callback;};
    static_assert(offsetof(Request,callback)==0x48);
    Request request{};request.animation=air?"AniGuard_Crush_Air":"AniGuard_Crush";request.force=1;
    fn<void(*)(Ptr,Request*)>(0x2ed730)(target,&request);
}
using Receive=bool(*)(Ptr,Ptr);
using Auto=bool(*)(Ptr,Ptr,bool);
thread_local Ptr forcing=0;
bool avoid(Ptr self,Ptr hit,bool probe){
    if(hit&&forcing==hit)return false;
    return fn<Auto>(0x1b6830)(self,hit,probe);
}
bool receive(Ptr self,Ptr hit){
    auto original=fn<Receive>(0x1b1b80);
    if(!hit||!at<unsigned char>(hit,0x78))return original(self,hit);
    if(state.buff>0&&self==state.beneficiary)return false;
    if(!state.source||at<Ptr>(hit)!=state.source)return original(self,hit);
    auto gp=game();if(!gp||self!=player(gp))return original(self,hit);
    observe(gp,self,0);
    const auto act=animation(self);
    const bool air=strstr(act,"Air")!=nullptr;
    auto& parry=at<float>(gp,0x2432c);
    auto& guard=at<float>(gp,0x24330);
    const bool blocking=parry>0||guard>0||!strncmp(act,"AniGuard",8)||!strcmp(act,"AniAtkParry");
    Result r=state.resolve(self,at<Ptr>(hit),blocking);
    audit::compare(self,blocking,parry>0,r);
    if(r==Result::Native)return original(self,hit);
    if(r==Result::Immune||r==Result::Miss)return false;
    if(r==Result::Perfect){
        echo::reset();echo::audio.play(0);
        slow(state.source);
        char log[160];sprintf_s(log,"dodge=%.3fs accept=%.3fs immunity+critical=4s",state.age,state.window);
        info("PERFECT",log);return false;
    }
    // Bypass the original two guard checks for this collision only. Do not grant parry SP or retaliation.
    auto& flags=at<U>(hit,0x54);U saved=flags;flags|=0x10u;
    auto previous=forcing;forcing=hit;
    if(blocking){
        char msg[192];sprintf_s(msg,"before=%.80s parry=%.3f guard=%.3f hp=%.1f",act,parry,guard,hp(self));
        info("BLOCK",msg);parry=0;guard=0;
    }
    auto& brief=at<float>(self,0xc54);auto& inv=at<float>(self,0xc5c);
    float oldBrief=brief,oldInv=inv;
    brief=inv=0;
    bool accepted=original(self,hit);
    brief=std::max(brief,oldBrief);inv=std::max(inv,oldInv);
    flags=saved;forcing=previous;
    if(blocking){
        auto stats=at<Ptr>(self,0x15f0);
        if(stats&&at<float>(stats,0x14)>0){
            state.fx={state.source,self,r,air};broken={self,air};
            if(strncmp(animation(self),"AniGuard_Crush",14))crush(self,air);
        }
        char msg[160];sprintf_s(msg,"accepted=%d hp=%.1f requested=%d action=%.72s",accepted,hp(self),broken.actor==self,animation(self));info("BREAK",msg);
    }else info("HIT",accepted?"Blue strike connected.":"Native collision rejected.");
    return accepted;
}
struct Patch {Ptr address;size_t size;uint8_t before[8],after[8];};
std::array<Patch,5> patches{};
size_t count=0;
bool replace(const Patch& patch,bool reverse){
    auto address=reinterpret_cast<void*>(patch.address);
    auto expected=reverse?patch.after:patch.before;
    auto next=reverse?patch.before:patch.after;
    if(memcmp(address,expected,patch.size))return false;
    DWORD old,unused;
    if(!VirtualProtect(address,patch.size,PAGE_EXECUTE_READWRITE,&old))return false;
    memcpy(address,next,patch.size);
    VirtualProtect(address,patch.size,old,&unused);
    FlushInstructionCache(GetCurrentProcess(),address,patch.size);return true;
}
bool apply(Patch p){
    if(!host->claim_code_patch(host->mod_id,p.address,p.size,"whitecat_flash")||!replace(p,false))return false;
    patches[count++]=p;return true;
}
bool slot(Ptr address,Ptr target,Ptr hook){
    Patch p{image+address,8};target+=image;
    memcpy(p.before,&target,8);memcpy(p.after,&hook,8);return apply(p);
}
bool site(Ptr off,Ptr old,Ptr target){
    Patch p{image+off,5};p.before[0]=p.after[0]=0xe8;
    int32_t before=int32_t(old-off-5);memcpy(p.before+1,&before,4);
    if(memcmp((void*)p.address,p.before,5))return false;
    auto stub=(uint8_t*)host->alloc_near_exec(p.address,16);if(!stub)return false;
    int64_t dist=int64_t(stub)-int64_t(p.address+5);
    if(dist<INT32_MIN||dist>INT32_MAX)return false;
    uint8_t code[14]={0xff,0x25,0,0,0,0};memcpy(code+6,&target,8);memcpy(stub,code,14);
    FlushInstructionCache(GetCurrentProcess(),stub,14);
    auto displacement=int32_t(dist);memcpy(p.after+1,&displacement,4);return apply(p);
}
void undo(){
    while(count)replace(patches[--count],true);
    host->release_code_patches_by_mod(host->mod_id);
}
bool install(){
    image=Ptr(GetModuleHandleW(nullptr));
    auto& nt=at<IMAGE_NT_HEADERS64>(image,at<IMAGE_DOS_HEADER>(image).e_lfanew);
    if(nt.FileHeader.TimeDateStamp!=0x6a1fcd81||nt.OptionalHeader.SizeOfImage!=0xf06000)return false;
    return slot(0xb52e10,0x461d60,Ptr(dispatch))&&slot(0xb37248,0x1b6830,Ptr(avoid))&&
           site(0x2fd48b,0x3431e0,Ptr(tick))&&site(0x23779d,0x33c480,Ptr(chance))&&
           slot(0xb36b60,0x1b1b80,Ptr(receive));
}
}
extern "C" __declspec(dllexport) int YsXMod_Init(const YsXModHostAPI* api){
    if(!api||!api->initial_enabled)return 1;
    if(api->api_version<12||!api->claim_code_patch||!api->release_code_patches_by_mod||!api->alloc_near_exec)return 0;
    flash::host=api;
    if(!flash::install()){flash::undo();api->log_warn("WC_FLASH","FAIL","Unsupported build or overlapping battle hook.");return 0;}
    flash::echo::init();flash::info("READY","White Cat blue finisher and Flash Move ready.");return 1;
}
extern "C" __declspec(dllexport) void YsXMod_Shutdown(){if(flash::host){flash::echo::stop();flash::undo();}}
