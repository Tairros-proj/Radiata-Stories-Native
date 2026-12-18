#include "combat_facing.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}}
float combatAttackFacingAngle(CombatTargetPosition self,CombatTargetPosition target,Vec4 q){
    for(float p:{self.x,self.y,self.z,target.x,target.y,target.z})require(std::isfinite(p),"Invalid combat facing position");
    float norm=0;for(float p:q){require(std::isfinite(p),"Invalid combat facing quaternion");norm+=p*p;}
    require(std::isfinite(norm)&&std::abs(norm-1.f)<=.001f,"Combat facing requires the source unit-orientation contract");
    const auto [x,y,z,w]=q;
    // Matrix1ea9e0 enters VU0 at720, AFTER its separate normalization entry.
    // Retain the actual slightly-rounded unit quaternion and identity-seeded
    // diagonal; do not normalize here or substitute scalar ww-xx-yy+zz.
    const float row1z=2.f*y*z+2.f*w*x;
    const float row2x=2.f*x*z+2.f*w*y;
    const float row2z=(1.f-2.f*x*x)-2.f*y*y;
    const float pitch=-std::asin(std::clamp(row1z,-1.f,1.f));
    const float cosine=std::cos(pitch);float heading=0;
    if(cosine!=0){heading=std::acos(std::clamp(row2z/cosine,-1.f,1.f));if(row2x*cosine>0)heading=-heading;}
    const float dx=target.x-self.x,dz=target.z-self.z;
    require(std::isfinite(dx)&&std::isfinite(dz),"Combat facing displacement overflow");
    constexpr float tau=6.283185482025146484375f,pi=3.1415927410125732421875f;
    float destination=std::fmod(std::atan2(dx,dz),tau);if(destination<0)destination+=tau;
    heading=std::fmod(heading,tau);if(heading<0)heading+=tau;
    float angle=std::abs(heading-destination);if(angle>pi)angle=tau-angle;return angle;
}
}
