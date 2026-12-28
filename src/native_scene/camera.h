#pragma once
#include "view_layout.h"
#include <DirectXMath.h>
#include <cmath>
#include <stdexcept>
namespace radiata::scene {
struct CameraMatrices {Matrix view,projection;float nearPlane=1;};
// Shared by GPU rendering and CPU hit-region projection. No pixel readback.
inline CameraMatrices cameraMatrices(const Scene& scene,const Frame& frame,size_t camera,float width,float height,
                                     ViewLayout layout={}){
    using namespace DirectX;const auto& n=scene.nodes.at(camera);
    if(frame.nodes.size()!=scene.nodes.size()||n.fov<=0||width<=0||height<=0)throw std::runtime_error("Invalid native camera/frame");
    const auto& cp=frame.nodes[camera].world;const auto& tp=frame.nodes.at(n.cameraTarget).world;
    const auto eye=XMVectorSet(cp[12],cp[13],cp[14],1),at=XMVectorSet(tp[12],tp[13],tp[14],1);
    const float roll=frame.cameraRoll.empty()?0:frame.cameraRoll.at(camera);
    if(!std::isfinite(roll))throw std::runtime_error("Invalid evaluated camera roll");
    const auto up=roll==0?XMVectorSet(0,-1,0,0):XMVector3TransformNormal(XMVectorSet(0,-1,0,0),XMMatrixRotationAxis(at-eye,roll));
    const auto view=XMMatrixLookAtRH(eye,at,up);
    // Authored focal length uses horizontal bounds, not vertical target size.
    const float fov=frame.cameraFov.empty()?n.fov:frame.cameraFov.at(camera);
    if(!std::isfinite(fov)||fov<=0||fov>=3.14159265f)throw std::runtime_error("Invalid evaluated native lens");
    float nearPlane=n.nearPlane;
    // Opt-in native close-shot policy. Only visible, in-frustum skeletal
    // anchors can bring the plane closer; unrelated walls/props cannot.
    // Retain a conservative quarter-depth margin for the skinned surface.
    // An extra in-frame bystander on an ultrawide monitor must not
    // change the near plane for the subject of the original shot.
    if(n.fitSkeletalNearPlane){const float authored=std::tan(fov*.5f),horizontal=authored,vertical=authored*height/width;
        const float focus=frame.cameraFocus.empty()?0.f:frame.cameraFocus.at(camera);
        bool insideForeground=false,nearRig=false,crossesPlane=false;
        for(size_t i=0;i<scene.nodes.size();++i)if(scene.nodes[i].mesh>=0&&frame.nodes[i].visible){
            const auto& mesh=scene.meshes[scene.nodes[i].mesh];
            // A reverse pan can start directly above a rig (e.g. a cart).
            // Its bones can all be behind the eye while its rigid cargo
            // crosses the lens. When even the quarter-depth margin of the
            // focused subject clears the authored plane, do not pull that
            // plane back into the rig to accommodate a nearer bystander.
            if(!mesh.bones.empty()&&focus*.25f>=n.nearPlane){
                const auto& root=frame.hierarchy.at(i);
                const float dx=root[12]-cp[12],dy=root[13]-cp[13],dz=root[14]-cp[14];
                nearRig|=dx*dx+dz*dz<n.nearPlane*n.nearPlane&&std::abs(dy)<n.nearPlane*2.5f;
            }
            for(const auto& bone:mesh.bones){const auto& m=frame.hierarchy.at(bone.node);
                const auto p=XMVector3TransformCoord(XMVectorSet(m[12],m[13],m[14],1),view);const float depth=-XMVectorGetZ(p);
                if(depth>0&&std::abs(XMVectorGetX(p))<=depth*horizontal&&std::abs(XMVectorGetY(p))<=depth*vertical){
                    // A reverse shot can put the lens inside a bystander's
                    // skeleton. Pulling the plane toward this anchor exposes
                    // the back of their head instead of the focused subject.
                    // Keep the authored plane when a foreground anchor is
                    // well inside the clipped region and focus is beyond it.
                    insideForeground|=depth<n.nearPlane*.4f&&focus>n.nearPlane*1.5f;
                    // A nearby rig can also be an off-axis neighbour.
                    // Don't let its root force a cut through a visible
                    // shoulder or head at the authored plane. The existing
                    // quarter-depth surface allowance bounds this overlap;
                    // a genuinely interior anchor still wins below.
                    crossesPlane|=std::abs(depth-n.nearPlane)<=depth*.25f;
                    nearPlane=std::min(nearPlane,std::max(1.f,depth*.25f));
                }
            }
        }
        // An actor-free insert has no skeleton to fit. When the script
        // zooms out, preserve the authored near rectangle's world width
        // instead of slicing through the very prop the shot is showing.
        // Never push the plane out or defeat the reverse-shot guard.
        if(insideForeground||(nearRig&&!crossesPlane))nearPlane=n.nearPlane;
        else if(focus>0&&fov>n.fov&&nearPlane==n.nearPlane){
            const float ratio=std::tan(n.fov*.5f)/authored;
            nearPlane=n.nearPlane*std::max(.1f,ratio);
        }
    }
    const auto projection=XMMatrixPerspectiveFovRH(2*std::atan(std::tan(fov*.5f)/(width/height)),width/height,nearPlane,n.farPlane);
    CameraMatrices result;result.nearPlane=nearPlane;XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.view.data()),view);XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.projection.data()),projection);
    result.projection[0]*=layout.scaleX();
    return result;
}
}
