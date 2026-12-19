//=============================================================================
// Common.hlsli
//   AS / MS / PS で共有するリソース宣言と構造体。
//   レジスタ番号は C++ 側のルートシグネチャ (MeshShaderApp::CreateRootSignature) と対応している。
//=============================================================================
#ifndef COMMON_HLSLI
#define COMMON_HLSLI

#include "ShaderShared.h"

// ---- ルートパラメータ（すべてルートディスクリプタ / ルート定数で渡す）---------------
ConstantBuffer<SceneConstants>  g_scene                 : register(b0);
ConstantBuffer<DrawConstants>   g_draw                  : register(b1);

StructuredBuffer<Vertex>        g_vertices              : register(t0);
StructuredBuffer<Meshlet>       g_meshlets              : register(t1);
StructuredBuffer<uint>          g_uniqueVertexIndices   : register(t2);  // ローカル頂点番号 → 元の頂点番号
StructuredBuffer<uint>          g_primitiveIndices      : register(t3);  // ローカル頂点番号 3 つを 8bit ずつ詰めたもの
StructuredBuffer<MeshletBounds> g_meshletBounds         : register(t4);
StructuredBuffer<InstanceData>  g_instances             : register(t5);

RWByteAddressBuffer             g_statistics            : register(u0);  // 統計（AS が InterlockedAdd する）

// ---- AS → MS へ渡すペイロード -----------------------------------------------------
// AS が「描画すると決めたメッシュレットの番号」を詰めて渡す。
// MS の i 番目のスレッドグループは meshletIndices[i] を描画する。
struct MeshletPayload
{
    uint meshletIndices[AS_GROUP_SIZE];
};

// ---- MS → PS へ渡す頂点データ -----------------------------------------------------
struct VertexOut
{
    float4 position : SV_Position;
    float3 worldPos : POSITION0;
    float3 normal   : NORMAL0;
    float3 color    : COLOR0;
};

#endif // COMMON_HLSLI
