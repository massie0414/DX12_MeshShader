//=============================================================================
// MeshGenerator.cpp
//=============================================================================
#include "MeshGenerator.h"

#include <DirectXMath.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <unordered_map>

using namespace DirectX;

namespace
{

// 頂点の位置をビット列のまま比べるためのキー（面の境目で重なる頂点を 1 つにまとめるのに使う）
struct PositionKey
{
    uint32_t x;
    uint32_t y;
    uint32_t z;

    bool operator==(const PositionKey&) const = default;
};

struct PositionKeyHash
{
    size_t operator()(const PositionKey& key) const noexcept
    {
        // FNV-1a (64bit) で 12 バイトをハッシュする
        uint64_t hash = 14695981039346656037ull;
        for (uint32_t value : { key.x, key.y, key.z })
        {
            for (int i = 0; i < 4; ++i)
            {
                hash ^= (value >> (8 * i)) & 0xFF;
                hash *= 1099511628211ull;
            }
        }
        return static_cast<size_t>(hash);
    }
};

// [-half, half] を n 等分したときの i 番目の座標。
// 隣の面の格子も同じ式で計算するので、面の境目の座標はビット単位で一致する
// （i = 0 なら -half、i = n なら half ちょうどになる）。
float GridCoordinate(uint32_t i, uint32_t n, float half)
{
    return -half + 2.0f * half * (static_cast<float>(i) / static_cast<float>(n));
}

#if defined(_DEBUG)
// 面の向き (cross(p1 - p0, p2 - p0)) が頂点法線と同じ側を向いているか確認する
void ValidateWinding(const MeshData& mesh)
{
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
}
#endif

} // namespace

MeshData CreateRoundedBox(const XMFLOAT3& halfExtents, float radius, uint32_t targetTriangleCount)
{
    if (!(radius > 0.0f) || halfExtents.x < 0.0f || halfExtents.y < 0.0f || halfExtents.z < 0.0f)
    {
        throw std::invalid_argument("CreateRoundedBox: 半径は正、大きさは 0 以上にしてください");
    }

    // 平らな部分（内側の直方体）と、丸みを含めた外側の直方体の大きさの半分
    const float inner[3] = { halfExtents.x, halfExtents.y, halfExtents.z };
    const float outer[3] = { inner[0] + radius, inner[1] + radius, inner[2] + radius };

    // 軸ごとの分割数。外側の直方体の表面をほぼ正方形の格子で覆い、三角形数が目標に近くなるようにする。
    //   三角形数 = 4 (nx ny + ny nz + nz nx),  n = 2 * outer * density
    const float sumOfProducts = outer[0] * outer[1] + outer[1] * outer[2] + outer[2] * outer[0];
    const float density       = std::sqrt(static_cast<float>(targetTriangleCount) / (16.0f * sumOfProducts));
    uint32_t    segments[3]   = {};
    for (int k = 0; k < 3; ++k)
    {
        segments[k] = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(2.0f * outer[k] * density)));
    }

    MeshData                                                   mesh;
    std::unordered_map<PositionKey, uint32_t, PositionKeyHash> indexOfPosition;

    // 外側の直方体の表面上の点 g を、角の丸い表面に移して頂点にする。
    //   内側の直方体の中で g に一番近い点 c から g へ向かう向きが法線になり、
    //   c から法線の向きに radius だけ進んだ点が表面上の点になる。
    //   隣り合う面の境目では同じ点が同じ計算で求まるので、位置が一致する頂点は 1 つにまとめる。
    auto addVertex = [&](const float (&g)[3]) -> uint32_t
    {
        float c[3] = {};
        float n[3] = {};
        for (int k = 0; k < 3; ++k)
        {
            c[k] = std::clamp(g[k], -inner[k], inner[k]);
            n[k] = g[k] - c[k];
        }
        const float invLength = 1.0f / std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);

        shader::Vertex vertex = {};
        vertex.normal         = XMFLOAT3(n[0] * invLength, n[1] * invLength, n[2] * invLength);
        vertex.position       = XMFLOAT3(c[0] + vertex.normal.x * radius,
                                         c[1] + vertex.normal.y * radius,
                                         c[2] + vertex.normal.z * radius);

        const PositionKey key = { std::bit_cast<uint32_t>(vertex.position.x),
                                  std::bit_cast<uint32_t>(vertex.position.y),
                                  std::bit_cast<uint32_t>(vertex.position.z) };
        const auto [it, inserted] = indexOfPosition.try_emplace(key, static_cast<uint32_t>(mesh.vertices.size()));
        if (inserted)
        {
            mesh.vertices.push_back(vertex);
        }
        return it->second;
    };

    // 6 つの面。cross(u 軸, v 軸) が外向きになるように u, v を選んでおくと、
    // 格子の四角形 (a, b, c, d) を (a, b, c), (a, c, d) に分けたとき外側から見て時計回りになる。
    struct Face
    {
        int   axis;     // 面に垂直な軸
        float sign;     // 外向きの符号
        int   u;        // 面に沿った軸 1
        int   v;        // 面に沿った軸 2
    };
    constexpr Face kFaces[6] = {
        { 0, +1.0f, 1, 2 },     // +X (u = Y, v = Z)
        { 0, -1.0f, 2, 1 },     // -X (u = Z, v = Y)
        { 1, +1.0f, 2, 0 },     // +Y (u = Z, v = X)
        { 1, -1.0f, 0, 2 },     // -Y (u = X, v = Z)
        { 2, +1.0f, 0, 1 },     // +Z (u = X, v = Y)
        { 2, -1.0f, 1, 0 },     // -Z (u = Y, v = X)
    };

    std::vector<uint32_t> grid;
    for (const Face& face : kFaces)
    {
        const uint32_t nu = segments[face.u];
        const uint32_t nv = segments[face.v];
        grid.resize(static_cast<size_t>(nu + 1) * (nv + 1));

        // ---- 頂点: 面を nu x nv の格子に分ける ----
        for (uint32_t j = 0; j <= nv; ++j)
        {
            for (uint32_t i = 0; i <= nu; ++i)
            {
                float g[3] = {};
                g[face.axis] = face.sign * outer[face.axis];
                g[face.u]    = GridCoordinate(i, nu, outer[face.u]);
                g[face.v]    = GridCoordinate(j, nv, outer[face.v]);
                grid[j * (nu + 1) + i] = addVertex(g);
            }
        }

        // ---- インデックス: 格子の四角形を 2 枚の三角形に分ける ----
        for (uint32_t j = 0; j < nv; ++j)
        {
            for (uint32_t i = 0; i < nu; ++i)
            {
                const uint32_t a = grid[j * (nu + 1) + i];
                const uint32_t b = grid[j * (nu + 1) + i + 1];
                const uint32_t c = grid[(j + 1) * (nu + 1) + i + 1];
                const uint32_t d = grid[(j + 1) * (nu + 1) + i];
                mesh.indices.insert(mesh.indices.end(), { a, b, c, a, c, d });
            }
        }
    }

#if defined(_DEBUG)
    ValidateWinding(mesh);
#endif
    return mesh;
}

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t ringSegments, uint32_t tubeSegments)
{
    if (ringSegments < 3 || tubeSegments < 3 || !(minorRadius > 0.0f) || !(majorRadius > minorRadius))
    {
        throw std::invalid_argument("CreateTorus: 分割数は 3 以上、半径は 0 < minorRadius < majorRadius にしてください");
    }

    MeshData mesh;
    mesh.vertices.reserve(static_cast<size_t>(ringSegments) * tubeSegments);
    mesh.indices.reserve(static_cast<size_t>(ringSegments) * tubeSegments * 6);

    // ---- 頂点: 輪に沿った角度 u と、チューブの断面の角度 v で格子状に並べる ----
    for (uint32_t i = 0; i < ringSegments; ++i)
    {
        const float u    = XM_2PI * static_cast<float>(i) / static_cast<float>(ringSegments);
        const float cosU = std::cos(u);
        const float sinU = std::sin(u);

        for (uint32_t j = 0; j < tubeSegments; ++j)
        {
            const float v    = XM_2PI * static_cast<float>(j) / static_cast<float>(tubeSegments);
            const float cosV = std::cos(v);
            const float sinV = std::sin(v);
            const float ring = majorRadius + minorRadius * cosV;   // Y 軸からの距離

            shader::Vertex vertex = {};
            vertex.position       = XMFLOAT3(ring * cosU, minorRadius * sinV, ring * sinU);
            vertex.normal         = XMFLOAT3(cosV * cosU, sinV, cosV * sinU);
            mesh.vertices.push_back(vertex);
        }
    }

    // ---- インデックス: 両方向とも周期的に閉じた格子を 2 枚の三角形でつなぐ ----
    for (uint32_t i = 0; i < ringSegments; ++i)
    {
        const uint32_t i1 = (i + 1) % ringSegments;
        for (uint32_t j = 0; j < tubeSegments; ++j)
        {
            const uint32_t j1 = (j + 1) % tubeSegments;
            const uint32_t a  = i * tubeSegments + j;
            const uint32_t b  = i1 * tubeSegments + j;
            const uint32_t c  = i1 * tubeSegments + j1;
            const uint32_t d  = i * tubeSegments + j1;

            // 外側から見て時計回り（＝ Direct3D の既定の「表」）になる順序
            mesh.indices.insert(mesh.indices.end(), { a, c, b, a, d, c });
        }
    }

#if defined(_DEBUG)
    ValidateWinding(mesh);
#endif
    return mesh;
}
