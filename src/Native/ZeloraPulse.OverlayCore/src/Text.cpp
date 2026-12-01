#include "Zelora/Overlay/Text.h"

#include <windows.h>

#include <cmath>
#include <cstdio>

namespace zelora::overlay {

namespace {

struct NumberPattern {
    int minInt = 1;
    int minDec = 0;
    int maxDec = 0;
    bool group = false;
    double scale = 1.0;
    std::wstring_view prefix;  // raw (may contain quotes / escapes)
    std::wstring_view suffix;
    bool percentSuffix = false;  // standard "P"
};

bool IsDigit(wchar_t c) noexcept { return c >= L'0' && c <= L'9'; }

int ParsePrecision(std::wstring_view digits, int fallback) noexcept {
    if (digits.empty()) {
        return fallback;
    }
    int value = 0;
    for (wchar_t c : digits) {
        if (!IsDigit(c)) {
            return -1;
        }
        value = value * 10 + (c - L'0');
        if (value > 15) {
            value = 15;
        }
    }
    return value;
}

bool TryStandard(std::wstring_view f, NumberPattern& p) noexcept {
    if (f.empty() || f.size() > 3) {
        return false;
    }
    const wchar_t kind = static_cast<wchar_t>(f[0] | 0x20);  // lower-case ASCII letter
    const int precision = ParsePrecision(f.substr(1), -2);
    if (precision == -1) {
        return false;
    }
    switch (kind) {
        case L'f':
        case L'n': {
            const int dec = precision == -2 ? 2 : precision;
            p.minDec = p.maxDec = dec;
            p.group = kind == L'n';
            return true;
        }
        case L'd':
            p.minInt = precision == -2 ? 1 : (precision < 1 ? 1 : precision);
            p.minDec = p.maxDec = 0;
            return true;
        case L'p': {
            const int dec = precision == -2 ? 2 : precision;
            p.minDec = p.maxDec = dec;
            p.group = true;
            p.scale = 100.0;
            p.percentSuffix = true;
            return true;
        }
        case L'g':
            p.minDec = 0;
            p.maxDec = precision > 0 ? precision : 6;
            return true;
        default: return false;
    }
}

// Custom numeric format: [prefix] digits-with-placeholders [suffix]; first section only.
void ParseCustom(std::wstring_view f, NumberPattern& p) noexcept {
    // Cut at the first unquoted ';'.
    bool inQuote = false;
    wchar_t quote = 0;
    for (std::size_t i = 0; i < f.size(); ++i) {
        const wchar_t c = f[i];
        if (inQuote) {
            if (c == quote) inQuote = false;
        } else if (c == L'\\') {
            ++i;
        } else if (c == L'\'' || c == L'"') {
            inQuote = true;
            quote = c;
        } else if (c == L';') {
            f = f.substr(0, i);
            break;
        }
    }

    std::size_t first = std::wstring_view::npos;
    std::size_t last = std::wstring_view::npos;
    inQuote = false;
    for (std::size_t i = 0; i < f.size(); ++i) {
        const wchar_t c = f[i];
        if (inQuote) {
            if (c == quote) inQuote = false;
            continue;
        }
        if (c == L'\\') {
            ++i;
            continue;
        }
        if (c == L'\'' || c == L'"') {
            inQuote = true;
            quote = c;
            continue;
        }
        if (c == L'0' || c == L'#' || ((c == L'.' || c == L',') && first == std::wstring_view::npos)) {
            if (first == std::wstring_view::npos) first = i;
            if (c == L'0' || c == L'#') last = i;
        }
        if ((c == L'0' || c == L'#') && first != std::wstring_view::npos) {
            last = i;
        }
    }
    if (first == std::wstring_view::npos || last == std::wstring_view::npos) {
        // No placeholders at all: the format is pure literal text with an implicit integer.
        p.prefix = f;
        p.minInt = 1;
        return;
    }
    p.prefix = f.substr(0, first);
    p.suffix = f.substr(last + 1);
    p.minInt = 0;
    bool afterPoint = false;
    bool seenPlaceholder = false;
    for (std::size_t i = first; i <= last; ++i) {
        const wchar_t c = f[i];
        if (c == L'.') {
            afterPoint = true;
        } else if (c == L',') {
            if (!afterPoint && seenPlaceholder) p.group = true;
        } else if (c == L'0') {
            seenPlaceholder = true;
            if (afterPoint) {
                ++p.maxDec;
                p.minDec = p.maxDec;
            } else {
                ++p.minInt;
            }
        } else if (c == L'#') {
            seenPlaceholder = true;
            if (afterPoint) ++p.maxDec;
        }
    }
    for (std::wstring_view part : {p.prefix, p.suffix}) {
        bool q = false;
        wchar_t qc = 0;
        for (std::size_t i = 0; i < part.size(); ++i) {
            const wchar_t c = part[i];
            if (q) {
                if (c == qc) q = false;
            } else if (c == L'\\') {
                ++i;
            } else if (c == L'\'' || c == L'"') {
                q = true;
                qc = c;
            } else if (c == L'%') {
                p.scale *= 100.0;
            }
        }
    }
    if (p.maxDec > 15) p.maxDec = 15;
    if (p.minDec > p.maxDec) p.minDec = p.maxDec;
}

void AppendLiteral(ValueText& out, std::wstring_view raw) noexcept {
    bool inQuote = false;
    wchar_t quote = 0;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const wchar_t c = raw[i];
        if (inQuote) {
            if (c == quote) {
                inQuote = false;
            } else {
                out.Append(c);
            }
        } else if (c == L'\\') {
            if (i + 1 < raw.size()) out.Append(raw[++i]);
        } else if (c == L'\'' || c == L'"') {
            inQuote = true;
            quote = c;
        } else {
            out.Append(c);
        }
    }
}

constexpr double kPow10[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};

}  // namespace

void AppendNumber(ValueText& out, double value, std::wstring_view format, const NumberCulture& culture) noexcept {
    if (!std::isfinite(value)) {
        out.Append(L'—');
        return;
    }
    NumberPattern p;
    if (format.empty()) {
        p.minInt = 1;
    } else if (!TryStandard(format, p)) {
        ParseCustom(format, p);
    }

    const bool negative = value < 0;
    const double magnitude = std::fabs(value) * p.scale;
    wchar_t intDigits[32];
    int intCount = 0;
    wchar_t decDigits[16];
    int decCount = 0;

    const double scaled = magnitude * kPow10[p.maxDec];
    bool nonZero = false;
    if (scaled < 9.0e18) {
        auto r = static_cast<unsigned long long>(std::floor(scaled + 0.5));
        nonZero = r != 0;
        const auto divisor = static_cast<unsigned long long>(kPow10[p.maxDec]);
        unsigned long long whole = r / divisor;
        unsigned long long frac = r % divisor;
        for (int i = p.maxDec - 1; i >= 0; --i) {
            decDigits[i] = static_cast<wchar_t>(L'0' + frac % 10);
            frac /= 10;
        }
        decCount = p.maxDec;
        do {
            intDigits[intCount++] = static_cast<wchar_t>(L'0' + whole % 10);
            whole /= 10;
        } while (whole != 0 && intCount < 31);
        if (intCount == 1 && intDigits[0] == L'0' && p.minInt == 0) {
            intCount = 0;
        }
    } else {
        // Beyond 64-bit integer precision: let the CRT produce the digits.
        wchar_t buffer[64];
        const int n = std::swprintf(buffer, 64, L"%.0f", std::floor(magnitude));
        nonZero = true;
        for (int i = n - 1; i >= 0 && intCount < 31; --i) {
            intDigits[intCount++] = buffer[i];
        }
        for (int i = 0; i < p.maxDec; ++i) decDigits[i] = L'0';
        decCount = p.maxDec;
    }
    while (intCount < p.minInt && intCount < 31) {
        intDigits[intCount++] = L'0';
    }
    while (decCount > p.minDec && decDigits[decCount - 1] == L'0') {
        --decCount;
    }

    if (negative && nonZero) {
        out.Append(L'-');
    }
    AppendLiteral(out, p.prefix);
    for (int i = intCount - 1; i >= 0; --i) {
        out.Append(intDigits[i]);
        if (p.group && i > 0 && i % 3 == 0) {
            out.Append(culture.groupSeparator);
        }
    }
    if (decCount > 0) {
        out.Append(culture.decimalSeparator);
        for (int i = 0; i < decCount; ++i) {
            out.Append(decDigits[i]);
        }
    }
    if (intCount == 0 && decCount == 0) {
        out.Append(L'0');
    }
    AppendLiteral(out, p.suffix);
    if (p.percentSuffix) {
        out.Append(L'%');
    }
}

void AppendFormat2(ValueText& out, std::wstring_view pattern, std::wstring_view arg0, std::wstring_view arg1) noexcept {
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == L'{' && i + 2 < pattern.size() && pattern[i + 2] == L'}' && (pattern[i + 1] == L'0' || pattern[i + 1] == L'1')) {
            out.Append(pattern[i + 1] == L'0' ? arg0 : arg1);
            i += 2;
        } else {
            out.Append(pattern[i]);
        }
    }
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    }
    return out;
}

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    }
    return out;
}

std::uint32_t ReadFileShared(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError();
    }
    std::uint32_t result = ERROR_SUCCESS;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        result = GetLastError();
    } else if (size.QuadPart > 16LL * 1024 * 1024) {
        result = ERROR_FILE_TOO_LARGE;
    } else {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        if (!out.empty() && (!ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) || read != out.size())) {
            result = GetLastError() != ERROR_SUCCESS ? GetLastError() : static_cast<std::uint32_t>(ERROR_READ_FAULT);
            out.clear();
        }
    }
    CloseHandle(file);
    return result;
}

std::uint32_t WriteFileAtomic(const std::wstring& path, std::string_view content) {
    const std::wstring temp = path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError();
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    const DWORD writeError = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (!ok || written != content.size()) {
        DeleteFileW(temp.c_str());
        return writeError != ERROR_SUCCESS ? writeError : static_cast<std::uint32_t>(ERROR_WRITE_FAULT);
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD error = GetLastError();
        DeleteFileW(temp.c_str());
        return error;
    }
    return ERROR_SUCCESS;
}

}  // namespace zelora::overlay
