//=============================================================================
// main.cpp
//   ウィンドウの作成とメッセージループ。
//=============================================================================
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <exception>
#include <memory>

#include "DxUtil.h"
#include "MeshShaderApp.h"

namespace
{

constexpr wchar_t kWindowClassName[]   = L"DX12MeshShaderWindow";
constexpr wchar_t kWindowTitle[]       = L"DX12 Mesh Shader";
constexpr int     kDefaultClientWidth  = 1280;
constexpr int     kDefaultClientHeight = 720;

MeshShaderApp* GetApp(HWND hwnd)
{
    return reinterpret_cast<MeshShaderApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    MeshShaderApp* app = GetApp(hwnd);

    switch (message)
    {
    case WM_SIZE:
        if (app != nullptr)
        {
            app->OnResize(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_DPICHANGED:
    {
        // モニターをまたいで DPI が変わったら、推奨されたサイズに合わせる
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_KEYDOWN:
        // 押しっぱなしによるキーリピートは無視する（bit 30 = 直前も押されていた）
        if (app != nullptr && (lParam & (1 << 30)) == 0)
        {
            app->OnKeyDown(wParam);
        }
        return 0;

    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        if (app != nullptr)
        {
            app->OnMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;

    case WM_CAPTURECHANGED:
        if (app != nullptr)
        {
            app->OnMouseUp();
        }
        return 0;

    case WM_MOUSEMOVE:
        if (app != nullptr)
        {
            app->OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (app != nullptr)
        {
            app->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

// DPI に合わせたウィンドウサイズを求める（画面からはみ出す場合は縮める）
SIZE CalculateWindowSize(DWORD style)
{
    const UINT dpi    = GetDpiForSystem();
    int        width  = MulDiv(kDefaultClientWidth, static_cast<int>(dpi), 96);
    int        height = MulDiv(kDefaultClientHeight, static_cast<int>(dpi), 96);

    RECT workArea = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int maxWidth  = (workArea.right - workArea.left) * 9 / 10;
    const int maxHeight = (workArea.bottom - workArea.top) * 9 / 10;
    if (width > maxWidth || height > maxHeight)
    {
        const double scale = std::min(static_cast<double>(maxWidth) / width, static_cast<double>(maxHeight) / height);
        width              = static_cast<int>(width * scale);
        height             = static_cast<int>(height * scale);
    }

    RECT rect = { 0, 0, width, height };
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);
    return SIZE{ rect.right - rect.left, rect.bottom - rect.top };
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand)
{
    try
    {
        WNDCLASSEXW windowClass   = {};
        windowClass.cbSize        = sizeof(windowClass);
        windowClass.style         = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc   = WindowProc;
        windowClass.hInstance     = instance;
        windowClass.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kWindowClassName;
        if (RegisterClassExW(&windowClass) == 0)
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }

        const DWORD style      = WS_OVERLAPPEDWINDOW;
        const SIZE  windowSize = CalculateWindowSize(style);
        HWND        hwnd       = CreateWindowExW(0, kWindowClassName, kWindowTitle, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                                 windowSize.cx, windowSize.cy, nullptr, nullptr, instance, nullptr);
        if (hwnd == nullptr)
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }

        // Direct3D 12 の初期化（失敗したら例外）
        std::unique_ptr<MeshShaderApp> app;
        try
        {
            app = std::make_unique<MeshShaderApp>(hwnd);
        }
        catch (...)
        {
            DestroyWindow(hwnd);
            throw;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app.get()));
        ShowWindow(hwnd, showCommand);

        // メッセージが無いときに 1 フレームずつ描画する
        MSG message = {};
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            else
            {
                try
                {
                    app->Tick();
                }
                catch (...)
                {
                    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                    DestroyWindow(hwnd);
                    throw;
                }
            }
        }
        return static_cast<int>(message.wParam);
    }
    catch (const std::exception& e)
    {
        // WM_QUIT が残っているとメッセージボックスがすぐ閉じてしまうので、先に取り除く
        MSG pending = {};
        while (PeekMessageW(&pending, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE))
        {
        }
        MessageBoxW(nullptr, dxutil::Utf8ToWide(e.what()).c_str(), L"DX12 Mesh Shader - エラー", MB_OK | MB_ICONERROR);
        return 1;
    }
}
