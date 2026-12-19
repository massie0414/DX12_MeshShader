//=============================================================================
// MeshletPS.hlsl  ―  ピクセルシェーダー
//   MS が出力した頂点を補間したものを受け取り、簡単なライティングをする。
//=============================================================================
#include "Common.hlsli"

float4 main(VertexOut input) : SV_Target
{
    const float3 n = normalize(input.normal);
    const float3 l = normalize(-g_scene.lightDirection.xyz);
    const float3 v = normalize(g_scene.cameraPosition.xyz - input.worldPos);
    const float3 h = normalize(l + v);

    const float  diffuse  = saturate(dot(n, l));
    const float  specular = (diffuse > 0.0) ? pow(saturate(dot(n, h)), 48.0) * 0.35 : 0.0;

    // 上向きの面は空の色、下向きの面は地面の色を少し受ける簡易アンビエント
    const float3 ambient = lerp(float3(0.06, 0.05, 0.05), float3(0.20, 0.23, 0.28), n.y * 0.5 + 0.5);

    const float3 color = input.color * (ambient + diffuse * 0.9) + specular;
    return float4(color, 1.0);
}
