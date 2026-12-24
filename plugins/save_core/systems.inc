// The temporary predicate namespace is independent of save values. Caller
// holds guard whenever interacting with session, edits or the policy context.
namespace systems {
using namespace ysx::systems;
Context ctx;
Token token{};
std::string sceneOwner;
uint64_t serial=0,scope=0;
Context::Providers providers;
std::map<U,std::string> abilities;
std::map<std::string,std::string> unlocks;
uint64_t checks=0,temporaryChecks=0;
void resetScope(){
    checks=temporaryChecks=0;
    ctx.reset();token=ctx.enter(session,{});
    scope=0;sceneOwner.clear();
}
Keys list(const char* input){
    Keys out;
    std::istringstream in(input?input:"");
    for(std::string s;std::getline(in,s,',');){
        if(s.empty())continue;
        out.insert(s);
    }
    return out;
}
Rule parse(const std::string& owner,const YsXSystemRule* rule){
    if(!rule||rule->size<sizeof(*rule)||rule->policy>YSX_ALLOW_LIST)
        throw std::invalid_argument("system policy");
    Rule r;
    r.owner=owner;r.policy=Policy(rule->policy);
    r.allow=list(rule->allow);r.deny=list(rule->deny);
    r.deny_categories=list(rule->deny_categories);
    r.grants=list(rule->temporary_grant);r.required=list(rule->require);
    return r;
}
Keys unlocked(){
    Keys result;
    for(auto& kv:unlocks){
        auto v=valueOf(kv.second);
        if(v&&*v)result.insert(kv.first);
    }
    return result;
}
U define(const char* owner,const char* key,const char* category,const char* unlock){
    try{
        auto id=name(owner,key),flag=name(owner,unlock);
        auto kind=part(category);
        if(id.empty()||flag.empty()||kind.empty()||part(key).rfind("system.",0)!=0||
           part(unlock).rfind("flag.",0)!=0)return 0;
        std::lock_guard l(guard);
        auto existing=providers.find(id);
        if(existing!=providers.end()){
            if(existing->second.category==kind&&unlocks[id]==flag){
                for(const auto& kv:abilities)if(kv.second==id)return kv.first;
            }
            return 0;
        }
        if(!canAllocate()||keys.size()>=limit-first)return 0;
        auto handle=first+U(keys.size());
        keys.push_back(""); // Runtime-only handle. Never serialized.
        providers.emplace(id,Ability{part(owner),part(key),kind});
        abilities.emplace(handle,id);unlocks.emplace(id,flag);
        return handle;
    }catch(...){return 0;}
}
U eligibility=0,wallHandle=0;
int predicates(char* owner,size_t cap,char* category,size_t n,U* normal,U* eligible){
    try{
        if(!owner||!category||!normal||!eligible)return 0;
        std::lock_guard l(guard);
        U id=0;
        for(auto& kv:abilities)if(providers.at(kv.second).key=="system.wall_run"){
            if(id)return 0;
            id=kv.first;
        }
        if(!id)return 0;
        auto& a=providers.at(abilities.at(id));
        if(a.owner.size()>=cap||a.category.size()>=n)return 0;
        if(!eligibility){
            if(keys.size()>=limit-first)return 0;
            auto next=first+U(keys.size());
            keys.emplace_back();
            wallHandle=id;eligibility=next;
        }
        std::memcpy(owner,a.owner.c_str(),a.owner.size()+1);
        std::memcpy(category,a.category.c_str(),a.category.size()+1);
        *normal=id;*eligible=eligibility;
        return 1;
    }catch(...){return 0;}
}
bool check(U handle,bool script=false){
    bool qualified=eligibility&&handle==eligibility;
    if(qualified){
        if(!script||inLoad)return false;
        handle=wallHandle;
    }
    auto it=abilities.find(handle);
    if(!writable||it==abilities.end())return false;
    auto v=valueOf(unlocks.at(it->second));
    auto& ability=providers.at(it->second);
    auto decision=ctx.resolve(token,ability,qualified||(v&&*v));
    if(script&&ability.key=="system.wall_run"){
        ++checks;
        if(decision.allowed()&&!(v&&*v)&&(qualified||decision.temporary))++temporaryChecks;
    }
    return decision.allowed();
}
int allowed(U handle){std::lock_guard l(guard);return check(handle);}
uint64_t enter(const char* owner,const char* map,const YsXSystemRule* rule){
    try{
        if(!owner||!map||!host||!host->get_service)return 0;
        uint64_t before;
        {std::lock_guard l(guard);before=session;}
        auto reg=static_cast<const YsXRegistrationV1*>(host->get_service("ysx.registration",1,nullptr));
        if(!reg||reg->size<sizeof(*reg)||!reg->map_ready||!reg->map_ready(owner,map))return 0;
        auto next=parse(part(owner),rule);
        std::lock_guard l(guard);
        if(session!=before||scope||!writable||inLoad)return 0;
        auto candidate=ctx;
        candidate.reset();
        auto fresh=candidate.enter(session,std::move(next));
        if(!candidate.unmet(fresh,providers,unlocked()).empty())return 0;
        checks=temporaryChecks=0;
        sceneOwner=part(owner);ctx=std::move(candidate);token=fresh;
        return scope=++serial;
    }catch(...){return 0;}
}
int zone(uint64_t id,const char* key,const YsXSystemRule* rule){
    try{
        std::lock_guard l(guard);
        if(!id||scope!=id||!key||!*key||!writable)return 0;
        auto next=ctx;
        Rule r;
        if(rule)r=parse(sceneOwner,rule);
        if(!next.update(token,key,rule?&r:nullptr))return 0;
        // Removing a grant and adding a hard deny must always be possible.
        if(rule&&!r.required.empty()&&!next.unmet(token,providers,unlocked()).empty())return 0;
        ctx=std::move(next);return 1;
    }catch(...){return 0;}
}
int leave(uint64_t id){
    std::lock_guard l(guard);
    if(!id||id!=scope)return 0;
    resetScope();return 1;
}
int snapshot(YsXWallSnapshot* out){
    if(!out||out->size<sizeof(*out))return 0;
    try{
        std::lock_guard l(guard);
        const Ability* a=nullptr;
        for(auto& pair:providers)if(pair.second.key=="system.wall_run"){
            if(a)return 0;
            a=&pair.second;
        }
        if(!a)return 0;
        auto v=valueOf(unlocks.at(a->identity()));
        bool earned=writable&&v&&*v;
        auto d=ctx.resolve(token,*a,earned,writable);
        *out={sizeof(*out),writable,earned,d.allowed(),scope!=0,d.temporary,session,checks,temporaryChecks};
        return 1;
    }catch(...){return 0;}
}
void rollbackHandles(U start){
    std::lock_guard lk(guard);
    for(auto it=abilities.lower_bound(start);it!=abilities.end() && it->first<0x12000000u;){
        providers.erase(it->second);
        unlocks.erase(it->second);
        it=abilities.erase(it);
    }
}
YsXSystemV1 service{sizeof(service),1,define,enter,zone,leave,allowed,predicates,snapshot,nullptr,nullptr,nullptr,rollbackHandles};
}
