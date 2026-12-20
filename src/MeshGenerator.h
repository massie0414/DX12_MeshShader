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

// 角の丸い直方体のメッシュを生成する。
//   halfExtents         : 平らな部分の大きさの半分（軸ごと）。
//                         (0, 0, 0) なら球、(0, h, 0) なら縦長のカプセルになる。
//   radius              : 角の丸みの半径
//   targetTriangleCount : 三角形数の目安（面の分割数をここから決める）
MeshData CreateRoundedBox(const DirectX::XMFLOAT3& halfExtents, float radius, uint32_t targetTriangleCount);

// トーラス（ドーナツ型）のメッシュを生成する。輪は XZ 平面上にあり、穴は Y 軸方向に開いている。
//   majorRadius  : 中心からチューブの中心までの半径
//   minorRadius  : チューブの半径
//   ringSegments : 輪に沿った分割数
//   tubeSegments : チューブの断面の分割数
MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t ringSegments, uint32_t tubeSegments);
