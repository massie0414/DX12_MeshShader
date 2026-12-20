//=============================================================================
// MeshShaderApp.cpp
//=============================================================================
#include "MeshShaderApp.h"

#include "MeshGenerator.h"
#include "MeshletBuilder.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <iterator>
#include <utility>

// Visual Studio の HLSL コンパイラ (FxCompile) がビルド時に生成するヘッダー。
// コンパイル済みシェーダーのバイトコードが配列として入っている。
#include "MeshletAS.h"          // g_MeshletAS        : 増幅シェーダー
#include "MeshletMS_WithAS.h"   // g_MeshletMS_WithAS : AS からペイロードを受け取るメッシュシェーダー
#include "MeshletMS_NoAS.h"     // g_MeshletMS_NoAS   : AS なしで使うメッシュシェーダー
#include "MeshletPS.h"          // g_MeshletPS        : ピクセルシェーダー

using namespace DirectX;

namespace
{

// ---- シーンのパラメータ -------------------------------------------------------
// 描画する形。インスタンスごとにどれか 1 つを使う（InstanceParams::meshIndex）。
constexpr uint32_t    kMeshCount             = 4;
constexpr const char* kMeshNames[kMeshCount] = { "Sphere", "RoundedCube", "Capsule", "Torus" };
constexpr uint32_t    kTrianglesPerMesh      = 65536;   // 1 メッシュあたりの三角形数の目安

constexpr uint32_t kGridSize        = 8;        // kGridSize x kGridSize 個のインスタンスを並べる
constexpr float    kGridSpacing     = 4.5f;

constexpr float    kFovY            = XM_PI / 3.0f;     // 60 度
constexpr float    kNearZ           = 0.1f;
constexpr float    kFarZ            = 500.0f;
constexpr float    kClearColor[4]   = { 0.015f, 0.018f, 0.025f, 1.0f };

constexpr double   kTitleUpdateInterval = 0.5;  // ウィンドウタイトルを更新する間隔 [秒]

constexpr D3D12_RANGE kNoCpuRead = { 0, 0 };    // Map で CPU から読まないことを示す範囲

constexpr wchar_t kHelpText[] =
    L"マウス左ドラッグ\tカメラを回転\n"
    L"マウスホイール\tズーム\n"
    L"\n"
    L"Space\tAS (増幅シェーダー) の ON / OFF\n"
    L"1\t視錐台カリングの ON / OFF\n"
    L"2\t法線コーン (背面) カリングの ON / OFF\n"
    L"F\tカリング用カメラを固定する\n"
    L"\t(固定してからカメラを回すと、カリングされた部分が見える)\n"
    L"C\t色分けの切り替え (物体ごとの色 / メッシュレットごとの色)\n"
    L"W\tワイヤーフレームの ON / OFF\n"
    L"P\tアニメーションの一時停止\n"
    L"V\t垂直同期の ON / OFF\n"
    L"R\tカメラを初期位置に戻す\n"
    L"H, F1\tこのヘルプを表示\n"
    L"Esc\t終了";

// ---- パイプラインステートストリーム ----------------------------------------------
// メッシュシェーダーを使う PSO は D3D12_GRAPHICS_PIPELINE_STATE_DESC では作れないので、
// 「サブオブジェクトの種類 + 中身」を並べたストリームを ID3D12Device2::CreatePipelineState に渡す。
// 各要素はポインタサイズ境界に揃える（d3dx12.h の CD3DX12_PIPELINE_STATE_STREAM_SUBOBJECT と同じ形）。
#pragma warning(push)
#pragma warning(disable : 4324)  // alignas によるパディングは意図したもの
template <D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type, typename T>
struct alignas(void*) PipelineSubobject
{
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type  = Type;
    T                                   value = {};
};
#pragma warning(pop)

struct MeshShaderPipelineStream
{
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE,        ID3D12RootSignature*>     rootSignature;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS,                    D3D12_SHADER_BYTECODE>    amplificationShader;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS,                    D3D12_SHADER_BYTECODE>    meshShader;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS,                    D3D12_SHADER_BYTECODE>    pixelShader;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND,                 D3D12_BLEND_DESC>         blend;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK,           UINT>                     sampleMask;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER,            D3D12_RASTERIZER_DESC>    rasterizer;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL,         D3D12_DEPTH_STENCIL_DESC> depthStencil;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY>    renderTargetFormats;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT,  DXGI_FORMAT>              depthStencilFormat;
    PipelineSubobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC,           DXGI_SAMPLE_DESC>         sampleDesc;
};

// ---- ヘルパー ---------------------------------------------------------------
D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource   = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter  = after;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return barrier;
}

// メッシュシェーダー（Shader Model 6.5 + Mesh Shader Tier 1）に対応しているか
bool SupportsMeshShaders(ID3D12Device* device)
{
    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel = { D3D_SHADER_MODEL_6_5 };
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))) ||
        shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_5)
    {
        return false;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7 = {};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7))))
    {
        return false;
    }
    return options7.MeshShaderTier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
}

// ビュー x プロジェクション行列から視錐台の 6 平面を取り出す（法線は内向き、正規化済み）。
// DirectXMath は行ベクトル (clip = v * M) なので、M の「列」を組み合わせる。
void ExtractFrustumPlanes(FXMMATRIX viewProj, XMFLOAT4 (&planes)[6])
{
    const XMMATRIX columns = XMMatrixTranspose(viewProj);   // columns.r[k] = M の k 列目
    const XMVECTOR c0 = columns.r[0];
    const XMVECTOR c1 = columns.r[1];
    const XMVECTOR c2 = columns.r[2];
    const XMVECTOR c3 = columns.r[3];

    const XMVECTOR rawPlanes[6] = {
        XMVectorAdd(c3, c0),        // 左   : -w <= x
        XMVectorSubtract(c3, c0),   // 右   :  x <= w
        XMVectorAdd(c3, c1),        // 下   : -w <= y
        XMVectorSubtract(c3, c1),   // 上   :  y <= w
        c2,                         // 手前 :  0 <= z
        XMVectorSubtract(c3, c2),   // 奥   :  z <= w
    };
    for (int i = 0; i < 6; ++i)
    {
        XMStoreFloat4(&planes[i], XMPlaneNormalize(rawPlanes[i]));
    }
}

// HSV → リニア RGB
XMFLOAT4 HsvToLinearColor(float h, float s, float v)
{
    const float r = std::clamp(std::fabs(h * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
    const float g = std::clamp(2.0f - std::fabs(h * 6.0f - 2.0f), 0.0f, 1.0f);
    const float b = std::clamp(2.0f - std::fabs(h * 6.0f - 4.0f), 0.0f, 1.0f);
    auto toLinear = [&](float c) { return std::pow(v * ((c - 1.0f) * s + 1.0f), 2.2f); };
    return XMFLOAT4(toLinear(r), toLinear(g), toLinear(b), 1.0f);
}

// meshIndex 番目の形のメッシュを生成する（大きさはどれも半径 1.5 前後にそろえてある）
MeshData CreateSceneMesh(uint32_t meshIndex)
{
    switch (meshIndex)
    {
    case 0:  return CreateRoundedBox(XMFLOAT3(0.0f, 0.0f, 0.0f), 1.45f, kTrianglesPerMesh);     // 球
    case 1:  return CreateRoundedBox(XMFLOAT3(0.75f, 0.75f, 0.75f), 0.45f, kTrianglesPerMesh);  // 角の丸い立方体
    case 2:  return CreateRoundedBox(XMFLOAT3(0.0f, 0.8f, 0.0f), 0.75f, kTrianglesPerMesh);     // カプセル
    default: return CreateTorus(1.15f, 0.5f, 256, 128);                                         // トーラス
    }
}

// 毎回同じ並びになる簡易乱数 (xorshift32)。[0, 1) を返す。
float NextRandom(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0xFFFFFF) / static_cast<float>(0x1000000);
}

[[noreturn]] void ThrowDeviceRemoved(ID3D12Device* device)
{
    throw std::runtime_error(std::format("GPU デバイスが失われました。\n  DeviceRemovedReason: {}",
                                         dxutil::HResultToString(device->GetDeviceRemovedReason())));
}

} // namespace

//=============================================================================
// 初期化
//=============================================================================
MeshShaderApp::MeshShaderApp(HWND hwnd)
    : m_hwnd(hwnd)
{
    RECT clientRect = {};
    GetClientRect(hwnd, &clientRect);
    m_width  = static_cast<uint32_t>(std::max<LONG>(1, clientRect.right - clientRect.left));
    m_height = static_cast<uint32_t>(std::max<LONG>(1, clientRect.bottom - clientRect.top));

    QueryPerformanceFrequency(&m_qpcFrequency);
    QueryPerformanceCounter(&m_qpcLastTime);

    CreateDevice();
    CreateCommandObjects();
    CreateDescriptorHeaps();
    CreateRootSignature();
    CreatePipelineStates();
    CreateInstances();
    CreateFrameResources();
    CreateMeshResources();
    ResizeSwapChain();
}

MeshShaderApp::~MeshShaderApp()
{
    // GPU がリソースを使い終わるまで待ってから解放する
    try
    {
        WaitForGpu();
    }
    catch (...)
    {
    }
    if (m_fenceEvent != nullptr)
    {
        CloseHandle(m_fenceEvent);
    }
}

void MeshShaderApp::CreateDevice()
{
    UINT factoryFlags = 0;

#if defined(_DEBUG)
    // デバッグレイヤー: API の誤用を Visual Studio の出力ウィンドウに報告してくれる。
    // (Windows の「グラフィックス ツール」が入っていない環境では有効にできないので、失敗しても続行する)
    {
        ComPtr<ID3D12Debug> debugController;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
        {
            debugController->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif

    THROW_IF_FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)));

    BOOL allowTearing = FALSE;
    if (SUCCEEDED(m_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))))
    {
        m_tearingSupported = (allowTearing == TRUE);
    }

    // 高性能な GPU から順に、メッシュシェーダーに対応しているものを探す
    for (UINT i = 0;; ++i)
    {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))))
        {
            break;  // DXGI_ERROR_NOT_FOUND: これ以上アダプターが無い
        }

        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
        {
            continue;
        }

        ComPtr<ID3D12Device2> device;
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
            SupportsMeshShaders(device.Get()))
        {
            m_device      = device;
            m_adapterName = desc.Description;
            break;
        }
    }

    // 対応する GPU が無ければ WARP（ソフトウェア実装）を試す
    if (!m_device)
    {
        ComPtr<IDXGIAdapter1> warpAdapter;
        ComPtr<ID3D12Device2> device;
        if (SUCCEEDED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter))) &&
            SUCCEEDED(D3D12CreateDevice(warpAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
            SupportsMeshShaders(device.Get()))
        {
            m_device      = device;
            m_adapterName = L"WARP (ソフトウェア)";
        }
    }

    if (!m_device)
    {
        throw std::runtime_error(
            "メッシュシェーダーに対応した GPU が見つかりませんでした。\n"
            "Shader Model 6.5 と Mesh Shader Tier 1 に対応した GPU とドライバーが必要です。\n"
            "(NVIDIA GeForce RTX 20 シリーズ以降, AMD Radeon RX 6000 シリーズ以降, Intel Arc など)");
    }
    m_device->SetName(L"MeshShaderDevice");

#if defined(_DEBUG)
    // デバッガーから起動しているときは、エラーが出た場所で止める
    ComPtr<ID3D12InfoQueue> infoQueue;
    if (IsDebuggerPresent() && SUCCEEDED(m_device.As(&infoQueue)))
    {
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
    }
#endif
}

void MeshShaderApp::CreateCommandObjects()
{
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    THROW_IF_FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));
    m_commandQueue->SetName(L"DirectQueue");

    for (FrameResources& frame : m_frames)
    {
        THROW_IF_FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.commandAllocator)));
    }

    // 初期化時のデータ転送にも使うので、記録できる状態のまま作る
    THROW_IF_FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].commandAllocator.Get(), nullptr,
                                                IID_PPV_ARGS(&m_commandList)));

    THROW_IF_FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_fenceEvent == nullptr)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }

    // GPU の処理時間を測るためのタイムスタンプクエリ（フレームごとに開始・終了の 2 個）
    THROW_IF_FAILED(m_commandQueue->GetTimestampFrequency(&m_timestampFrequency));
    D3D12_QUERY_HEAP_DESC queryHeapDesc = {};
    queryHeapDesc.Type  = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    queryHeapDesc.Count = kFrameCount * 2;
    THROW_IF_FAILED(m_device->CreateQueryHeap(&queryHeapDesc, IID_PPV_ARGS(&m_timestampQueryHeap)));
}

void MeshShaderApp::CreateDescriptorHeaps()
{
    // SRV / CBV / UAV はすべてルートディスクリプタで渡すので、シェーダーから見えるヒープは不要。
    // 必要なのはレンダーターゲットと深度バッファ用のヒープだけ。
    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.NumDescriptors = kFrameCount;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap)));
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
    dsvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHeapDesc.NumDescriptors = 1;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap)));
}

void MeshShaderApp::CreateRootSignature()
{
    // ルートディスクリプタ（ディスクリプタヒープを介さず GPU アドレスを直接渡す）だけで構成する
    D3D12_ROOT_PARAMETER parameters[RootParameterCount] = {};

    auto setDescriptor = [&](RootParameter index, D3D12_ROOT_PARAMETER_TYPE type, UINT shaderRegister)
    {
        parameters[index].ParameterType             = type;
        parameters[index].Descriptor.ShaderRegister = shaderRegister;
        parameters[index].Descriptor.RegisterSpace  = 0;
        parameters[index].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
    };
    setDescriptor(RootSceneConstants,      D3D12_ROOT_PARAMETER_TYPE_CBV, 0);  // b0
    setDescriptor(RootVertices,            D3D12_ROOT_PARAMETER_TYPE_SRV, 0);  // t0
    setDescriptor(RootMeshlets,            D3D12_ROOT_PARAMETER_TYPE_SRV, 1);  // t1
    setDescriptor(RootUniqueVertexIndices, D3D12_ROOT_PARAMETER_TYPE_SRV, 2);  // t2
    setDescriptor(RootPrimitiveIndices,    D3D12_ROOT_PARAMETER_TYPE_SRV, 3);  // t3
    setDescriptor(RootMeshletBounds,       D3D12_ROOT_PARAMETER_TYPE_SRV, 4);  // t4
    setDescriptor(RootInstances,           D3D12_ROOT_PARAMETER_TYPE_SRV, 5);  // t5
    setDescriptor(RootStatistics,          D3D12_ROOT_PARAMETER_TYPE_UAV, 0);  // u0

    // b1: DispatchMesh ごとに変えるインスタンス番号（32bit 定数 1 個）
    parameters[RootDrawConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[RootDrawConstants].Constants.ShaderRegister = 1;
    parameters[RootDrawConstants].Constants.RegisterSpace  = 0;
    parameters[RootDrawConstants].Constants.Num32BitValues = sizeof(shader::DrawConstants) / sizeof(uint32_t);
    parameters[RootDrawConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = RootParameterCount;
    desc.pParameters   = parameters;
    // メッシュシェーダーのパイプラインでは使わないステージからのアクセスは拒否しておく
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT    hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &error);
    if (FAILED(hr))
    {
        const std::string message = error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize())
                                          : dxutil::HResultToString(hr);
        throw std::runtime_error("ルートシグネチャのシリアライズに失敗しました: " + message);
    }
    THROW_IF_FAILED(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_rootSignature)));
}

void MeshShaderApp::CreatePipelineStates()
{
    for (int withAS = 0; withAS < 2; ++withAS)
    {
        for (int wireframe = 0; wireframe < 2; ++wireframe)
        {
            MeshShaderPipelineStream stream;
            stream.rootSignature.value = m_rootSignature.Get();

            if (withAS)
            {
                // AS + MS + PS
                stream.amplificationShader.value = { g_MeshletAS, sizeof(g_MeshletAS) };
                stream.meshShader.value          = { g_MeshletMS_WithAS, sizeof(g_MeshletMS_WithAS) };
            }
            else
            {
                // MS + PS（AS のバイトコードを空にすると、AS を使わないパイプラインになる）
                stream.amplificationShader.value = { nullptr, 0 };
                stream.meshShader.value          = { g_MeshletMS_NoAS, sizeof(g_MeshletMS_NoAS) };
            }
            stream.pixelShader.value = { g_MeshletPS, sizeof(g_MeshletPS) };

            D3D12_BLEND_DESC& blend      = stream.blend.value;
            blend.AlphaToCoverageEnable  = FALSE;
            blend.IndependentBlendEnable = FALSE;
            for (D3D12_RENDER_TARGET_BLEND_DESC& rt : blend.RenderTarget)
            {
                rt.BlendEnable           = FALSE;
                rt.LogicOpEnable         = FALSE;
                rt.SrcBlend              = D3D12_BLEND_ONE;
                rt.DestBlend             = D3D12_BLEND_ZERO;
                rt.BlendOp               = D3D12_BLEND_OP_ADD;
                rt.SrcBlendAlpha         = D3D12_BLEND_ONE;
                rt.DestBlendAlpha        = D3D12_BLEND_ZERO;
                rt.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
                rt.LogicOp               = D3D12_LOGIC_OP_NOOP;
                rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }

            stream.sampleMask.value = UINT_MAX;

            D3D12_RASTERIZER_DESC& raster = stream.rasterizer.value;
            raster.FillMode               = wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
            raster.CullMode               = D3D12_CULL_MODE_BACK;
            raster.FrontCounterClockwise  = FALSE;    // 時計回りが表
            raster.DepthBias              = D3D12_DEFAULT_DEPTH_BIAS;
            raster.DepthBiasClamp         = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
            raster.SlopeScaledDepthBias   = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
            raster.DepthClipEnable        = TRUE;
            raster.MultisampleEnable      = FALSE;
            raster.AntialiasedLineEnable  = FALSE;
            raster.ForcedSampleCount      = 0;
            raster.ConservativeRaster     = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

            D3D12_DEPTH_STENCIL_DESC& depth = stream.depthStencil.value;
            depth.DepthEnable               = TRUE;
            depth.DepthWriteMask            = D3D12_DEPTH_WRITE_MASK_ALL;
            depth.DepthFunc                 = D3D12_COMPARISON_FUNC_LESS;
            depth.StencilEnable             = FALSE;
            depth.StencilReadMask           = D3D12_DEFAULT_STENCIL_READ_MASK;
            depth.StencilWriteMask          = D3D12_DEFAULT_STENCIL_WRITE_MASK;
            depth.FrontFace                 = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
            depth.BackFace                  = depth.FrontFace;

            stream.renderTargetFormats.value.NumRenderTargets = 1;
            stream.renderTargetFormats.value.RTFormats[0]     = kRenderTargetFormat;
            stream.depthStencilFormat.value                   = kDepthFormat;
            stream.sampleDesc.value                           = { 1, 0 };

            D3D12_PIPELINE_STATE_STREAM_DESC streamDesc = {};
            streamDesc.SizeInBytes                   = sizeof(stream);
            streamDesc.pPipelineStateSubobjectStream = &stream;
            THROW_IF_FAILED(m_device->CreatePipelineState(&streamDesc, IID_PPV_ARGS(&m_pipelineStates[withAS][wireframe])));
        }
    }
}

void MeshShaderApp::CreateInstances()
{
    // 格子状に並べ、それぞれ違う軸・速さで回転させる
    uint32_t randomState = 0x9E3779B9u;
    const float center = static_cast<float>(kGridSize - 1) * 0.5f;

    // 形は全種類が同じ数ずつになるように割り当て、並び順だけをばらばらにする（Fisher-Yates シャッフル）
    std::vector<uint32_t> meshIndices(kGridSize * kGridSize);
    for (size_t i = 0; i < meshIndices.size(); ++i)
    {
        meshIndices[i] = static_cast<uint32_t>(i % kMeshCount);
    }
    for (size_t i = meshIndices.size() - 1; i > 0; --i)
    {
        const size_t j = static_cast<size_t>(NextRandom(randomState) * static_cast<float>(i + 1));
        std::swap(meshIndices[i], meshIndices[std::min(j, i)]);
    }

    m_instances.resize(kGridSize * kGridSize);
    for (uint32_t z = 0; z < kGridSize; ++z)
    {
        for (uint32_t x = 0; x < kGridSize; ++x)
        {
            const uint32_t  index = z * kGridSize + x;
            InstanceParams& p     = m_instances[index];

            p.meshIndex = meshIndices[index];
            p.position  = XMFLOAT3((static_cast<float>(x) - center) * kGridSpacing, 0.0f,
                                   (static_cast<float>(z) - center) * kGridSpacing);

            const XMVECTOR axis = XMVectorSet(NextRandom(randomState) * 2.0f - 1.0f,
                                              NextRandom(randomState) * 2.0f - 1.0f + 0.5f,
                                              NextRandom(randomState) * 2.0f - 1.0f, 0.0f);
            XMStoreFloat3(&p.rotationAxis, XMVector3Normalize(axis));
            p.rotationSpeed  = 0.2f + 0.5f * NextRandom(randomState);
            p.rotationOffset = XM_2PI * NextRandom(randomState);
            p.scale          = 0.85f + 0.3f * NextRandom(randomState);
            p.color          = HsvToLinearColor(static_cast<float>(index) / static_cast<float>(kGridSize * kGridSize), 0.55f, 0.95f);
        }
    }
}

void MeshShaderApp::CreateFrameResources()
{
    const uint64_t constantBufferSize = dxutil::AlignUp(sizeof(shader::SceneConstants), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    const uint64_t instanceBufferSize = sizeof(shader::InstanceData) * m_instances.size();

    for (FrameResources& frame : m_frames)
    {
        // CPU が毎フレーム書き込むバッファはアップロードヒープに置き、Map したままにしておく
        frame.sceneConstantBuffer = CreateBuffer(constantBufferSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        THROW_IF_FAILED(frame.sceneConstantBuffer->Map(0, &kNoCpuRead, reinterpret_cast<void**>(&frame.mappedSceneConstants)));

        frame.instanceBuffer = CreateBuffer(instanceBufferSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        THROW_IF_FAILED(frame.instanceBuffer->Map(0, &kNoCpuRead, reinterpret_cast<void**>(&frame.mappedInstances)));

        // GPU → CPU の読み戻し用
        frame.readbackBuffer = CreateBuffer(sizeof(ReadbackData), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    }

    // AS が可視メッシュレット数を数えるカウンタ (UAV)
    m_statisticsBuffer = CreateBuffer(sizeof(shader::GpuStatistics), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON,
                                      D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    m_statisticsBuffer->SetName(L"Statistics");

    // カウンタを毎フレーム 0 に戻すためのコピー元
    m_statisticsClearBuffer = CreateBuffer(sizeof(shader::GpuStatistics), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    THROW_IF_FAILED(m_statisticsClearBuffer->Map(0, &kNoCpuRead, &mapped));
    std::memset(mapped, 0, sizeof(shader::GpuStatistics));
    m_statisticsClearBuffer->Unmap(0, nullptr);
}

void MeshShaderApp::CreateMeshResources()
{
    // ---- 1. 形ごとにメッシュを生成し、メッシュレットに分割する（CPU）----
    // すべての形のデータを 1 本ずつのバッファに続けて入れ、形ごとにメッシュレットの範囲を覚えておく。
    std::vector<shader::Vertex>        vertices;
    std::vector<shader::Meshlet>       meshlets;
    std::vector<shader::MeshletBounds> bounds;
    std::vector<uint32_t>              uniqueVertexIndices;
    std::vector<uint32_t>              primitiveIndices;

    m_meshes.resize(kMeshCount);
    for (uint32_t m = 0; m < kMeshCount; ++m)
    {
        const MeshData mesh = CreateSceneMesh(m);

        const auto        buildStart = std::chrono::steady_clock::now();
        const MeshletData meshlet    = BuildMeshlets(mesh.vertices, mesh.indices);
        const auto        buildEnd   = std::chrono::steady_clock::now();

        MeshInfo& info     = m_meshes[m];
        info.meshletOffset = static_cast<uint32_t>(meshlets.size());
        info.meshletCount  = static_cast<uint32_t>(meshlet.meshlets.size());
        info.triangleCount = static_cast<uint32_t>(mesh.indices.size() / 3);

        // 頂点番号とオフセットを、まとめたバッファの中での位置にずらして追加する
        const uint32_t baseVertex    = static_cast<uint32_t>(vertices.size());
        const uint32_t baseUnique    = static_cast<uint32_t>(uniqueVertexIndices.size());
        const uint32_t basePrimitive = static_cast<uint32_t>(primitiveIndices.size());

        vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        for (uint32_t vertexIndex : meshlet.uniqueVertexIndices)
        {
            uniqueVertexIndices.push_back(baseVertex + vertexIndex);
        }
        primitiveIndices.insert(primitiveIndices.end(), meshlet.primitiveIndices.begin(), meshlet.primitiveIndices.end());  // ローカル番号なのでそのまま
        for (shader::Meshlet entry : meshlet.meshlets)
        {
            entry.vertexOffset    += baseUnique;
            entry.primitiveOffset += basePrimitive;
            meshlets.push_back(entry);
        }
        bounds.insert(bounds.end(), meshlet.bounds.begin(), meshlet.bounds.end());

        // 分割結果をデバッガーの出力ウィンドウに表示する
        const auto coneCount = std::count_if(meshlet.bounds.begin(), meshlet.bounds.end(),
                                             [](const shader::MeshletBounds& b) { return b.coneCutoff <= 1.0f; });
        OutputDebugStringA(std::format("[Meshlet] {}: vertices={} triangles={} meshlets={} (avg {:.1f} vertices, {:.1f} triangles / meshlet), "
                                       "normal cone={}/{}, build {:.1f} ms\n",
                                       kMeshNames[m], mesh.vertices.size(), info.triangleCount, info.meshletCount,
                                       static_cast<double>(meshlet.uniqueVertexIndices.size()) / info.meshletCount,
                                       static_cast<double>(meshlet.primitiveIndices.size()) / info.meshletCount,
                                       coneCount, info.meshletCount,
                                       std::chrono::duration<double, std::milli>(buildEnd - buildStart).count())
                               .c_str());
    }

    // 全インスタンスの合計（ウィンドウタイトルの表示用）
    m_totalMeshlets  = 0;
    m_totalTriangles = 0;
    for (const InstanceParams& instance : m_instances)
    {
        m_totalMeshlets  += m_meshes[instance.meshIndex].meshletCount;
        m_totalTriangles += m_meshes[instance.meshIndex].triangleCount;
    }

    // ---- 2. GPU のデフォルトヒープにアップロードする ----
    std::vector<ComPtr<ID3D12Resource>> uploadBuffers;   // コピーが終わるまで保持する
    std::vector<D3D12_RESOURCE_BARRIER> barriers;

    auto upload = [&](const void* data, size_t size, const wchar_t* name) -> ComPtr<ID3D12Resource>
    {
        ComPtr<ID3D12Resource> buffer  = CreateBuffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
        ComPtr<ID3D12Resource> staging = CreateBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        buffer->SetName(name);

        void* mapped = nullptr;
        THROW_IF_FAILED(staging->Map(0, &kNoCpuRead, &mapped));
        std::memcpy(mapped, data, size);
        staging->Unmap(0, nullptr);

        // COMMON 状態のバッファはコピー時に自動で COPY_DEST に昇格する
        m_commandList->CopyBufferRegion(buffer.Get(), 0, staging.Get(), 0, size);
        barriers.push_back(TransitionBarrier(buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));

        uploadBuffers.push_back(staging);
        return buffer;
    };

    m_vertexBuffer            = upload(vertices.data(), vertices.size() * sizeof(shader::Vertex), L"Vertices");
    m_meshletBuffer           = upload(meshlets.data(), meshlets.size() * sizeof(shader::Meshlet), L"Meshlets");
    m_uniqueVertexIndexBuffer = upload(uniqueVertexIndices.data(), uniqueVertexIndices.size() * sizeof(uint32_t), L"UniqueVertexIndices");
    m_primitiveIndexBuffer    = upload(primitiveIndices.data(), primitiveIndices.size() * sizeof(uint32_t), L"PrimitiveIndices");
    m_meshletBoundsBuffer     = upload(bounds.data(), bounds.size() * sizeof(shader::MeshletBounds), L"MeshletBounds");

    m_commandList->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());

    THROW_IF_FAILED(m_commandList->Close());
    ID3D12CommandList* const commandLists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(static_cast<UINT>(std::size(commandLists)), commandLists);

    // 転送が終わるまで待つ（ここを抜けると uploadBuffers が解放される）
    WaitForGpu();
}

void MeshShaderApp::ResizeSwapChain()
{
    // GPU がバックバッファを使い終わるまで待ってから作り直す
    WaitForGpu();

    for (ComPtr<ID3D12Resource>& renderTarget : m_renderTargets)
    {
        renderTarget.Reset();
    }
    m_depthBuffer.Reset();

    const UINT swapChainFlags = m_tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (m_swapChain)
    {
        const HRESULT hr = m_swapChain->ResizeBuffers(kFrameCount, m_width, m_height, kSwapChainFormat, swapChainFlags);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
        {
            ThrowDeviceRemoved(m_device.Get());
        }
        THROW_IF_FAILED(hr);
    }
    else
    {
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width                 = m_width;
        desc.Height                = m_height;
        desc.Format                = kSwapChainFormat;   // フリップモデルでは _SRGB を指定できないので RTV 側で sRGB にする
        desc.SampleDesc.Count      = 1;
        desc.BufferUsage           = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount           = kFrameCount;
        desc.Scaling               = DXGI_SCALING_STRETCH;
        desc.SwapEffect            = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode             = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags                 = swapChainFlags;

        ComPtr<IDXGISwapChain1> swapChain;
        THROW_IF_FAILED(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), m_hwnd, &desc, nullptr, nullptr, &swapChain));
        THROW_IF_FAILED(swapChain.As(&m_swapChain));
        THROW_IF_FAILED(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
    }
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    // ---- レンダーターゲットビュー（sRGB として書き込む）----
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
    rtvDesc.Format                        = kRenderTargetFormat;
    rtvDesc.ViewDimension                 = D3D12_RTV_DIMENSION_TEXTURE2D;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kFrameCount; ++i)
    {
        THROW_IF_FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i])));
        m_device->CreateRenderTargetView(m_renderTargets[i].Get(), &rtvDesc, rtvHandle);
        rtvHandle.ptr += m_rtvDescriptorSize;
    }

    // ---- 深度バッファ ----
    D3D12_HEAP_PROPERTIES heapProperties = {};
    heapProperties.Type                  = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC depthDesc = {};
    depthDesc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width               = m_width;
    depthDesc.Height              = m_height;
    depthDesc.DepthOrArraySize    = 1;
    depthDesc.MipLevels           = 1;
    depthDesc.Format              = kDepthFormat;
    depthDesc.SampleDesc.Count    = 1;
    depthDesc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    depthDesc.Flags               = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

    D3D12_CLEAR_VALUE clearValue    = {};
    clearValue.Format               = kDepthFormat;
    clearValue.DepthStencil.Depth   = 1.0f;
    clearValue.DepthStencil.Stencil = 0;

    THROW_IF_FAILED(m_device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                                      D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue, IID_PPV_ARGS(&m_depthBuffer)));
    m_depthBuffer->SetName(L"DepthBuffer");

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format                        = kDepthFormat;
    dsvDesc.ViewDimension                 = D3D12_DSV_DIMENSION_TEXTURE2D;
    m_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsvDesc, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

ComPtr<ID3D12Resource> MeshShaderApp::CreateBuffer(uint64_t size, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES initialState,
                                                   D3D12_RESOURCE_FLAGS flags) const
{
    D3D12_HEAP_PROPERTIES heapProperties = {};
    heapProperties.Type                  = heapType;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension           = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width               = size;
    desc.Height              = 1;
    desc.DepthOrArraySize    = 1;
    desc.MipLevels           = 1;
    desc.Format              = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count    = 1;
    desc.Layout              = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags               = flags;

    ComPtr<ID3D12Resource> buffer;
    THROW_IF_FAILED(m_device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
                                                      IID_PPV_ARGS(&buffer)));
    return buffer;
}

//=============================================================================
// 毎フレームの処理
//=============================================================================
void MeshShaderApp::Tick()
{
    if (m_resizePending && m_width > 0 && m_height > 0)
    {
        m_resizePending = false;
        ResizeSwapChain();
    }
    if (m_width == 0 || m_height == 0)
    {
        WaitMessage();  // 最小化中は描画せず、次のメッセージまで待つ
        return;
    }

    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    const double frameSeconds = static_cast<double>(now.QuadPart - m_qpcLastTime.QuadPart) / static_cast<double>(m_qpcFrequency.QuadPart);
    m_qpcLastTime = now;

    // このフレーム枠を前回使ったときの GPU の結果（統計・時間）を読む。GPU の処理は完了済み。
    ReadbackStatistics(m_frames[m_frameIndex]);

    Update(static_cast<float>(std::min(frameSeconds, 0.1)));
    Render();
    UpdateStatistics(frameSeconds);
}

XMVECTOR MeshShaderApp::OrbitCamera::Position() const
{
    const float cosPitch = std::cos(pitch);
    return XMVectorSet(distance * cosPitch * std::sin(yaw), distance * std::sin(pitch), -distance * cosPitch * std::cos(yaw), 1.0f);
}

void MeshShaderApp::Update(float deltaSeconds)
{
    if (m_settings.animate)
    {
        m_animationTime += deltaSeconds;
    }

    // ---- カメラ ----
    const XMVECTOR eye      = m_camera.Position();
    const XMVECTOR target   = XMVectorZero();
    const XMVECTOR up       = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    const float    aspect   = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX view     = XMMatrixLookAtLH(eye, target, up);
    const XMMATRIX proj     = XMMatrixPerspectiveFovLH(kFovY, aspect, kNearZ, kFarZ);
    const XMMATRIX viewProj = XMMatrixMultiply(view, proj);

    // カリング用のカメラ。フリーズ中は前の値をそのまま使う。
    if (!m_settings.freezeCulling)
    {
        XMStoreFloat3(&m_cullCameraPosition, eye);
        ExtractFrustumPlanes(viewProj, m_cullFrustumPlanes);
    }

    FrameResources& frame = m_frames[m_frameIndex];

    // ---- シーン定数 (b0) ----
    shader::SceneConstants constants = {};
    XMStoreFloat4x4(&constants.viewProj, XMMatrixTranspose(viewProj));  // HLSL の行列は列優先なので転置して渡す
    XMStoreFloat4(&constants.cameraPosition, eye);
    constants.cullCameraPosition = XMFLOAT4(m_cullCameraPosition.x, m_cullCameraPosition.y, m_cullCameraPosition.z, 1.0f);
    std::copy(std::begin(m_cullFrustumPlanes), std::end(m_cullFrustumPlanes), constants.frustumPlanes);
    XMStoreFloat4(&constants.lightDirection, XMVector3Normalize(XMVectorSet(-0.4f, -1.0f, 0.5f, 0.0f)));
    constants.cullFlags = (m_settings.frustumCulling ? CULL_FLAG_FRUSTUM : 0u) | (m_settings.coneCulling ? CULL_FLAG_CONE : 0u);
    constants.colorMode = m_settings.colorMode;
    std::memcpy(frame.mappedSceneConstants, &constants, sizeof(constants));

    // ---- インスタンス (t5) ----
    for (size_t i = 0; i < m_instances.size(); ++i)
    {
        const InstanceParams& p     = m_instances[i];
        const float           angle = p.rotationOffset + p.rotationSpeed * m_animationTime;
        const XMMATRIX        world = XMMatrixScaling(p.scale, p.scale, p.scale) *
                                      XMMatrixRotationAxis(XMLoadFloat3(&p.rotationAxis), angle) *
                                      XMMatrixTranslation(p.position.x, p.position.y, p.position.z);

        const MeshInfo&      mesh = m_meshes[p.meshIndex];
        shader::InstanceData data = {};
        XMStoreFloat4x4(&data.world, XMMatrixTranspose(world));
        data.color         = p.color;
        data.scale         = p.scale;
        data.meshletOffset = mesh.meshletOffset;
        data.meshletCount  = mesh.meshletCount;
        std::memcpy(&frame.mappedInstances[i], &data, sizeof(data));
    }
}

void MeshShaderApp::Render()
{
    FrameResources& frame = m_frames[m_frameIndex];
    const bool      useAS = m_settings.useAmplificationShader;

    THROW_IF_FAILED(frame.commandAllocator->Reset());
    THROW_IF_FAILED(m_commandList->Reset(frame.commandAllocator.Get(), nullptr));

    ID3D12Resource* const backBuffer = m_renderTargets[m_frameIndex].Get();

    // 統計カウンタを 0 に戻す。
    // (バッファは ExecuteCommandLists が終わるたびに COMMON 状態に戻り、コピーで自動的に COPY_DEST になる)
    m_commandList->CopyBufferRegion(m_statisticsBuffer.Get(), 0, m_statisticsClearBuffer.Get(), 0, sizeof(shader::GpuStatistics));
    {
        const D3D12_RESOURCE_BARRIER barriers[] = {
            TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET),
            TransitionBarrier(m_statisticsBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        };
        m_commandList->ResourceBarrier(static_cast<UINT>(std::size(barriers)), barriers);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(m_frameIndex) * m_rtvDescriptorSize;
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

    m_commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    m_commandList->ClearRenderTargetView(rtv, kClearColor, 0, nullptr);
    m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
    const D3D12_RECT     scissor  = { 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissor);

    // ---- メッシュシェーダーで描画 ----
    m_commandList->EndQuery(m_timestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, m_frameIndex * 2 + 0);

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    m_commandList->SetPipelineState(m_pipelineStates[useAS ? 1 : 0][m_settings.wireframe ? 1 : 0].Get());

    m_commandList->SetGraphicsRootConstantBufferView(RootSceneConstants, frame.sceneConstantBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootVertices, m_vertexBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootMeshlets, m_meshletBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootUniqueVertexIndices, m_uniqueVertexIndexBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootPrimitiveIndices, m_primitiveIndexBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootMeshletBounds, m_meshletBoundsBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootShaderResourceView(RootInstances, frame.instanceBuffer->GetGPUVirtualAddress());
    m_commandList->SetGraphicsRootUnorderedAccessView(RootStatistics, m_statisticsBuffer->GetGPUVirtualAddress());

    // インスタンスごとに DispatchMesh を 1 回呼ぶ（頂点バッファもインデックスバッファも使わない）
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_instances.size()); ++i)
    {
        const uint32_t meshletCount = m_meshes[m_instances[i].meshIndex].meshletCount;

        m_commandList->SetGraphicsRoot32BitConstant(RootDrawConstants, i, 0);
        if (useAS)
        {
            // AS あり: AS の 1 グループが AS_GROUP_SIZE 個のメッシュレットを受け持つ
            m_commandList->DispatchMesh(dxutil::DivRoundUp(meshletCount, AS_GROUP_SIZE), 1, 1);
        }
        else
        {
            // AS なし: メッシュレット 1 個につき MS のスレッドグループを 1 個起動する
            m_commandList->DispatchMesh(meshletCount, 1, 1);
        }
    }

    m_commandList->EndQuery(m_timestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, m_frameIndex * 2 + 1);

    // ---- 統計とタイムスタンプを読み戻し用バッファにコピー ----
    {
        const D3D12_RESOURCE_BARRIER barriers[] = {
            TransitionBarrier(m_statisticsBuffer.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
            TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT),
        };
        m_commandList->ResourceBarrier(static_cast<UINT>(std::size(barriers)), barriers);
    }
    m_commandList->CopyBufferRegion(frame.readbackBuffer.Get(), offsetof(ReadbackData, statistics), m_statisticsBuffer.Get(), 0,
                                    sizeof(shader::GpuStatistics));
    m_commandList->ResolveQueryData(m_timestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, m_frameIndex * 2, 2,
                                    frame.readbackBuffer.Get(), offsetof(ReadbackData, timestamps));

    THROW_IF_FAILED(m_commandList->Close());
    ID3D12CommandList* const commandLists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(static_cast<UINT>(std::size(commandLists)), commandLists);

    frame.readbackPending         = true;
    frame.usedAmplificationShader = useAS;

    Present();
    MoveToNextFrame();
}

void MeshShaderApp::Present()
{
    const UINT    syncInterval = m_settings.vsync ? 1 : 0;
    const UINT    presentFlags = (!m_settings.vsync && m_tearingSupported) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    const HRESULT hr           = m_swapChain->Present(syncInterval, presentFlags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
    {
        ThrowDeviceRemoved(m_device.Get());
    }
    THROW_IF_FAILED(hr);
}

void MeshShaderApp::ReadbackStatistics(FrameResources& frame)
{
    if (!frame.readbackPending)
    {
        return;
    }
    frame.readbackPending = false;

    ReadbackData      data      = {};
    void*             mapped    = nullptr;
    const D3D12_RANGE readRange = { 0, sizeof(ReadbackData) };
    THROW_IF_FAILED(frame.readbackBuffer->Map(0, &readRange, &mapped));
    std::memcpy(&data, mapped, sizeof(data));
    const D3D12_RANGE noWrite = { 0, 0 };
    frame.readbackBuffer->Unmap(0, &noWrite);

    if (frame.usedAmplificationShader)
    {
        m_statistics.visibleMeshlets  = data.statistics.visibleMeshlets;
        m_statistics.visibleTriangles = data.statistics.visibleTriangles;
    }
    else
    {
        // AS なしではカリングしないので、すべて描画している
        m_statistics.visibleMeshlets  = m_totalMeshlets;
        m_statistics.visibleTriangles = m_totalTriangles;
    }

    if (data.timestamps[1] > data.timestamps[0])
    {
        m_statistics.gpuTimeSumMs += static_cast<double>(data.timestamps[1] - data.timestamps[0]) * 1000.0 / static_cast<double>(m_timestampFrequency);
        ++m_statistics.gpuTimeSamples;
    }
}

void MeshShaderApp::UpdateStatistics(double frameSeconds)
{
    ++m_statistics.frames;
    m_statistics.elapsedSeconds += frameSeconds;

    if (m_statistics.elapsedSeconds >= kTitleUpdateInterval)
    {
        m_statistics.fps       = m_statistics.frames / m_statistics.elapsedSeconds;
        m_statistics.gpuTimeMs = (m_statistics.gpuTimeSamples > 0) ? m_statistics.gpuTimeSumMs / m_statistics.gpuTimeSamples : 0.0;

        m_statistics.frames         = 0;
        m_statistics.elapsedSeconds = 0.0;
        m_statistics.gpuTimeSumMs   = 0.0;
        m_statistics.gpuTimeSamples = 0;
        m_titleDirty                = true;
    }

    if (m_titleDirty)
    {
        m_titleDirty = false;
        UpdateWindowTitle();
    }
}

void MeshShaderApp::UpdateWindowTitle()
{
    const uint32_t totalMeshlets  = m_totalMeshlets;
    const double   totalTriangles = static_cast<double>(m_totalTriangles);
    const double   ratio          = (totalMeshlets > 0) ? 100.0 * m_statistics.visibleMeshlets / totalMeshlets : 0.0;

    const std::wstring mode = m_settings.useAmplificationShader
                                  ? std::format(L"AS+MS [視錐台:{} 背面:{}]", m_settings.frustumCulling ? L"ON" : L"OFF",
                                                m_settings.coneCulling ? L"ON" : L"OFF")
                                  : std::wstring(L"MS のみ (AS なし)");

    std::wstring title = std::format(L"DX12 Mesh Shader | {} | メッシュレット {}/{} ({:.1f}%) | 三角形 {:.2f}M/{:.2f}M | GPU {:.2f} ms | {:.0f} FPS",
                                     mode, m_statistics.visibleMeshlets, totalMeshlets, ratio,
                                     m_statistics.visibleTriangles / 1.0e6, totalTriangles / 1.0e6,
                                     m_statistics.gpuTimeMs, m_statistics.fps);
    if (m_settings.freezeCulling)
    {
        title += L" | カリング固定中";
    }
    if (!m_settings.vsync)
    {
        title += L" | VSync OFF";
    }
    title += std::format(L" | {} | H: ヘルプ", m_adapterName);

    SetWindowTextW(m_hwnd, title.c_str());
}

void MeshShaderApp::MoveToNextFrame()
{
    // 今のフレームの完了を知るためのフェンス値を積む
    const uint64_t submittedValue = ++m_fenceValue;
    THROW_IF_FAILED(m_commandQueue->Signal(m_fence.Get(), submittedValue));
    m_frames[m_frameIndex].fenceValue = submittedValue;

    // 次に使うフレーム枠を、GPU が使い終わるまで待つ
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    const uint64_t waitValue = m_frames[m_frameIndex].fenceValue;
    if (m_fence->GetCompletedValue() < waitValue)
    {
        THROW_IF_FAILED(m_fence->SetEventOnCompletion(waitValue, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
}

void MeshShaderApp::WaitForGpu()
{
    if (!m_commandQueue || !m_fence)
    {
        return;
    }
    const uint64_t value = ++m_fenceValue;
    THROW_IF_FAILED(m_commandQueue->Signal(m_fence.Get(), value));
    if (m_fence->GetCompletedValue() < value)
    {
        THROW_IF_FAILED(m_fence->SetEventOnCompletion(value, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
}

void MeshShaderApp::ShowHelp() const
{
    MessageBoxW(m_hwnd, kHelpText, L"操作方法 - DX12 Mesh Shader", MB_OK | MB_ICONINFORMATION);
}

//=============================================================================
// 入力
//=============================================================================
void MeshShaderApp::OnResize(uint32_t width, uint32_t height)
{
    if (width == m_width && height == m_height)
    {
        return;
    }
    m_width         = width;
    m_height        = height;
    m_resizePending = true;     // 実際の作り直しは次の Tick で行う
}

void MeshShaderApp::OnKeyDown(WPARAM key)
{
    switch (key)
    {
    case VK_SPACE: m_settings.useAmplificationShader = !m_settings.useAmplificationShader; break;
    case '1':      m_settings.frustumCulling = !m_settings.frustumCulling; break;
    case '2':      m_settings.coneCulling = !m_settings.coneCulling; break;
    case 'F':      m_settings.freezeCulling = !m_settings.freezeCulling; break;
    case 'C':      m_settings.colorMode = (m_settings.colorMode + 1) % COLOR_MODE_COUNT; break;
    case 'W':      m_settings.wireframe = !m_settings.wireframe; break;
    case 'P':      m_settings.animate = !m_settings.animate; break;
    case 'V':      m_settings.vsync = !m_settings.vsync; break;
    case 'R':      m_camera = OrbitCamera{}; break;
    case 'H':
    case VK_F1:    ShowHelp(); break;
    case VK_ESCAPE: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); break;
    default:       return;
    }
    m_titleDirty = true;
}

void MeshShaderApp::OnMouseDown(int x, int y)
{
    m_dragging   = true;
    m_lastMouseX = x;
    m_lastMouseY = y;
}

void MeshShaderApp::OnMouseUp()
{
    m_dragging = false;
}

void MeshShaderApp::OnMouseMove(int x, int y)
{
    if (!m_dragging)
    {
        return;
    }
    constexpr float kRotateSpeed = 0.005f;  // [rad / pixel]
    m_camera.yaw -= static_cast<float>(x - m_lastMouseX) * kRotateSpeed;
    m_camera.pitch = std::clamp(m_camera.pitch + static_cast<float>(y - m_lastMouseY) * kRotateSpeed, -1.5f, 1.5f);
    m_lastMouseX = x;
    m_lastMouseY = y;
}

void MeshShaderApp::OnMouseWheel(int wheelDelta)
{
    m_camera.distance *= std::pow(0.9f, static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA));
    m_camera.distance = std::clamp(m_camera.distance, 2.0f, 200.0f);
}
