//=============================================================================
// MeshletBuilder.cpp
//
//   メッシュレット分割のアルゴリズム（貪欲法）
//     1. 「頂点 → その頂点を使う三角形」の対応表を作る。
//     2. 種となる三角形を 1 つ選び、新しいメッシュレットに入れる。
//     3. メッシュレットに隣接する三角形のうち、追加しても「増える頂点が少ないもの」
//        （0 個 → 1 個 → 2 個の順）を、頂点数・三角形数の上限まで追加していく。
//        ただし「取り残されそうな三角形」（頂点のどれかを使う未割り当ての三角形が、
//        もうその三角形しか無いもの）は、頂点が増えない三角形の次に優先する。
//        これで小さな切れ端のメッシュレットができにくくなる。
//        優先度が同じなら、メッシュレットの中心に近いものを選ぶ。
//        こうするとメッシュレットが丸くまとまり、バウンディングスフィアが小さく、
//        法線コーンも狭くなるので、AS でカリングしやすくなる。
//     4. 上限に達するか、追加できる三角形が無くなったらメッシュレットを確定し、
//        その境界から次の種を選んで 2. に戻る。
//
//   最後に、メッシュレットごとに AS のカリングで使う
//   バウンディングスフィアと法線コーンを計算する。
//=============================================================================
#include "MeshletBuilder.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <stdexcept>

using namespace DirectX;

namespace
{

constexpr uint8_t  kNotInMeshlet = 0xFF;
constexpr uint32_t kInvalidIndex = UINT32_MAX;

// メッシュレット 1 つ分のカリング用データ（バウンディングスフィア + 法線コーン）を計算する
shader::MeshletBounds ComputeMeshletBounds(const std::vector<shader::Vertex>& vertices,
                                           const std::vector<uint32_t>&       meshletVertices,
                                           const std::vector<uint32_t>&       meshletPrimitives)
{
    shader::MeshletBounds bounds = {};

    // ---- バウンディングスフィア（AABB の中心を球の中心にする簡易版）----
    XMVECTOR minPos = XMVectorReplicate(FLT_MAX);
    XMVECTOR maxPos = XMVectorReplicate(-FLT_MAX);
    for (uint32_t v : meshletVertices)
    {
        const XMVECTOR p = XMLoadFloat3(&vertices[v].position);
        minPos = XMVectorMin(minPos, p);
        maxPos = XMVectorMax(maxPos, p);
    }
    const XMVECTOR center = XMVectorScale(XMVectorAdd(minPos, maxPos), 0.5f);

    float radiusSq = 0.0f;
    for (uint32_t v : meshletVertices)
    {
        const XMVECTOR p = XMLoadFloat3(&vertices[v].position);
        radiusSq = std::max(radiusSq, XMVectorGetX(XMVector3LengthSq(XMVectorSubtract(p, center))));
    }
    XMStoreFloat3(&bounds.center, center);
    bounds.radius = std::sqrt(radiusSq);

    // ---- 法線コーン ----
    // 既定値は「コーンカリングしない」（cutoff > 1 なので AS の判定が常に偽になる）
    bounds.coneApex   = bounds.center;
    bounds.coneAxis   = XMFLOAT3(0.0f, 0.0f, 1.0f);
    bounds.coneCutoff = 2.0f;

    // 三角形の外向きの面法線を求める。面積 0 の三角形なら false を返す。
    auto faceNormal = [&](uint32_t packed, XMVECTOR& p0, XMVECTOR& normal) -> bool
    {
        p0 = XMLoadFloat3(&vertices[meshletVertices[packed & 0xFF]].position);
        const XMVECTOR p1 = XMLoadFloat3(&vertices[meshletVertices[(packed >> 8) & 0xFF]].position);
        const XMVECTOR p2 = XMLoadFloat3(&vertices[meshletVertices[(packed >> 16) & 0xFF]].position);
        const XMVECTOR n  = XMVector3Cross(XMVectorSubtract(p1, p0), XMVectorSubtract(p2, p0));
        const float length = XMVectorGetX(XMVector3Length(n));
        if (length < 1e-12f)
        {
            return false;
        }
        normal = XMVectorScale(n, 1.0f / length);
        return true;
    };

    // コーンの軸 = 面法線の平均の向き
    XMVECTOR normalSum = XMVectorZero();
    for (uint32_t packed : meshletPrimitives)
    {
        XMVECTOR p0, n;
        if (faceNormal(packed, p0, n))
        {
            normalSum = XMVectorAdd(normalSum, n);
        }
    }
    const float sumLength = XMVectorGetX(XMVector3Length(normalSum));
    if (sumLength < 1e-6f)
    {
        return bounds;  // 法線がばらばらでコーンにならない
    }
    const XMVECTOR axis = XMVectorScale(normalSum, 1.0f / sumLength);

    // 軸と面法線の内積の最小値 = cos(コーンの半角)
    float minDot = 1.0f;
    for (uint32_t packed : meshletPrimitives)
    {
        XMVECTOR p0, n;
        if (faceNormal(packed, p0, n))
        {
            minDot = std::min(minDot, XMVectorGetX(XMVector3Dot(n, axis)));
        }
    }

    // コーンが広すぎる（半角がおよそ 84 度以上）とほとんどカリングできないので使わない
    if (minDot <= 0.1f)
    {
        return bounds;
    }

    // コーンの頂点: 中心から軸と逆向きに進み、すべての三角形の「裏側」に入る点を求める
    //   dot(center - axis * t - p0, n) <= 0  ⇔  t >= dot(center - p0, n) / dot(axis, n)
    float maxT = 0.0f;
    for (uint32_t packed : meshletPrimitives)
    {
        XMVECTOR p0, n;
        if (faceNormal(packed, p0, n))
        {
            const float dc = XMVectorGetX(XMVector3Dot(XMVectorSubtract(center, p0), n));
            const float dn = XMVectorGetX(XMVector3Dot(axis, n));  // minDot > 0.1 なので正
            maxT = std::max(maxT, dc / dn);
        }
    }

    XMStoreFloat3(&bounds.coneApex, XMVectorSubtract(center, XMVectorScale(axis, maxT)));
    XMStoreFloat3(&bounds.coneAxis, axis);
    // cos(半角) = minDot なので sin(半角) = sqrt(1 - minDot^2)
    bounds.coneCutoff = std::sqrt(1.0f - minDot * minDot);
    return bounds;
}

} // namespace

MeshletData BuildMeshlets(const std::vector<shader::Vertex>& vertices,
                          const std::vector<uint32_t>&       indices,
                          uint32_t                           maxVertices,
                          uint32_t                           maxPrimitives)
{
    if (indices.size() % 3 != 0)
    {
        throw std::invalid_argument("BuildMeshlets: インデックス数が 3 の倍数ではありません");
    }
    if (maxVertices < 3 || maxVertices > 255 || maxPrimitives < 1 || maxPrimitives > 256)
    {
        throw std::invalid_argument("BuildMeshlets: 頂点数・三角形数の上限が範囲外です");
    }

    const uint32_t vertexCount   = static_cast<uint32_t>(vertices.size());
    const uint32_t triangleCount = static_cast<uint32_t>(indices.size() / 3);

    for (uint32_t index : indices)
    {
        if (index >= vertexCount)
        {
            throw std::out_of_range("BuildMeshlets: 頂点番号が範囲外です");
        }
    }

    // ------------------------------------------------------------------
    // 1. 頂点 → その頂点を使う三角形 の対応表 (CSR 形式)
    //    頂点 v を使う三角形は adjacency[adjacencyOffsets[v] ～ adjacencyOffsets[v + 1]) に並ぶ
    // ------------------------------------------------------------------
    std::vector<uint32_t> adjacencyOffsets(static_cast<size_t>(vertexCount) + 1, 0);
    for (uint32_t index : indices)
    {
        ++adjacencyOffsets[index + 1];
    }
    for (uint32_t v = 0; v < vertexCount; ++v)
    {
        adjacencyOffsets[v + 1] += adjacencyOffsets[v];
    }

    std::vector<uint32_t> adjacency(indices.size());
    {
        std::vector<uint32_t> cursor(adjacencyOffsets.begin(), adjacencyOffsets.end() - 1);
        for (uint32_t t = 0; t < triangleCount; ++t)
        {
            for (uint32_t k = 0; k < 3; ++k)
            {
                adjacency[cursor[indices[t * 3 + k]]++] = t;
            }
        }
    }

    // 頂点ごとの「まだどのメッシュレットにも入っていない三角形」の数（次の種選びに使う）
    std::vector<uint32_t> liveTriangles(vertexCount);
    for (uint32_t v = 0; v < vertexCount; ++v)
    {
        liveTriangles[v] = adjacencyOffsets[v + 1] - adjacencyOffsets[v];
    }

    // 三角形の重心（メッシュレットの中心からの距離を測るのに使う）
    std::vector<XMFLOAT3> triangleCenters(triangleCount);
    for (uint32_t t = 0; t < triangleCount; ++t)
    {
        const XMFLOAT3& p0 = vertices[indices[t * 3 + 0]].position;
        const XMFLOAT3& p1 = vertices[indices[t * 3 + 1]].position;
        const XMFLOAT3& p2 = vertices[indices[t * 3 + 2]].position;
        triangleCenters[t] = XMFLOAT3((p0.x + p1.x + p2.x) / 3.0f, (p0.y + p1.y + p2.y) / 3.0f, (p0.z + p1.z + p2.z) / 3.0f);
    }

    // ------------------------------------------------------------------
    // 2. 作業用の状態
    // ------------------------------------------------------------------
    std::vector<uint8_t>  assigned(triangleCount, 0);                  // メッシュレットに割り当て済みか
    std::vector<uint8_t>  localIndex(vertexCount, kNotInMeshlet);      // 作成中メッシュレットでのローカル頂点番号
    std::vector<uint32_t> candidateOf(triangleCount, kInvalidIndex);   // どのメッシュレットの候補になったか
    std::vector<uint8_t>  newVertexCount(triangleCount, 0);            // 追加すると増える頂点数 (0 ～ 2)
    std::vector<uint32_t> candidates;                                  // 作成中メッシュレットに隣接する三角形

    std::vector<uint32_t> meshletVertices;      // 作成中メッシュレットの頂点（元のメッシュの頂点番号）
    std::vector<uint32_t> meshletPrimitives;    // 作成中メッシュレットの三角形（ローカル頂点番号を詰めた値）
    meshletVertices.reserve(maxVertices);
    meshletPrimitives.reserve(maxPrimitives);
    float centroidSum[3] = {};                  // 作成中メッシュレットの頂点座標の合計

    uint32_t remaining  = triangleCount;
    uint32_t meshletId  = 0;
    uint32_t scanCursor = 0;

    // 同じ頂点を 2 回使う縮退三角形は描画されないので、最初から除外しておく
    for (uint32_t t = 0; t < triangleCount; ++t)
    {
        const uint32_t i0 = indices[t * 3 + 0];
        const uint32_t i1 = indices[t * 3 + 1];
        const uint32_t i2 = indices[t * 3 + 2];
        if (i0 == i1 || i1 == i2 || i0 == i2)
        {
            assigned[t] = 1;
            --remaining;
            --liveTriangles[i0];
            --liveTriangles[i1];
            --liveTriangles[i2];
        }
    }

    // 頂点 v をメッシュレットに追加し、v を使う三角形を候補に加える（または「増える頂点数」を更新する）
    auto addVertex = [&](uint32_t v)
    {
        localIndex[v] = static_cast<uint8_t>(meshletVertices.size());
        meshletVertices.push_back(v);
        centroidSum[0] += vertices[v].position.x;
        centroidSum[1] += vertices[v].position.y;
        centroidSum[2] += vertices[v].position.z;

        for (uint32_t a = adjacencyOffsets[v]; a < adjacencyOffsets[v + 1]; ++a)
        {
            const uint32_t t = adjacency[a];
            if (assigned[t])
            {
                continue;
            }

            if (candidateOf[t] != meshletId)
            {
                // 初めて候補になった三角形: メッシュレットにまだ無い頂点を数える
                candidateOf[t] = meshletId;
                uint8_t count = 0;
                for (uint32_t k = 0; k < 3; ++k)
                {
                    if (localIndex[indices[t * 3 + k]] == kNotInMeshlet)
                    {
                        ++count;
                    }
                }
                newVertexCount[t] = count;
                candidates.push_back(t);
            }
            else
            {
                // すでに候補だった三角形: 頂点が 1 つメッシュレットに入ったので 1 減る
                --newVertexCount[t];
            }
        }
    };

    // 三角形 t をメッシュレットに追加する
    auto addTriangle = [&](uint32_t t)
    {
        assigned[t] = 1;
        --remaining;

        uint32_t packed = 0;
        for (uint32_t k = 0; k < 3; ++k)
        {
            const uint32_t v = indices[t * 3 + k];
            --liveTriangles[v];
            if (localIndex[v] == kNotInMeshlet)
            {
                addVertex(v);
            }
            packed |= static_cast<uint32_t>(localIndex[v]) << (8 * k);
        }
        meshletPrimitives.push_back(packed);
    };

    // 次に追加する三角形を候補から選ぶ。
    //   (1) 追加しても増える頂点が少ないもの (0 → 1 → 2 個)
    //   (2) 同じならメッシュレットの中心に近いもの
    auto chooseNextTriangle = [&]() -> uint32_t
    {
        const float scale    = 1.0f / static_cast<float>(meshletVertices.size());
        const float center[] = { centroidSum[0] * scale, centroidSum[1] * scale, centroidSum[2] * scale };

        uint32_t best         = kInvalidIndex;
        uint32_t bestPriority = UINT32_MAX;
        float    bestDistance = FLT_MAX;
        for (size_t i = 0; i < candidates.size();)
        {
            const uint32_t t = candidates[i];
            if (assigned[t])
            {
                // 割り当て済みになった候補は取り除く（末尾と入れ替えて削除）
                candidates[i] = candidates.back();
                candidates.pop_back();
                continue;
            }
            ++i;

            const uint32_t added = newVertexCount[t];
            if (meshletVertices.size() + added > maxVertices)
            {
                continue;  // 頂点数の上限を超える
            }

            // 優先度（小さいほど優先）: 0 = 頂点が増えない, 1 = 取り残されそうな三角形, 2 = 頂点 +1, 3 = 頂点 +2
            uint32_t priority = 0;
            if (added > 0)
            {
                const bool dangling = liveTriangles[indices[t * 3 + 0]] == 1 ||
                                      liveTriangles[indices[t * 3 + 1]] == 1 ||
                                      liveTriangles[indices[t * 3 + 2]] == 1;
                priority = dangling ? 1 : added + 1;
            }
            if (priority > bestPriority)
            {
                continue;  // すでにもっと良い候補がある
            }

            const XMFLOAT3& c        = triangleCenters[t];
            const float     dx       = c.x - center[0];
            const float     dy       = c.y - center[1];
            const float     dz       = c.z - center[2];
            const float     distance = dx * dx + dy * dy + dz * dz;
            if (priority < bestPriority || distance < bestDistance)
            {
                best         = t;
                bestPriority = priority;
                bestDistance = distance;
            }
        }
        return best;
    };

    // 次のメッシュレットの「種」を選ぶ。
    //   直前のメッシュレットに隣接する未割り当ての三角形のうち、周りに残っている三角形が
    //   少ないもの（放っておくと取り残されそうなもの）を優先する。
    //   隣接するものが無ければ、未割り当ての三角形を番号順に探す。
    auto chooseSeed = [&]() -> uint32_t
    {
        uint32_t best      = kInvalidIndex;
        uint32_t bestScore = UINT32_MAX;
        for (uint32_t t : candidates)
        {
            if (assigned[t])
            {
                continue;
            }
            const uint32_t score = liveTriangles[indices[t * 3 + 0]] +
                                   liveTriangles[indices[t * 3 + 1]] +
                                   liveTriangles[indices[t * 3 + 2]];
            if (score < bestScore)
            {
                bestScore = score;
                best      = t;
            }
        }
        if (best != kInvalidIndex)
        {
            return best;
        }

        while (assigned[scanCursor])
        {
            ++scanCursor;
        }
        return scanCursor;
    };

    // ------------------------------------------------------------------
    // 3. メッシュレットを 1 つずつ作る
    // ------------------------------------------------------------------
    MeshletData result;
    while (remaining > 0)
    {
        const uint32_t seed = chooseSeed();

        // 新しいメッシュレットを始める
        ++meshletId;
        candidates.clear();
        centroidSum[0] = centroidSum[1] = centroidSum[2] = 0.0f;
        addTriangle(seed);

        // 上限に達するか候補が無くなるまで、隣接する三角形を追加していく
        while (meshletPrimitives.size() < maxPrimitives)
        {
            const uint32_t t = chooseNextTriangle();
            if (t == kInvalidIndex)
            {
                break;
            }
            addTriangle(t);
        }

        // メッシュレットを確定する
        shader::Meshlet meshlet = {};
        meshlet.vertexOffset    = static_cast<uint32_t>(result.uniqueVertexIndices.size());
        meshlet.vertexCount     = static_cast<uint32_t>(meshletVertices.size());
        meshlet.primitiveOffset = static_cast<uint32_t>(result.primitiveIndices.size());
        meshlet.primitiveCount  = static_cast<uint32_t>(meshletPrimitives.size());
        result.meshlets.push_back(meshlet);
        result.bounds.push_back(ComputeMeshletBounds(vertices, meshletVertices, meshletPrimitives));
        result.uniqueVertexIndices.insert(result.uniqueVertexIndices.end(), meshletVertices.begin(), meshletVertices.end());
        result.primitiveIndices.insert(result.primitiveIndices.end(), meshletPrimitives.begin(), meshletPrimitives.end());

        for (uint32_t v : meshletVertices)
        {
            localIndex[v] = kNotInMeshlet;
        }
        meshletVertices.clear();
        meshletPrimitives.clear();
    }

    return result;
}
