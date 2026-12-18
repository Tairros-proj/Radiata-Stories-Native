#include "dynamics.h"
#include <DirectXMath.h>
#include <fstream>
#include <iomanip>
#include <cmath>
#include <algorithm>
#include <stdexcept>
namespace radiata::scene {
using namespace DirectX;
namespace {
void check(bool v,const char* why){if(!v)throw std::runtime_error(why);}
Vec3 at(const Matrix& m){return {m[12],m[13],m[14]};}
XMVECTOR vec(Vec3 p){return XMVectorSet(p[0],p[1],p[2],0);}
Vec3 xyz(FXMVECTOR p){XMFLOAT3 v;XMStoreFloat3(&v,p);return {v.x,v.y,v.z};}
float dot(FXMVECTOR a,FXMVECTOR b){return XMVectorGetX(XMVector3Dot(a,b));}
// Closest point on AB to CD, including degenerate segments.
float segmentParameter(FXMVECTOR a,FXMVECTOR b,FXMVECTOR c,FXMVECTOR d){
    const auto u=b-a,v=d-c,w=a-c;const float aa=dot(u,u),bb=dot(v,v),uv=dot(u,v),uw=dot(u,w),vw=dot(v,w);
    if(aa<1e-10f)return 0;
    if(bb<1e-10f)return std::clamp(-uw/aa,0.f,1.f);
    const float den=aa*bb-uv*uv;float s=den>1e-10f?std::clamp((uv*vw-uw*bb)/den,0.f,1.f):0;
    const float t=(uv*s+vw)/bb;
    if(t<0)s=std::clamp(-uw/aa,0.f,1.f);else if(t>1)s=std::clamp((uv-uw)/aa,0.f,1.f);return s;
}
}
SkeletalDynamics::SkeletalDynamics(const Scene& s,const std::filesystem::path& path,bool collisions):scene_(s),collisionsEnabled_(collisions){
    load(path);
}
void SkeletalDynamics::load(const std::filesystem::path& path){
    const auto& s=scene_;
    std::ifstream in(path);std::string magic,name,collider;size_t count;
    check(bool(in>>magic>>count)&&(magic=="RADIATA_SKELETAL_DYNAMICS_V1"||magic=="RADIATA_SKELETAL_DYNAMICS_V2"||magic=="RADIATA_SKELETAL_DYNAMICS_V3")&&count<=256,"Invalid dynamics catalog");
    const bool extended=magic=="RADIATA_SKELETAL_DYNAMICS_V3",shapes=extended||magic=="RADIATA_SKELETAL_DYNAMICS_V2";
    for(size_t i=0;i<count;++i){Chain c;size_t points,edges;check(bool(in>>std::quoted(name)>>std::quoted(collider)>>points>>edges)&&points<=256&&edges<=512,"Invalid dynamics chain");
        c.actor=s.find(name);c.owner=s.find(collider);
        if(extended)check(bool(in>>c.blend)&&c.blend>=0&&c.blend<=1,"Invalid dynamics pose blend");
        for(size_t j=0;j<points;++j){Particle p{};check(bool(in>>std::quoted(name)>>std::quoted(collider)>>p.mass>>p.radius>>p.angle>>p.damping>>p.weight),"Invalid dynamics joint");
            p.node=s.find(name);if(!collider.empty())p.collider=s.find(collider);
            // NDNC+21 is an unsigned outgoing-constraint count. In this
            // native catalog the edges themselves are already explicit.
            for(size_t k=0;k<p.flags.size();++k)
                check(bool(in>>p.flags[k])&&p.flags[k]<=(k==5?std::min<size_t>(edges,255):1),"Invalid dynamics flags");
            // 1bbcf8..1bbd60: a zero mass bypasses division, not an
            // anchored particle. The latter is selected by flags[0].
            check((p.mass>0||(extended&&p.mass==0))&&p.mass<=1000&&p.radius>=0&&p.radius<1000&&p.angle>=0&&p.angle<=180&&p.damping>=0&&p.damping<=2&&p.weight>=0&&p.weight<=1000,"Invalid secondary-motion coefficient");c.particles.push_back(p);}
        for(size_t j=0;j<edges;++j){Edge e{};check(bool(in>>e.a>>e.b>>e.strength>>e.collisionRadius>>e.follow)&&e.a<points&&e.b<points&&e.a!=e.b&&e.strength>=0&&e.strength<=1&&e.collisionRadius>0&&e.collisionRadius<=100&&e.follow<=1,"Invalid dynamics edge");
            for(auto& v:e.collisionOffset)check(bool(in>>v)&&std::isfinite(v),"Invalid constraint collision offset");
            for(auto& v:e.collisionExtent)check(bool(in>>v)&&std::isfinite(v)&&v>0,"Invalid constraint collision extent");
            if(extended)check(bool(in>>e.startInset>>e.endInset)&&std::abs(e.startInset)<=1&&std::abs(e.endInset)<=1&&e.startInset+e.endInset<1,"Invalid constraint contact range");
            c.edges.push_back(e);}
        for(size_t j=0;j<points;++j)if(const auto links=c.particles[j].flags[5])
            check(links==std::count_if(c.edges.begin(),c.edges.end(),[&](const Edge& e){return e.a==j;}),
                  "Inconsistent dynamics link count");
        if(shapes){size_t total;check(bool(in>>total)&&total<=256,"Invalid collider count");
            for(size_t j=0;j<total;++j){Collider shape;std::string kind;unsigned body;
                check(bool(in>>std::quoted(name)>>kind>>body)&&body<=1&&(kind=="capsule"||kind=="box"||kind=="plate"||(extended&&kind=="plane")),"Invalid collider shape");
                shape.node=s.find(name);shape.capsule=kind=="capsule";shape.plane=kind=="plane"||kind=="plate";shape.body=body!=0;
                check(!shape.body||shape.capsule,"Unsupported body-edge collider shape");
                for(auto& v:shape.dimensions)check(bool(in>>v)&&std::isfinite(v)&&v>=0&&v<10000,"Invalid collider extent");
                check(kind=="plate"?shape.dimensions[0]>0&&shape.dimensions[1]==0&&shape.dimensions[2]>0:
                      shape.plane?shape.dimensions==Vec3{}:shape.dimensions[0]>0&&(shape.capsule||(shape.dimensions[1]>0&&shape.dimensions[2]>0)),"Empty collider");
                check(bool(in>>shape.friction)&&shape.friction>=0&&shape.friction<=(kind=="box"?2.f:1.f),"Invalid collider friction");
                for(const auto& old:c.colliders)check(old.node!=shape.node,"Duplicate collider");c.colliders.push_back(shape);}
            for(const auto& p:c.particles)if(p.collider!=SIZE_MAX)check(std::any_of(c.colliders.begin(),c.colliders.end(),[&](const auto& v){return v.node==p.collider;}),"Missing particle collider");}
        // The loader builds outgoing lists in particle order (2322d0),
        // not the depth-first order of the constraint table.
        std::stable_sort(c.edges.begin(),c.edges.end(),[](const Edge& a,const Edge& b){return a.a<b.a;});
        chains_.push_back(std::move(c));}
    check(!(in>>magic),"Trailing dynamics catalog");
    // Corrections follow the static skeleton, not the evaluated attachment
    // parents. Walk that ancestry once, preserving scene order and including
    // the joint itself. Several edges can rotate the same subtree in sequence.
    correctionNodes_.clear();
    for(const auto& c:chains_)for(const auto& e:c.edges)
        correctionNodes_.try_emplace(c.particles[e.a].node);
    if(correctionNodes_.empty())return;
    for(size_t n=0;n<s.nodes.size();++n){
        size_t remaining=s.nodes.size();
        for(int64_t p=n;p>=0;p=s.nodes[p].parent){
            check(size_t(p)<s.nodes.size()&&remaining--,"Invalid dynamics hierarchy");
            const auto found=correctionNodes_.find(size_t(p));
            if(found!=correctionNodes_.end())found->second.push_back(n);
        }
    }
}
void SkeletalDynamics::settle(size_t actor,float duration,double tick){
    check(actor<scene_.nodes.size()&&std::isfinite(duration)&&duration>=0&&duration<=65535&&std::isfinite(tick),"Invalid dynamics settling request");
    // Some actors have no dynamic accessory. Their source node search is
    // legitimately empty; no pretend actor-specific animation is installed.
    settling_[actor]=tick+duration;
}
void SkeletalDynamics::translate(size_t actor,Vec3 delta){
    // 1bb2d0: an instant placement carries both samples with the actor.
    // Velocity is already relative to the prior sample; retain its swing.
    for(auto& c:chains_)if(c.actor==actor&&c.primed)
        for(auto& p:c.particles)for(size_t k=0;k<3;++k){
            p.position[k]+=delta[k];p.previous[k]+=delta[k];
        }
}
float SkeletalDynamics::collide(Chain& c,const Frame& frame){
    float largest=0;
    for(const auto& shape:c.colliders){
        const auto matrix=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes[shape.node].world.data()));
        const float scale=std::min({XMVectorGetX(XMVector3Length(matrix.r[0])),XMVectorGetX(XMVector3Length(matrix.r[1])),XMVectorGetX(XMVector3Length(matrix.r[2]))});
        check(std::isfinite(scale)&&scale>1e-6f,"Singular skeletal collider");
        const auto inverse=XMMatrixInverse(nullptr,matrix);
        const auto push=[&](FXMVECTOR point,float radius,FXMVECTOR reference){
            const auto local=XMVector3TransformCoord(point,inverse);auto p=xyz(local);const float margin=radius/scale;
            XMVECTOR correction=XMVectorZero();
            if(shape.plane){
                if(shape.dimensions[0]&&(std::abs(p[0])>shape.dimensions[0]||std::abs(p[2])>shape.dimensions[2]))return correction;
                correction=XMVectorSet(0,-std::max(0.f,p[1]+margin),0,0);
            }else if(shape.capsule){const auto center=XMVectorSet(0,std::clamp(p[1],-shape.dimensions[1],0.f),0,0);
                auto delta=local-center;float length=std::sqrt(dot(delta,delta));const float limit=shape.dimensions[0]+margin;
                if(length>=limit)return correction;
                if(length<1e-6f){delta=XMVector3TransformNormal(reference,inverse);delta=XMVectorSetY(delta,0);length=std::sqrt(dot(delta,delta));
                    if(length<1e-6f){delta=XMVectorSet(1,0,0,0);length=1;}}
                correction=delta*((limit-length)/length);
            }else{
                // XBDC point query (1ba5c0..1ba6d4) is a travel limit.
                // Keep the whole particle INSIDE, independently on each
                // local axis. Body capsules remain solid obstacles.
                Vec3 move{};
                for(size_t k=0;k<3;++k){
                    const float limit=std::max(0.f,shape.dimensions[k]-margin);
                    move[k]=std::clamp(p[k],-limit,limit)-p[k];
                }
                correction=vec(move);
            }
            return XMVector3TransformNormal(correction,matrix);
        };
        // NDNC edge collision is distinct from a particle's dedicated shape.
        if(shape.body)for(const auto& e:c.edges)if(e.follow){auto& a=c.particles[e.a];auto& b=c.particles[e.b];
            const auto basis=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy[a.node].data()));
            const auto offset=XMVector3TransformNormal(vec(e.collisionOffset),basis);
            float t=1;
            if(shape.capsule){const auto first=XMVector3TransformCoord(XMVectorZero(),matrix),last=XMVector3TransformCoord(XMVectorSet(0,-shape.dimensions[1],0,0),matrix);
                const auto start=vec(a.position)+offset,delta=vec(b.position)-vec(a.position);
                t=e.startInset+(1-e.startInset-e.endInset)*segmentParameter(start+delta*e.startInset,start+delta*(1-e.endInset),first,last);}
            if(a.flags[0]&&b.flags[0])continue;
            const auto point=vec(a.position)*(1-t)+vec(b.position)*t+offset;
            const auto correction=push(point,e.collisionRadius,vec(b.position)-vec(a.position));
            if(dot(correction,correction)>1e-10f){++collisionCorrections_;
                largest=std::max(largest,dot(correction,correction));
                // 1ba790: a body contact splits half the displacement
                // between free endpoints. A pinned end has no leverage.
                if(!a.flags[0])a.position=xyz(vec(a.position)+correction*(b.flags[0]?0.5f/std::max(.01f,1-t):.5f*(1-t)));
                if(!b.flags[0])b.position=xyz(vec(b.position)+correction*(a.flags[0]?0.5f/std::max(.01f,t):.5f*t));
                a.friction+=shape.friction*.5f;b.friction+=shape.friction*.5f;}
        }
        for(auto& p:c.particles)if(!p.flags[0]&&p.collider==shape.node){
            const auto correction=push(vec(p.position),p.radius,vec(at(frame.hierarchy[p.node]))-vec(at(frame.hierarchy[shape.node])));
            if(dot(correction,correction)>1e-10f){++collisionCorrections_;largest=std::max(largest,dot(correction,correction));p.position=xyz(vec(p.position)+correction);p.friction+=shape.friction;}
        }
    }
    return largest;
}
float SkeletalDynamics::collisionDepth(const Frame& frame,size_t actor,std::string* detail)const{
    float worst=0;
    for(const auto& c:chains_)if(c.actor==actor&&frame.nodes[c.owner].visible)for(const auto& shape:c.colliders){
        const auto matrix=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes[shape.node].world.data()));
        const auto inverse=XMMatrixInverse(nullptr,matrix);
        const auto depth=[&](FXMVECTOR position,float radius){const auto p=xyz(XMVector3TransformCoord(position,inverse));
            if(shape.plane)return shape.dimensions[0]&&(std::abs(p[0])>shape.dimensions[0]||std::abs(p[2])>shape.dimensions[2])?0.f:std::max(0.f,p[1]+radius);
            if(shape.capsule){const float y=p[1]-std::clamp(p[1],-shape.dimensions[1],0.f);
                return std::max(0.f,shape.dimensions[0]+radius-std::sqrt(p[0]*p[0]+y*y+p[2]*p[2]));}
            const float margin=radius/std::min({XMVectorGetX(XMVector3Length(matrix.r[0])),XMVectorGetX(XMVector3Length(matrix.r[1])),XMVectorGetX(XMVector3Length(matrix.r[2]))});
            float result=0;for(size_t k=0;k<3;++k)result=std::max(result,std::abs(p[k])-std::max(0.f,shape.dimensions[k]-margin));return result;};
        if(shape.body&&shape.capsule)for(const auto& e:c.edges)if(e.follow){const auto& a=c.particles[e.a];const auto& b=c.particles[e.b];
            const auto basis=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy[a.node].data()));
            const auto start=vec(at(frame.hierarchy[a.node]))+XMVector3TransformNormal(vec(e.collisionOffset),basis);
            const auto delta=vec(at(frame.hierarchy[b.node]))-vec(at(frame.hierarchy[a.node]));
            const auto first=start+delta*e.startInset,last=start+delta*(1-e.endInset);
            const float t=segmentParameter(first,last,XMVector3TransformCoord(XMVectorZero(),matrix),XMVector3TransformCoord(XMVectorSet(0,-shape.dimensions[1],0,0),matrix));
            const float value=depth(first*(1-t)+last*t,e.collisionRadius);if(value>worst){worst=value;if(detail)*detail=scene_.nodes[shape.node].name+" edge="+scene_.nodes[a.node].name+" -> "+scene_.nodes[b.node].name;}}
        for(const auto& p:c.particles)if(!p.flags[0]&&p.collider==shape.node){const float value=depth(vec(at(frame.hierarchy[p.node])),p.radius);
            if(value>worst){worst=value;if(detail)*detail=scene_.nodes[shape.node].name+" point="+scene_.nodes[p.node].name;}}
    }
    return worst;
}
void SkeletalDynamics::update(const Frame& frame,uint64_t tick){
    check(frame.hierarchy.size()==scene_.nodes.size()&&(!started_||tick==lastTick_+1),"Dynamics must advance at fixed 60 Hz");
    started_=true;lastTick_=tick;corrections_.clear();constexpr float dt=1.f/60;
    for(auto& c:chains_){if(!frame.nodes[c.owner].visible){c.primed=false;continue;}
        const bool settling=settling_.contains(c.actor)&&double(tick)<settling_.at(c.actor);
        std::vector<Vec3> targets;
        targets.reserve(c.particles.size());
        for(auto& p:c.particles){
            const auto target=at(frame.hierarchy[p.node]);targets.push_back(target);
            p.previous=p.position;p.friction=0;
            if(!c.primed||p.flags[0]||c.blend>=.9999f){
                p.position=p.previous=target;p.velocity={};continue;
            }
            const float retain=p.flags[2]?1-p.damping:1.f;
            for(size_t k=0;k<3;++k){
                const float gravity=k==1&&p.flags[1]?980.f:0;
                p.position[k]+=p.velocity[k]*retain*dt+gravity*dt*dt;
            }
        }
        if(!c.primed||c.blend>=.9999f){c.primed=true;continue;}
        // 1bb040: one distance solve in outgoing-list order. A fixed end
        // transfers its entire correction. Zero mass is not a pin.
        for(const auto& e:c.edges){
            auto& a=c.particles[e.a];auto& b=c.particles[e.b];
            if(a.flags[0]&&b.flags[0])continue;
            const auto rest=vec(targets[e.b])-vec(targets[e.a]);
            const float length=std::sqrt(dot(rest,rest));
            if(length<1e-5f)continue;
            const auto d=vec(b.position)-vec(a.position);
            const float current=std::sqrt(dot(d,d));
            const auto correction=d-(current<1e-5f?rest:d*(length/current));
            const float share=a.flags[0]?0.f:b.flags[0]?1.f:a.mass+b.mass>0?b.mass/(a.mass+b.mass):.5f;
            a.position=xyz(vec(a.position)+correction*share);
            b.position=xyz(vec(b.position)-correction*(1-share));
        }
        // The native skeleton, not the provisional positions, supplies each
        // pivot. Rotate all descendants before fitting the next link. In
        // particular, a heavy spring at the root must not throw the two
        // much lighter links below it away from their particle targets.
        auto resolved=targets;
        const auto fit=[&](bool contact){
            for(const auto& e:c.edges){
                const auto& a=c.particles[e.a];const auto& b=c.particles[e.b];
                if(scene_.nodes[b.node].parent!=int32_t(a.node)||b.angle==0)continue;
                const auto pivot=vec(resolved[e.a]);
                const auto from=vec(resolved[e.b])-pivot,to=vec(b.position)-pivot;
                if(dot(from,from)<1e-8f||dot(to,to)<1e-8f)continue;
                const auto u=XMVector3Normalize(from),v=XMVector3Normalize(to);
                const auto axis=XMVector3Cross(u,v);
                if(dot(axis,axis)<1e-10f)continue;
                float angle=std::acos(std::clamp(dot(u,v),-1.f,1.f));
                if(!contact){
                    // 1bb678..1bb71c: spring then pose blend, each once.
                    const float blend=std::min(1.f,(settling?.95f:c.blend)*a.angle*dt);
                    const float spring=collisionsEnabled_&&a.flags[3]?std::min(a.weight*dt,1.f):0.f;
                    angle*=(1-spring)*(1-blend);
                }
                if(angle<1e-6f)continue;
                const auto rotation=XMQuaternionRotationAxis(axis,angle);
                corrections_.push_back({a.node,b.node,xyz(XMVector3Rotate(u,rotation))});
                const auto& affected=correctionNodes_.at(a.node);
                for(size_t j=0;j<resolved.size();++j){
                    if(!std::binary_search(affected.begin(),affected.end(),c.particles[j].node))continue;
                    resolved[j]=xyz(pivot+XMVector3Rotate(vec(resolved[j])-pivot,rotation));
                }
            }
        };
        const auto readBack=[&]{
            for(size_t i=0;i<resolved.size();++i)c.particles[i].position=resolved[i];
        };
        fit(false);readBack();
        // All extracted NDNC controllers resolve orientations first.
        // 1bc9ac..1bccdc refits contacts without reapplying the spring.
        if(collisionsEnabled_&&collide(c,frame)>0){fit(true);readBack();}
        for(auto& p:c.particles)if(!p.flags[0]){
            const float retain=1.f-std::min(1.9f,p.friction);
            for(size_t k=0;k<3;++k){
                check(std::isfinite(p.position[k])&&std::abs(p.position[k])<1e7,"Unstable secondary skeleton");
                p.velocity[k]=(p.position[k]-p.previous[k])*retain/dt;
            }
        }
    }
}
void SkeletalDynamics::apply(Frame& frame)const{
    for(const auto& correction:corrections_){const auto owner=correction.parent;
        const auto anchor=vec(at(frame.hierarchy[owner]));const auto rest=vec(at(frame.hierarchy[correction.child]))-anchor;
        if(XMVectorGetX(XMVector3LengthSq(rest))<1e-8f)continue;
        const auto u=XMVector3Normalize(rest),v=XMVector3Normalize(vec(correction.direction)),axis=XMVector3Cross(u,v);
        if(XMVectorGetX(XMVector3LengthSq(axis))<1e-10f)continue;
        const auto angle=std::acos(std::clamp(XMVectorGetX(XMVector3Dot(u,v)),-1.f,1.f));
        const auto delta=XMMatrixTranslationFromVector(-anchor)*XMMatrixRotationAxis(axis,angle)*XMMatrixTranslationFromVector(anchor);
        for(const auto n:correctionNodes_.at(owner))
            for(auto* m:{&frame.hierarchy[n],&frame.nodes[n].world})
                XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(m->data()),XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m->data()))*delta);
    }
}
}
