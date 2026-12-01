// =====================================================================================
//  Zelora Pulse - overlay diagnostics log (<data>\overlay.log, UTF-8, truncated at start).
//  Only state changes and errors are logged; never per frame.
// =====================================================================================
#pragma once

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <string>

namespace zelora::overlay {

class OverlayLog {
public:
    ~OverlayLog() { Close(); }

    void Open(const std::wstring& path) {
        Close();
        file_ = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) {
            file_ = nullptr;
        }
    }

    void Close() noexcept {
        if (file_ != nullptr) {
            CloseHandle(file_);
            file_ = nullptr;
        }
    }

    void Write(const wchar_t* format, ...) {
        if (file_ == nullptr || written_ > kMaxBytes) {
            return;
        }
        wchar_t message[1024];
        va_list args;
        va_start(args, format);
        std::vswprintf(message, 1024, format, args);
        va_end(args);
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t line[1200];
        const int n = std::swprintf(line, 1200, L"%02u:%02u:%02u.%03u  %ls\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, message);
        if (n <= 0) {
            return;
        }
        char utf8[3600];
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, n, utf8, sizeof(utf8), nullptr, nullptr);
        DWORD done = 0;
        if (bytes > 0 && WriteFile(file_, utf8, static_cast<DWORD>(bytes), &done, nullptr)) {
            written_ += done;
        }
    }

private:
    static constexpr unsigned long kMaxBytes = 512 * 1024;
    HANDLE file_ = nullptr;
    unsigned long written_ = 0;
};

}  // namespace zelora::overlay
