#include "shadows.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>
namespace radiata::scene {
namespace {
void check(bool v,const char* why){if(!v)throw std::runtime_error(why);}
Vec3 sub(Vec3 a,Vec3 b){for(size_t i=0;i<3;++i)a[i]-=b[i];return a;}
float dot(Vec3 a,Vec3 b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Vec3 cross(Vec3 a,Vec3 b){return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
Vec3 point(Vec3 p,const Matrix& m){return {p[0]*m[0]+p[1]*m[4]+p[2]*m[8]+m[12],p[0]*m[1]+p[1]*m[5]+p[2]*m[9]+m[13],p[0]*m[2]+p[1]*m[6]+p[2]*m[10]+m[14]};}
Vec3 location(const Matrix& m){return {m[12],m[13],m[14]};}
}
void ProjectedShadows::addCasters(const std::filesystem::path& path){
    std::ifstream in(path);std::string magic,name,actor;size_t count;
    check(bool(in>>magic>>count)&&magic=="RADIATA_SHADOW_CASTERS_V1"&&count<=128,"Invalid party shadows");
    for(size_t i=0;i<count;++i){
        Caster c{};
        check(bool(in>>std::quoted(name)>>std::quoted(actor)>>c.offset>>c.height>>c.opacity>>c.lights),"Invalid party shadow caster");
        c.node=scene_.find(name);c.actor=scene_.find(actor);
        check(scene_.nodes[c.node].mesh>=0&&std::isfinite(c.offset)&&c.height>0&&c.height<10000&&c.opacity>=0&&c.opacity<=1&&c.lights<=4,"Invalid party caster parameters");
        check(std::none_of(casters_.begin(),casters_.end(),[&](auto x){return x.node==c.node;}),"Duplicate shadow caster");
        casters_.push_back(c);
    }
    check(!(in>>magic),"Trailing party shadow data");
}
Matrix ProjectedShadows::projection(Vec4 plane,Vec4 light){
    float d=0;for(size_t i=0;i<4;++i)d+=plane[i]*light[i];
    check(std::isfinite(d)&&std::abs(d)>1e-6f,"Degenerate shadow light/plane");
    // Divide by dot to keep homogeneous W positive for directional lights.
    Matrix result{};for(size_t r=0;r<4;++r)for(size_t c=0;c<4;++c)result[r*4+c]=(r==c?1.f:0.f)-plane[r]*light[c]/d;
    return result;
}
ProjectedShadows::ProjectedShadows(const Scene& s,const std::filesystem::path& path):scene_(s){
    std::ifstream in(path);std::string magic,name,actor;size_t count;
    check(bool(in>>magic>>count)&&(magic=="RADIATA_PROJECTED_SHADOWS_V1"||magic=="RADIATA_PROJECTED_SHADOWS_V2")&&count<=1024,"Invalid shadow catalog");
    const bool version2=magic=="RADIATA_PROJECTED_SHADOWS_V2";
    for(size_t i=0;i<count;++i){Caster c{};check(bool(in>>std::quoted(name)>>std::quoted(actor)>>c.offset>>c.height>>c.opacity>>c.lights),"Invalid shadow caster");
        c.node=s.find(name);c.actor=s.find(actor);check(s.nodes[c.node].mesh>=0&&std::isfinite(c.offset)&&c.height>0&&c.height<10000&&c.opacity>=0&&c.opacity<=1&&c.lights<=4,"Invalid shadow caster parameters");
        check(std::none_of(casters_.begin(),casters_.end(),[&](auto x){return x.node==c.node;}),"Duplicate shadow caster");casters_.push_back(c);}
    check(bool(in>>count)&&count<=1024,"Invalid shadow lights");
    for(size_t i=0;i<count;++i){Light l{};check(bool(in>>std::quoted(name)>>std::quoted(actor)>>l.type>>l.nearDistance>>l.farDistance>>l.cosine),"Invalid shadow light");
        if(version2){uint32_t attenuate,bounded;check(bool(in>>l.coneInverse>>l.opacity>>l.falloff>>attenuate>>bounded)&&attenuate<=1&&bounded<=1,"Invalid shadow falloff");
            l.attenuate=attenuate!=0;l.bounded=bounded!=0;l.legacy=false;
            check(l.nearDistance>0&&l.farDistance>0&&l.falloff<=2&&std::isfinite(l.coneInverse)&&l.coneInverse>=0,"Invalid shadow attenuation");}
        else check(bool(in>>l.opacity)&&l.farDistance>l.nearDistance&&l.nearDistance>=0,"Invalid legacy shadow light");
        l.node=s.find(name);l.target=s.find(actor);check(l.type<=2&&std::isfinite(l.nearDistance)&&std::isfinite(l.farDistance)&&l.cosine>=-1&&l.cosine<=1&&l.opacity>=0&&l.opacity<=1,"Invalid shadow light parameters");
        // Mines reuse SUN lights without a sky. Preserve interior ambient
        // compensation there, but use the authored opacity in open sunlight.
        if(!l.type&&name.starts_with("Map/")&&name.find("/WLD_SUN")!=std::string::npos){
            const auto sky=name.substr(0,name.rfind('/'))+"/WLD_sky";
            l.outdoorSun=std::any_of(s.nodes.begin(),s.nodes.end(),[&](const auto& n){return n.mesh>=0&&n.name.starts_with(sky);});
        }
        lights_.push_back(l);}
    check(bool(in>>count)&&count<=1024,"Invalid shadow receivers");std::vector<size_t> roots;
    for(size_t i=0;i<count;++i){check(bool(in>>std::quoted(name)),"Missing shadow receiver");roots.push_back(s.find(name));}
    check(!(in>>name),"Trailing shadow catalog data");
    for(size_t i=0;i<s.nodes.size();++i){const auto& n=s.nodes[i];if(n.mesh<0)continue;
        bool receiver=false;for(int64_t p=i;p>=0;p=s.nodes[p].parent)if(std::find(roots.begin(),roots.end(),size_t(p))!=roots.end()){receiver=true;break;}
        if(!receiver)continue;const auto& m=s.meshes[n.mesh];if(!m.bones.empty()||m.material.blend!=Blend::Opaque)continue;
        if(m.indices.empty())continue;
        auto& triangles=receivers_.emplace_back(Receiver{i,{}}).triangles;
        triangles.reserve(m.indices.size()/3);
        for(size_t k=0;k<m.indices.size();k+=3)triangles.push_back({m.vertices.at(m.indices[k]).position,m.vertices.at(m.indices[k+1]).position,m.vertices.at(m.indices[k+2]).position});
    }
    check(!casters_.empty()&&!lights_.empty()&&!receivers_.empty(),"Incomplete native shadow bindings");
}
std::optional<Vec4> ProjectedShadows::ground(const Frame& f,Vec3 p,float height)const{
    float best=1e30f;std::optional<Vec4> plane;
    // Y points down in the native asset coordinate system. Search starts at
    // the authored actor-height offset, not at a hardcoded world floor.
    p[1]-=height;
    // Entire districts are resident together. Reject a hidden receiver once,
    // not once per triangle per character. Preserve tie order and live poses.
    for(const auto& receiver:receivers_){
      if(!f.nodes[receiver.node].visible)continue;
      const auto& m=f.nodes[receiver.node].world;
      for(const auto& t:receiver.triangles){
        const auto a=point(t.a,m),b=point(t.b,m),c=point(t.c,m);const auto u=sub(b,a),v=sub(c,a);auto n=cross(u,v);
        const float length=std::sqrt(dot(n,n));if(length<1e-5f||std::abs(n[1])<length*.2f)continue;
        const float det=u[0]*v[2]-v[0]*u[2];if(std::abs(det)<1e-5f)continue;
        const float x=p[0]-a[0],z=p[2]-a[2],s=(x*v[2]-v[0]*z)/det,q=(u[0]*z-x*u[2])/det;
        if(s<-.0001f||q<-.0001f||s+q>1.0001f)continue;
        const float y=a[1]+s*u[1]+q*v[1],distance=y-p[1];if(distance<0||distance>=best)continue;
        best=distance;const float divisor=n[1]<0?length:-length;for(auto& component:n)component/=divisor;plane=Vec4{n[0],n[1],n[2],-dot(n,a)};
      }
    }return plane;
}
ShadowFrame ProjectedShadows::evaluate(const Frame& f)const{
    check(f.nodes.size()==scene_.nodes.size(),"Invalid shadow frame");ShadowFrame result;
    for(const auto& c:casters_){
        result.owners.push_back(c.node);
        if(!f.nodes[c.node].visible||f.nodes[c.node].color[3]<=0)continue;
        append(result.draws,f,location(f.hierarchy.at(c.actor)),c,f.nodes[c.node].color[3]);
    }
    return result;
}
std::vector<ShadowDraw> ProjectedShadows::project(const Frame& field,Vec3 position,float height)const{
    check(field.nodes.size()==scene_.nodes.size()&&field.hierarchy.size()==scene_.nodes.size(),"Invalid shadow frame");
    check(height>0&&height<10000&&std::all_of(position.begin(),position.end(),[](float v){return std::isfinite(v);}),
          "Invalid field shadow placement");
    std::vector<ShadowDraw> draws;
    append(draws,field,position,Caster{0,0,4.f,height,1.f,3},1.f);
    return draws;
}
void ProjectedShadows::append(std::vector<ShadowDraw>& draws,const Frame& f,Vec3 p,const Caster& c,float alphaScale)const{
    auto plane=ground(f,p,c.height);if(!plane)return;
    // Native plane offset follows the source receiver bias; depth bias is
    // handled by the GPU rasterizer and does not alter silhouette geometry.
    (*plane)[3]-=c.offset;
    struct Candidate {Vec4 light;float alpha;bool outdoorSun;};std::vector<Candidate> candidates;
    for(const auto& l:lights_){if(!f.nodes[l.node].visible)continue;auto pos=location(f.hierarchy[l.node]),target=location(f.hierarchy[l.target]);auto dir=sub(pos,target);
        const float length=std::sqrt(dot(dir,dir));if(length<1e-5f)continue;for(auto& x:dir)x/=length;
        float alpha=l.opacity;Vec4 light{dir[0],dir[1],dir[2],0};
        if(l.type){const auto toward=sub(p,pos);const float distance=std::sqrt(dot(toward,toward));
            if(l.legacy){alpha*=std::clamp((l.farDistance-distance)/(l.farDistance-l.nearDistance),0.f,1.f);
                if(l.type==2&&distance>0&&-dot(toward,dir)/distance<l.cosine)continue;}
            else {
                // +268 is the source attenuation scale. Cone angles do
                // not impose a near/far distance on omnidirectional lights.
                const float scale=l.nearDistance;
                const float factor=l.falloff==2?scale*scale/(scale*scale+distance*distance):scale/std::sqrt(scale+distance*distance);
                const float cutoff=l.falloff==2?scale*scale/(l.farDistance*l.farDistance):scale/l.farDistance;
                if(l.bounded&&factor<=cutoff)continue;
                if(l.attenuate&&l.falloff)alpha*=factor;
                if(l.type==2&&distance>0){const float cosine=-dot(toward,dir)/distance;
                    alpha*=cosine>0?std::clamp((cosine*cosine-l.cosine)*l.coneInverse,0.f,1.f):0.f;}
            }
            light={pos[0],pos[1],pos[2],1};}
        float dp=0;for(size_t i=0;i<4;++i)dp+=(*plane)[i]*light[i];if(std::abs(dp)<1e-6f||alpha<=.001f)continue;
        candidates.push_back({light,alpha,l.outdoorSun});}
    std::stable_sort(candidates.begin(),candidates.end(),[](auto a,auto b){return a.alpha>b.alpha;});
    for(size_t i=0;i<std::min(size_t(c.lights),candidates.size());++i)draws.push_back({c.node,projection(*plane,candidates[i].light),std::clamp(c.opacity*candidates[i].alpha*alphaScale,0.f,1.f),candidates[i].outdoorSun});
}
}
