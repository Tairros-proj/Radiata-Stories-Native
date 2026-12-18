#include "mod_model.h"
#include <DirectXMath.h>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace radiata::frontend {
namespace {
void check(bool valid,const char* why){if(!valid)throw std::runtime_error(why);}
struct Reader {
    std::span<const uint8_t> input;
    uint32_t word(){
        check(input.size()>=4,"Truncated character model");
        const uint32_t value=uint32_t(input[0])|uint32_t(input[1])<<8|
            uint32_t(input[2])<<16|uint32_t(input[3])<<24;
        input=input.subspan(4);
        return value;
    }
    float number(float limit){
        const auto value=std::bit_cast<float>(word());
        check(std::isfinite(value)&&std::abs(value)<=limit,"Invalid character model scalar");
        return value;
    }
    scene::Vec3 position(){return {number(500),number(500),number(500)};}
    scene::Vec4 quaternion(){
        scene::Vec4 q{};
        float norm=0;
        for(float& v:q){v=number(1.01f);norm+=v*v;}
        check(std::abs(norm-1)<.011f,"Non-unit character quaternion");
        const float scale=1/std::sqrt(norm);
        for(float& v:q)v*=scale;
        return q;
    }
};

void bindSkeleton(scene::Scene& model){
    // Evaluate the actual passive-rotation hierarchy BEFORE attaching any idle
    // channels. Tick zero need not be the bind pose. No root placement yet.
    using namespace DirectX;
    const auto frame=model.evaluate(0);
    auto& bones=model.meshes.front().bones;
    bones.reserve(model.nodes.size());
    for(uint32_t i=0;i<model.nodes.size();++i){
        XMFLOAT4X4 rest;
        std::memcpy(&rest,frame.hierarchy[i].data(),sizeof(rest));
        const auto inverse=XMMatrixInverse(nullptr,XMLoadFloat4x4(&rest));
        XMStoreFloat4x4(&rest,inverse);
        auto& bone=bones.emplace_back();
        bone.node=i;
        std::memcpy(bone.inverseBind.data(),&rest,sizeof(rest));
    }
}

void readClips(Reader& in,scene::Scene& model,bool textured,uint32_t count){
    using namespace scene;
    bool driven[128][3]{};
    for(uint32_t i=0;i<count;++i){
        // V1: kind is an Euler axis. V2: 0 = passive xyzw, 1 = local xyz.
        const auto joint=in.word(),kind=in.word(),keys=in.word();
        check(joint&&joint<model.nodes.size()&&kind<(textured?2u:3u)&&!driven[joint][kind],
              "Invalid or duplicate character track");
        driven[joint][kind]=true;
        check(keys>=2&&keys<=256,"Invalid character animation key count");
        auto time=[&](uint32_t k,float last){
            const float t=in.number(36000);
            check((k?t>last:t==0)&&(k+1!=keys||t>=1),"Invalid character animation timing");
            return t;
        };
        if(textured&&!kind){
            auto& c=model.quaternions.emplace_back();
            c.node=joint;c.repeatAfter=true;c.keys.reserve(keys);
            for(uint32_t k=0;k<keys;++k){
                const auto tick=time(k,k?c.keys.back().time:0);
                c.keys.push_back({tick,in.quaternion(),1,1}); // constant angular speed between samples
            }
            continue;
        }
        auto& c=model.channels.emplace_back();
        c.node=int32_t(joint);c.axis=textured?0:kind;
        c.property=textured?Property::Position:Property::Rotation;
        c.dimensions=textured?3:1;c.cubic=true;c.repeatAfter=true;c.keys.reserve(keys);
        for(uint32_t k=0;k<keys;++k){
            const auto tick=time(k,k?c.keys.back().time:0);
            const auto value=textured?in.position():Vec3{in.number(7),0,0};
            Key key{tick,value,{},{}};
            if(textured&&k){
                // Native tangents are segment displacements. Equal in/out
                // deltas give linear interpolation of an already sampled clip.
                auto& prev=c.keys.back();
                for(unsigned a=0;a<3;++a)prev.outgoing[a]=key.incoming[a]=value[a]-prev.value[a];
            }
            c.keys.push_back(key);
        }
    }
}
}

scene::Scene readCharacterModel(std::span<const uint8_t> bytes,CharacterAtlas* atlas){
    using namespace scene;
    check(bytes.size()>=24&&bytes.size()<=32*1024*1024,"Invalid character model size");
    const std::string_view magic(reinterpret_cast<const char*>(bytes.data()),8);
    const bool textured=magic=="RCHAR002";
    check(textured||magic=="RCHAR001","Invalid character model signature");
    Reader in{bytes.subspan(magic.size())};
    const auto joints=in.word(),vertices=in.word(),indices=in.word(),channels=in.word();
    check(joints&&joints<=128&&vertices>=3&&vertices<=150000&&indices>=3&&indices<=450000&&
          indices%3==0&&channels<=(textured?2:3)*(joints-1),"Invalid character model counts");
    CharacterAtlas image;
    if(textured){
        image.width=in.word();image.height=in.word();
        check(image.width&&image.width<=2048&&image.height&&image.height<=2048,"Invalid character atlas size");
    }
    const size_t texels=image.width*image.height;
    check(in.input.size()>=texels*4,"Missing character atlas");
    const auto pixels=in.input.last(texels*4);
    in.input=in.input.first(in.input.size()-pixels.size());
    // Reject inconsistent lengths before allocating the expanded scene.
    const size_t geometry=(textured?32:16)*joints+(textured?44:16)*vertices+4*indices;
    check(in.input.size()>=geometry+channels*(12+2*(textured?16:8))&&
          in.input.size()<=geometry+channels*(12+256*(textured?20:8)),
          "Invalid character model length");

    Scene model;
    auto& mesh=model.meshes.emplace_back();
    mesh.id="Character";mesh.material.blend=textured?Blend::Alpha:Blend::Opaque;mesh.material.depthWrite=true;
    if(textured)mesh.texture="Atlas";
    model.nodes.reserve(joints);
    for(uint32_t i=0;i<joints;++i){
        auto& node=model.nodes.emplace_back();
        node.name=i?"Joint/"+std::to_string(i):"Root";
        node.parent=std::bit_cast<int32_t>(in.word());
        node.position=in.position();
        if(textured)node.rotation=in.quaternion();
        if(!i){
            check(node.parent==-1&&node.position==Vec3{}&&node.rotation==Vec4{0,0,0,1},
                  "Character root must have identity placement");
            node.mesh=0;
        }else check(node.parent>=0&&node.parent<int32_t(i),"Invalid character joint parent");
    }
    bindSkeleton(model);
    mesh.vertices.reserve(vertices);mesh.influences.reserve(vertices);
    for(uint32_t i=0;i<vertices;++i){
        const auto position=in.position();
        std::array<float,2> uv{};
        if(textured)uv={in.number(64),in.number(64)};
        const auto packed=in.word(),slots=textured?in.word():packed>>24;
        const Vec4 color{float(packed&255)/255,float((packed>>8)&255)/255,
                         float((packed>>16)&255)/255,textured?float(packed>>24)/255:1};
        mesh.vertices.push_back({position,{0,0,1},uv,color});
        auto& skin=mesh.influences.emplace_back();
        float total=0;
        for(unsigned k=0;k<4;++k){
            skin.joints[k]=(slots>>(8*k))&255u;
            check(skin.joints[k]<joints,"Invalid character skin joint");
            const float weight=textured?in.number(1):float(k==0);
            check(weight>=0,"Negative character skin weight");
            skin.weights[k]=weight;total+=weight;
        }
        check(std::abs(total-1)<1e-5f,"Character skin weights must sum to one");
    }
    mesh.indices.reserve(indices);
    for(uint32_t i=0;i<indices;++i){
        const auto index=in.word();
        check(index<vertices,"Invalid character triangle index");
        mesh.indices.push_back(index);
    }
    readClips(in,model,textured,channels);
    check(in.input.empty(),"Unexpected trailing character model data");
    if(atlas){
        static_assert(std::endian::native==std::endian::little);
        image.pixels.resize(texels);
        if(texels)std::memcpy(image.pixels.data(),pixels.data(),pixels.size());
        *atlas=std::move(image);
    }
    return model;
}
}
