#pragma once
#include "camera.h"

namespace radiata::scene {
// Original effect-camera owner:1cfe54..1cff88 and battle27abdc..27abf8.
// The ordinary FSS matrices/UVs are unchanged; this is a distinct camera,
// not an actor billboard. Its authoring canvas is always640:448.
inline constexpr float SourceOverlayNear=100.f,SourceOverlayFar=1800.f;
inline constexpr float SourceOverlayMinDepth=1.f-float(0x00ff7fff)/float(0x00ffffff);
inline constexpr float SourceOverlayMaxDepth=1.f-float(0x00fc0000)/float(0x00ffffff);
// Normal map camera2746f8..27471c retains the lower source0..0xefffff
// interval. Reserving the disjoint effect band keeps authored depth tests.
inline constexpr float SourceWorldMinDepth=1.f-float(0x00efffff)/float(0x00ffffff);

inline CameraMatrices sourceOverlayCameraMatrices(float width,float height,ViewLayout layout={}){
    using namespace DirectX;
    if(!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)
        throw std::runtime_error("Invalid native effect-camera target");
    // Source1b4fd4..1b5024 focal=width/2 at FOVpi/2. The explicit
    // camera+27c=(4/3)*(15/14)*height/width cancels output aspect in Y.
    // Source1ebe00..1ebe94 therefore gives NDC(x/z,-(10/7)*y/z).
    const auto view=XMMatrixLookAtRH(XMVectorSet(0,0,-320,1),XMVectorZero(),XMVectorSet(0,-1,0,0));
    const auto projection=XMMatrixPerspectiveFovRH(2*std::atan(.7f),10.f/7.f,SourceOverlayNear,SourceOverlayFar);
    // Apply SourceOverlayMinDepth/MaxDepth in the viewport, NOT this
    // projection: the homogeneous near/far clip planes must stay intact.
    CameraMatrices result;result.nearPlane=SourceOverlayNear;
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.view.data()),view);
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.projection.data()),projection);
    result.projection[0]*=layout.scaleX();
    return result;
}
}
