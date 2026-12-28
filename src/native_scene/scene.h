#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// Native authoring/runtime boundary. No console types or compatibility headers.
namespace radiata::scene {
using Vec3 = std::array<float,3>;
using Vec4 = std::array<float,4>;
using Matrix = std::array<float,16>; // Row-vector, row-major.
struct Vertex { Vec3 position, normal; std::array<float,2> uv; Vec4 color; };
struct Influence {std::array<uint32_t,4> joints;Vec4 weights;};
struct Bone {uint32_t node;Matrix inverseBind;};
struct MorphDelta {Vec3 position,normal;};
struct MorphShape {uint32_t node;float initial=0,minimum=0,maximum=100;std::vector<MorphDelta> deltas;};
enum class Lighting : uint32_t { Unlit, Ambient };
enum class Blend : uint32_t { Opaque, Alpha, Add, Subtract, Brighten };
enum class SurfaceSides : uint32_t { Inherit, Front, Both };
struct Submesh {uint32_t firstIndex,indexCount;std::string texture;std::optional<Blend> blend;std::optional<bool> uvOffsetEnabled;
    SurfaceSides sides=SurfaceSides::Inherit;};
struct Material {
    bool uvOffsetEnabled=false;
    uint32_t uvFractionBits=0;
    std::array<float,2> uvOffset{};
    Lighting lighting=Lighting::Ambient; // Legacy previews applied ambient to all materials.
    Blend blend=Blend::Alpha;
    bool depthWrite=false; // Legacy authored 2D scenes retain their accepted ordering.
    bool cullBack=false;
    bool reverseWinding=false; // Runtime winding classification for reflected source meshes.
    SurfaceSides sides=SurfaceSides::Inherit;
};
struct Mesh {
    std::string id, texture;std::vector<Vertex> vertices;std::vector<uint32_t> indices;Material material;
    std::vector<Bone> bones;std::vector<Influence> influences;
    std::vector<Submesh> submeshes;
    std::vector<MorphShape> morphs;
};
struct Node {
    std::string name;
    int32_t parent=-1, mesh=-1;
    bool visible=true;
    uint32_t cameraTarget=0;
    Vec3 position{}, scale{1,1,1}, geometryPosition{}, geometryScale{1,1,1};
    Vec4 rotation{0,0,0,1}, geometryRotation{0,0,0,1}, color{1,1,1,1};
    float fov=0, nearPlane=1, farPlane=100000;
    bool inheritColor=true; // Explicit native policy; imported FSS draw tint is actor-local.
    bool fitSkeletalNearPlane=false;
    // Authored drawable camera routing, independent of actor transforms.
    // 0: main scene camera; 1: fixed source screen camera, final overlay pass.
    uint32_t cameraSpace=0;
    // World-space transient effects sort after mixed opaque/transparent
    // environment batches. Keep depth tests against actors and solid walls.
    bool lateTranslucent=false;
    bool effectSurface=false; // Runtime classification; never inferred from brightness.
    int32_t meshSource=-1; // Resolved placement owning a shared map skin.
};
enum class Property : uint32_t { Position, Scale, Rotation, Visibility, Color, Opacity, Ambient, EmissionRate, ParticleColor, UvOffset, Control, MorphWeight,
    BirthExtent, BirthVerticalSpeed, BirthRadialSpeed, BirthCone, BirthScale, BirthVelocity, BirthSpread };
template<size_t N> struct Distribution {uint32_t mode=0;std::array<float,N> mean{},spread{};};
struct Sprite {Vec4 bounds,uv;float durationTicks;};
struct Emitter {
    std::string id,texture;
    uint32_t node=0,capacity=0;
    uint32_t poolOwner=UINT32_MAX; // Shared drawable pool; default is independent.
    uint32_t birthChild=UINT32_MAX; // One secondary birth at each accepted parent birth.
    void rebase(uint32_t nodeBase,uint32_t emitterBase){
        node+=nodeBase;
        if(poolOwner!=UINT32_MAX)poolOwner+=emitterBase;
        if(birthChild!=UINT32_MAX)birthChild+=emitterBase;
    }
    float rate=0,minPercent=100;
    Vec3 box{};
    Distribution<3> velocity,acceleration;
    Distribution<4> color,colorVelocity;
    Distribution<2> phase;
    Distribution<3> amplitude;
    Distribution<2> frequency;
    Distribution<3> growth;
    Distribution<1> angle,spin,scale,scaleVelocity;
    uint32_t spriteStart=0,spriteRandomCount=1,spriteStride=1,spriteLoop=0;
    std::vector<Sprite> sprites;
    uint32_t shape=1,removal=2,sway=1,worldVelocity=0,worldAcceleration=1;
    float cycleLimit=0,birthOffsetTicks=0,shapeBias=0;
    Vec4 colorAcceleration{};
    // Authored two-point Gouraud trail. Zero keeps the legacy billboard path.
    // History 1 fixes RGB, 2 follows prior RGBA, 3 fixes all four lanes.
    uint32_t trailPoints=0,birthMode=0,trailHistory=0;
    float trailStretch=1,trailAlphaLoss=0,trailHalfWidth=0;
    Vec4 trailColor{};
    // Version 19: exclusive vertex ends for each authored source part.
    // Empty preserves the older single-part rigid sampler.
    std::vector<uint32_t> birthPartEnds;
    bool volumeRadial()const{return shape==7||(shape==2&&(velocity.mode==4||velocity.mode==7));}
    bool boxRadial()const{return shape==1&&velocity.mode==4;}
    bool sphericalTrail()const{
        return shape==2&&velocity.mode==3&&!sway&&removal==2&&trailPoints==2&&
            birthMode==1&&birthOffsetTicks>0&&birthOffsetTicks<=600&&
            (trailHistory==2||trailHistory==3)&&box[0]>0&&box[1]>0&&box[2]>0;
    }
    bool validSpriteRange()const{
        if(sphericalTrail()&&trailHistory==3&&sprites.size()==2&&spriteRandomCount==4&&
           spriteStart==0&&spriteStride==1&&spriteLoop==0)return true;
        return spriteRandomCount>0&&spriteRandomCount<=sprites.size()&&
               uint64_t(spriteStart)+uint64_t(spriteRandomCount-1)*spriteStride<sprites.size();
    }
    void validateBirth(const Mesh* parent)const;
};
struct Key { float time; Vec3 value, incoming, outgoing; };
struct Channel {
    int32_t node=-1;
    Property property{};
    uint32_t axis=0, dimensions=1;
    bool cubic=false, repeatBefore=false, repeatAfter=false;
    std::vector<Key> keys;
    bool transition=false; // Native pre-roll support, certified by the importer.
    bool relativeBefore=false,relativeAfter=false;
};
struct QuaternionKey {float time;Vec4 value;float incoming=0,outgoing=0;};
struct QuaternionChannel {
    uint32_t node=0;bool repeatBefore=false,repeatAfter=false;
    std::vector<QuaternionKey> keys;
    uint32_t transition=0; // 0 static, 1 eased pre-roll, 2 linear pre-roll.
    bool relativeBefore=false,relativeAfter=false;
};
struct MotionSample {
    std::span<const size_t> nodes;
    std::span<const Channel> channels;
    std::span<const QuaternionChannel> quaternions;
    float ticks=0;
    std::span<const Channel> transitionChannels;
    std::span<const QuaternionChannel> transitionQuaternions;
};
struct LocalPose {
    Vec3 position,scale,euler;
    Vec4 rotation,color; // Rotation retains the passive asset convention.
    bool rotationDriven=false,visible=true;
    std::array<float,2> uvOffset{};
    float morphWeight=0;
};
struct Pose { Matrix world; Vec4 color; bool visible; std::array<float,2> uvOffset{}; };
struct NodeAnimation {
    float ticks=0;bool enabled=true;float opacity=1;bool activate=false;
    std::optional<Vec3> position,rotation; // Local position / active Euler orientation.
    std::optional<float> cameraFov;
    std::optional<Vec4> passiveRotation;
    std::optional<int32_t> parent; // Dynamic actor attachment; -1 detaches.
    std::optional<Vec3> scale;
    std::optional<Vec4> tint; // Local material multiplier, separate from authored color inheritance.
};
struct Frame {
    std::vector<Pose> nodes; Vec3 ambient{1,1,1}; float ticks=0;
    std::vector<Matrix> hierarchy; // Bone transforms exclude mesh-only geometry offsets.
    // Optional per-actor animation times. Particle age still uses ticks, not
    // the independently seekable menu/scene animation clocks.
    std::vector<float> animationTicks;
    std::vector<float> cameraFov;
    std::vector<float> cameraRoll,cameraAperture,cameraFocus;
    std::vector<float> morphWeights;
    // Evaluated per-node particle rates, including actor-bound motion clips.
    // Empty is allowed for external pose providers without particle channels.
    std::vector<float> emissionRates;
    // Sparse per-motion settings for newly emitted particles. Kept separate
    // from the resident emitter so a later key cannot redirect a live birth.
    struct BirthControl {uint32_t node;Property property;uint32_t axis;float value;};
    std::vector<BirthControl> birthControls;
    // Optional camera-dependent scenery opacity. Empty preserves authored
    // materials; the view handler supplies one factor per scene node.
    std::vector<float> geometryOpacity;
    // The camera environment doubles as the clear colour on indoor maps
    // where the FSS disables distance fog.
    Vec3 environmentColour{};
};
Vec3 sample(const Channel &channel,float ticks);
Vec4 sample(const QuaternionChannel &channel,float ticks);
std::vector<Matrix> skinPalette(const Mesh &mesh,const Frame &frame,int32_t owner=-1,size_t placement=0);
// Control tracks are authored queries, not automatic visual effects/events.
// Clip selection uses the last exact-value marker (duplicate values matter),
// or the next strictly later key. Missing markers are explicit, not tick zero.
std::optional<float> markerTime(const Channel &channel,float value);
std::optional<float> nextKeyTime(const Channel &channel,float ticks);
class Scene {
public:
    Scene()=default;
    explicit Scene(const std::filesystem::path &file);
    void appendActor(Scene part);
    std::vector<Node> nodes;
    std::vector<Mesh> meshes;
    std::vector<Channel> channels;
    std::vector<QuaternionChannel> quaternions;
    std::vector<Emitter> emitters;
    bool motionOnly=false;
    float ticksPerSecond=60;
    std::optional<float> motionDuration; // Authored range, independent of stored support keys.
    Frame evaluate(float ticks) const;
    Frame evaluate(float ticks,std::span<const NodeAnimation> animation) const;
    Frame evaluate(float ticks,std::span<const NodeAnimation> animation,std::span<const MotionSample> motions,
                   std::vector<LocalPose>* localPose=nullptr) const;
    size_t find(const std::string &name) const;
    const Channel *control(size_t node,uint32_t slot=0) const;
    std::optional<float> controlValue(size_t node,float ticks,uint32_t slot=0) const;
private:
    // Only the immutable prefix from the scene file. Runtime effects can
    // append nodes; hand-built scenes and renamed nodes use the fallback.
    std::unordered_map<std::string,size_t> fileNames_;
};
}
