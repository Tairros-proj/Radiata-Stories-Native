#include "scene.h"
#include "pose_matrix.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
namespace {
void check(bool condition,const char *message) { if(!condition) throw std::runtime_error(message); }
struct Reader {
    std::vector<char> data;
    size_t cursor=0;
    explicit Reader(const std::filesystem::path &file) {
        std::ifstream input(file,std::ios::binary|std::ios::ate);
        const std::streamoff size=input.tellg();
        // The combined travel district exceeds 64 MiB after Fort Helencia.
        // Keep a hard file limit and independent decoded geometry budgets.
        check(size>=0,"Native scene missing");
        check(size<=96*1024*1024,"Native scene exceeds 96 MiB budget");
        data.resize(size_t(size));
        check(bool(input.seekg(0).read(data.data(),size))&&input.peek()==std::char_traits<char>::eof(),"Cannot read native scene");
    }
    void bytes(void *p,size_t n) {
        check(n<=data.size()-cursor,"Truncated native scene");
        if(n)std::memcpy(p,data.data()+cursor,n);
        cursor+=n;
    }
    template<class T> T value() { T v;bytes(&v,sizeof(v));return v; }
    uint32_t count(uint32_t maximum) { auto n=value<uint32_t>();check(n<=maximum,"Native scene count exceeds budget");return n; }
    float number() {auto f=value<float>();check(std::isfinite(f),"Nonfinite native scene value");return f;}
    template<size_t N> std::array<float,N> vector() { std::array<float,N> v;for(auto &f:v)f=number();return v; }
    std::string string() {std::string s(count(4096),'\0');bytes(s.data(),s.size());check(s.find('\0')==s.npos,"Embedded NUL in scene name");return s;}
    bool flag() {auto n=count(1);return n!=0;}
    template<size_t N> Distribution<N> distribution(uint32_t maximum) {
        return {count(maximum),vector<N>(),vector<N>()};
    }
};
}
void Emitter::validateBirth(const Mesh* parent)const{
    check(validSpriteRange(),"Invalid particle sprite range");
    check(std::isfinite(shapeBias)&&std::abs(shapeBias)<2&&
          (!shapeBias||shape==3||shape==8||(boxRadial()&&shapeBias>0)),"Unsupported particle shape bias");
    if(shape==5||boxRadial()){
        check(!sway&&removal==2&&!trailPoints&&velocity.mode==4&&box[0]>0&&box[2]>0&&
              (shape==5?box[0]<3.141592654f&&box[1]==0&&!birthMode&&!birthOffsetTicks:box[1]>0),
              "Unsupported radial spray");
    }
    if(removal==0)check(shape==2&&!sway&&!trailPoints&&velocity.mode==1&&cycleLimit>0&&cycleLimit<=10000,
                        "Unsupported fixed particle lifetime");
    const bool swaySprite=sway==1&&removal==2&&!trailPoints&&!birthMode&&!birthOffsetTicks;
    if(velocity.mode==3){
        const bool shellSprite=shape==3&&!sway&&removal==2&&!trailPoints&&
            ((!birthMode&&!birthOffsetTicks)||(birthMode==1&&birthOffsetTicks>0&&birthOffsetTicks<=600));
        check(((swaySprite&&shape==2)||shellSprite||sphericalTrail())&&velocity.mean[1]==0&&velocity.mean[2]==0&&
              velocity.spread[1]==0&&velocity.spread[2]==0,"Unsupported spherical birth");
    }else check(velocity.mode<=2||velocity.mode==4||velocity.mode==7,"Unsupported particle velocity mode");
    if(volumeRadial()){
        // Shape 7 also emits a column of independently sampled Cartesian
        // velocities (the casting aura). The shape controls birth, not speed.
        check((shape==2||velocity.mode==7||velocity.mode==1)&&!sway&&removal==2&&!trailPoints&&!birthMode&&!birthOffsetTicks&&
              !shapeBias&&box[0]>0&&box[1]>0&&box[2]>0,"Unsupported radial volume");
    }
    if(!birthPartEnds.empty()){
        check(shape==11&&swaySprite&&velocity.mode==7&&parent&&parent->bones.empty()&&
              birthPartEnds.size()>1&&birthPartEnds.size()<=4096&&birthPartEnds.back()==parent->vertices.size(),
              "Invalid multipart particle geometry");
        uint32_t cursor=0;
        for(auto end:birthPartEnds){
            check(end>cursor&&end-cursor<32768,"Invalid particle part span");
            cursor=end;
        }
        for(const auto& morph:parent->morphs)
            check(morph.deltas.size()==parent->vertices.size(),"Incomplete particle morph");
    }
}
Scene::Scene(const std::filesystem::path &file) {
    Reader r(file);char magic[8];r.bytes(magic,8);const bool motion5=std::memcmp(magic,"RNMOTN05",8)==0;
    const bool motion4=motion5||std::memcmp(magic,"RNMOTN04",8)==0;
    const bool motion3=motion4||std::memcmp(magic,"RNMOTN03",8)==0;
    const bool motion2=motion3||std::memcmp(magic,"RNMOTN02",8)==0;
    motionOnly=motion2||std::memcmp(magic,"RNMOTN01",8)==0;
    const bool version21=std::memcmp(magic,"RNSCEN21",8)==0;
    const bool version20=version21||std::memcmp(magic,"RNSCEN20",8)==0;
    const bool version19=version20||std::memcmp(magic,"RNSCEN19",8)==0;
    const bool version18=version19||std::memcmp(magic,"RNSCEN18",8)==0;
    const bool version17=version18||std::memcmp(magic,"RNSCEN17",8)==0;
    const bool version16=version17||std::memcmp(magic,"RNSCEN16",8)==0;
    const bool version15=version16||std::memcmp(magic,"RNSCEN15",8)==0;
    const bool version14=version15||std::memcmp(magic,"RNSCEN14",8)==0;
    const bool version13=version14||std::memcmp(magic,"RNSCEN13",8)==0;
    const bool version12=version13||motion5||std::memcmp(magic,"RNSCEN12",8)==0;
    const bool version11=version12||motion3||std::memcmp(magic,"RNSCEN11",8)==0;
    const bool version10=version11||std::memcmp(magic,"RNSCEN10",8)==0;
    const bool version9=version10||motionOnly||std::memcmp(magic,"RNSCENE9",8)==0;
    const bool version8=version9||std::memcmp(magic,"RNSCENE8",8)==0;
    const bool version7=version8||std::memcmp(magic,"RNSCENE7",8)==0;
    const bool version6=version7||std::memcmp(magic,"RNSCENE6",8)==0;
    const bool version5=version6||std::memcmp(magic,"RNSCENE5",8)==0;
    const bool version4=version5||std::memcmp(magic,"RNSCENE4",8)==0;
    const bool version3=version4||std::memcmp(magic,"RNSCENE3",8)==0;
    const bool particles=version3||std::memcmp(magic,"RNSCENE2",8)==0;
    check(particles||std::memcmp(magic,"RNSCENE1",8)==0,"Unknown native scene version");
    // A field binds its scheduled cast once, even though only a subset is
    // enabled at any given hour. Earth Valley brings the shared set to 10,073.
    // Packed field scenes include dormant patrols and adjacent map rigs.
    // Their node indices are 32-bit. Keep the skeleton-only limit separate.
    const auto nc=r.count(motionOnly?4096:32768),mc=r.count(4096),cc=r.count(32768);ticksPerSecond=r.number();
    if(motion4){motionDuration=r.number();check(*motionDuration>=0&&*motionDuration<=1e9f,"Invalid native motion duration");}
    check(!motionOnly||mc==0,"Native motion contains geometry");
    check(ticksPerSecond>0 && ticksPerSecond<=1000,"Invalid native scene clock");
    nodes.reserve(nc);fileNames_.reserve(nc);meshes.reserve(mc);channels.reserve(cc);
    for(uint32_t i=0;i<nc;++i){
        Node n;n.name=r.string();n.parent=r.value<int32_t>();n.mesh=r.value<int32_t>();n.visible=r.flag();n.cameraTarget=r.count(nc?nc-1:0);
        check(n.parent>=-1 && n.parent<int32_t(i),"Cyclic/invalid native scene hierarchy");
        check(n.mesh>=-1 && n.mesh<int32_t(mc),"Invalid mesh reference");
        n.position=r.vector<3>();n.rotation=r.vector<4>();n.scale=r.vector<3>();n.geometryPosition=r.vector<3>();
        n.geometryRotation=r.vector<4>();n.geometryScale=r.vector<3>();n.color=r.vector<4>();n.fov=r.number();n.nearPlane=r.number();n.farPlane=r.number();
        if(version7)n.inheritColor=r.flag();
        if(version14)n.fitSkeletalNearPlane=r.flag();
        if(version18)n.cameraSpace=r.count(1);
        if(version21)n.meshSource=r.value<int32_t>();
        check(n.fov>=0 && n.fov<3.14159265f && n.nearPlane>0 && n.farPlane>n.nearPlane,"Invalid scene camera");
        check(fileNames_.emplace(n.name,nodes.size()).second,"Duplicate native node name");
        nodes.push_back(std::move(n));
    }
    if(version21)for(const auto& n:nodes)if(n.meshSource!=-1){
        check(n.mesh>=0&&uint32_t(n.meshSource)<nc&&nodes[n.meshSource].mesh==n.mesh&&
              nodes[n.meshSource].meshSource==-1,"Invalid native mesh instance");
    }
    uint64_t totalVertices=0,totalIndices=0,totalKeys=0,totalMorphDeltas=0;std::vector<bool> morphOwners(nc);
    for(uint32_t i=0;i<mc;++i){
        Mesh m;m.id=r.string();m.texture=r.string();
        if(version4){m.material.uvOffsetEnabled=r.flag();m.material.uvFractionBits=r.count(12);m.material.uvOffset=r.vector<2>();
            check(m.material.uvFractionBits==0||m.material.uvFractionBits==12,"Unsupported UV coordinate precision");}
        if(version5)m.material.lighting=Lighting(r.count(uint32_t(Lighting::Ambient)));
        if(version6)m.material.blend=Blend(r.count(uint32_t(Blend::Brighten)));
        if(version14)m.material.cullBack=r.flag();
        if(version21)m.material.sides=SurfaceSides(r.count(2));
        auto vc=r.count(1000000),ic=r.count(3000000);
        totalVertices+=vc;totalIndices+=ic;
        // A district contains all its rooms and roads, with separate skin,
        // index and vertex checks per mesh above. Keep aggregate caps too.
        check(totalVertices<=1250000 && totalIndices<=3750000,"Scene geometry budget exceeded");
        check(ic%3==0,"Native mesh indices are not triangles");
        m.vertices.reserve(vc);m.indices.reserve(ic);
        for(uint32_t v=0;v<vc;++v)m.vertices.push_back({r.vector<3>(),r.vector<3>(),r.vector<2>(),r.vector<4>()});
        for(uint32_t j=0;j<ic;++j){auto index=r.value<uint32_t>();check(index<vc,"Invalid native triangle index");m.indices.push_back(index);}
        if(version8){
            m.material.depthWrite=r.flag();const auto bc=r.count(256);
            for(uint32_t b=0;b<bc;++b){Bone bone{r.value<uint32_t>(),r.vector<16>()};
                check(bone.node<nc,"Invalid skin joint node");
                check(bone.inverseBind[3]==0 && bone.inverseBind[7]==0 && bone.inverseBind[11]==0 && bone.inverseBind[15]==1,"Non-affine inverse bind");
                m.bones.push_back(bone);}
            if(bc)m.influences.reserve(vc);
            if(bc)for(uint32_t v=0;v<vc;++v){Influence influence{};
                for(auto &j:influence.joints){j=r.value<uint32_t>();check(j<bc,"Invalid skin palette index");}
                influence.weights=r.vector<4>();float total=0;
                for(auto weight:influence.weights){check(weight>=0&&weight<=1,"Invalid skin weight");total+=weight;}
                check(std::abs(total-1)<1e-5f,"Skin weights must sum to one");m.influences.push_back(influence);}
        }
        if(version9){const auto gc=r.count(4096);uint32_t cursor=0;
            for(uint32_t g=0;g<gc;++g){Submesh group{r.value<uint32_t>(),r.value<uint32_t>(),r.string()};
                if(version10){const auto mode=r.count(5);if(mode<4)group.blend=Blend(mode);else if(mode==5)group.blend=Blend::Brighten;}
                if(version13){const auto mode=r.count(2);if(mode<2)group.uvOffsetEnabled=bool(mode);}
                if(version21)group.sides=SurfaceSides(r.count(2));
                check(group.firstIndex==cursor&&group.indexCount&&group.indexCount%3==0&&group.indexCount<=ic-cursor,"Invalid submesh range");
                cursor+=group.indexCount;m.submeshes.push_back(std::move(group));}
            check(!gc||cursor==ic,"Incomplete submesh coverage");}
        if(version11)for(uint32_t j=0,count=r.count(64);j<count;++j){
            MorphShape shape{r.value<uint32_t>(),r.number(),r.number(),r.number()};
            check(shape.node<nc&&!morphOwners[shape.node],"Invalid/duplicate morph target");morphOwners[shape.node]=true;
            check(shape.minimum<=shape.initial&&shape.initial<=shape.maximum,"Invalid morph limits");
            totalMorphDeltas+=vc;check(totalMorphDeltas<=1000000,"Morph geometry budget exceeded");
            shape.deltas.reserve(vc);
            for(uint32_t v=0;v<vc;++v)shape.deltas.push_back({r.vector<3>(),r.vector<3>()});
            m.morphs.push_back(std::move(shape));
        }
        meshes.push_back(std::move(m));
    }
    for(uint32_t i=0;i<cc;++i){
        Channel c;c.node=r.value<int32_t>();c.property=Property(r.count(version11?11:version4?10:(particles?8:6)));c.axis=r.count(c.property==Property::Control?15:2);
        c.cubic=r.flag();const auto before=r.count(version12?2:1),after=r.count(version12?2:1);
        c.repeatBefore=before!=0;c.repeatAfter=after!=0;c.relativeBefore=before==2;c.relativeAfter=after==2;c.dimensions=r.count(3);auto kc=r.count(65536);
        check(kc && (c.dimensions==1 || c.dimensions==3),"Invalid curve dimensions");
        check((c.node>=0 && c.node<int32_t(nc)) || (c.node==-1 && c.property==Property::Ambient),"Invalid animation target");
        const bool vector=c.property==Property::Position||c.property==Property::Scale||c.property==Property::Color||c.property==Property::Ambient||c.property==Property::ParticleColor;
        check(c.dimensions==(vector?3u:1u),"Animation property dimension mismatch");
        if(c.property==Property::UvOffset)check(c.axis<2 && (motionOnly||nodes[c.node].mesh>=0),"Invalid UV animation target/axis");
        if(c.property==Property::Control)check(!control(size_t(c.node),c.axis),"Ambiguous native control binding");
        if(c.property==Property::MorphWeight)check(c.axis==0&&(motionOnly||morphOwners[c.node]),"Invalid morph animation target");
        totalKeys+=kc;check(totalKeys<=1000000,"Scene curve budget exceeded");
        c.keys.reserve(kc);
        for(uint32_t k=0;k<kc;++k){Key key{r.number(),r.vector<3>(),r.vector<3>(),r.vector<3>()};
            check(c.keys.empty() || key.time>c.keys.back().time,"Non-increasing curve keys");c.keys.push_back(key);}
        channels.push_back(std::move(c));
    }
    if(particles)for(uint32_t i=0,ec=r.count(256);i<ec;++i){
        Emitter e;e.id=r.string();e.texture=r.string();e.node=r.count(nc?nc-1:0);e.capacity=r.count(4096);
        e.rate=r.number();e.minPercent=r.number();e.box=r.vector<3>();
        check(nc && e.capacity && e.rate>=0 && e.rate<=1000 && e.minPercent>=0 && e.minPercent<=100,"Invalid native emitter");
        check(std::all_of(e.box.begin(),e.box.end(),[](float f){return f>=0;}),"Negative emitter box extent");
        e.velocity=r.distribution<3>(7);e.acceleration=r.distribution<3>(2);e.color=r.distribution<4>(2);e.colorVelocity=r.distribution<4>(2);
        check(version19||e.velocity.mode!=3,"Spherical birth needs native scene 19");
        e.phase=r.distribution<2>(1);e.amplitude=r.distribution<3>(1);e.frequency=r.distribution<2>(1);e.growth=r.distribution<3>(1);
        e.angle=r.distribution<1>(1);e.spin=r.distribution<1>(1);e.scale=r.distribution<1>(2);e.scaleVelocity=r.distribution<1>(2);
        e.spriteStart=r.count(255);e.spriteRandomCount=r.count(256);e.spriteStride=r.count(255);e.spriteLoop=r.count(version3?2:0);
        const auto count=r.count(256);check(count,"Missing particle sprites");
        for(uint32_t j=0;j<count;++j){Sprite s{r.vector<4>(),r.vector<4>(),r.number()};check(s.durationTicks>0,"Invalid sprite duration");e.sprites.push_back(s);}
        if(version3){e.shape=r.count(11);e.removal=r.count(3);e.sway=r.count(1);e.worldVelocity=r.count(1);e.worldAcceleration=r.count(1);
            check(e.shape<=3||e.shape==8||e.shape==11||(version19&&e.shape==7)||(version20&&e.shape==5),"Unsupported particle shape");
            check(version19||!e.volumeRadial(),"Filled radial birth needs native scene 19");
            if(e.shape==11)check(nodes[e.node].parent>=0&&nodes[nodes[e.node].parent].mesh>=0,
                "Mesh emitter missing source geometry");
            e.cycleLimit=r.number();e.birthOffsetTicks=r.number();e.colorAcceleration=r.vector<4>();
            check((e.removal>=2||(version20&&!e.removal)) && e.cycleLimit>=0 && e.cycleLimit<=10000 && e.birthOffsetTicks>=0 && e.birthOffsetTicks<=600,"Invalid particle behavior controls");}
        if(version15)e.poolOwner=r.count(ec-1);
        if(version16)e.shapeBias=r.number();
        check(version20||!e.boxRadial(),"Radial box birth needs native scene 20");
        if(version17){e.trailPoints=r.count(2);e.birthMode=r.count(2);e.trailHistory=r.count(version20?3:2);e.trailStretch=r.number();e.trailAlphaLoss=r.number();e.trailHalfWidth=r.number();e.trailColor=r.vector<4>();
            check((e.trailPoints==0&&e.birthMode<2&&e.trailHistory==0)||(version20&&e.sphericalTrail()&&e.trailHalfWidth>0)||(e.trailPoints==2&&
                (e.birthMode==2||(e.birthMode==0&&(e.trailHistory==1||
                  (e.trailHistory==2&&!e.birthOffsetTicks&&e.shape==8&&e.velocity.mode==4))))&&
                e.trailHistory!=0&&e.trailHistory<=2&&e.sway==0&&e.trailHalfWidth>0),"Unsupported native trail family");
            check(e.trailStretch>=0&&e.trailStretch<=100&&e.trailAlphaLoss>=0&&e.trailAlphaLoss<=255&&
                e.trailHalfWidth>=0&&e.trailHalfWidth<=10000&&
                std::all_of(e.trailColor.begin(),e.trailColor.end(),[](float v){return v>=0&&v<=255;}),"Invalid native trail controls");}
        if(version19){
            uint32_t end=0;
            for(uint32_t j=0,parts=r.count(4096);j<parts;++j){
                end+=r.count(32767);
                e.birthPartEnds.push_back(end);
            }
        }
        if(version20)if(auto child=r.count(ec))e.birthChild=child-1;
        e.validateBirth(e.shape==11?&meshes.at(nodes.at(nodes.at(e.node).parent).mesh):nullptr);
        emitters.push_back(std::move(e));
    }
    if(version9)for(uint32_t i=0,qc=r.count(nc);i<qc;++i){
        QuaternionChannel c;c.node=r.value<uint32_t>();const auto before=r.count(version12?2:1),after=r.count(version12?2:1);
        c.repeatBefore=before!=0;c.repeatAfter=after!=0;c.relativeBefore=before==2;c.relativeAfter=after==2;const auto kc=r.count(65536);
        check(c.node<nc && kc,"Invalid quaternion target/key count");
        check(std::none_of(quaternions.begin(),quaternions.end(),[&](const auto &q){return q.node==c.node;}),"Duplicate quaternion target");
        check(std::none_of(channels.begin(),channels.end(),[&](const auto &v){return v.node==int32_t(c.node)&&v.property==Property::Rotation;}),"Conflicting Euler/quaternion animation");
        totalKeys+=kc;check(totalKeys<=1000000,"Scene curve budget exceeded");
        c.keys.reserve(kc);
        for(uint32_t k=0;k<kc;++k){QuaternionKey key{r.number(),r.vector<4>(),r.number(),r.number()};float norm=0;
            for(auto v:key.value)norm+=v*v;
            check(std::isfinite(norm)&&norm>1e-10f,"Invalid quaternion key");
            check(c.keys.empty()||key.time>c.keys.back().time,"Non-increasing quaternion keys");c.keys.push_back(key);}
        quaternions.push_back(std::move(c));
    }
    if(motion2){
        for(auto& c:channels){c.transition=r.flag();check(!c.transition||(c.cubic&&c.property!=Property::Control),"Invalid motion transition policy");}
        for(auto& c:quaternions)c.transition=r.count(2);
    }
    check(r.cursor==r.data.size(),"Trailing native scene data");
    check(!motionOnly||emitters.empty(),"Native motion contains particles");
}
Vec4 sample(const QuaternionChannel &c,float t){
    using namespace DirectX;
    check(std::isfinite(t)&&!c.keys.empty(),"Invalid quaternion sample");
    const auto &first=c.keys.front(),&last=c.keys.back();
    if(last.time>first.time&&((t<first.time&&c.relativeBefore)||(t>last.time&&c.relativeAfter))){
        const double cycles=std::floor((double(t)-first.time)/(last.time-first.time));check(std::abs(cycles)<=1e9,"Relative quaternion cycle budget exceeded");
        auto base=c;base.repeatBefore=base.repeatAfter=base.relativeBefore=base.relativeAfter=false;
        const auto pose=sample(base,float(double(t)-cycles*(last.time-first.time)));
        // Source 21d100..478 accumulates end * inverse(start), then
        // post-multiplies the in-range pose. Exponentiation avoids a cycle loop.
        auto delta=XMQuaternionMultiply(XMQuaternionInverse(XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(first.value.data()))),XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(last.value.data())));
        if(cycles<0)delta=XMQuaternionInverse(delta);auto power=XMQuaternionIdentity();auto count=uint64_t(std::abs(cycles));
        while(count){if(count&1)power=XMQuaternionNormalize(XMQuaternionMultiply(power,delta));delta=XMQuaternionNormalize(XMQuaternionMultiply(delta,delta));count>>=1;}
        auto value=XMQuaternionMultiply(power,XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(pose.data())));Vec4 result;
        XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(result.data()),XMQuaternionNormalize(value));return result;
    }
    if(last.time>first.time&&((t<first.time&&c.repeatBefore)||(t>last.time&&c.repeatAfter))){
        const float duration=last.time-first.time;t=first.time+std::fmod(std::fmod(t-first.time,duration)+duration,duration);}
    auto value=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(first.value.data()));
    if(t>=last.time)value=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(last.value.data()));
    else if(t>first.time){
        const auto right=std::upper_bound(c.keys.begin(),c.keys.end(),t,[](float v,const QuaternionKey &k){return v<k.time;});
        const auto &a=*(right-1),&b=*right;const float u=(t-a.time)/(b.time-a.time),u2=u*u;
        const float eased=u2*(3-2*u)+u*(1-u)*(1-u)*a.outgoing+(u-1)*u2*b.incoming;
        auto qa=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(a.value.data()));
        auto qb=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(b.value.data()));
        float dot=XMVectorGetX(XMVector4Dot(qa,qb));if(dot<0){qb=XMVectorNegate(qb);dot=-dot;}
        const float angle=std::acos(std::clamp(dot,0.f,1.f));
        // The source uses linear interpolation only below 0.01 radians,
        // then normalizes both paths. Easing tangents are segment-relative.
        if(angle<.01f)value=XMVectorLerp(qa,qb,eased);
        else value=XMVectorAdd(XMVectorScale(qa,std::sin((1-eased)*angle)/std::sin(angle)),XMVectorScale(qb,std::sin(eased*angle)/std::sin(angle)));
    }
    check(XMVectorGetX(XMVector4LengthSq(value))>1e-10f,"Degenerate quaternion sample");
    Vec4 result;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(result.data()),XMQuaternionNormalize(value));return result;
}
Vec3 sample(const Channel &c,float t) {
    check(std::isfinite(t) && !c.keys.empty(),"Invalid animation sample");
    const auto &first=c.keys.front(),&last=c.keys.back();
    if(last.time>first.time&&((t<first.time&&c.relativeBefore)||(t>last.time&&c.relativeAfter))){
        const double cycles=std::floor((double(t)-first.time)/(last.time-first.time));check(std::abs(cycles)<=1e9,"Relative curve cycle budget exceeded");
        auto base=c;base.repeatBefore=base.repeatAfter=base.relativeBefore=base.relativeAfter=false;
        auto value=sample(base,float(double(t)-cycles*(last.time-first.time)));
        for(uint32_t i=0;i<c.dimensions;++i)value[i]+=float(cycles)*(last.value[i]-first.value[i]);return value;
    }
    if(last.time>first.time && ((t<first.time && c.repeatBefore) || (t>last.time && c.repeatAfter))){
        const float duration=last.time-first.time;
        t=first.time+std::fmod(std::fmod(t-first.time,duration)+duration,duration);
    }
    if(t<=first.time)return first.value;
    if(t>=last.time)return last.value;
    const auto right=std::upper_bound(c.keys.begin(),c.keys.end(),t,[](float v,const Key &k){return v<k.time;});
    const auto &a=*(right-1),&b=*right;
    if(!c.cubic)return a.value;
    const float u=(t-a.time)/(b.time-a.time),u2=u*u,u3=u2*u;
    Vec3 result{};
    // Authoring tangents are normalized-segment displacements, not per-tick
    // velocities. Multiplying them by duration would wildly overshoot.
    for(uint32_t i=0;i<c.dimensions;++i)
        result[i]=(2*u3-3*u2+1)*a.value[i]+(u3-2*u2+u)*a.outgoing[i]+(-2*u3+3*u2)*b.value[i]+(u3-u2)*b.incoming[i];
    return result;
}
std::optional<float> markerTime(const Channel &c,float value){
    check(std::isfinite(value)&&!c.keys.empty()&&c.dimensions==1,"Invalid marker query");
    // Original controller 0x278538..0x278588 scans the whole key list and
    // overwrites the selected time for every exact-value match.
    for(auto i=c.keys.rbegin();i!=c.keys.rend();++i)if(i->value[0]==value)return i->time;
    return std::nullopt;
}
std::optional<float> nextKeyTime(const Channel &c,float ticks){
    check(std::isfinite(ticks)&&!c.keys.empty(),"Invalid key-time query");
    const auto i=std::upper_bound(c.keys.begin(),c.keys.end(),ticks,[](float t,const Key &k){return t<k.time;});
    return i==c.keys.end()?std::nullopt:std::optional<float>(i->time);
}
Frame Scene::evaluate(float ticks) const {
    return evaluate(ticks,{});
}
Frame Scene::evaluate(float ticks,std::span<const NodeAnimation> animation) const {
    return evaluate(ticks,animation,{});
}
Frame Scene::evaluate(float ticks,std::span<const NodeAnimation> animation,std::span<const MotionSample> motions,std::vector<LocalPose>* localPose) const {
    using namespace DirectX;
    check(!motionOnly,"Motion assets must be bound to a native actor before evaluation");
    check(std::isfinite(ticks),"Invalid scene time");
    check(animation.empty()||animation.size()==nodes.size(),"Invalid actor animation count");
    for(const auto &a:animation)check(std::isfinite(a.ticks)&&std::isfinite(a.opacity)&&a.opacity>=0&&a.opacity<=1,"Invalid actor animation state");
    // Only copy the fields that channels or scripted placement can modify.
    // In particular, don't allocate every actor and mesh name on every pose.
    struct AnimatedNode {
        Vec3 position,scale;
        Vec4 rotation,color;
        int32_t parent;
        float fov;
        bool visible;
    };
    std::vector<AnimatedNode> local;local.reserve(nodes.size());
    for(const auto& n:nodes)local.push_back({n.position,n.scale,n.rotation,n.color,n.parent,n.fov,n.visible});
    std::vector<Vec3> euler(nodes.size());std::vector<bool> rotationDriven(nodes.size());Frame frame;frame.ticks=ticks;
    frame.morphWeights.resize(nodes.size());
    if(!emitters.empty()){frame.emissionRates.resize(nodes.size());for(const auto& e:emitters)frame.emissionRates.at(e.node)=e.rate;}
    for(const auto& mesh:meshes)for(const auto& shape:mesh.morphs){check(shape.node<nodes.size(),"Invalid morph owner");frame.morphWeights[shape.node]=shape.initial;}
    // An explicit script enable changes an actor's authored initial visibility.
    // Its own visibility animation can still hide it, and a disabled script
    // gate remains authoritative. Opacity-only commands do not activate actors.
    if(!animation.empty())for(size_t i=0;i<local.size();++i)if(animation[i].activate)local[i].visible=true;
    std::vector<std::array<float,2>> uvOffsets(nodes.size());
    for(size_t i=0;i<nodes.size();++i)if(nodes[i].mesh>=0)uvOffsets[i]=meshes.at(nodes[i].mesh).material.uvOffset;
    if(!animation.empty()){frame.animationTicks.reserve(nodes.size());for(const auto &a:animation)frame.animationTicks.push_back(a.ticks);}
    std::vector<bool> replaced;
    if(!motions.empty()){replaced.resize(nodes.size());for(const auto &m:motions){
        check(std::isfinite(m.ticks),"Invalid motion clock");
        for(auto node:m.nodes){check(node<nodes.size()&&!replaced[node],"Overlapping actor motion owners");replaced[node]=true;}
    }}
    auto apply=[&](const Channel &c,float time){if(c.property==Property::Control)return;
        const auto v=sample(c,time);
        if(c.property==Property::Ambient){frame.ambient=v;return;}
        auto &n=local.at(c.node);
        switch(c.property){
        case Property::Position:n.position=v;break;
        case Property::Scale:n.scale=v;break;
        case Property::Rotation:euler[c.node][c.axis]=v[0];rotationDriven[c.node]=true;break;
        // Source1ce870 accepts a scalar visibility curve, not only step keys.
        // Both the static/Hermite variants and ordinary step variant hide
        // below one half. Nonzero tangents must not reveal a node too early.
        case Property::Visibility:n.visible=v[0]>=.5f;break;
        case Property::Color:std::copy(v.begin(),v.end(),n.color.begin());break;
        case Property::Opacity:n.color[3]=v[0];break;
        case Property::UvOffset:uvOffsets[c.node].at(c.axis)=v[0];break;
        case Property::MorphWeight:frame.morphWeights.at(c.node)=v[0];break;
        case Property::EmissionRate:if(!frame.emissionRates.empty())frame.emissionRates.at(c.node)=v[0];break;
        case Property::ParticleColor:
            for(unsigned j=0;j<3;++j)frame.birthControls.push_back({uint32_t(c.node),c.property,j,v[j]});
            break;
        case Property::BirthVelocity:case Property::BirthSpread:
        case Property::BirthExtent:case Property::BirthVerticalSpeed:case Property::BirthRadialSpeed:case Property::BirthCone:case Property::BirthScale:
            check(c.axis<3&&c.dimensions==1&&std::isfinite(v[0])&&std::abs(v[0])<=1e6f&&
                (c.property!=Property::BirthExtent||v[0]>=0),"Invalid emitter motion value");
            frame.birthControls.push_back({uint32_t(c.node),c.property,c.axis,v[0]});break;
        default:break;
        }
    };
    for(const auto &c:channels)if(replaced.empty()||c.node<0||!replaced.at(c.node))
        apply(c,animation.empty()||c.node<0?ticks:animation[size_t(c.node)].ticks);
    auto quaternion=[&](const QuaternionChannel &c,float time){check(c.node<local.size()&&!rotationDriven[c.node],"Conflicting/invalid quaternion animation");
        local[c.node].rotation=sample(c,time);};
    for(const auto &c:quaternions)if(replaced.empty()||!replaced.at(c.node))quaternion(c,animation.empty()?ticks:animation[c.node].ticks);
    for(const auto &m:motions){
        for(const auto &c:m.channels){check(c.node>=0&&size_t(c.node)<nodes.size(),"Invalid bound motion channel");
            apply(c,animation.empty()?m.ticks:animation[size_t(c.node)].ticks);}
        for(const auto &c:m.quaternions){check(c.node<nodes.size(),"Invalid bound motion quaternion");
            quaternion(c,animation.empty()?m.ticks:animation[c.node].ticks);}
        for(const auto &c:m.transitionChannels){check(c.node>=0&&size_t(c.node)<nodes.size()&&!c.keys.empty(),"Invalid transition target");const auto time=animation.empty()?m.ticks:animation[size_t(c.node)].ticks;
            if(time<c.keys.back().time)apply(c,time);}
        for(const auto &c:m.transitionQuaternions){check(c.node<nodes.size()&&!c.keys.empty(),"Invalid quaternion transition target");const auto time=animation.empty()?m.ticks:animation[c.node].ticks;
            if(time<c.keys.back().time)quaternion(c,time);}
    }
    if(!animation.empty())for(size_t i=0;i<local.size();++i){const auto &a=animation[i];
        auto finite=[](const Vec3 &v){return std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x);});};
        if(a.position){check(finite(*a.position),"Invalid scripted position");local[i].position=*a.position;}
        if(a.scale){check(finite(*a.scale),"Invalid scripted scale");local[i].scale=*a.scale;}
        if(a.parent){check(*a.parent>=-1&&*a.parent<int32_t(local.size())&&*a.parent!=int32_t(i),"Invalid attached parent");local[i].parent=*a.parent;}
        if(a.rotation){check(finite(*a.rotation),"Invalid scripted rotation");euler[i]=*a.rotation;rotationDriven[i]=true;}
        if(a.passiveRotation){check(!a.rotation&&std::all_of(a.passiveRotation->begin(),a.passiveRotation->end(),[](float v){return std::isfinite(v);}),"Conflicting/invalid scripted quaternion");
            local[i].rotation=*a.passiveRotation;rotationDriven[i]=false;}
        if(a.cameraFov){check(local[i].fov>0&&std::isfinite(*a.cameraFov)&&*a.cameraFov>0&&*a.cameraFov<3.14159265f,"Invalid scripted lens");local[i].fov=*a.cameraFov;}
    }
    for(const auto& mesh:meshes)for(const auto& shape:mesh.morphs)
        frame.morphWeights[shape.node]=std::clamp(frame.morphWeights[shape.node],shape.minimum,shape.maximum);
    frame.cameraFov.reserve(local.size());for(const auto &n:local)frame.cameraFov.push_back(n.fov);
    if(localPose){localPose->clear();localPose->reserve(local.size());for(size_t i=0;i<local.size();++i){const auto& n=local[i];
        localPose->push_back({n.position,n.scale,euler[i],n.rotation,n.color,rotationDriven[i],n.visible,uvOffsets[i],frame.morphWeights[i]});}}
    frame.nodes.resize(nodes.size());std::vector<Matrix> hierarchy(nodes.size());std::vector<uint8_t> assembled(nodes.size());
    std::vector<Vec4> inheritedTint(nodes.size(),Vec4{1,1,1,1});
    const auto assemble=[&](auto&& self,size_t i,size_t depth)->void{const auto &n=local[i];
        if(assembled[i]==2)return;check(assembled[i]==0&&depth<1024,"Cyclic/excessive attached hierarchy");assembled[i]=1;
        if(n.parent>=0)self(self,size_t(n.parent),depth+1);
        auto q=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(n.rotation.data()));
        // FSS stores the passive/inverse orientation. FAS Euler angles are
        // active: Leaf01's -0.086268 first key matches conjugate(FSS +0.04312).
        q=XMQuaternionConjugate(q);
        if(rotationDriven[i])q=XMQuaternionRotationRollPitchYaw(euler[i][0],euler[i][1],euler[i][2]);
        q=detail::poseRotation(q);
        auto w=XMMatrixScaling(n.scale[0],n.scale[1],n.scale[2]) * XMMatrixRotationQuaternion(q)*XMMatrixTranslation(n.position[0],n.position[1],n.position[2]);
        Pose p{};p.color=n.color;p.visible=n.visible;p.uvOffset=uvOffsets[i];
        if(!animation.empty()&&animation[i].tint)inheritedTint[i]=*animation[i].tint;
        if(n.parent>=0)for(size_t k=0;k<4;++k)inheritedTint[i][k]*=inheritedTint[n.parent][k];
        if(!animation.empty()){p.visible=p.visible&&animation[i].enabled;p.color[3]*=animation[i].opacity;}
        if(n.parent>=0){const auto &parent=frame.nodes.at(n.parent);
            w=w*XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(hierarchy[n.parent].data()));
            p.visible=p.visible && parent.visible;
            if(nodes[i].inheritColor)for(size_t j=0;j<4;++j)p.color[j]*=parent.color[j];
        }
        XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(hierarchy[i].data()),w);
        w=detail::geometryWorld(nodes[i],w);
        XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(p.world.data()),w);frame.nodes[i]=p;assembled[i]=2;
    };
    for(size_t i=0;i<local.size();++i)assemble(assemble,i,0);
    // A hidden sampling mesh is not a visibility switch for its emitter.
    // Preserve the emitter's own gate and every ancestor above the mesh.
    for(const auto& e:emitters)if(e.shape==11){
        const auto parent=local.at(e.node).parent;
        check(parent>=0&&parent==nodes[e.node].parent,"Detached particle sampling mesh");
        const auto ancestor=local.at(parent).parent;
        frame.nodes[e.node].visible=local[e.node].visible&&(ancestor<0||frame.nodes.at(ancestor).visible)&&
            (animation.empty()||(animation[e.node].enabled&&animation[parent].enabled));
    }
    // Event material multipliers follow the hierarchy independently of FSS's
    // authored color-inheritance flag. Apply after assembly so inherited node
    // colors cannot multiply the same event tint a second time.
    for(size_t i=0;i<local.size();++i)for(size_t k=0;k<4;++k)frame.nodes[i].color[k]*=inheritedTint[i][k];
    frame.hierarchy=std::move(hierarchy);return frame;
}
std::vector<Matrix> skinPalette(const Mesh &mesh,const Frame &frame,int32_t owner,size_t placement){
    using namespace DirectX;
    check(mesh.bones.size()<=256 && mesh.influences.size()==mesh.vertices.size(),"Invalid skin binding");
    check(frame.hierarchy.size()==frame.nodes.size(),"Missing skeletal hierarchy");
    // Skin matrices already include world space. Convert the posed owner
    // back to its mesh space before applying this instance's own world.
    auto instance=XMMatrixIdentity();
    if(owner>=0){
        const auto source=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes.at(owner).world.data()));
        const auto target=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes.at(placement).world.data()));
        const float det=XMVectorGetX(XMMatrixDeterminant(source));
        // Some visibility curves collapse their parent to zero on transition.
        // Never send a non-finite palette to the GPU.
        if(std::isfinite(det)&&std::abs(det)>1.e-12f)instance=XMMatrixInverse(nullptr,source)*target;
        else instance=XMMatrixScaling(0,0,0);
    }
    std::vector<Matrix> palette;palette.reserve(mesh.bones.size());
    for(const auto &bone:mesh.bones){check(bone.node<frame.hierarchy.size(),"Invalid skin bone");Matrix matrix;
        const auto bind=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(bone.inverseBind.data()));
        const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes[bone.node].world.data()));
        const auto posed=bind*world;
        XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(matrix.data()),owner>=0?posed*instance:posed);palette.push_back(matrix);}
    return palette;
}
void Scene::appendActor(Scene part){
    // Append before any controllers, collision data or renderer bind to
    // this scene. Mesh palette indices are local; their bones are not.
    check(!part.motionOnly&&part.ticksPerSecond==ticksPerSecond&&
          part.nodes.size()+nodes.size()<=100000&&part.meshes.size()+meshes.size()<=50000,
          "Invalid actor scene");
    const auto base=uint32_t(nodes.size()),firstMesh=uint32_t(meshes.size()),pool=uint32_t(emitters.size());
    for(auto& n:part.nodes){
        check(n.name.starts_with("Actor/")&&fileNames_.emplace(n.name,nodes.size()).second,
              "Invalid or duplicate party node");
        // A few rigs include a local camera and aim node. Keep them in
        // the rig's namespace; the arena's active camera stays unchanged.
        if(n.fov)n.cameraTarget+=base;
        if(n.parent>=0)n.parent+=base;
        if(n.mesh>=0)n.mesh+=firstMesh;
        if(n.meshSource>=0)n.meshSource+=int32_t(base);
        nodes.push_back(std::move(n));
    }
    for(auto& m:part.meshes){
        for(auto& b:m.bones)b.node+=base;
        for(auto& d:m.morphs)d.node+=base;
        meshes.push_back(std::move(m));
    }
    for(auto& c:part.channels){check(c.node>=0,"Unexpected global actor track");c.node+=base;channels.push_back(std::move(c));}
    for(auto& c:part.quaternions){c.node+=base;quaternions.push_back(std::move(c));}
    for(auto& e:part.emitters){
        e.rebase(base,pool);emitters.push_back(std::move(e));
    }
}
size_t Scene::find(const std::string &name)const {
    const auto cached=fileNames_.find(name);
    if(cached!=fileNames_.end()&&cached->second<nodes.size()&&nodes[cached->second].name==name)return cached->second;
    for(size_t i=0;i<nodes.size();++i)if(nodes[i].name==name)return i;
    throw std::runtime_error("Unknown native scene node: "+name);
}
const Channel *Scene::control(size_t node,uint32_t slot)const {
    check(node<nodes.size() && slot<=15,"Invalid control binding query");
    const Channel *found=nullptr;
    for(const auto &c:channels)if(c.property==Property::Control && c.node==int32_t(node) && c.axis==slot){
        check(!found,"Ambiguous native control binding");found=&c;}
    return found;
}
std::optional<float> Scene::controlValue(size_t node,float ticks,uint32_t slot)const {
    check(std::isfinite(ticks),"Invalid control sample time");
    const auto *c=control(node,slot);return c?std::optional<float>(sample(*c,ticks)[0]):std::nullopt;
}
}
