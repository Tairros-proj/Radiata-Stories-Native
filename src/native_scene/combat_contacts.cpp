#include "combat_contacts.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <set>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void vectorValid(const Vec3& v){for(float x:v)require(std::isfinite(x)&&std::abs(x)<=1e8f,"Invalid contact vector");}
void radiusValid(float r){require(std::isfinite(r)&&r>=0&&r<=1e9f,"Invalid contact radius");}
void affine(const Matrix& m){
    for(float x:m)require(std::isfinite(x)&&std::abs(x)<=1e8f,"Invalid contact matrix");
    require(m[3]==0&&m[7]==0&&m[11]==0&&m[15]==1,"Non-affine contact matrix");
}
float radiusScale(const Matrix& m){
    affine(m);float scale=0;
    // 1b79d0..7a08 calls VU0:7f0. Source +90 is the transpose of
    // our row-vector matrix: componentwise squared sums of source vectors
    // 12/13/14 are native basis-row squared lengths. This is the source's
    // max-row policy even for shear, not an invented singular-value bound.
    for(size_t row=0;row<3;++row){const auto i=4*row;
        const float square=(m[i]*m[i]+m[i+1]*m[i+1])+m[i+2]*m[i+2];
        require(std::isfinite(square),"Contact scale overflow");scale=std::max(scale,std::sqrt(square));}
    return scale;
}
Vec3 point(const Vec3& v,const Matrix& m){Vec3 r{};
    for(size_t i=0;i<3;++i)r[i]=((v[0]*m[i]+v[1]*m[4+i])+v[2]*m[8+i])+m[12+i];
    vectorValid(r);return r;
}
bool sphere(const Vec3& a,float ar,const Vec3& b,float br){
    const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2],r=ar+br;
    // 1b7570 subtracts radius squared before adding the Z term.
    const float residual=((x*x+y*y)-r*r)+z*z;
    require(std::isfinite(residual),"Contact distance overflow");return residual<=0;
}
uint32_t number(std::istream& in,uint32_t maximum){uint64_t v=0;in>>std::ws;
    require(in.peek()!='-'&&bool(in>>v)&&v<=maximum,"Invalid contact integer");return uint32_t(v);}
int32_t index(std::istream& in,int32_t maximum){int64_t v=0;require(bool(in>>v)&&v>=-1&&v<maximum,"Invalid contact index");return int32_t(v);}
std::string name(std::istream& in){std::string s;require(bool(in>>std::quoted(s))&&!s.empty()&&s.size()<=4096&&
    s.find('\0')==std::string::npos,"Invalid contact name");return s;}
Vec3 vectorRead(std::istream& in){Vec3 v{};require(bool(in>>v[0]>>v[1]>>v[2]),"Truncated contact vector");vectorValid(v);return v;}
float radiusRead(std::istream& in){float r=0;require(bool(in>>r),"Truncated contact radius");radiusValid(r);return r;}
std::vector<CombatContactActorGeometry> read(const Scene& scene,const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Contact catalog exceeds budget");
    std::ifstream in(path);require(name(in)=="RADIATA_COMBAT_CONTACTS_V1","Invalid contact catalog");
    const auto count=number(in,1024);require(count>0,"Empty contact catalog");
    std::vector<CombatContactActorGeometry> result;size_t totalOwners=0,totalShapes=0;
    for(uint32_t i=0;i<count;++i){CombatContactActorGeometry a;a.actor=number(in,0xffffff);a.model=number(in,255);
        a.modelRoot=scene.find(name(in));const auto owners=number(in,4096),shapes=number(in,16384);
        require(owners&&shapes&&totalOwners+owners<=65536&&totalShapes+shapes<=65536,"Contact table budget exceeded");
        totalOwners+=owners;totalShapes+=shapes;
        for(uint32_t j=0;j<owners;++j){CombatContactOwner o;o.node=scene.find(name(in));o.flags=uint8_t(number(in,255));
            o.subtreeMask=uint8_t(number(in,255));o.siblingEnd=number(in,1)!=0;o.child=index(in,int32_t(owners));
            o.firstShape=index(in,int32_t(shapes));o.broadCenter=vectorRead(in);o.broadRadius=radiusRead(in);a.owners.push_back(o);}
        for(uint32_t j=0;j<shapes;++j){CombatContactShape s;s.flags=number(in,UINT32_MAX);s.center=vectorRead(in);s.radius=radiusRead(in);a.shapes.push_back(s);}
        result.push_back(std::move(a));}
    std::string tail;require(!(in>>tail),"Trailing contact data");return result;
}
bool descendant(const Scene& s,size_t node,size_t root){
    for(size_t i=0;i<=s.nodes.size();++i){require(node<s.nodes.size(),"Invalid contact bone hierarchy");if(node==root)return true;
        const auto parent=s.nodes[node].parent;if(parent<0)return false;node=size_t(parent);}
    throw std::runtime_error("Cyclic contact bone hierarchy");
}
void actorValid(const Scene& scene,const CombatContactActorGeometry& a){
    require(a.actor&&a.actor<=0xffffff&&a.model&&a.model<=255&&a.modelRoot<scene.nodes.size(),"Invalid contact actor identity");
    require(!a.owners.empty()&&a.owners.size()<=4096&&!a.shapes.empty()&&a.shapes.size()<=16384,"Invalid contact geometry tables");
    for(const auto& s:a.shapes){require((s.flags&15)==1,"Untranslated contact primitive");vectorValid(s.center);radiusValid(s.radius);}
    std::set<size_t> visited;
    std::function<void(size_t,size_t)> visit=[&](size_t i,size_t depth){
        require(i<a.owners.size()&&depth<=32&&visited.insert(i).second,"Invalid contact owner tree");const auto& o=a.owners[i];
        require(o.node<scene.nodes.size()&&descendant(scene,o.node,a.modelRoot),"Contact owner outside selected model");
        vectorValid(o.broadCenter);radiusValid(o.broadRadius);
        require(o.firstShape>=-1&&o.firstShape<int64_t(a.shapes.size())&&o.child>=-1&&o.child<int64_t(a.owners.size()),"Invalid contact owner index");
        if(o.firstShape>=0){size_t shape=size_t(o.firstShape);while(true){require(shape<a.shapes.size(),"Unterminated contact shape chain");
            if(a.shapes[shape++].flags&32)break;}}
        if(o.child>=0){size_t child=size_t(o.child);while(true){visit(child,depth+1);if(a.owners[child++].siblingEnd)break;}}
    };visit(0,0);require(visited.size()==a.owners.size(),"Unreachable contact owner");
}
}
CombatContactGeometry::CombatContactGeometry(const Scene& s,std::vector<CombatContactActorGeometry> actors):nodes_(s.nodes.size()){
    require(!actors.empty()&&actors.size()<=1024,"Invalid contact actor count");size_t owners=0,shapes=0;
    for(auto& a:actors){actorValid(s,a);owners+=a.owners.size();shapes+=a.shapes.size();
        require(owners<=65536&&shapes<=65536,"Contact geometry budget exceeded");
        require(actors_.emplace(a.actor,std::move(a)).second,"Duplicate contact actor");}
}
CombatContactGeometry::CombatContactGeometry(const Scene& s,const std::filesystem::path& p):CombatContactGeometry(s,read(s,p)){}
bool CombatContactGeometry::hasActor(uint32_t actor,uint32_t model)const{const auto i=actors_.find(actor);return i!=actors_.end()&&i->second.model==model;}
std::vector<CombatContactPosedOwner> CombatContactGeometry::posedOwners(const Frame& frame,uint32_t actor)const{
    const auto found=actors_.find(actor);require(found!=actors_.end(),"Missing posed contact actor");
    require(frame.nodes.size()==nodes_&&frame.hierarchy.size()==nodes_,"Contact pose does not match scene");
    const auto& a=found->second;std::vector<CombatContactPosedOwner> result;result.reserve(a.owners.size());
    for(size_t i=0;i<a.owners.size();++i){const auto& owner=a.owners[i];const auto& h=frame.hierarchy[owner.node];affine(h);
        CombatContactPosedOwner out;out.index=uint32_t(i);out.node=owner.node;out.flags=owner.flags;out.subtreeMask=owner.subtreeMask;
        out.radiusScale=radiusScale(frame.nodes[owner.node].world);out.broadCenter=point(owner.broadCenter,h);
        out.broadRadius=owner.broadRadius*out.radiusScale;require(std::isfinite(out.broadRadius),"Posed contact radius overflow");
        if(owner.firstShape>=0){size_t shape=size_t(owner.firstShape);while(true){const auto& s=a.shapes[shape];
            const float radius=s.radius*out.radiusScale;require(std::isfinite(radius),"Posed contact radius overflow");
            out.shapes.push_back({uint32_t(shape),s.flags,point(s.center,h),radius});if(s.flags&32)break;++shape;}}
        result.push_back(std::move(out));}
    return result;
}
void CombatContactGeometry::configureEnvelope(uint32_t actor,float radius){
    radiusValid(radius);auto i=actors_.find(actor);require(i!=actors_.end(),"Missing contact envelope actor");if(radius==0)return;
    auto& a=i->second;
    for(auto& owner:a.owners)if((owner.flags&12)&&owner.firstShape>=0){size_t shape=size_t(owner.firstShape);
        while(true){a.shapes[shape].radius=radius;if(a.shapes[shape++].flags&32)break;}
        owner.broadCenter={0,0,0};owner.broadRadius=1000.f+radius;
        a.owners[0].broadCenter={0,0,0};a.owners[0].broadRadius=1000.f+radius;}
}
std::optional<CombatContact> CombatContactGeometry::overlap(const Frame& frame,uint32_t attacker,uint8_t amask,uint32_t target,uint8_t bmask)const{
    require(attacker&&target,"Invalid contact pair identity");
    const auto ai=actors_.find(attacker),bi=actors_.find(target);require(ai!=actors_.end()&&bi!=actors_.end(),"Missing contact actor binding");
    require(frame.nodes.size()==nodes_&&frame.hierarchy.size()==nodes_,"Contact pose does not match scene");
    if(!amask||!bmask)return {};
    const auto& a=ai->second;const auto& b=bi->second;
    // Validate before any partial traversal result. Source radius scale uses
    // geometry-composed +90, while both broad and primitive centers use +d0.
    std::vector<float> aScale,bScale;
    for(auto pair:{std::pair{&a,&aScale},std::pair{&b,&bScale}}){pair.second->reserve(pair.first->owners.size());
        for(const auto& owner:pair.first->owners){affine(frame.hierarchy[owner.node]);
            pair.second->push_back(radiusScale(frame.nodes[owner.node].world));}}
    size_t calls=0;
    std::function<std::optional<CombatContact>(size_t,size_t)> visit=[&](size_t x,size_t y)->std::optional<CombatContact>{
        require(++calls<=1048576,"Contact owner pair budget exceeded");const auto& ao=a.owners[x];const auto& bo=b.owners[y];
        if(!(ao.subtreeMask&amask)||!(bo.subtreeMask&bmask))return {};
        const auto& ma=frame.hierarchy[ao.node];const auto& mb=frame.hierarchy[bo.node];
        if(!sphere(point(ao.broadCenter,ma),ao.broadRadius*aScale[x],point(bo.broadCenter,mb),bo.broadRadius*bScale[y]))return {};
        if(ao.firstShape>=0&&bo.firstShape>=0){
            // Source returns immediately here; it does NOT continue children
            // when both owners have shapes but their direct masks fail.
            if(!(ao.flags&amask)||!(bo.flags&bmask))return {};
            size_t as=size_t(ao.firstShape);while(true){size_t bs=size_t(bo.firstShape);while(true){
                const auto& sa=a.shapes[as];const auto& sb=b.shapes[bs];
                if(!((sa.flags|sb.flags)&16)&&sphere(point(sa.center,ma),sa.radius*aScale[x],point(sb.center,mb),sb.radius*bScale[y]))
                    return CombatContact{attacker,target,uint32_t(x),uint32_t(as),uint32_t(y),uint32_t(bs)};
                if(sb.flags&32)break;++bs;}
                if(a.shapes[as].flags&32)break;++as;}}
        // Both-child source order is all (A,childB), then all (childA,B).
        if(bo.child>=0){size_t child=size_t(bo.child);while(true){if(auto r=visit(x,child))return r;if(b.owners[child++].siblingEnd)break;}}
        if(ao.child>=0){size_t child=size_t(ao.child);while(true){if(auto r=visit(child,y))return r;if(a.owners[child++].siblingEnd)break;}}
        return {};
    };return visit(0,0);
}
std::optional<CombatContact> CombatContactGeometry::strikeOverlap(const Frame& frame,uint32_t attacker,uint8_t amask,
                                                               uint32_t target,uint8_t bmask,float angle)const{
    require(std::isfinite(angle)&&angle>=0,"Invalid contact sweep angle");
    const auto pair=overlap(frame,attacker,amask,target,bmask);
    if(!pair)return {};
    // 601 update 3a0860 -> 3a0150 -> 3b66e0 -> 3b7740, NOT the simpler
    // 39fa20 -> 3b6800 path. 1b7c70/7c7c retain the first matching owners.
    // 3b78ac..7aa0 compares their +90 translations to the attacking node's
    // +Z axis, all projected onto XZ. These are not the sphere centers or
    // actor roots. A rejected pair ends this target's query.
    const auto& a=frame.nodes[actors_.at(attacker).owners[pair->attackerOwner].node].world;
    const auto& b=frame.nodes[actors_.at(target).owners[pair->targetOwner].node].world;
    const auto unit=[](float x,float z){
        const float length=std::sqrt(x*x+z*z);
        const float inverse=length>0 ? 1.f/length : 0.f;
        return std::array{x*inverse,z*inverse};
    };
    const auto [fx,fz]=unit(a[8],a[10]);
    const auto [dx,dz]=unit(b[12]-a[12],b[14]-a[14]);
    if(fx*dx+fz*dz<std::cos(.5f*angle))return {};
    return pair;
}
uint8_t combatContactOwnerMask(uint8_t requested,std::optional<uint32_t> flags){if(!flags)return requested;
    for(auto [mask,flag]:{std::pair{4u,0x400000u},std::pair{8u,0x800000u},std::pair{32u,0x10000u}})
        if(!(*flags&flag))requested=uint8_t(requested&~mask);return requested;
}
std::vector<uint32_t> combatContactCandidates(std::span<const CombatContactRosterActor> roster,
        const CombatContactSelectionState& state,const CombatTechniqueAction& action,const CombatTechniqueParameter& parameter){
    require(!roster.empty()&&roster.size()<=196&&state.ownerHandle,"Invalid contact roster");
    std::set<uint32_t> handles;const CombatContactRosterActor* owner=nullptr;
    for(const auto& actor:roster){require(actor.handle&&handles.insert(actor.handle).second&&actor.team<=15,"Invalid/duplicate contact roster actor");
        if(actor.handle==state.ownerHandle)owner=&actor;}
    require(owner,"Missing contact owner handle");std::vector<uint32_t> result;
    if(!(state.handleFlags&0xffc00000u))return result;
    uint32_t mode=action.metadata[3];require(mode<=4&&parameter.flags02<=255,"Unsupported contact target policy");
    if(mode!=0&&mode!=1&&(state.statsStatus60==2||state.status19))mode=2;
    require((mode!=3&&mode!=4)||owner->team!=15,"Untranslated team15 resource contact selection");
    const auto excludedRoot=owner->rootHandle?owner->rootHandle:owner->handle;
    for(const auto& actor:roster){if(actor.lifecycle!=4)continue;
        bool selected=false;
        switch(mode){
        case 0:selected=actor.handle==state.statsActor40;break;
        case 1:selected=actor.handle==owner->rootHandle;break;
        case 2:selected=actor.handle!=excludedRoot&&(!actor.rootHandle||actor.rootHandle!=excludedRoot);break;
        case 3:selected=actor.team!=owner->team;break;
        case 4:selected=actor.team==owner->team;break;
        }
        if(!selected)continue;
        if((parameter.flags02&32)&&(!actor.geometryFlags||!(*actor.geometryFlags&2)))continue;
        // Source caller inverts this predicate and compares its full byte to1.
        if(actor.actionF8==1)continue;result.push_back(actor.handle);
    }return result;
}
bool CombatContactCooldowns::contains(uint32_t attacker)const{
    require(attacker,"Invalid cooldown attacker");
    return std::any_of(entries_.begin(),entries_.end(),[&](const auto& e){return e.attacker==attacker;});
}
void CombatContactCooldowns::advance(float delta){require(std::isfinite(delta)&&delta>=0,"Invalid cooldown tick delta");
    for(auto& e:entries_)e.remainingTicks-=delta;
    std::erase_if(entries_,[](const auto& e){return e.remainingTicks<=0;});
}
void CombatContactCooldowns::clearFirst(uint32_t attacker){require(attacker,"Invalid cooldown attacker");
    const auto i=std::find_if(entries_.begin(),entries_.end(),[&](const auto& e){return e.attacker==attacker;});if(i!=entries_.end())entries_.erase(i);
}
void CombatContactCooldowns::record(uint32_t attacker,float duration){require(attacker&&std::isfinite(duration),"Invalid cooldown registration");
    if(duration<=0){clearFirst(attacker);return;}if(entries_.size()<30)entries_.push_back({attacker,duration});
}
CombatContactRejection combatContactGate(uint32_t attacker,const CombatContactCooldowns& cooldowns,const CombatContactTargetGate& gate,bool bypass){
    require(std::isfinite(gate.timer2a4)&&std::isfinite(gate.timer2ac),"Invalid contact gate timers");
    if(cooldowns.contains(attacker))return CombatContactRejection::Cooldown;
    if(gate.action78)return CombatContactRejection::Action78;
    if(!bypass&&(gate.timer2a4>0||gate.timer2ac>0||gate.action2c0))return CombatContactRejection::Transient;
    return CombatContactRejection::None;
}
CombatContactResult resolveNeutralCombatContact(const std::optional<CombatContact>& contact,CombatContactIdentity attackerId,CombatContactIdentity targetId,
        const CombatTechniqueAction& action,uint32_t parameterIndex,const CombatHitActor& attacker,const CombatHitActor& target,
        const CombatContactCooldowns& cooldowns,const CombatContactTargetGate& gate,const CombatNeutralContactState& state,
        CombatHitContext context,CombatDamageRandom& random){
    require(attackerId.handle&&targetId.handle&&attackerId.handle!=targetId.handle&&attackerId.geometryActor&&targetId.geometryActor,
        "Invalid contact transaction identity");
    CombatContactResult r;r.targetCooldowns=cooldowns;if(!contact)return r;
    require(contact->attacker==attackerId.geometryActor&&contact->target==targetId.geometryActor,"Contact transaction pair mismatch");
    const auto p=std::find_if(action.parameters.begin(),action.parameters.end(),[&](const auto& q){return q.index==parameterIndex;});
    require(p!=action.parameters.end()&&std::count_if(action.parameters.begin(),action.parameters.end(),[&](const auto& q){return q.index==parameterIndex;})==1,
        "Missing/duplicate contact parameter");require(p->flags02<=255&&p->property0c<=65535,"Invalid source contact parameter");
    r.rejection=combatContactGate(attackerId.handle,cooldowns,gate,(p->flags02&64)!=0);if(r.rejection!=CombatContactRejection::None)return r;
    //39b99c guard dispatch is state5 (or status61), not all non-idle
    // states. Grounded travel3, attack4 and the existing stagger15 all use
    // the ordinary branch. A further sword contact during a stagger still
    // deals damage and refreshes the source repeated-hit reaction table.
    require(((state.coordinatorState>=1&&state.coordinatorState<=4)||state.coordinatorState==6||state.coordinatorState==15)&&!state.targetStatus61&&!state.rootAttackerStatus80&&
        state.targetModifier24==0&&state.targetModifier2a==-1&&(state.targetStatus5c==0||state.targetStatus5c==10),
        "Untranslated contact reaction/status state");
    require(!context.parameter.special&&context.parameter.guardMode==0&&!context.reactiveCancellationRoll&&
        context.interveningEffects==CombatHitNumericEffects::VerifiedNoMutation,
        "Unresolved contact numeric/effect context");
    require(p->damageKind==1&&std::all_of(p->effects.begin(),p->effects.end(),[](uint32_t v){return v==0;}),
        "Untranslated normal contact effects");
    if(context.targetStats74)require(*context.targetStats74==(target.hp!=0),"Contact Stats74 does not match live HP");
    // 39b850 draws even when modifier24 is zero. This stage cannot be folded
    // into Accuracy: that later draw can be bypassed independently.
    const auto roll=random.bounded(100,CombatDamageDraw::ContactReaction);require(roll<100,"Contact RNG outside source bounds");
    r.initialReaction=(p->flags02&8)?0:((state.targetAction2c1||!(p->flags02&1))?1:2);
    context.eligibility=CombatHitEligibility::Accepted;
    context.targetStats74=target.hp!=0;
    r.hit=resolveCombatHit(action,parameterIndex,attacker,target,context,random);
    // 39cd64 registers even on an accuracy miss. FFFF duration is FLT_MAX.
    const float duration=p->property0c==65535?std::numeric_limits<float>::max():float(p->property0c);
    r.targetCooldowns.record(attackerId.handle,duration);return r;
}
namespace {
CombatContactExitReaction exitScore(int32_t value,uint32_t roll,uint32_t ac,uint32_t a4){
    require(roll<100,"Contact-exit RNG outside source bounds");CombatContactExitReaction r;r.roll=roll;r.quotient=value/200;
    const uint32_t bits=uint32_t(r.quotient)+roll+ac-a4;r.score=std::bit_cast<int32_t>(bits);r.passed=r.score>=101;return r;
}
}
CombatContactExitReaction combatContactExitReaction(int32_t value,uint32_t ac,uint32_t a4,CombatDamageRandom& random){
    return exitScore(value,random.bounded(100,CombatDamageDraw::ContactExitReaction),ac,a4);
}
std::vector<CombatContactExitResult> reconcileCombatContactHistory(uint32_t attacker,std::span<const CombatContactExitEntry> entries,
        CombatContactExitHost& host,CombatDamageRandom& random){
    require(attacker&&entries.size()<=24,"Invalid contact-exit history");
    for(const auto& e:entries)if(e.target)require(host.canReconcile(attacker,e.target),"Unresolved contact-exit host");
    std::vector<CombatContactExitResult> result;result.reserve(entries.size());
    for(const auto& e:entries){if(!e.target)continue;CombatContactExitResult r;r.target=e.target;
        // Source draws first, then samples both getters. Earlier entries can
        // change live state, so do not batch all draws or precompute outcomes.
        const auto roll=random.bounded(100,CombatDamageDraw::ContactExitReaction);
        require(roll<100,"Contact-exit RNG outside source bounds");
        const auto ac=host.statAc(attacker),a4=host.statA4(e.target);r.reaction=exitScore(e.sourceValue,roll,ac,a4);
        if(r.reaction.passed){r.targetE8=host.applyTargetE8(e.target);
            if(*r.targetE8>=0){const auto at=host.team(attacker),tt=host.team(e.target);require(at<=15&&tt<=15,"Invalid contact-exit team");
                const bool friendly=at==tt&&tt!=15;
                if(!friendly){if(host.hasEventReceiver())host.notifyD0(attacker);if(at==0)host.setTeamZeroCredit(attacker);}
                if(host.hasWeaponProgressOwner())host.awardWeaponProgress(attacker);
            }}result.push_back(r);
    }return result;
}
}
