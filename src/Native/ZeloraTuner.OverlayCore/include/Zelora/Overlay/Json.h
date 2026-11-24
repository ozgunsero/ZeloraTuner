// =====================================================================================
//  Zelora Tuner - minimal JSON DOM (UTF-8)
//  Reads the files written by the DesktopHub (layouts/<id>.json, runtime.json). Accepts the
//  same relaxed syntax as the hub's System.Text.Json options: // and /* */ comments and
//  trailing commas. Object keys are matched case-insensitively (ASCII), like the hub.
// =====================================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace zelora::overlay::json {

enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

struct Member;

class Value {
public:
    Value() = default;

    Type GetType() const noexcept { return type_; }
    bool IsNull() const noexcept { return type_ == Type::Null; }
    bool IsBool() const noexcept { return type_ == Type::Bool; }
    bool IsNumber() const noexcept { return type_ == Type::Number; }
    bool IsString() const noexcept { return type_ == Type::String; }
    bool IsArray() const noexcept { return type_ == Type::Array; }
    bool IsObject() const noexcept { return type_ == Type::Object; }

    bool AsBool(bool fallback) const noexcept { return type_ == Type::Bool ? bool_ : fallback; }
    double AsNumber(double fallback) const noexcept { return type_ == Type::Number ? number_ : fallback; }
    // UTF-8 text; empty when the value is not a string.
    const std::string& AsString() const noexcept;

    std::span<const Value> Items() const noexcept { return items_; }
    std::span<const Member> Members() const noexcept;

    // Case-insensitive (ASCII) member lookup; nullptr when absent or not an object.
    const Value* Find(std::string_view key) const noexcept;

private:
    friend class Parser;

    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<Value> items_;
    std::vector<Member> members_;
};

struct Member {
    std::string key;
    Value value;
};

struct ParseError {
    std::size_t offset = 0;
    std::string message;
};

// Parses a complete document. A UTF-8 BOM is skipped. Returns false (and fills `error`) on
// malformed input or nesting deeper than 128 levels.
bool Parse(std::string_view utf8, Value& out, ParseError* error = nullptr);

}  // namespace zelora::overlay::json
