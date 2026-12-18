#pragma once
#include "scene.h"
#include <DirectXMath.h>

namespace radiata::scene::detail {
inline DirectX::XMVECTOR poseRotation(DirectX::FXMVECTOR q){
    using namespace DirectX;
    return XMVectorGetX(XMVector4LengthSq(q))<1e-10f?XMQuaternionIdentity():XMQuaternionNormalize(q);
}

// FSS +0x54/+0x64/+0x74 are a separate geometry TRS (loader 23c484;
// matrix construction 1ceda0). Skinning reads +90, not +d0, even on
// a joint without its own mesh (209084/2090f4). Children inherit only
// the hierarchy, never this offset. Keep both paths identical after aim.
inline DirectX::XMMATRIX geometryWorld(const Node& n,DirectX::FXMMATRIX hierarchy){
    using namespace DirectX;
    const auto q=XMQuaternionConjugate(XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(n.geometryRotation.data())));
    return XMMatrixScaling(n.geometryScale[0],n.geometryScale[1],n.geometryScale[2])*
        XMMatrixRotationQuaternion(poseRotation(q))*
        XMMatrixTranslation(n.geometryPosition[0],n.geometryPosition[1],n.geometryPosition[2])*hierarchy;
}
}
