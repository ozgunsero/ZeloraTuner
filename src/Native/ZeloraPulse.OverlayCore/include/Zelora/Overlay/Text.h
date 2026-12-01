// =====================================================================================
//  Zelora Pulse - text helpers for the overlay: allocation-free fixed strings for per-frame
//  value text, .NET-compatible numeric formatting, UTF-8/UTF-16 conversion and file reads.
// =====================================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zelora::overlay {

// Fixed-capacity UTF-16 string (silently truncates). Used for text rebuilt every frame so
// the steady-state render loop does not touch the heap.
template <std::size_t N>
class FixedText {
public:
    FixedText() noexcept { data_[0] = L'\0'; }

    void Clear() noexcept {
        size_ = 0;
        data_[0] = L'\0';
    }
    void Append(wchar_t c) noexcept {
        if (size_ + 1 < N) {
            data_[size_++] = c;
            data_[size_] = L'\0';
        }
    }
    void Append(std::wstring_view text) noexcept {
        for (wchar_t c : text) {
            Append(c);
        }
    }
    void Assign(std::wstring_view text) noexcept {
        Clear();
        Append(text);
    }
    std::wstring_view View() const noexcept { return {data_, size_}; }
    const wchar_t* CStr() const noexcept { return data_; }
    std::size_t Size() const noexcept { return size_; }
    bool Empty() const noexcept { return size_ == 0; }

private:
    wchar_t data_[N];
    std::size_t size_ = 0;
};

using ValueText = FixedText<96>;

struct NumberCulture {
    wchar_t decimalSeparator = L'.';
    wchar_t groupSeparator = L',';
};

// Appends `value` formatted with a .NET numeric format string:
//   standard  F/N/D/P with optional precision ("F1", "N0", "P")
//   custom    digit placeholders 0 and #, '.', ',' grouping, literal prefix/suffix
//             (quoted or backslash-escaped), '%' scaling; only the first ';' section is used.
// Non-finite values produce "—" (same as MetricCatalog.Format on the C# side).
// Rounding is half away from zero like .NET.
void AppendNumber(ValueText& out, double value, std::wstring_view format, const NumberCulture& culture) noexcept;

// Replaces {0} and {1} in `pattern` with the given arguments.
void AppendFormat2(ValueText& out, std::wstring_view pattern, std::wstring_view arg0, std::wstring_view arg1) noexcept;

std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);

// Reads a whole file while allowing concurrent writers / atomic replacement by the hub
// (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE). Returns a Win32 error code (0 = ok).
std::uint32_t ReadFileShared(const std::wstring& path, std::string& out);

// Writes `content` to `path` atomically (temp file + MoveFileEx REPLACE_EXISTING).
std::uint32_t WriteFileAtomic(const std::wstring& path, std::string_view content);

}  // namespace zelora::overlay
