// Map rules compile into the published jump script. No enter/exit bit is set.
// Each query evaluates the actor and scene again without yielding to the game.
namespace wall_policy {
using namespace ysx::systems;
using Fields=std::map<std::string,std::string>;
using Sections=std::map<std::string,Fields>;
struct Zone {Rule rule;std::array<float,6> bounds;};
struct Scene {Rule rule;std::vector<Zone> zones;};
struct Plan {
    Ability ability;
    uint32_t normal=0,temporary=0;
    std::map<std::string,Scene> scenes;
};
void require(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
Sections parse(const std::string& path){
    std::vector<uint8_t> raw;
    require(ReadAllBytes(path,raw)&&raw.size()<=65536,"cannot read "+path);
    std::string text(raw.begin(),raw.end());
    if(text.compare(0,3,"\xef\xbb\xbf")==0)text.erase(0,3);
    require(text.find('\0')==text.npos,"NUL in systems.ini");
    Sections result;
    Fields* fields=nullptr;
    std::istringstream in(text);
    for(std::string line;std::getline(in,line);){
        line=ToLowerAscii(Trim(line));
        if(line.empty()||line[0]=='#'||line[0]==';')continue;
        if(line.front()=='['&&line.back()==']'){
            auto id=line.substr(1,line.size()-2);
            require((id.rfind("map.",0)==0||id.rfind("zone.",0)==0)&&result.emplace(id,Fields{}).second,
                    "duplicate or unsupported section "+id);
            fields=&result.at(id);
            continue;
        }
        auto eq=line.find('=');
        require(fields&&eq!=line.npos&&fields->emplace(Trim(line.substr(0,eq)),Trim(line.substr(eq+1))).second,"invalid policy field");
    }
    return result;
}
Keys csv(const std::string& s){
    Keys keys;
    std::istringstream in(s);
    for(std::string v;std::getline(in,v,',');){
        v=Trim(v);
        require(!v.empty()&&keys.insert(v).second,"empty or duplicate permission");
    }
    return keys;
}
Rule ruleFor(Fields fields,const std::string& owner,const Ability& wall,bool zone){
    static const Keys allowed{"policy","allow","deny","deny_category","temporary_grant","require"};
    for(auto& kv:fields)
        require(allowed.count(kv.first)||(zone&&(kv.first=="bounds"||kv.first=="map")),"unknown rule "+kv.first);
    Rule r;r.owner=owner;
    auto mode=fields["policy"];
    if(mode=="allow_list")r.policy=Policy::allow_list;
    else if(mode=="deny_external")r.policy=Policy::deny_external;
    else require(mode=="inherit"||(zone&&mode.empty()),"unknown or missing policy");
    r.allow=csv(fields["allow"]);r.deny=csv(fields["deny"]);r.deny_categories=csv(fields["deny_category"]);
    r.grants=csv(fields["temporary_grant"]);r.required=csv(fields["require"]);
    for(auto& category:r.deny_categories)require(category==wall.category,"unknown category "+category);
    require(r.allow.empty()||r.policy==Policy::allow_list,"allow requires allow_list");
    for(auto set:{&r.allow,&r.deny,&r.grants,&r.required})
        for(auto& id:*set)require(id==wall.identity(),"unknown ability "+id);
    require(r.grants.empty()||r.permits(wall),"grant denied by same rule");
    return r;
}
std::array<float,6> bounds(const std::string& s){
    std::array<float,6> out{};
    std::istringstream in(s);
    for(auto& x:out){
        std::string value;
        require(bool(std::getline(in,value,',')),"six coordinates required");
        value=Trim(value);size_t pos=0;x=std::stof(value,&pos);
        require(pos==value.size()&&std::isfinite(x)&&std::abs(x)<=100000,"bad coordinate");
        uint32_t bits;std::memcpy(&bits,&x,4);bits&=~3u;std::memcpy(&x,&bits,4);
    }
    require(in.eof()&&out[0]<out[3]&&out[1]<out[4]&&out[2]<out[5],"invalid bounds");
    return out;
}
Plan prepare(const std::vector<ModScanInfo>& mods,const std::vector<MapPatch>& maps){
    Plan out;
    for(const auto& m:mods){
        auto path=m.dir+"systems.ini";
        if(m.is_service||!FileExistsUtf8(path))continue;
        auto cfg=parse(path);
        if(cfg.empty())continue;
        if(!out.normal){
            auto svc=g_api&&g_api->get_service?static_cast<const YsXSystemV1*>(g_api->get_service("ysx.system",1,nullptr)):nullptr;
            char owner[256]{},category[256]{};
            require(svc&&svc->size>=offsetof(YsXSystemV1,wall_predicates)+sizeof(svc->wall_predicates)&&svc->wall_predicates&&
                svc->wall_predicates(owner,sizeof(owner),category,sizeof(category),&out.normal,&out.temporary),
                "need one wall_run provider");
            out.ability={owner,"system.wall_run",category};
        }
        auto owner=ToLowerAscii(m.id);
        std::map<std::string,std::string> names;
        for(auto& [section,fields]:cfg)if(section.rfind("map.",0)==0){
            auto it=std::find_if(maps.begin(),maps.end(),[&](auto& map){
                return map.is_declarative&&ToLowerAscii(map.mod_id)==owner&&map.stable_key==owner+"/"+section;
            });
            require(it!=maps.end(),"map not registered by "+owner+"/"+section);
            auto name=it->map_name;
            require(name.rfind("mp_mod_",0)==0&&name.size()<=63&&name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")==name.npos,"expected custom scene name");
            auto rule=ruleFor(fields,owner,out.ability,false);
            require(rule.required.empty()||(rule.permits(out.ability)&&!rule.grants.empty()),"required wall_run needs automatic eligibility");
            require(out.scenes.emplace(name,Scene{rule,{}}).second,"duplicate scene");
            names.emplace(section.substr(4),name);
        }
        for(auto& [section,fields]:cfg)if(section.rfind("zone.",0)==0){
            require(section.size()>5,"missing zone name");
            require(names.count(fields["map"])!=0,"zone needs local parent map");
            auto& scene=out.scenes.at(names.at(fields["map"]));
            auto r=ruleFor(fields,owner,out.ability,true);
            require(r.grants.empty()||scene.rule.permits(out.ability),"map overrides zone grant");
            require(r.required.empty()||(scene.rule.permits(out.ability)&&r.permits(out.ability)&&
                (!r.grants.empty()||!scene.rule.grants.empty())),"unsatisfied zone requirement");
            scene.zones.push_back({std::move(r),bounds(fields["bounds"])});
        }
    }
    size_t count=out.scenes.size();
    for(auto& v:out.scenes)count+=v.second.zones.size();
    require(count<=64,"too many wall rules");
    return out;
}

// Bytecode matches the original #scp wrappers. Each exit leaves one boolean
// on the original operand stack, directly before the caller's original JZ.
struct Code {
    std::string& b;
    void byte(uint8_t x){b+=char(x);}
    void u32(uint32_t x){b.append(reinterpret_cast<const char*>(&x),4);}
    void push(uint32_t x){byte(0);byte(4);u32(x);}
    void number(float f){uint32_t v;std::memcpy(&v,&f,4);push(0x80000000u|(v>>2));}
    void pop(int n){byte(1);byte(uint8_t(n));}
    void call(int group,int cmd,int argc){
        byte(0x24);byte(group);byte(cmd);byte(argc);
        if(argc)pop(4*argc);
        byte(9);byte(0);
    }
    size_t branch(int op){byte(op);auto p=b.size();u32(0);return p;}
    void link(size_t p,uint32_t dest){std::memcpy(b.data()+p,&dest,4);}
    void here(size_t p){link(p,uint32_t(b.size()));}
    void jump(uint32_t dest){byte(11);u32(dest);}
    void flag(uint32_t id){push(0x40000000|id);call(0,0,1);}
    void position(){
        for(int i=0;i<3;++i)number(0);
        push(0x40000001);
        for(int n:{-8,-16,-24}){byte(4);u32(uint32_t(n));}
        for(int i=0;i<3;++i)number(0);
        push(0x4ffffffe);byte(0x24);byte(1);byte(74);byte(8);pop(32);
    }
    void zone(const Zone& z,std::vector<size_t>& hits){
        std::vector<size_t> outside;
        for(int i=0;i<6;++i){
            byte(2);u32(uint32_t(-12+4*(i%3)));
            number(z.bounds[i]);byte(i<3?0x17:0x19);
            outside.push_back(branch(15));
        }
        hits.push_back(branch(11));
        for(auto p:outside)here(p);
    }
    void scene(const Scene& s,const Plan& plan,uint32_t resume,uint32_t abort){
        push(0x4ffffffe);call(1,0x44,1);link(branch(15),abort);
        call(3,0x33,0);link(branch(14),abort);
        if(!s.rule.permits(plan.ability)){push(0x40000000);jump(resume);return;}
        std::vector<size_t> deny,grant;
        if(!s.zones.empty()){
            position();
            for(auto& z:s.zones)if(!z.rule.permits(plan.ability))zone(z,deny);
            for(auto& z:s.zones)if(!z.rule.grants.empty())zone(z,grant);
            pop(12);
        }
        flag(s.rule.grants.empty()?plan.normal:plan.temporary);jump(resume);
        if(!grant.empty()){
            for(auto p:grant)here(p);
            pop(12);flag(plan.temporary);jump(resume);
        }
        if(!deny.empty()){
            for(auto p:deny)here(p);
            pop(12);
        }
        push(0x40000000);jump(resume);
    }
};
std::string compile(const Plan& plan,const void* bytes,size_t len){
    require(len>=32&&len<64*1024*1024&&std::memcmp(bytes,"#scp",4)==0,"invalid player script");
    std::string b(static_cast<const char*>(bytes),len);
    std::string probe;Code{probe}.flag(plan.normal);
    std::vector<size_t> sites;
    for(size_t i=0;(i=b.find(probe,i))!=b.npos;i+=probe.size()){
        require(i+probe.size()+5<=len&&b[i+probe.size()]==15,"unexpected ability predicate");
        sites.push_back(i);
    }
    require(sites.size()==20,"unverified player jump layout");
    auto target=[&](size_t site){
        uint32_t result;
        std::memcpy(&result,b.data()+site+probe.size()+1,4);
        require(result<len-6,"jump destination outside script");
        return result;
    };
    // A death or event must not replace the engine's animation with jump_lp.
    // Reuse the action's own stack cleanup. A normal denial still releases.
    const auto resumeJump=target(sites[0]),cleanup=target(sites[1]),release=target(sites[2]);
    require(cleanup+2==resumeJump&&b.compare(cleanup,2,"\x01\x24",2)==0&&
        release<cleanup&&b.compare(release,4,"\x24\x0b\x04\x00",4)==0,"unverified wall cleanup");
    for(size_t i=2;i<sites.size();++i)require(target(sites[i])==release&&sites[i]<release,"mixed wall branches");
    Code code{b};std::map<std::string,uint32_t> names;
    for(auto& kv:plan.scenes){names[kv.first]=uint32_t(b.size());b+=kv.first;b+='\0';}
    for(auto site:sites){
        auto resume=uint32_t(site+probe.size());
        b[site]=char(11);code.link(site+1,uint32_t(b.size()));
        for(auto& [name,scene]:plan.scenes){
            code.push(0xc0000000|names.at(name));code.call(0,0x18,1);
            auto other=code.branch(15);
            code.scene(scene,plan,resume,site==sites.front()?resumeJump:cleanup);code.here(other);
        }
        code.flag(plan.normal);code.jump(resume);
    }
    return b;
}
} // namespace wall_policy
