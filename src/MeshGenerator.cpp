//=============================================================================
// MeshGenerator.cpp
//=============================================================================
#include "MeshGenerator.h"

#include <DirectXMath.h>

#include <cassert>
#include <cmath>
#include <stdexcept>

using namespace DirectX;

namespace
{

// 結び目の中心線上の点:  ((2 + cos qt) cos pt, (2 + cos qt) sin pt, sin qt) * scale
XMVECTOR KnotCurve(float t, float p, float q, float scale)
{
    const float r = 2.0f + std::cos(q * t);
    return XMVectorSet(r * std::cos(p * t) * scale, r * std::sin(p * t) * scale, std::sin(q * t) * scale, 0.0f);
}

// 中心線の接線（KnotCurve を t で微分したもの）
XMVECTOR KnotTangent(float t, float p, float q)
{
    const float r  = 2.0f + std::cos(q * t);
    const float dr = -q * std::sin(q * t);
    const float dx = dr * std::cos(p * t) - p * r * std::sin(p * t);
    const float dy = dr * std::sin(p * t) + p * r * std::cos(p * t);
    const float dz = q * std::cos(q * t);
    return XMVector3Normalize(XMVectorSet(dx, dy, dz, 0.0f));
}

} // namespace

MeshData CreateTorusKnot(uint32_t p, uint32_t q, uint32_t tubularSegments, uint32_t radialSegments,
                         float knotScale, float tubeRadius)
{
    if (tubularSegments < 3 || radialSegments < 3)
    {
        throw std::invalid_argument("CreateTorusKnot: 分割数は 3 以上にしてください");
    }

    MeshData mesh;
    mesh.vertices.reserve(static_cast<size_t>(tubularSegments) * radialSegments);
    mesh.indices.reserve(static_cast<size_t>(tubularSegments) * radialSegments * 6);

    const float fp = static_cast<float>(p);
    const float fq = static_cast<float>(q);

    // ---- 頂点: 中心線に沿って、断面の円周上に頂点を並べる ----
    for (uint32_t i = 0; i < tubularSegments; ++i)
    {
        const float    t       = XM_2PI * static_cast<float>(i) / static_cast<float>(tubularSegments);
        const XMVECTOR center  = KnotCurve(t, fp, fq, knotScale);
        const XMVECTOR tangent = KnotTangent(t, fp, fq);

        // 中心線に垂直な座標軸 (normal, binormal) を作る。
        // 参照ベクトルに「原点から見た水平方向」を使うと、1 周してもねじれずに閉じる。
        const XMVECTOR radial   = XMVectorSet(std::cos(fp * t), std::sin(fp * t), 0.0f, 0.0f);
        const XMVECTOR normal   = XMVector3Normalize(XMVectorSubtract(radial, XMVectorMultiply(tangent, XMVector3Dot(radial, tangent))));
        const XMVECTOR binormal = XMVector3Cross(tangent, normal);

        for (uint32_t j = 0; j < radialSegments; ++j)
        {
            const float    v         = XM_2PI * static_cast<float>(j) / static_cast<float>(radialSegments);
            const XMVECTOR direction = XMVectorAdd(XMVectorScale(normal, std::cos(v)), XMVectorScale(binormal, std::sin(v)));

            shader::Vertex vertex = {};
            XMStoreFloat3(&vertex.position, XMVectorAdd(center, XMVectorScale(direction, tubeRadius)));
            XMStoreFloat3(&vertex.normal, direction);
            mesh.vertices.push_back(vertex);
        }
    }

    // ---- インデックス: 格子状の頂点を 2 枚の三角形でつなぐ（両方向とも周期的に閉じる）----
    for (uint32_t i = 0; i < tubularSegments; ++i)
    {
        const uint32_t i1 = (i + 1) % tubularSegments;
        for (uint32_t j = 0; j < radialSegments; ++j)
        {
            const uint32_t j1 = (j + 1) % radialSegments;
            const uint32_t a  = i * radialSegments + j;
            const uint32_t b  = i1 * radialSegments + j;
            const uint32_t c  = i1 * radialSegments + j1;
            const uint32_t d  = i * radialSegments + j1;

            // 外側から見て時計回り（＝ Direct3D の既定の「表」）になる順序
            mesh.indices.insert(mesh.indices.end(), { a, c, b, a, d, c });
        }
    }

#if defined(_DEBUG)
    // 面の向き (cross(p1 - p0, p2 - p0)) が頂点法線と同じ側を向いているか確認する
    for (size_t k = 0; k < mesh.indices.size(); k += 3)
    {
        const shader::Vertex& v0 = mesh.vertices[mesh.indices[k + 0]];
        const shader::Vertex& v1 = mesh.vertices[mesh.indices[k + 1]];
        const shader::Vertex& v2 = mesh.vertices[mesh.indices[k + 2]];
        const XMVECTOR p0 = XMLoadFloat3(&v0.position);
        const XMVECTOR faceNormal = XMVector3Cross(XMVectorSubtract(XMLoadFloat3(&v1.position), p0),
                                                   XMVectorSubtract(XMLoadFloat3(&v2.position), p0));
        const XMVECTOR vertexNormal = XMVectorAdd(XMVectorAdd(XMLoadFloat3(&v0.normal), XMLoadFloat3(&v1.normal)), XMLoadFloat3(&v2.normal));
        assert(XMVectorGetX(XMVector3Dot(faceNormal, vertexNormal)) > 0.0f);
    }
#endif

    return mesh;
}
