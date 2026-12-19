//=============================================================================
// DxUtil.h
//   Direct3D 12 まわりで使う小さなユーティリティ。
//=============================================================================
#pragma once

#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

template <typename T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

namespace dxutil
{

// UTF-16 → UTF-8
inline std::string WideToUtf8(std::wstring_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
    return result;
}

// UTF-8 → UTF-16
inline std::wstring Utf8ToWide(std::string_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

// HRESULT を「0x887A0005 (説明)」の形の文字列にする
inline std::string HResultToString(HRESULT hr)
{
    std::string result = std::format("0x{:08X}", static_cast<uint32_t>(hr));

    wchar_t* message = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<LPWSTR>(&message), 0, nullptr);
    if (length > 0 && message != nullptr)
    {
        std::wstring_view text(message, length);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
        {
            text.remove_suffix(1);
        }
        result += " (" + WideToUtf8(text) + ")";
    }
    if (message != nullptr)
    {
        LocalFree(message);
    }
    return result;
}

[[noreturn]] inline void ThrowHResult(HRESULT hr, const char* expression, const char* file, int line)
{
    std::string_view fileName(file);
    if (const size_t pos = fileName.find_last_of("\\/"); pos != std::string_view::npos)
    {
        fileName.remove_prefix(pos + 1);
    }
    throw std::runtime_error(std::format("{}\n  -> {}\n  ({}:{})", expression, HResultToString(hr), fileName, line));
}

inline void ThrowIfFailed(HRESULT hr, const char* expression, const char* file, int line)
{
    if (FAILED(hr))
    {
        ThrowHResult(hr, expression, file, line);
    }
}

constexpr uint64_t AlignUp(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

constexpr uint32_t DivRoundUp(uint32_t value, uint32_t divisor)
{
    return (value + divisor - 1) / divisor;
}

} // namespace dxutil

// HRESULT が失敗なら、式・エラー内容・場所を含む例外を投げる
#define THROW_IF_FAILED(expr) ::dxutil::ThrowIfFailed((expr), #expr, __FILE__, __LINE__)
