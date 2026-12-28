#include "road_encounter.h"
#include <algorithm>
#include <fstream>
#include <cmath>
#include <set>
#include <random>
namespace radiata::frontend {
namespace {
void valid(bool ok){if(!ok)throw std::runtime_error("Invalid road population");}
float gap(scene::Vec3 a,scene::Vec3 b){return std::hypot(a[0]-b[0],a[2]-b[2]);}
void readPoint(std::istream& in,scene::Vec3& p){
    for(float& v:p)valid(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<1e6);
}
std::string activityKey(const std::string& graph,unsigned code,unsigned clip){
    valid(code>>10==2&&clip&&clip<=65535);
    constexpr char hex[]="0123456789abcdef";
    auto result=graph+"/event-";
    for(int shift=12;shift>=0;shift-=4)result+=hex[(code>>shift)&15u];
    return result+"/"+std::to_string(clip);
}
}
bool RoadEncounter::available(const FieldProgress& progress)const{
    int minutes=progress.clock[1]*60+progress.clock[2];
    if(flag&&progress.counters.contains(progressKey()))return false;
    return begin<end?(minutes>=begin&&minutes<end):(minutes>=begin||minutes<end);
}
void RoadPopulation::readPlacements(std::istream& in){
    std::string token;unsigned n;
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_ENCOUNTERS_V1"&&n<=4096);
    std::set<std::pair<uint32_t,uint32_t>> unique;
    for(unsigned i=0;i<n;++i){
        Agent a;auto& d=a.data;unsigned count;auto& p=d.pose.position;
        valid(bool(in>>d.map>>d.actor>>d.model>>p[0]>>p[1]>>p[2]>>d.pose.yaw>>d.flag>>d.begin>>d.end
                >>d.music>>d.formation>>count>>d.radius>>d.arena)&&d.actor&&d.model&&d.map&&d.flag<65536&&d.begin<1440&&d.end<=1440&&
              count<=16&&(!count||(d.music&&d.formation))&&unique.emplace(d.map,d.actor).second);
        for(float v:p)valid(std::isfinite(v)&&std::abs(v)<1e6);
        d.enemies.resize(count);
        for(auto& e:d.enemies)valid(bool(in>>e.id>>e.marker>>e.level>>e.model>>e.leader>>e.divisor>>e.chance)&&
              e.id>0&&e.id<=65535&&e.marker>0&&e.leader<=1&&e.divisor&&e.chance<=100);
        agents_.push_back(std::move(a));
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_FLIGHTS_V2"&&n<=agents_.size());
    while(n--){
        unsigned map,actor;
        valid(bool(in>>map>>actor));
        auto it=std::find_if(agents_.begin(),agents_.end(),[&](const auto& a){
            return a.data.map==map&&a.data.actor==actor;
        });
        valid(it!=agents_.end()&&!it->flightStride);
        valid(bool(in>>it->flightStride>>it->patrolRate>>it->arrival)&&
              it->flightStride>0&&it->flightStride<100&&it->patrolRate>0&&
              it->patrolRate<=16&&it->arrival>=0&&it->arrival<1024);
        readPoint(in,it->destination);
        auto& patrol=it->patrol;
        valid(bool(in>>patrol.leash>>patrol.headingStep>>patrol.turnStep>>patrol.duration));
        if(patrol.leash){
            valid(patrol.leash>it->arrival&&patrol.leash<4096&&it->arrival>it->flightStride*it->patrolRate&&
                  patrol.turnStep>0&&patrol.turnStep<=patrol.headingStep&&patrol.headingStep<.286f&&
                  patrol.duration&&patrol.duration<=3600&&it->destination==it->data.pose.position);
        }else valid(!patrol.headingStep&&!patrol.turnStep&&!patrol.duration);
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_DORMANT_V1"&&n<=agents_.size());
    while(n--){
        unsigned map,actor;
        valid(bool(in>>map>>actor));
        auto it=std::find_if(agents_.begin(),agents_.end(),[&](const auto& a){
            return a.data.map==map&&a.data.actor==actor;
        });
        valid(it!=agents_.end()&&!it->dormant);
        it->dormant=true;
    }
}
std::vector<RoadEncounter> RoadPopulation::formations(const std::filesystem::path& path){
    RoadPopulation data;
    std::ifstream in(path);
    data.readPlacements(in);
    std::vector<RoadEncounter> rows;
    for(auto& a:data.agents_)if(!a.dormant&&!a.data.enemies.empty())
        rows.push_back(std::move(a.data));
    return rows;
}
void RoadPopulation::load(const std::filesystem::path& path,const std::filesystem::path& populations,const scene::Scene& scene){
    std::ifstream in(path);std::string token;unsigned n;
    readPlacements(in);
    for(auto& a:agents_){
        const auto& d=a.data;
        a.node=scene.find("Actor/"+std::to_string(d.actor&65535)+":"+std::to_string(d.actor>>16));
        a.graph="cast/"+std::to_string(d.actor)+"/"+std::to_string(d.model);
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_RESIDENTS_V2"&&n<=4096);
    std::map<std::array<unsigned,3>,unsigned> nextStart;
    overrides_.clear();
    while(n--){
        Resident r;unsigned actor,code,clip,count;
        valid(bool(in>>r.map>>actor>>r.model>>r.begin>>r.end)&&r.map&&actor&&r.model&&
              r.begin<r.end&&r.end<=86400);
        readPoint(in,r.pose.position);
        valid(bool(in>>r.pose.yaw>>code>>clip>>count>>r.guard)&&r.guard<8192&&std::isfinite(r.pose.yaw)&&
              ((!code&&!clip)||(code>>10==2&&clip&&clip<=65535&&!count))&&count<=1024&&count!=1);
        // A guarded schedule can replace the ordinary one on the same
        // map. Within a single assignment shifts must remain disjoint.
        auto& end=nextStart[{r.map,actor,r.guard}];
        valid(r.begin>=end);
        end=r.end;
        r.node=scene.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16));
        r.graph="cast/"+std::to_string(actor)+"/"+std::to_string(r.model);
        if(code)r.activity=activityKey(r.graph,code,clip);
        for(unsigned i=0;i<count;++i){
            scene::Vec3 p;readPoint(in,p);
            float distance=i?gap(p,r.path.back()):0;
            r.distances.push_back(i?r.distances.back()+distance:0);
            r.path.push_back(p);
        }
        valid(!count||r.distances.back()>0);
        if(r.guard){
            valid(!r.begin&&r.end==86400);
            overrides_.push_back(residents_.size());
        }
        residents_.push_back(std::move(r));
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_LEADS_V1"&&n<=residents_.size());
    while(n--){
        unsigned job,code,clip,hold;
        valid(bool(in>>job>>code>>clip)&&job<residents_.size());
        auto& r=residents_[job];
        valid(!r.guard&&r.path.empty()&&r.lead.empty());
        r.lead=activityKey(r.graph,code,clip);
        readPoint(in,r.leadPose.position);
        valid(bool(in>>r.leadPose.yaw>>hold)&&std::isfinite(r.leadPose.yaw)&&hold<=1&&(!hold||!r.activity.empty()));
        r.hold=hold!=0;
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_CYCLES_V1"&&n<=residents_.size());
    while(n--){
        unsigned job,code,work,start,other,finish;
        valid(bool(in>>job>>code>>work)&&job<residents_.size());
        auto& r=residents_[job];
        valid(!r.cycle&&!r.hold&&r.activity==activityKey(r.graph,code,work));
        auto& c=r.cycle.emplace();
        valid(bool(in>>c.minimum[0]>>c.range[0]>>start>>other>>c.minimum[2]>>c.range[2]>>finish));
        for(unsigned index:{0u,2u})valid(c.minimum[index]&&c.minimum[index]<256&&c.range[index]&&c.range[index]<256);
        c.clips={r.activity,activityKey(r.graph,code,start),activityKey(r.graph,code,other),activityKey(r.graph,code,finish)};
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_TOOLS_V1"&&n<=2*residents_.size());
    std::map<size_t,unsigned> owners;
    while(n--){
        unsigned job,actor;
        Resident::Tool tool;
        valid(bool(in>>job>>actor>>tool.model>>token)&&job<residents_.size()&&actor&&tool.model);
        auto& resident=residents_[job];
        auto prefix=scene.nodes[resident.node].name+"/Model/"+std::to_string(resident.model)+"/";
        valid(token.starts_with(prefix)&&resident.tools.size()<2);
        tool.mount=scene.find(token);
        tool.node=scene.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16));
        scene.find(scene.nodes[tool.node].name+"/Model/"+std::to_string(tool.model));
        valid(tool.node!=resident.node&&owners.emplace(tool.node,resident.node).first->second==resident.node);
        valid(std::none_of(resident.tools.begin(),resident.tools.end(),[&](auto& t){return t.node==tool.node;}));
        readPoint(in,tool.position);readPoint(in,tool.rotation);
        resident.tools.push_back(tool);
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_PROPS_V1"&&n<=residents_.size());
    std::map<std::pair<unsigned,size_t>,size_t> locals;
    while(n--){
        unsigned job,count,loop,code,bridge,carry;
        valid(bool(in>>job)&&job<residents_.size());
        auto& r=residents_[job];
        valid(!r.props&&!r.cycle);
        auto& track=r.props.emplace();
        valid(bool(in>>track.blend[0]>>track.blend[1]>>track.blend[2]>>loop>>code>>bridge>>carry>>count)
              &&loop<=1&&count&&count<=1024&&(!bridge||!r.lead.empty())&&bool(carry)==!r.path.empty());
        for(float blend:track.blend)valid(blend>=0&&blend<=65535);
        track.loop=loop!=0;
        if(bridge)track.bridge=activityKey(r.graph,code,bridge);
        if(carry)r.activity=activityKey(r.graph,code,carry);
        auto prefix=scene.nodes[r.node].name+"/Model/"+std::to_string(r.model)+"/";
        while(count--){
            Resident::PropCue cue;
            auto& tool=cue.tool;
            unsigned phase,actor,mode;int marker;
            valid(bool(in>>phase>>marker>>cue.frame>>actor>>tool.model>>mode>>token)&&
                  phase<=2&&(phase||!r.lead.empty())&&(phase!=1||bridge)&&actor&&tool.model&&mode<=5&&
                  ((marker==0&&(cue.frame==-1||cue.frame==0))||(marker!=0&&marker>=-1&&cue.frame>=0&&cue.frame<=65535)));
            cue.mode=Resident::PropCue::Mode(mode);
            auto& cues=track.cues[phase];
            valid(cues.empty()||cues.back().frame<=cue.frame);
            if(mode>=1&&mode<=3){
                valid(token.starts_with(prefix)||token.starts_with("Map/"+std::to_string(r.map)+"/"));
                tool.mount=scene.find(token);
            }else valid(token=="-");
            tool.node=scene.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16));
            scene.find(scene.nodes[tool.node].name+"/Model/"+std::to_string(tool.model));
            valid(tool.node!=r.node&&!owners.contains(tool.node)&&
                  locals.emplace(std::pair{r.map,tool.node},r.node).first->second==r.node);
            valid(std::none_of(r.tools.begin(),r.tools.end(),[&](auto& t){return t.node==tool.node;}));
            readPoint(in,tool.position);readPoint(in,tool.rotation);
            auto instance=std::find_if(track.instances.begin(),track.instances.end(),
                                       [&](auto& t){return t.node==tool.node;});
            if(instance==track.instances.end())track.instances.push_back(tool);
            else valid(instance->model==tool.model);
            cues.push_back(cue);
        }
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_PARENTS_V1"&&n<=residents_.size());
    while(n--){
        unsigned job;
        valid(bool(in>>job>>token)&&job<residents_.size());
        auto& r=residents_[job];
        r.localAnchor=token.starts_with("local:");
        if(r.localAnchor)token.erase(0,6);
        valid(!r.anchor&&r.path.empty()&&token.starts_with("Map/"+std::to_string(r.map)+"/"));
        r.anchor=scene.find(token);
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_PLACEMENTS_V1"&&n<=4096);
    while(n--){
        WorkProp p;
        unsigned actor;
        valid(bool(in>>p.map>>actor>>p.tool.model>>token>>p.world)&&p.map&&actor&&p.tool.model);
        if(token!="-"){
            valid(token.starts_with("Map/"+std::to_string(p.map)+"/"));
            p.mount=scene.find(token);
        }else valid(!p.world);
        p.tool.node=scene.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16));
        scene.find(scene.nodes[p.tool.node].name+"/Model/"+std::to_string(p.tool.model));
        valid(!owners.contains(p.tool.node));
        readPoint(in,p.tool.position);readPoint(in,p.tool.rotation);
        workProps_.push_back(p);
    }
    valid(bool(in>>token>>n)&&token=="RADIATA_ROAD_EXCLUSIONS_V1"&&n<=4096);
    exclusions_.clear();
    std::set<std::pair<unsigned,unsigned>> tested;
    while(n--){
        unsigned actor,flag,value;
        valid(bool(in>>actor>>flag>>value)&&actor&&actor<=65535&&flag&&flag<8192&&value<=1&&
              tested.emplace(actor,flag).second);
        const auto node=scene.find("Actor/"+std::to_string(actor)+":0");
        valid(std::any_of(residents_.begin(),residents_.end(),[&](const auto& r){return r.node==node&&!r.guard;}));
        exclusions_.push_back({node,flag,value});
    }
    valid(!(in>>token));
    std::ifstream pop(populations);
    valid(bool(pop>>token>>n)&&token=="RADIATA_ROAD_POPULATIONS_V1"&&n<=256);
    while(n--){
        unsigned shuffle,refill,count;Pool pool;
        // A fixed, fully occupied pool has no random choice (e.g. Dova 470).
        valid(bool(pop>>pool.id>>shuffle>>refill>>count>>pool.active)&&count&&count<=256&&
              pool.active&&pool.active<=count&&(shuffle==1||(!shuffle&&pool.active==count))&&!refill);
        pool.options.resize(count);
        for(auto& f:pool.options)valid(bool(pop>>f)&&f&&f<=65535);
        pools_.push_back(std::move(pool));
    }
    valid(!(pop>>token));
}
void RoadPopulation::Resident::cycleMotion(scene::AnimationController& anim,uint64_t tick){
    auto& c=*cycle;
    auto i=c.next;
    scene::MotionRequest request;
    request.repeats=int(c.minimum[i]+(c.range[i]>1?c.draw()%c.range[i]:0))-1;
    anim.requestMotion(tick,c.clips[i],request);
    c.next=(i+1)%c.clips.size();
}
void RoadPopulation::Resident::advanceProps(scene::AnimationController& anim,uint64_t tick,bool start){
    auto& track=*props;
    const auto& cues=track.cues[leading?(track.bridging?1:0):2];
    const float frame=anim.animationTime(node,tick);
    if(start)track.next=0;
    else if(frame<track.previous&&track.loop&&!leading){
        // The script jumps back to the motion, not the placement block.
        track.next=0;
        while(track.next<cues.size()&&cues[track.next].frame<0)++track.next;
    }
    track.previous=frame;
    while(track.next<cues.size()){
        const auto& cue=cues[track.next];
        if(cue.frame>=0&&cue.frame>frame)break;
        const auto& t=cue.tool;
        if(cue.mode==PropCue::Release){
            anim.enable(tick,t.node,false);
            anim.attach(tick,t.node,std::nullopt,false);
        }else{
            // A detach-and-reparent pair is one atomic handoff at the
            // marker pose. Keep world space until another local override.
            const bool preserve=cue.mode==PropCue::Handoff||cue.mode==PropCue::Drop;
            const bool detached=cue.mode==PropCue::World||cue.mode==PropCue::Drop;
            anim.attach(tick,t.node,detached?std::nullopt:std::optional(t.mount),preserve);
            if(!preserve){
                anim.position(tick,t.node,t.position);
                anim.rotation(tick,t.node,t.rotation);
            }
            anim.enable(tick,t.node,cue.mode!=PropCue::Hidden);
        }
        ++track.next;
    }
}
void RoadPopulation::WorkProp::place(scene::AnimationController& anim,uint64_t tick){
    anim.selectModel(tick,tool.node,tool.model);
    anim.attach(tick,tool.node,world?std::nullopt:mount,false);
    anim.position(tick,tool.node,tool.position);
    anim.rotation(tick,tool.node,tool.rotation);
    if(world)anim.attach(tick,tool.node,mount,true);
    anim.enable(tick,tool.node,true);
    active=true;
}
void RoadPopulation::Resident::place(scene::AnimationController& anim,uint64_t tick,const scene::FieldEntry& entry){
    if(anchor)anim.attach(tick,node,localAnchor?anchor:std::nullopt,false);
    anim.position(tick,node,entry.position);anim.rotation(tick,node,{0,entry.yaw,0});
    if(anchor&&!localAnchor)anim.attach(tick,node,anchor,true);
}
void RoadPopulation::Resident::settle(scene::AnimationController& anim,uint64_t tick){
    leading=false;
    place(anim,tick,pose);
    if(cycle){
        cycle->draw.seed(unsigned(node)^unsigned(tick));cycle->next=0;
        cycleMotion(anim,tick);
    }else if(activity.empty())anim.requestMotionState(tick,graph,{path.empty()?"idle":"walk",true});
    else{
        scene::MotionRequest motion;motion.repeats=(hold||(props&&!props->loop))?0:-1;
        if(props)motion.blend=props->blend[2];
        anim.requestMotion(tick,activity,motion);
    }
    if(props)advanceProps(anim,tick,true);
}
void RoadPopulation::Resident::leave(scene::AnimationController& anim,uint64_t tick){
    auto release=[&](const auto& instances){
        for(const auto& tool:instances){
            anim.enable(tick,tool.node,false);
            anim.attach(tick,tool.node,std::nullopt,false);
        }
    };
    release(tools);
    if(props)release(props->instances);
    if(anchor)anim.attach(tick,node,std::nullopt,false);
    anim.enable(tick,node,false);
    active=leading=false;
}
void RoadPopulation::HomeFlight::start(float heading){
    // A private stream leaves the encounter lottery and combat draws alone.
    draw.seed(seed);
    yaw=heading;
    phase=Phase::Hover;
    remaining=0;
}
bool RoadPopulation::HomeFlight::glide(const scene::Vec3& position,const scene::Vec3& home,float arrival){
    const auto distance=std::hypot(gap(position,home),position[1]-home[1]);
    auto faceHome=[&]{return std::atan2(home[0]-position[0],home[2]-position[2]);};
    if(phase==Phase::Return){
        if(distance>arrival){yaw=faceHome();return true;}
        phase=Phase::Hover;remaining=0;
    }
    if(phase==Phase::Glide){
        if(distance<=leash&&remaining){--remaining;return true;}
        phase=Phase::Hover;remaining=draw()%duration;
    }
    if(phase==Phase::Hover){
        if(remaining){--remaining;return false;}
        if(distance>leash){
            phase=Phase::TurnHome;goal=faceHome();
        }else{
            // Group 7 gait 12 turn switch: positive then negative offsets,
            // excluding both straight ahead and the exact half turn.
            const auto choice=draw()%22;
            goal=yaw+float(choice%11+1)*(choice<11?headingStep:-headingStep);
            phase=Phase::Aim;
        }
    }
    const float diff=std::remainder(goal-yaw,6.28318530718f);
    yaw=std::remainder(yaw+std::clamp(diff,-turnStep,turnStep),6.28318530718f);
    if(std::abs(diff)<=turnStep+.000001f){
        if(phase==Phase::TurnHome)phase=Phase::Return;
        else{phase=Phase::Glide;remaining=draw()%duration;}
    }
    return false;
}
void RoadPopulation::enter(scene::AnimationController& anim,uint64_t tick,const scene::FieldMesh& mesh,FieldProgress& state,scene::Vec3 player){
    for(const auto& pool:pools_){
        auto& seed=state.counters[0x50000000u|pool.id];
        if(!seed)seed=std::random_device{}()|1;
        std::mt19937 random(seed);
        std::set<unsigned> active;
        for(unsigned j=0;j<pool.active;++j){
            size_t idx=random()%pool.options.size();
            while(!active.insert(pool.options[idx]).second)idx=(idx+1)%pool.options.size();
        }
        for(auto flag:pool.options)if(!active.contains(flag))state.counters[0x45000000u|flag]=1;
        for(auto& a:agents_)if(a.patrol.leash&&active.contains(a.data.flag))
            a.patrol.seed=seed^(a.data.flag*0x9e3779b9u);
    }
    for(auto& a:agents_){
        if(a.active)anim.enable(tick,a.node,false);
        a.active=a.eligible=false;
    }
    for(auto& r:residents_)if(r.active)r.leave(anim,tick);
    for(auto& p:workProps_)if(p.active){
        anim.enable(tick,p.tool.node,false);
        anim.attach(tick,p.tool.node,std::nullopt,false);
        p.active=false;
    }
    for(auto& p:workProps_)if(p.map==mesh.map())p.place(anim,tick);
    lastSecond_=-1;
    schedule(anim,tick,mesh,state,player);
}
bool RoadPopulation::Exclusion::matches(const FieldProgress& state)const{
    const auto it=state.counters.find(FieldProgress::storyKey(flag));
    if(it!=state.counters.end())return it->second==value;
    // Saves from before the 501/1 flag was exported still retain both
    // departure milestones, even after arrival. An explicit clear wins.
    const bool departed=flag==4757&&state.counters.contains(FieldProgress::storyKey(241))&&
                                    state.counters.contains(FieldProgress::storyKey(242));
    return unsigned(departed)==value;
}
RoadPopulation::Assignment RoadPopulation::assignment(size_t node,uint32_t map,const FieldProgress& state)const{
    for(auto i:overrides_){
        const auto& r=residents_[i];
        if(r.node!=node)continue;
        auto it=state.counters.find(FieldProgress::storyKey(r.guard));
        if(it!=state.counters.end()&&it->second)
            return r.map==map?Assignment::Override:Assignment::Elsewhere;
    }
    for(const auto& gate:exclusions_)if(gate.node==node&&gate.matches(state))return Assignment::Elsewhere;
    return Assignment::Normal;
}
void RoadPopulation::schedule(scene::AnimationController& anim,uint64_t tick,const scene::FieldMesh& mesh,const FieldProgress& state,scene::Vec3 player){
    const auto map=mesh.map();
    const auto& clock=state.clock;
    const int seconds=(clock[1]*60+clock[2])*60+clock[3];
    // The motion clock can finish even with a paused field clock (dialogue).
    for(auto& r:residents_)if(r.active){
        if(r.props)r.advanceProps(anim,tick);
        if((r.leading||r.cycle)&&anim.motionComplete(r.node,tick)){
            if(r.leading&&r.props&&!r.props->bridge.empty()&&!r.props->bridging){
                auto& track=*r.props;
                track.bridging=true;
                r.place(anim,tick,r.pose);
                scene::MotionRequest motion;
                motion.blend=track.blend[1];
                anim.requestMotion(tick,track.bridge,motion);
                r.advanceProps(anim,tick,true);
            }else if(r.leading)r.settle(anim,tick);
            else r.cycleMotion(anim,tick);
        }
    }
    // A story change can happen while the clock is stopped. Reevaluate
    // on that tick so the actor and its talk/kick target change together.
    bool changed=false;
    for(auto& gate:exclusions_){
        const bool now=gate.matches(state);
        changed|=gate.active!=now;
        gate.active=now;
    }
    if(seconds==lastSecond_&&!changed)return;
    const bool consecutive=lastSecond_>=0&&(lastSecond_+1)%86400==seconds;
    lastSecond_=seconds;
    // Refresh availability on a change of shift only. Do not re-roll the
    // RCP selection or respawn a rejected actor as Jack walks away from it.
    for(auto& a:agents_){
        const auto& d=a.data;
        // Winning a population draw cannot make a skipped map task execute.
        if(d.map!=map||a.dormant)continue;
        bool eligible=d.available(state);
        if(eligible==a.eligible)continue;
        a.eligible=eligible;
        if(!eligible){
            if(a.active)anim.enable(tick,a.node,false);
            a.active=false;
            continue;
        }
        if(d.radius&&std::hypot(gap(d.pose.position,player),d.pose.position[1]-player[1])<=d.radius)continue;
        a.position=d.pose.position;a.active=true;a.running=false;a.fleeStart=0;
        // Keep EVD's raw exclusion vector above. A ground encounter needs
        // a supported pose before testing vertical pursuit range, not just
        // after its first step. Do not project flyers or off-mesh scenery.
        if(!a.flightStride&&!d.enemies.empty()&&mesh.contains(a.position))
            a.position=mesh.move(a.position,{});
        anim.selectModel(tick,a.node,d.model);anim.enable(tick,a.node,true);
        anim.position(tick,a.node,a.position);anim.rotation(tick,a.node,{0,d.pose.yaw,0});
        if(a.flightStride){
            scene::MotionRequest flight;flight.repeats=-1;
            if(a.patrol.leash)a.patrol.start(d.pose.yaw);
            else flight.speed=a.patrolRate;
            anim.requestMotion(tick,a.graph+(a.patrol.leash?"/base/151":"/base/153"),flight);
        }else anim.requestMotionState(tick,a.graph,{"idle",true});
    }
    const auto now=uint32_t(seconds);
    // Release expired jobs before enabling the next one; they can reuse the
    // same model, including across a midnight wrap or a backwards time jump.
    auto onDuty=[&](const Resident& r){
        if(r.map!=map||now<r.begin||now>=r.end)return false;
        if(!r.guard)return assignment(r.node,map,state)==Assignment::Normal;
        auto it=state.counters.find(FieldProgress::storyKey(r.guard));
        return it!=state.counters.end()&&it->second!=0;
    };
    for(auto& r:residents_)if(r.active&&!onDuty(r)){
        r.leave(anim,tick);
        if(r.props)for(const auto& tool:r.props->instances)
            for(auto& p:workProps_)if(p.active&&p.tool.node==tool.node)p.place(anim,tick);
    }
    for(auto& r:residents_){
        if(!onDuty(r))continue;
        if(!r.active){
            anim.selectModel(tick,r.node,r.model);anim.enable(tick,r.node,true);
            if(r.props){
                r.props->bridging=false;
                for(const auto& tool:r.props->instances){
                    const bool placed=std::any_of(workProps_.begin(),workProps_.end(),
                        [&](const auto& p){return p.active&&p.tool.node==tool.node;});
                    if(!placed){
                        anim.selectModel(tick,tool.node,tool.model);
                        anim.enable(tick,tool.node,false);
                    }
                }
            }
            // The task's first clip runs only when its start edge is
            // crossed. Mid-shift loads and clock jumps enter the loop.
            if(consecutive&&now==r.begin&&!r.lead.empty()){
                r.leading=true;
                r.place(anim,tick,r.leadPose);
                scene::MotionRequest motion;
                if(r.props)motion.blend=r.props->blend[0];
                anim.requestMotion(tick,r.lead,motion);
                if(r.props)r.advanceProps(anim,tick,true);
            }else r.settle(anim,tick);
            r.active=true;
            for(const auto& tool:r.tools){
                anim.selectModel(tick,tool.node,tool.model);
                anim.attach(tick,tool.node,tool.mount,false);
                anim.position(tick,tool.node,tool.position);
                anim.rotation(tick,tool.node,tool.rotation);
                anim.enable(tick,tool.node,true);
            }
        }
        if(r.path.empty())continue;
        // Seek by accumulated distance, not by waypoint index. Entering the
        // map halfway through an itinerary starts halfway along its route.
        const float distance=r.distances.back()*float(now-r.begin)/float(r.end-r.begin);
        auto next=std::upper_bound(r.distances.begin(),r.distances.end(),distance);
        if(next==r.distances.end())continue;
        size_t i=next-r.distances.begin();
        const auto& a=r.path[i-1];const auto& b=r.path[i];
        const float phase=(distance-r.distances[i-1])/(*next-r.distances[i-1]);
        scene::Vec3 p{};
        for(int j=0;j<3;++j)p[j]=a[j]+(b[j]-a[j])*phase;
        anim.position(tick,r.node,p);anim.rotation(tick,r.node,{0,std::atan2(b[0]-a[0],b[2]-a[2]),0});
    }
}
void RoadPopulation::bindResponses(const FieldKick::Responses& responses){
    for(const auto& [key,response]:responses){
        auto it=std::find_if(agents_.begin(),agents_.end(),[&](auto& a){
            return a.data.map==key.first&&a.data.actor==key.second;
        });
        valid(it!=agents_.end()&&it->data.enemies.empty()&&!it->flightStride);
        it->response=response;
    }
}
uint32_t RoadPopulation::kickTarget(scene::Vec3 p,float yaw)const{
    const auto dx=std::sin(yaw),dz=std::cos(yaw);
    float best=67;uint32_t actor=0;
    for(const auto& a:agents_)if(a.active&&a.response.range&&std::abs(a.position[1]-p[1])<=100){
        const auto x=a.position[0]-p[0],z=a.position[2]-p[2];
        const float d=std::hypot(x-dx*55,z-dz*55);
        if(d<best&&x*dx+z*dz>=0){best=d;actor=a.data.actor;}
    }
    return actor;
}
void RoadPopulation::react(scene::AnimationController& anim,uint64_t tick,uint32_t actor,scene::Vec3 p,float yaw){
    for(auto& a:agents_)if(a.active&&a.data.actor==actor&&a.response.range){
        a.fleeStart=tick;a.returning=false;
        a.fleeYaw=gap(a.position,p)>1?std::atan2(a.position[0]-p[0],a.position[2]-p[2]):yaw;
        scene::MotionStateRequest run{"run",true};
        run.extractTranslation=true;run.speed=a.response.speed;
        anim.requestMotionState(tick,a.graph,run);
        anim.rotation(tick,a.node,{0,a.fleeYaw,0});
        return;
    }
}
void RoadPopulation::retire(scene::AnimationController& anim,uint64_t tick,const RoadEncounter& e){
    for(auto& a:agents_)if(a.active&&(e.flag?a.data.flag==e.flag:&a.data==&e)){
        anim.enable(tick,a.node,false);a.active=false;
    }
}
const RoadEncounter* RoadPopulation::advance(scene::AnimationController& anim,uint64_t tick,const scene::FieldMesh& mesh,
                                            const FieldProgress& state,const scene::Vec3& player,bool engage,float facingYaw){
    schedule(anim,tick,mesh,state,player);
    auto contact=[&](Agent& a){
        const auto toward=std::atan2(player[0]-a.position[0],player[2]-a.position[2]);
        a.data.rearAngle=std::abs(std::remainder(toward-facingYaw,6.283185307f))*57.2957795f;
        return &a.data;
    };
    for(auto& a:agents_)if(a.active){
        if(a.fleeStart){
            const auto origin=a.data.pose.position;
            const float distance=gap(a.position,origin);
            if(distance>=a.response.range||tick-a.fleeStart>240)a.returning=true;
            if((a.returning&&distance<=a.response.returnRange)||tick-a.fleeStart>480){
                anim.requestMotionState(tick,a.graph,{"idle",true});a.fleeStart=0;
                continue;
            }
            const auto stride=anim.extractedTranslation(a.node);
            const float step=std::hypot(stride[0],stride[2]);
            if(a.returning)a.fleeYaw=std::atan2(origin[0]-a.position[0],origin[2]-a.position[2]);
            const auto next=mesh.move(a.position,{std::sin(a.fleeYaw)*step,0,std::cos(a.fleeYaw)*step});
            if(step>.01f&&gap(a.position,next)<step*.1f)a.returning=true;
            a.position=next;
            anim.position(tick,a.node,next);anim.rotation(tick,a.node,{0,a.fleeYaw,0});
            continue;
        }
        const auto d=gap(player,a.position);
        if(a.flightStride){
            // Airborne roots are deliberately above or entirely outside
            // the walking mesh. Descend on approach; never snap to a floor.
            const float space=std::hypot(d,player[1]-a.position[1]);
            bool pursue=engage&&!a.data.enemies.empty()&&space<flightDetection;
            if(pursue&&space<80)return contact(a);
            auto& patrol=a.patrol;
            if(patrol.leash&&pursue){
                // Loss of contact should not leave a flyer stranded at
                // ground level. Reacquire its actual 3D home before roaming.
                patrol.phase=HomeFlight::Phase::TurnHome;
                patrol.goal=std::atan2(a.destination[0]-a.position[0],a.destination[2]-a.position[2]);
            }
            const bool glide=pursue||!patrol.leash||patrol.glide(a.position,a.destination,a.arrival);
            if((patrol.leash?glide:pursue)!=a.running){
                a.running=patrol.leash?glide:pursue;
                scene::MotionRequest flight;flight.repeats=-1;flight.blend=4;
                if(!pursue&&glide)flight.speed=a.patrolRate;
                anim.requestMotion(tick,a.graph+(glide?"/base/153":"/base/151"),flight);
            }
            if(patrol.leash&&!pursue){
                anim.rotation(tick,a.node,{0,patrol.yaw,0});
                if(!glide)continue;
                if(patrol.phase==HomeFlight::Phase::Glide){
                    const float step=a.flightStride*a.patrolRate;
                    a.position[0]+=std::sin(patrol.yaw)*step;
                    a.position[2]+=std::cos(patrol.yaw)*step;
                    anim.position(tick,a.node,a.position);
                    continue;
                }
            }
            const auto& target=pursue?player:a.destination;
            const float distance=std::hypot(gap(target,a.position),target[1]-a.position[1]);
            float rate=pursue?1.f:a.patrolRate;
            if(!patrol.leash&&!pursue&&distance<=a.arrival){
                // The task restarts each crossing at its off-map source.
                a.position=a.data.pose.position;
            }else if(distance>0){
                float yaw=std::atan2(target[0]-a.position[0],target[2]-a.position[2]);
                patrol.yaw=yaw;
                anim.rotation(tick,a.node,{0,yaw,0});
                const float scale=std::min(1.f,a.flightStride*rate/distance);
                for(int j=0;j<3;++j)a.position[j]+=(target[j]-a.position[j])*scale;
            }
            anim.position(tick,a.node,a.position);
            continue;
        }
        if(a.data.enemies.empty())continue;
        const bool level=std::abs(a.position[1]-player[1])<100;
        if(engage&&level&&d<80)return contact(a);
        bool run=engage&&level&&d<410&&gap(player,a.data.pose.position)<760&&mesh.contains(a.position);
        if(run!=a.running){
            a.running=run;
            scene::MotionStateRequest gait{run?"run":"idle"};gait.extractTranslation=run;
            anim.requestMotionState(tick,a.graph,gait);
        }
        if(run){
            const float yaw=std::atan2(player[0]-a.position[0],player[2]-a.position[2]);
            const auto stride=anim.extractedTranslation(a.node);
            const float step=std::hypot(stride[0],stride[2]);
            a.position=mesh.move(a.position,{std::sin(yaw)*step,0,std::cos(yaw)*step});
            anim.position(tick,a.node,a.position);anim.rotation(tick,a.node,{0,yaw,0});
        }
    }
    return nullptr;
}
}
