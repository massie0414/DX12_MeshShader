//=============================================================================
// MeshletBuilder.h
//   インデックス付き三角形メッシュをメッシュレット（小さな三角形のまとまり）に分割する。
//=============================================================================
#pragma once

#include <cstdint>
#include <vector>

#include "ShaderShared.h"

// メッシュレットに分割した結果。どれもそのまま GPU バッファにアップロードできる形。
//
//   meshlets[m]            : m 番目のメッシュレットが使う範囲
//   uniqueVertexIndices[]  : メッシュレット内のローカル頂点番号 → 元のメッシュの頂点番号
//                            (meshlets[m].vertexOffset から vertexCount 個)
//   primitiveIndices[]     : 三角形ごとのローカル頂点番号 3 つを 8bit ずつ詰めた値
//                            (meshlets[m].primitiveOffset から primitiveCount 個)
//   bounds[m]              : AS でのカリングに使うバウンディングスフィアと法線コーン
struct MeshletData
{
    std::vector<shader::Meshlet>       meshlets;
    std::vector<shader::MeshletBounds> bounds;
    std::vector<uint32_t>              uniqueVertexIndices;
    std::vector<uint32_t>              primitiveIndices;
};

// 三角形を貪欲法でまとめてメッシュレットを作る。
//   maxVertices   : 1 メッシュレットの最大頂点数 (3 ～ 255)
//   maxPrimitives : 1 メッシュレットの最大三角形数 (1 ～ 256)
MeshletData BuildMeshlets(const std::vector<shader::Vertex>& vertices,
                          const std::vector<uint32_t>&       indices,
                          uint32_t                           maxVertices   = MAX_MESHLET_VERTICES,
                          uint32_t                           maxPrimitives = MAX_MESHLET_PRIMITIVES);
