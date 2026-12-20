//=============================================================================
// MeshletAS.hlsl  ―  増幅シェーダー (Amplification Shader)
//
//   1 スレッドグループが AS_GROUP_SIZE 個のメッシュレットを受け持ち、
//   1 スレッドが 1 メッシュレットの可視判定（カリング）を行う。
//   見えると判定したメッシュレットの番号だけをペイロードに詰めて、
//   DispatchMesh() でその個数ぶんのメッシュシェーダーのスレッドグループを起動する。
//
//   CPU 側: インスタンスごとに DispatchMesh(ceil(そのメッシュのメッシュレット数 / AS_GROUP_SIZE), 1, 1)
//=============================================================================
#include "Common.hlsli"

groupshared MeshletPayload gs_payload;          // MS に渡すペイロード
groupshared uint           gs_visibleCount;     // このグループで可視と判定した数
groupshared uint           gs_visibleTriangles; // 可視メッシュレットの三角形数の合計（統計用）

// 視錐台カリング: バウンディングスフィアが 6 平面のどれかの完全に外側なら見えない
bool IsInsideFrustum(float3 center, float radius)
{
    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        const float4 plane = g_scene.frustumPlanes[i];
        if (dot(plane.xyz, center) + plane.w < -radius)
        {
            return false;
        }
    }
    return true;
}

// 法線コーンカリング: メッシュレット内のすべての三角形がカメラから裏向きなら見えない。
//   全三角形の法線は「軸 axis から半角 a 以内」に収まっている。
//   コーンの頂点 apex を見る視線の向きと axis のなす角が (90° - a) 以下なら、
//   どの三角形も裏を向いている（cutoff = sin(a)）。
bool IsBackFacingCone(float3 apex, float3 axis, float cutoff, float3 cameraPosition)
{
    return dot(normalize(apex - cameraPosition), axis) >= cutoff;
}

bool IsMeshletVisible(uint meshletIndex, InstanceData instance)
{
    const MeshletBounds bounds = g_meshletBounds[meshletIndex];

    // オブジェクト空間 → ワールド空間（一様スケールなので半径はスケール倍するだけでよい）
    const float3 center = mul(float4(bounds.center, 1.0), instance.world).xyz;
    const float  radius = bounds.radius * instance.scale;

    if ((g_scene.cullFlags & CULL_FLAG_FRUSTUM) != 0)
    {
        if (!IsInsideFrustum(center, radius))
        {
            return false;
        }
    }

    if ((g_scene.cullFlags & CULL_FLAG_CONE) != 0)
    {
        const float3 apex = mul(float4(bounds.coneApex, 1.0), instance.world).xyz;
        const float3 axis = normalize(mul(float4(bounds.coneAxis, 0.0), instance.world).xyz);
        if (IsBackFacingCone(apex, axis, bounds.coneCutoff, g_scene.cullCameraPosition.xyz))
        {
            return false;
        }
    }

    return true;
}

[numthreads(AS_GROUP_SIZE, 1, 1)]
void main(uint groupThreadId : SV_GroupThreadID, uint dispatchThreadId : SV_DispatchThreadID)
{
    if (groupThreadId == 0)
    {
        gs_visibleCount     = 0;
        gs_visibleTriangles = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    // ---- 1 スレッド = 1 メッシュレットの可視判定 ----
    // dispatchThreadId は、このインスタンスのメッシュの中でのメッシュレット番号
    const InstanceData instance = g_instances[g_draw.instanceIndex];
    if (dispatchThreadId < instance.meshletCount)
    {
        const uint meshletIndex = instance.meshletOffset + dispatchThreadId;  // バッファ全体での番号
        if (IsMeshletVisible(meshletIndex, instance))
        {
            // 見えるものだけをペイロードに前詰めで書き込む
            uint slot;
            InterlockedAdd(gs_visibleCount, 1, slot);
            gs_payload.meshletIndices[slot] = meshletIndex;
            InterlockedAdd(gs_visibleTriangles, g_meshlets[meshletIndex].primitiveCount);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // ---- 統計（ウィンドウタイトルに表示する）----
    if (groupThreadId == 0 && gs_visibleCount > 0)
    {
        g_statistics.InterlockedAdd(STATS_OFFSET_VISIBLE_MESHLETS, gs_visibleCount);
        g_statistics.InterlockedAdd(STATS_OFFSET_VISIBLE_TRIANGLES, gs_visibleTriangles);
    }

    // ---- 可視メッシュレットの数だけ MS のスレッドグループを起動する ----
    // DispatchMesh はグループ内で必ず 1 回、全スレッドが同じ引数で呼ぶ。
    // 0 個なら MS は 1 つも起動されない（＝このグループのメッシュレットは丸ごとカリング）。
    DispatchMesh(gs_visibleCount, 1, 1, gs_payload);
}
