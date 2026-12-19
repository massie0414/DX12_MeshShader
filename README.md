# DX12_MeshShader

Direct3D 12 のメッシュシェーダーパイプラインのサンプルです。

メッシュを小さなまとまり（**メッシュレット**）に分け、**増幅シェーダー（Amplification Shader, AS）** で描画するメッシュレットを選び、**メッシュシェーダー（Mesh Shader, MS）** で頂点と三角形を出力します。
AS は省略することもでき、AS を使わない「MS のみ」の構成にも実行中に切り替えられます。

![メッシュレットごとに色分けした表示](docs/screenshot.jpg)

*メッシュレットごとに色分けして表示しています。1 個 65,536 三角形のトーラス結び目を 64 個描画しています。*

## 特徴

- **メッシュレット分割**: CPU でメッシュを 1 個あたり最大 64 頂点 / 126 三角形のメッシュレットに分割します。カリング用のバウンディングスフィアと法線コーンもここで計算します。
- **AS によるカリング**: AS の 1 スレッドが 1 メッシュレットを担当して、視錐台カリングと法線コーンによる背面カリングを行い、見えるメッシュレットの分だけ MS を起動します。
- **MS による頂点・三角形の出力**: 頂点バッファ・インデックスバッファ・入力レイアウトは使わず、StructuredBuffer から読んだデータを MS が直接出力します。
- **AS の省略**: AS を使わない PSO も用意してあり、`Space` キーで切り替えて GPU 時間を比べられます。
- **統計表示**: 実際に描画したメッシュレット数・三角形数（AS が数えた値）と GPU 時間（タイムスタンプクエリ）をウィンドウタイトルに表示します。
- **外部ライブラリ不要**: Windows SDK だけでビルドできます（`d3dx12.h` も使っていません）。シェーダーはビルド時に DXC でコンパイルして exe に埋め込みます。

## 動作環境

| 項目 | 内容 |
|---|---|
| OS | Windows 10 バージョン 2004 以降 / Windows 11 |
| GPU | Shader Model 6.5 と Mesh Shader Tier 1 に対応した GPU とドライバー<br>（例: NVIDIA GeForce RTX 20 シリーズ以降、AMD Radeon RX 6000 シリーズ以降、Intel Arc） |
| 開発環境 | Visual Studio 2026（「C++ によるデスクトップ開発」ワークロード。Windows 11 SDK を含む） |

対応する GPU が見つからない場合は WARP（ソフトウェアレンダラー）を試し、それも対応していなければエラーメッセージを表示して終了します。

動作確認環境: Windows 11 / Visual Studio Community 2026（18.13, プラットフォームツールセット v145）/ Windows SDK 10.0.26100 / NVIDIA GeForce RTX 4060 Laptop GPU

## ビルドと実行

### Visual Studio から

1. `DX12_MeshShader.sln` を Visual Studio 2026 で開きます。
2. ソリューション構成で `Debug` か `Release` を、プラットフォームで `x64` を選びます。
3. **ビルド > ソリューションのビルド**（Ctrl+Shift+B）でビルドし、F5 で実行します。

### コマンドラインから

「Developer PowerShell for VS 2026」で次のように実行します。

```powershell
msbuild DX12_MeshShader.sln /p:Configuration=Release /p:Platform=x64
.\bin\x64\Release\DX12_MeshShader.exe
```

- 実行ファイルは `bin\x64\<構成>\`、中間ファイル（コンパイル済みシェーダーのヘッダーを含む）は `obj\x64\<構成>\` に出力されます。
- シェーダーは exe に埋め込まれているので、exe 単体で実行できます。
- Debug ビルドでは D3D12 のデバッグレイヤーを有効にし、API の誤用を Visual Studio の出力ウィンドウに表示します。デバッグレイヤーは Windows のオプション機能「グラフィックス ツール」に含まれています。入っていない環境ではデバッグレイヤーなしで動作します。

## 操作方法

| 操作 | 内容 |
|---|---|
| マウス左ドラッグ | カメラを回転 |
| マウスホイール | ズーム |
| `Space` | AS（増幅シェーダー）の ON / OFF |
| `1` | 視錐台カリングの ON / OFF |
| `2` | 法線コーン（背面）カリングの ON / OFF |
| `F` | カリング用のカメラを固定する（固定したままカメラを動かすと、カリングされた部分が見える） |
| `C` | 色分けの切り替え（メッシュレットごと / インスタンスごと） |
| `W` | ワイヤーフレームの ON / OFF |
| `P` | アニメーションの一時停止 |
| `V` | 垂直同期（VSync）の ON / OFF |
| `R` | カメラを初期位置に戻す |
| `H` / `F1` | ヘルプを表示 |
| `Esc` | 終了 |

ウィンドウタイトルには、現在のモード、描画したメッシュレット数 / 全メッシュレット数、描画した三角形数、GPU 時間、FPS が表示されます。

```
DX12 Mesh Shader | AS+MS [視錐台:ON 背面:ON] | メッシュレット 27933/46400 (60.2%) | 三角形 2.54M/4.19M | GPU 0.30 ms | 1769 FPS | VSync OFF | ...
```

![カリングを固定してカメラを動かした様子](docs/culling_frozen.jpg)

*`F` でカリング用のカメラを固定してから、カメラを上に動かした様子です。元のカメラの視錐台の外にあった結び目は丸ごと消え、残った結び目も元のカメラから裏向きだったメッシュレットが欠けています。*

## 処理の流れ

```mermaid
flowchart TB
    subgraph CPU["CPU（起動時に 1 回）"]
        direction LR
        Mesh["メッシュ生成"] --> Build["メッシュレット分割<br/>BuildMeshlets()"] --> Upload["GPU のバッファへ転送"]
    end
    subgraph GPU["GPU（毎フレーム、インスタンスごとに DispatchMesh）"]
        direction LR
        AS["増幅シェーダー（AS）※省略可<br/>1 スレッド = 1 メッシュレット<br/>視錐台・法線コーンでカリング"]
        MS["メッシュシェーダー（MS）<br/>1 グループ = 1 メッシュレット<br/>頂点と三角形を出力"]
        RS["ラスタライザー"]
        PS["ピクセルシェーダー（PS）"]
        AS -->|"見えた数だけ MS を起動<br/>ペイロード = メッシュレット番号"| MS --> RS --> PS
    end
    CPU --> GPU
    style AS stroke-dasharray: 5 5
```

AS ありのときは `DispatchMesh(ceil(メッシュレット数 / 32), 1, 1)` で AS を起動し、AS が見えると判定したメッシュレットの数だけ MS が起動されます。
AS を省略したときは `DispatchMesh(メッシュレット数, 1, 1)` で MS が直接起動され、すべてのメッシュレットを描画します。

### 1. メッシュレットへの分割（CPU）

[`src/MeshletBuilder.cpp`](src/MeshletBuilder.cpp) の `BuildMeshlets()` が、インデックス付きの三角形メッシュを 1 個あたり最大 **64 頂点 / 126 三角形** のメッシュレットに分割します。
これは NVIDIA が推奨している大きさで、MS の 1 グループ（128 スレッド）で 1 スレッドが頂点 1 個・三角形 1 個を出力すれば済みます。

分割は貪欲法で行います。

1. 「頂点 → その頂点を使う三角形」の対応表を作ります。
2. 種となる三角形から始めて、メッシュレットに隣接する三角形を 1 つずつ追加していきます。次に追加する三角形は
   1. 追加しても頂点が増えないもの
   2. このままだと取り残されそうなもの（その三角形の頂点のどれかを使う未割り当ての三角形が、もうその三角形しか残っていないもの）
   3. 頂点が 1 個増えるもの → 2 個増えるもの

   の順に優先し、同じ優先度ならメッシュレットの中心に近いものを選びます。メッシュレットが丸くまとまり、バウンディングスフィアが小さく法線コーンが狭くなるので、カリングが効きやすくなります。
   また、取り残されそうな三角形を早めに拾うことで、あとで小さな切れ端のメッシュレットができにくくなります。
3. 三角形数が上限に達するか、頂点数の上限を超えずに追加できる三角形がなくなったら、メッシュレットを確定します。その境界から次の種を選んで 2. に戻ります。

このサンプルのトーラス結び目（32,768 頂点 / 65,536 三角形）は **725 個** のメッシュレット（平均 61.1 頂点 / 90.4 三角形）に分割されます。

あわせて、メッシュレットごとに AS のカリングで使う値を計算します。

- **バウンディングスフィア**: 中心 `center` と半径 `radius`
- **法線コーン**: メッシュレット内のすべての三角形の法線が収まるコーン。軸 `coneAxis`、頂点 `coneApex`、`coneCutoff`（= コーンの半角 θ の sin）で表します。法線がばらばらで広がりすぎる場合は `coneCutoff = 2` として、背面カリングの対象外にします。

GPU には次のバッファを置きます。すべてルートディスクリプター（ルート CBV / SRV / UAV）とルート定数で渡しているので、シェーダーから見えるディスクリプターヒープは使っていません。

| レジスタ | 名前 | 内容 |
|---|---|---|
| t0 | `g_vertices` | 元のメッシュの頂点（位置・法線） |
| t1 | `g_meshlets` | メッシュレットごとの `vertexOffset`, `vertexCount`, `primitiveOffset`, `primitiveCount` |
| t2 | `g_uniqueVertexIndices` | メッシュレット内のローカル頂点番号 → 元の頂点番号 |
| t3 | `g_primitiveIndices` | 三角形のローカル頂点番号 3 つを 8 bit ずつ詰めた `uint` |
| t4 | `g_meshletBounds` | カリング用のバウンディングスフィアと法線コーン |
| t5 | `g_instances` | インスタンスごとのワールド行列と色 |
| b0 | `g_scene` | カメラ・視錐台の平面・カリングの設定など |
| b1 | `g_draw` | 描画中のインスタンス番号（ルート定数） |
| u0 | `g_statistics` | AS が数えた描画メッシュレット数・三角形数（統計表示用） |

メッシュレット `i` の三角形 `j` の、`k` 番目の頂点は次のようにたどります。

```hlsl
const Meshlet m     = g_meshlets[i];
const uint    local = (g_primitiveIndices[m.primitiveOffset + j] >> (8 * k)) & 0xFF;  // 0 ～ 63
const Vertex  v     = g_vertices[g_uniqueVertexIndices[m.vertexOffset + local]];
```

### 2. 増幅シェーダー（AS）: 描画するメッシュレットを選ぶ

[`shaders/MeshletAS.hlsl`](shaders/MeshletAS.hlsl)

- `[numthreads(32, 1, 1)]` で、1 グループが 32 個のメッシュレットを受け持ち、1 スレッドが 1 メッシュレットの可視判定をします。
- 見えると判定したメッシュレットの番号だけを `groupshared` のペイロードに前から詰めて書き込み（書き込む位置は `InterlockedAdd` で決めます）、最後に `DispatchMesh(見えた数, 1, 1, payload)` でその数だけ MS のスレッドグループを起動します。
- 見えるものが 0 個なら、そのグループからは MS が 1 つも起動されません。

```hlsl
[numthreads(AS_GROUP_SIZE, 1, 1)]
void main(uint groupThreadId : SV_GroupThreadID, uint dispatchThreadId : SV_DispatchThreadID)
{
    // ...（gs_visibleCount を 0 にしてから同期）
    const uint meshletIndex = dispatchThreadId;
    if (meshletIndex < g_scene.meshletCount && IsMeshletVisible(meshletIndex, instance))
    {
        uint slot;
        InterlockedAdd(gs_visibleCount, 1, slot);
        gs_payload.meshletIndices[slot] = meshletIndex;
    }
    GroupMemoryBarrierWithGroupSync();

    DispatchMesh(gs_visibleCount, 1, 1, gs_payload);  // グループ内で必ず 1 回呼ぶ
}
```

カリングは 2 種類です。バウンディングスフィアと法線コーンはオブジェクト空間で持っておき、AS でインスタンスのワールド行列を掛けてから判定します。

- **視錐台カリング**: バウンディングスフィアが視錐台の 6 平面のどれかの完全に外側にあれば捨てます。<br>
  `dot(plane.xyz, center) + plane.w < -radius`
- **法線コーンカリング（背面カリング）**: メッシュレットの三角形がすべてカメラから裏向きなら捨てます。法線コーンの半角を θ とすると、カメラからコーンの頂点へ向かう方向と軸のなす角が 90° − θ 以下のとき、すべての三角形が裏向きになります。<br>
  `dot(normalize(coneApex - cameraPosition), coneAxis) >= coneCutoff`（`coneCutoff` = sin θ）

### 3. メッシュシェーダー（MS）: 頂点と三角形を出力する

[`shaders/MeshletMS.hlsli`](shaders/MeshletMS.hlsli)

- `[numthreads(128, 1, 1)]` と `[outputtopology("triangle")]` を指定し、1 グループで 1 メッシュレットを担当します。
- 最初に `SetMeshOutputCounts(頂点数, 三角形数)` で出力する数を宣言し、スレッド `i` が頂点 `i` と三角形 `i` を書き込みます。
- 頂点はワールド空間・クリップ空間に変換して出力します。色はメッシュレット番号のハッシュ（またはインスタンスの色）から決めます。

```hlsl
[outputtopology("triangle")]
[numthreads(MS_GROUP_SIZE, 1, 1)]
void main(
    uint groupThreadId : SV_GroupThreadID,
    uint groupId       : SV_GroupID,
#if USE_AMPLIFICATION_SHADER
    in payload MeshletPayload payload,                       // AS から受け取る
#endif
    out vertices VertexOut outVertices[MAX_MESHLET_VERTICES],
    out indices  uint3     outTriangles[MAX_MESHLET_PRIMITIVES])
{
#if USE_AMPLIFICATION_SHADER
    const uint meshletIndex = payload.meshletIndices[groupId];  // AS が選んだメッシュレット
#else
    const uint meshletIndex = groupId;                          // AS なし: グループ ID がそのまま番号
#endif
    const Meshlet meshlet = g_meshlets[meshletIndex];
    SetMeshOutputCounts(meshlet.vertexCount, meshlet.primitiveCount);
    // ...（スレッド i が頂点 i と三角形 i を出力）
}
```

### 4. AS を省略する場合

AS は省略できます。このサンプルでは AS あり・なしの両方の PSO を作っておき、`Space` キーで切り替えます。

| | AS あり | AS なし |
|---|---|---|
| PSO の AS | `MeshletAS` | 空（`{ nullptr, 0 }`） |
| MS | `MeshletMS_WithAS`（ペイロードを受け取る） | `MeshletMS_NoAS` |
| `DispatchMesh` の引数 | AS のグループ数 = ceil(メッシュレット数 / 32) | MS のグループ数 = メッシュレット数 |
| カリング | する | しない（すべてのメッシュレットを描画） |

ペイロードを受け取るかどうかで MS の引数が変わるため、同じ `MeshletMS.hlsli` を `USE_AMPLIFICATION_SHADER` を 1 / 0 にして 2 回コンパイルしています（`MeshletMS_WithAS.hlsl` / `MeshletMS_NoAS.hlsl`）。

### パイプラインステート（PSO）の作り方

メッシュシェーダーを使う PSO は `D3D12_GRAPHICS_PIPELINE_STATE_DESC` では作れません。「サブオブジェクトの種類 + 中身」を並べた**パイプラインステートストリーム**を作り、`ID3D12Device2::CreatePipelineState()` に渡します。入力レイアウトや頂点シェーダーは指定しません。

```cpp
struct MeshShaderPipelineStream
{
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*>  rootSignature;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS,             D3D12_SHADER_BYTECODE> amplificationShader;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS,             D3D12_SHADER_BYTECODE> meshShader;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS,             D3D12_SHADER_BYTECODE> pixelShader;
    // ... ブレンド・ラスタライザー・深度ステンシル・レンダーターゲットのフォーマットなど
};

// AS のバイトコードを空にすると、AS を使わないパイプラインになる
stream.amplificationShader.value = withAS ? D3D12_SHADER_BYTECODE{ g_MeshletAS, sizeof(g_MeshletAS) }
                                          : D3D12_SHADER_BYTECODE{ nullptr, 0 };

D3D12_PIPELINE_STATE_STREAM_DESC streamDesc = { sizeof(stream), &stream };
device->CreatePipelineState(&streamDesc, IID_PPV_ARGS(&pipelineState));
```

描画には `ID3D12GraphicsCommandList6::DispatchMesh()` を使います。インスタンスごとに番号をルート定数で渡して、1 回ずつ呼びます。

```cpp
commandList->SetGraphicsRoot32BitConstant(RootDrawConstants, instanceIndex, 0);
commandList->DispatchMesh(useAS ? DivRoundUp(meshletCount, 32) : meshletCount, 1, 1);
```

### シェーダーのビルド

シェーダーは Visual Studio の HLSL コンパイラ（FxCompile）でビルド時にコンパイルします。Shader Model 6.x なので、内部では DXC が使われます。

| ファイル | シェーダーの種類 | ターゲット |
|---|---|---|
| `MeshletAS.hlsl` | Amplification | `as_6_5` |
| `MeshletMS_WithAS.hlsl` / `MeshletMS_NoAS.hlsl` | Mesh | `ms_6_5` |
| `MeshletPS.hlsl` | Pixel | `ps_6_5` |

コンパイル結果は `obj\x64\<構成>\CompiledShaders\<ファイル名>.h` にバイト配列 `g_<ファイル名>` として出力され、`MeshShaderApp.cpp` から `#include` して exe に埋め込みます。
Debug ビルドでは `-Qembed_debug` でデバッグ情報も埋め込むので、PIX などでシェーダーをデバッグできます。

C++ と HLSL で共有する定数と構造体（メッシュレットの上限、バッファの構造体など）は [`shaders/ShaderShared.h`](shaders/ShaderShared.h) にまとめ、両方からインクルードしています。

## 計測例

初期カメラ位置、1280×720、Release ビルド、VSync OFF での値です。GPU 時間は `DispatchMesh` の前後に置いたタイムスタンプの差です。アニメーション中なので、数値は少し揺れます。

| モード | 描画したメッシュレット | 描画した三角形 | GPU 時間 |
|---|---:|---:|---:|
| MS のみ（AS なし） | 46,400（100%） | 4.19M | 0.68 ms |
| AS あり・カリングなし | 46,400（100%） | 4.19M | 0.47 ms |
| AS あり・視錐台カリングのみ | 約 41,200（89%） | 3.73M | 0.43 ms |
| AS あり・法線コーンカリングのみ | 約 31,600（68%） | 2.88M | 0.33 ms |
| AS あり・両方（既定） | 約 28,000（60%） | 2.55M | 0.30 ms |

計測環境: NVIDIA GeForce RTX 4060 Laptop GPU（ドライバー 610.88）。結果は GPU、ドライバー、カメラの位置によって変わります。
VSync が ON だと GPU のクロックが下がって時間が長めに出るので、比べるときは `V` キーで VSync を OFF にしてください。

## ファイル構成

```
DX12_MeshShader/
├── DX12_MeshShader.sln             ソリューション（Visual Studio 2026）
├── DX12_MeshShader.vcxproj         プロジェクト（シェーダーのコンパイル設定を含む）
├── DX12_MeshShader.vcxproj.filters
├── src/
│   ├── main.cpp                    ウィンドウの作成とメッセージループ
│   ├── MeshShaderApp.h / .cpp      D3D12 の初期化、PSO の作成、描画、入力
│   ├── MeshGenerator.h / .cpp      トーラス結び目メッシュの生成
│   ├── MeshletBuilder.h / .cpp     メッシュレット分割とカリング用データの計算
│   └── DxUtil.h                    エラー処理などの小さなヘルパー
├── shaders/
│   ├── ShaderShared.h              C++ と HLSL で共有する定数・構造体
│   ├── Common.hlsli                リソースの宣言と共通の構造体
│   ├── MeshletAS.hlsl              増幅シェーダー（カリング）
│   ├── MeshletMS.hlsli             メッシュシェーダー本体
│   ├── MeshletMS_WithAS.hlsl       MeshletMS.hlsli を AS あり用（ペイロードあり）にコンパイル
│   ├── MeshletMS_NoAS.hlsl         MeshletMS.hlsli を AS なし用にコンパイル
│   └── MeshletPS.hlsl              ピクセルシェーダー（ライティング）
└── docs/                           README 用の画像
```

## 参考資料

- [DirectX-Specs: Mesh Shader](https://microsoft.github.io/DirectX-Specs/d3d/MeshShader.html): メッシュシェーダーと増幅シェーダーの仕様
- [DirectX-Graphics-Samples: D3D12MeshShaders](https://github.com/microsoft/DirectX-Graphics-Samples/tree/master/Samples/Desktop/D3D12MeshShaders): Microsoft 公式のサンプル
- [Introduction to Turing Mesh Shaders (NVIDIA)](https://developer.nvidia.com/blog/introduction-turing-mesh-shaders/): メッシュシェーダーの解説と、推奨されるメッシュレットの大きさ
- [meshoptimizer](https://github.com/zeux/meshoptimizer): メッシュレットの生成と法線コーンによるカリングの参考
