//=============================================================================
// MeshGenerator.h
//   描画に使うメッシュをプログラムで生成する。
//=============================================================================
#pragma once

#include <cstdint>
#include <vector>

#include "ShaderShared.h"

// インデックス付きの三角形メッシュ
struct MeshData
{
    std::vector<shader::Vertex> vertices;
    std::vector<uint32_t>       indices;    // 三角形リスト。外側から見て時計回りが表 (Direct3D の既定)
};

// (p, q) トーラス結び目の形をしたチューブのメッシュを生成する。
//   tubularSegments : 結び目に沿った分割数
//   radialSegments  : チューブ断面の分割数
//   knotScale       : 結び目全体の大きさ
//   tubeRadius      : チューブの半径
MeshData CreateTorusKnot(uint32_t p, uint32_t q, uint32_t tubularSegments, uint32_t radialSegments,
                         float knotScale, float tubeRadius);
