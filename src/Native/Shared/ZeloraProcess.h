// =====================================================================================
//  ZeloraProcess.h - recognises Zelora Pulse's own processes, whatever their file name.
//
//  The hub can run as "ZeloraPulse.exe", "ZeloraPulse-0.7.0-win-x64.exe" or any name the user
//  gave the single-file exe, so the file name is not enough. Every Zelora executable carries the
//  ProductName "Zelora Pulse" in its version resource (older builds: "Zelora Tuner"); the engine
//  uses this to never pick the hub as the analysed game, and the external overlay uses it to stay
//  hidden over the hub's own windows.
// =====================================================================================
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cwchar>
#include <string_view>
#include <vector>

#pragma comment(lib, "version.lib")

namespace zelora {

inline constexpr std::wstring_view kProductNames[] = {L"Zelora Pulse", L"Zelora Tuner"};
inline constexpr std::wstring_view kFilePrefixes[] = {L"ZeloraPulse", L"ZeloraTuner"};

inline bool StartsWithNoCase(std::wstring_view text, std::wstring_view prefix) noexcept {
    return text.size() >= prefix.size() &&
           CompareStringOrdinal(text.data(), static_cast<int>(prefix.size()), prefix.data(), static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

// True when the image at `path` is one of ours: file name prefix or version-resource ProductName.
inline bool IsZeloraImage(const wchar_t* path) noexcept {
    if (path == nullptr || path[0] == L'\0') {
        return false;
    }
    std::wstring_view full(path);
    const std::size_t slash = full.find_last_of(L"\\/");
    const std::wstring_view file = slash == std::wstring_view::npos ? full : full.substr(slash + 1);
    for (std::wstring_view prefix : kFilePrefixes) {
        if (StartsWithNoCase(file, prefix)) {
            return true;
        }
    }
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeExW(FILE_VER_GET_NEUTRAL, path, &ignored);
    if (size == 0) {
        return false;
    }
    std::vector<std::uint8_t> data(size);
    if (!GetFileVersionInfoExW(FILE_VER_GET_NEUTRAL, path, 0, size, data.data())) {
        return false;
    }
    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translations = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &bytes) ||
        translations == nullptr) {
        return false;
    }
    for (UINT i = 0; i < bytes / sizeof(Translation); ++i) {
        wchar_t key[64]{};
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductName", translations[i].language, translations[i].codePage);
        wchar_t* product = nullptr;
        UINT chars = 0;
        if (VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&product), &chars) && product != nullptr && chars > 0) {
            const std::wstring_view name(product, wcsnlen(product, chars));
            for (std::wstring_view ours : kProductNames) {
                if (name.size() == ours.size() && StartsWithNoCase(name, ours)) {
                    return true;
                }
            }
        }
    }
    return false;
}

// True when `pid` runs a Zelora executable (false when the process cannot be queried).
inline bool IsZeloraProcess(std::uint32_t pid) noexcept {
    if (pid == 0) {
        return false;
    }
    if (pid == GetCurrentProcessId()) {
        return true;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return false;
    }
    wchar_t path[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    return ok != FALSE && IsZeloraImage(path);
}

}  // namespace zelora
