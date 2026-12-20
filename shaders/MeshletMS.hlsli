//=============================================================================
// MeshletMS.hlsli  ―  メッシュシェーダー (Mesh Shader) 本体
//
//   1 スレッドグループで 1 メッシュレットを担当し、
//   そのメッシュレットの「頂点」と「三角形（ローカル頂点番号 x 3）」を出力する。
//
//   USE_AMPLIFICATION_SHADER = 1 : AS が選んだメッシュレットの番号をペイロードで受け取る
//   USE_AMPLIFICATION_SHADER = 0 : AS なし。スレッドグループ ID がメッシュ内のメッシュレット番号
//
//   ペイロードを受け取るかどうかでシグネチャが変わるので、
//   MeshletMS_WithAS.hlsl / MeshletMS_NoAS.hlsl からマクロを変えて 2 回コンパイルしている。
//=============================================================================
#include "Common.hlsli"

#ifndef USE_AMPLIFICATION_SHADER
#error "USE_AMPLIFICATION_SHADER を 0 か 1 で定義してからインクルードしてください"
#endif

// 整数ハッシュ（メッシュレット番号から色を作る）
uint Hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// HSV → リニア RGB（レンダーターゲットが sRGB なので、ピクセルシェーダーの出力はリニアで扱う）
float3 HsvToLinear(float h, float s, float v)
{
    const float3 rgb = saturate(float3(abs(h * 6.0 - 3.0) - 1.0,
                                       2.0 - abs(h * 6.0 - 2.0),
                                       2.0 - abs(h * 6.0 - 4.0)));
    return pow(lerp(1.0.xxx, rgb, s) * v, 2.2);
}

// メッシュレット番号から、隣り合っても見分けやすい鮮やかな色を作る
float3 MeshletColor(uint meshletIndex)
{
    const uint  h          = Hash(meshletIndex);
    const float hue        = (h & 0xFFFF) / 65535.0;
    const float saturation = 0.60 + 0.35 * (((h >> 16) & 0xFF) / 255.0);
    const float value      = 0.70 + 0.30 * (((h >> 24) & 0xFF) / 255.0);
    return HsvToLinear(hue, saturation, value);
}

[outputtopology("triangle")]
[numthreads(MS_GROUP_SIZE, 1, 1)]
void main(
    uint groupThreadId : SV_GroupThreadID,
    uint groupId       : SV_GroupID,
#if USE_AMPLIFICATION_SHADER
    in payload MeshletPayload payload,
#endif
    out vertices VertexOut outVertices[MAX_MESHLET_VERTICES],
    out indices  uint3     outTriangles[MAX_MESHLET_PRIMITIVES])
{
    const InstanceData instance = g_instances[g_draw.instanceIndex];

#if USE_AMPLIFICATION_SHADER
    const uint meshletIndex = payload.meshletIndices[groupId];     // AS が選んだメッシュレット（バッファ全体での番号）
#else
    const uint meshletIndex = instance.meshletOffset + groupId;    // AS なし: このインスタンスのメッシュの groupId 番目
#endif

    const Meshlet meshlet = g_meshlets[meshletIndex];

    // まず「このグループが出力する頂点数と三角形数」を宣言する（グループで 1 回）
    SetMeshOutputCounts(meshlet.vertexCount, meshlet.primitiveCount);

    // ---- 頂点の出力: スレッド i がローカル頂点 i を担当 ----
    if (groupThreadId < meshlet.vertexCount)
    {
        const uint   vertexIndex = g_uniqueVertexIndices[meshlet.vertexOffset + groupThreadId];
        const Vertex vertex      = g_vertices[vertexIndex];

        const float4 worldPos = mul(float4(vertex.position, 1.0), instance.world);

        VertexOut output;
        output.position = mul(worldPos, g_scene.viewProj);
        output.worldPos = worldPos.xyz;
        output.normal   = normalize(mul(float4(vertex.normal, 0.0), instance.world).xyz);
        output.color    = (g_scene.colorMode == COLOR_MODE_MESHLET) ? MeshletColor(meshletIndex) : instance.color.rgb;
        outVertices[groupThreadId] = output;
    }

    // ---- 三角形の出力: スレッド i が三角形 i を担当 ----
    // 8bit ずつ詰めたローカル頂点番号を展開する
    if (groupThreadId < meshlet.primitiveCount)
    {
        const uint packed = g_primitiveIndices[meshlet.primitiveOffset + groupThreadId];
        outTriangles[groupThreadId] = uint3(packed & 0xFF, (packed >> 8) & 0xFF, (packed >> 16) & 0xFF);
    }
}
