//=============================================================================
// MeshShaderApp.h
//   Direct3D 12 の初期化と、メッシュシェーダーを使った描画を行うクラス。
//=============================================================================
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "DxUtil.h"
#include "ShaderShared.h"

class MeshShaderApp
{
public:
    explicit MeshShaderApp(HWND hwnd);
    ~MeshShaderApp();

    MeshShaderApp(const MeshShaderApp&)            = delete;
    MeshShaderApp& operator=(const MeshShaderApp&) = delete;

    // メインループから呼ばれる。1 フレーム分の更新と描画を行う。
    void Tick();

    // ウィンドウメッセージからの通知（ここでは状態を記録するだけで、例外は投げない）
    void OnResize(uint32_t width, uint32_t height);
    void OnKeyDown(WPARAM key);
    void OnMouseDown(int x, int y);
    void OnMouseUp();
    void OnMouseMove(int x, int y);
    void OnMouseWheel(int wheelDelta);

private:
    static constexpr uint32_t    kFrameCount         = 2;                                // バックバッファ数 = 同時に処理するフレーム数
    static constexpr DXGI_FORMAT kSwapChainFormat    = DXGI_FORMAT_R8G8B8A8_UNORM;
    static constexpr DXGI_FORMAT kRenderTargetFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;  // sRGB として書き込む
    static constexpr DXGI_FORMAT kDepthFormat        = DXGI_FORMAT_D32_FLOAT;

    // ルートパラメータの番号（Common.hlsli のレジスタ割り当てと対応）
    enum RootParameter : UINT
    {
        RootSceneConstants = 0,     // b0 : CBV
        RootDrawConstants,          // b1 : 32bit 定数（インスタンス番号）
        RootVertices,               // t0 : SRV
        RootMeshlets,               // t1 : SRV
        RootUniqueVertexIndices,    // t2 : SRV
        RootPrimitiveIndices,       // t3 : SRV
        RootMeshletBounds,          // t4 : SRV
        RootInstances,              // t5 : SRV
        RootStatistics,             // u0 : UAV
        RootParameterCount
    };

    // GPU から CPU に読み戻すデータ（AS が数えた統計 + GPU タイムスタンプ）
    struct ReadbackData
    {
        shader::GpuStatistics statistics;
        uint64_t              timestamps[2];
    };

    // フレームごとのリソース。GPU が前のフレームを処理している間も次のフレームを準備できるよう分けておく。
    struct FrameResources
    {
        ComPtr<ID3D12CommandAllocator> commandAllocator;
        ComPtr<ID3D12Resource>         sceneConstantBuffer;                 // アップロードヒープ (b0)
        shader::SceneConstants*        mappedSceneConstants    = nullptr;
        ComPtr<ID3D12Resource>         instanceBuffer;                      // アップロードヒープ (t5)
        shader::InstanceData*          mappedInstances         = nullptr;
        ComPtr<ID3D12Resource>         readbackBuffer;                      // リードバックヒープ
        uint64_t                       fenceValue              = 0;
        bool                           readbackPending         = false;
        bool                           usedAmplificationShader = false;
    };

    // キー操作で切り替える設定
    struct Settings
    {
        bool     useAmplificationShader = true;    // false なら AS を使わず MS だけで描く
        bool     frustumCulling         = true;
        bool     coneCulling            = true;
        bool     freezeCulling          = false;   // カリングに使うカメラを固定する
        bool     wireframe              = false;
        bool     animate                = true;
        bool     vsync                  = true;
        uint32_t colorMode              = COLOR_MODE_INSTANCE;  // C キーでメッシュレットごとの色分けに切り替える
    };

    // 原点の周りを回るカメラ
    struct OrbitCamera
    {
        float yaw      = 0.6f;      // 水平方向の角度 [rad]
        float pitch    = 0.5f;      // 仰角 [rad]
        float distance = 24.0f;     // 原点からの距離

        DirectX::XMVECTOR Position() const;
    };

    // 形ごとのメッシュ。メッシュレットはすべての形のぶんを 1 本のバッファに続けて入れてあり、
    // ここにはそのうちこのメッシュが使う範囲を持つ。
    struct MeshInfo
    {
        uint32_t meshletOffset = 0;     // 最初のメッシュレットの番号
        uint32_t meshletCount  = 0;
        uint32_t triangleCount = 0;
    };

    // インスタンスの配置とアニメーションのパラメータ
    struct InstanceParams
    {
        uint32_t          meshIndex;    // 使うメッシュ (m_meshes の番号)
        DirectX::XMFLOAT3 position;
        DirectX::XMFLOAT3 rotationAxis;
        float             rotationSpeed;
        float             rotationOffset;
        float             scale;
        DirectX::XMFLOAT4 color;
    };

    // ウィンドウタイトルに表示する統計
    struct DisplayStatistics
    {
        uint32_t visibleMeshlets  = 0;
        uint32_t visibleTriangles = 0;
        double   gpuTimeMs        = 0.0;
        double   fps              = 0.0;

        // 集計中の値
        double   gpuTimeSumMs     = 0.0;
        uint32_t gpuTimeSamples   = 0;
        uint32_t frames           = 0;
        double   elapsedSeconds   = 0.0;
    };

    // ---- 初期化 ----
    void CreateDevice();
    void CreateCommandObjects();
    void CreateDescriptorHeaps();
    void CreateRootSignature();
    void CreatePipelineStates();
    void CreateInstances();
    void CreateFrameResources();
    void CreateMeshResources();
    void ResizeSwapChain();

    // ---- 毎フレームの処理 ----
    void Update(float deltaSeconds);
    void Render();
    void Present();
    void ReadbackStatistics(FrameResources& frame);
    void UpdateStatistics(double frameSeconds);
    void UpdateWindowTitle();
    void MoveToNextFrame();
    void WaitForGpu();
    void ShowHelp() const;

    ComPtr<ID3D12Resource> CreateBuffer(uint64_t size, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES initialState,
                                        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) const;

    // ---- ウィンドウ ----
    HWND     m_hwnd          = nullptr;
    uint32_t m_width         = 0;
    uint32_t m_height        = 0;
    bool     m_resizePending = false;

    // ---- デバイスとスワップチェーン ----
    ComPtr<IDXGIFactory6>              m_factory;
    ComPtr<ID3D12Device2>              m_device;          // CreatePipelineState (ストリーム形式) は Device2 以降
    ComPtr<ID3D12CommandQueue>         m_commandQueue;
    ComPtr<ID3D12GraphicsCommandList6> m_commandList;     // DispatchMesh は CommandList6 以降
    ComPtr<IDXGISwapChain3>            m_swapChain;
    std::wstring                       m_adapterName;
    bool                               m_tearingSupported = false;

    std::array<ComPtr<ID3D12Resource>, kFrameCount> m_renderTargets;
    ComPtr<ID3D12Resource>                          m_depthBuffer;
    ComPtr<ID3D12DescriptorHeap>                    m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap>                    m_dsvHeap;
    uint32_t                                        m_rtvDescriptorSize = 0;

    // ---- フレームと同期 ----
    std::array<FrameResources, kFrameCount> m_frames;
    uint32_t                                m_frameIndex = 0;
    ComPtr<ID3D12Fence>                     m_fence;
    uint64_t                                m_fenceValue = 0;
    HANDLE                                  m_fenceEvent = nullptr;

    // ---- パイプライン ----
    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_pipelineStates[2][2];   // [AS を使うか][ワイヤーフレームか]

    // ---- メッシュとメッシュレット（デフォルトヒープ、読み取り専用。全メッシュぶんをまとめて入れる）----
    ComPtr<ID3D12Resource> m_vertexBuffer;              // t0
    ComPtr<ID3D12Resource> m_meshletBuffer;             // t1
    ComPtr<ID3D12Resource> m_uniqueVertexIndexBuffer;   // t2
    ComPtr<ID3D12Resource> m_primitiveIndexBuffer;      // t3
    ComPtr<ID3D12Resource> m_meshletBoundsBuffer;       // t4
    std::vector<MeshInfo>  m_meshes;
    uint32_t               m_totalMeshlets  = 0;        // 全インスタンスの合計
    uint32_t               m_totalTriangles = 0;        // 全インスタンスの合計

    // ---- インスタンス ----
    std::vector<InstanceParams> m_instances;

    // ---- 統計 ----
    ComPtr<ID3D12Resource>  m_statisticsBuffer;         // AS が InterlockedAdd するカウンタ (u0)
    ComPtr<ID3D12Resource>  m_statisticsClearBuffer;    // カウンタを 0 に戻すためのコピー元
    ComPtr<ID3D12QueryHeap> m_timestampQueryHeap;
    uint64_t                m_timestampFrequency = 0;
    DisplayStatistics       m_statistics;

    // ---- 状態 ----
    Settings          m_settings;
    OrbitCamera       m_camera;
    DirectX::XMFLOAT3 m_cullCameraPosition   = {};
    DirectX::XMFLOAT4 m_cullFrustumPlanes[6] = {};
    float             m_animationTime        = 0.0f;
    bool              m_dragging             = false;
    int               m_lastMouseX           = 0;
    int               m_lastMouseY           = 0;
    bool              m_titleDirty           = true;
    LARGE_INTEGER     m_qpcFrequency         = {};
    LARGE_INTEGER     m_qpcLastTime          = {};
};
