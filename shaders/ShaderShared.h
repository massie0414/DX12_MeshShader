//=============================================================================
// ShaderShared.h
//   C++ と HLSL の両方からインクルードされる共有定義。
//   GPU に渡す構造体のレイアウトをここ 1 か所で管理し、CPU / GPU 間のずれを防ぐ。
//=============================================================================
#ifndef SHADER_SHARED_H
#define SHADER_SHARED_H

// ---- メッシュレットの上限 ---------------------------------------------------
// 1 メッシュレットあたりの最大頂点数と最大三角形数。
// NVIDIA が推奨している 64 頂点 / 126 三角形を採用している。
// 三角形のローカル頂点番号を 8bit x 3 に詰めるので、頂点数は 255 以下にすること。
#define MAX_MESHLET_VERTICES    64
#define MAX_MESHLET_PRIMITIVES  126

// ---- スレッドグループのサイズ -----------------------------------------------
// AS : 1 スレッドが 1 メッシュレットの可視判定を担当する。
// MS : 1 スレッドが最大 1 頂点 + 1 三角形を出力する（128 >= max(64, 126)）。
#define AS_GROUP_SIZE           32
#define MS_GROUP_SIZE           128

// ---- SceneConstants::cullFlags ---------------------------------------------
#define CULL_FLAG_FRUSTUM       0x1     // 視錐台カリング
#define CULL_FLAG_CONE          0x2     // 法線コーンによる背面カリング

// ---- SceneConstants::colorMode ---------------------------------------------
#define COLOR_MODE_INSTANCE     0       // 物体（インスタンス）ごとの色で普通に描く
#define COLOR_MODE_MESHLET      1       // メッシュレットごとに色分けする（分割の様子を確かめる用）
#define COLOR_MODE_COUNT        2

// ---- 統計バッファ (u0) 内のバイトオフセット ------------------------------------
#define STATS_OFFSET_VISIBLE_MESHLETS   0
#define STATS_OFFSET_VISIBLE_TRIANGLES  4

#ifdef __cplusplus
#include <cstdint>
#include <DirectXMath.h>

namespace shader
{
using uint     = std::uint32_t;
using float3   = DirectX::XMFLOAT3;
using float4   = DirectX::XMFLOAT4;
using float4x4 = DirectX::XMFLOAT4X4;
#endif

// 頂点 (t0: StructuredBuffer<Vertex>)
struct Vertex
{
    float3 position;
    float3 normal;
};

// メッシュレット (t1)。
// 頂点や三角形の実データは別のバッファにまとめて入れ、ここにはその範囲だけを持つ。
struct Meshlet
{
    uint vertexOffset;      // UniqueVertexIndices (t2) 内の開始位置
    uint vertexCount;       // 頂点数   (<= MAX_MESHLET_VERTICES)
    uint primitiveOffset;   // PrimitiveIndices (t3) 内の開始位置
    uint primitiveCount;    // 三角形数 (<= MAX_MESHLET_PRIMITIVES)
};

// メッシュレットのカリング用データ (t4)。すべてオブジェクト空間。
struct MeshletBounds
{
    float3 center;          // バウンディングスフィアの中心
    float  radius;          // バウンディングスフィアの半径
    float3 coneApex;        // 法線コーンの頂点
    float  coneCutoff;      // sin(コーンの半角)。1 より大きければコーンカリングしない
    float3 coneAxis;        // 法線コーンの軸（メッシュレットの平均的な法線の向き）
    float  padding;
};

// インスタンスごとのデータ (t5)
//   形の違う複数のメッシュのメッシュレットは 1 本のバッファ (t1, t4) に続けて入れてあり、
//   インスタンスは自分の使うメッシュの範囲 [meshletOffset, meshletOffset + meshletCount) を持つ。
struct InstanceData
{
    float4x4 world;         // ワールド行列（HLSL の列優先に合わせて転置して格納）
    float4   color;         // ベースカラー（リニア）
    float    scale;         // 一様スケール（バウンディングスフィアの半径に掛ける）
    uint     meshletOffset; // 使うメッシュの最初のメッシュレットの番号
    uint     meshletCount;  // 使うメッシュのメッシュレット数
    uint     padding;
};

// シーン全体の定数 (b0)
struct SceneConstants
{
    float4x4 viewProj;              // ビュー x プロジェクション（転置して格納）
    float4   cameraPosition;        // 描画用カメラの位置
    float4   cullCameraPosition;    // カリング用カメラの位置（フリーズ中は固定される）
    float4   frustumPlanes[6];      // カリング用の視錐台の 6 平面（ワールド空間。xyz = 法線, w = 距離）
    float4   lightDirection;        // 平行光源の進む向き
    uint     cullFlags;             // CULL_FLAG_*
    uint     colorMode;             // COLOR_MODE_*
    uint     padding0;
    uint     padding1;
};

// DispatchMesh ごとに切り替えるルート定数 (b1)
struct DrawConstants
{
    uint instanceIndex;
};

// AS が数える統計 (u0: RWByteAddressBuffer)
struct GpuStatistics
{
    uint visibleMeshlets;   // 描画したメッシュレット数
    uint visibleTriangles;  // 描画した三角形数
};

#ifdef __cplusplus
} // namespace shader
#endif

#endif // SHADER_SHARED_H
