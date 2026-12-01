#include "Zelora/Overlay/Json.h"

#include <charconv>
#include <cstring>

namespace zelora::overlay::json {

namespace {

const std::string kEmptyString;

char LowerAscii(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (LowerAscii(a[i]) != LowerAscii(b[i])) {
            return false;
        }
    }
    return true;
}

void AppendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

}  // namespace

const std::string& Value::AsString() const noexcept { return type_ == Type::String ? string_ : kEmptyString; }

std::span<const Member> Value::Members() const noexcept { return members_; }

const Value* Value::Find(std::string_view key) const noexcept {
    if (type_ != Type::Object) {
        return nullptr;
    }
    for (const Member& m : members_) {
        if (EqualsIgnoreCase(m.key, key)) {
            return &m.value;
        }
    }
    return nullptr;
}

class Parser {
public:
    explicit Parser(std::string_view text) noexcept : text_(text) {}

    bool ParseDocument(Value& out, ParseError* error) {
        if (text_.size() >= 3 && std::memcmp(text_.data(), "\xEF\xBB\xBF", 3) == 0) {
            pos_ = 3;
        }
        bool ok = SkipTrivia() && ParseValue(out, 0) && SkipTrivia();
        if (ok && pos_ != text_.size()) {
            ok = Fail("unexpected characters after the document");
        }
        if (!ok && error != nullptr) {
            error->offset = errorOffset_;
            error->message = errorMessage_;
        }
        return ok;
    }

private:
    static constexpr int kMaxDepth = 128;

    bool Fail(const char* message) {
        if (errorMessage_.empty()) {
            errorOffset_ = pos_;
            errorMessage_ = message;
        }
        return false;
    }

    bool AtEnd() const noexcept { return pos_ >= text_.size(); }
    char Peek() const noexcept { return AtEnd() ? '\0' : text_[pos_]; }

    // Whitespace plus // line and /* block */ comments.
    bool SkipTrivia() {
        while (!AtEnd()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else if (c == '/' && pos_ + 1 < text_.size() && text_[pos_ + 1] == '/') {
                pos_ += 2;
                while (!AtEnd() && text_[pos_] != '\n') {
                    ++pos_;
                }
            } else if (c == '/' && pos_ + 1 < text_.size() && text_[pos_ + 1] == '*') {
                pos_ += 2;
                const std::size_t end = text_.find("*/", pos_);
                if (end == std::string_view::npos) {
                    return Fail("unterminated block comment");
                }
                pos_ = end + 2;
            } else {
                break;
            }
        }
        return true;
    }

    bool Literal(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word) {
            return Fail("invalid literal");
        }
        pos_ += word.size();
        return true;
    }

    bool ParseValue(Value& out, int depth) {
        if (depth > kMaxDepth) {
            return Fail("nesting too deep");
        }
        switch (Peek()) {
            case '{': return ParseObject(out, depth);
            case '[': return ParseArray(out, depth);
            case '"':
                out.type_ = Type::String;
                return ParseString(out.string_);
            case 't':
                out.type_ = Type::Bool;
                out.bool_ = true;
                return Literal("true");
            case 'f':
                out.type_ = Type::Bool;
                out.bool_ = false;
                return Literal("false");
            case 'n':
                out.type_ = Type::Null;
                return Literal("null");
            default: return ParseNumber(out);
        }
    }

    bool ParseObject(Value& out, int depth) {
        out.type_ = Type::Object;
        ++pos_;  // '{'
        for (;;) {
            if (!SkipTrivia()) {
                return false;
            }
            if (Peek() == '}') {
                ++pos_;
                return true;
            }
            if (Peek() != '"') {
                return Fail("expected a property name");
            }
            Member& member = out.members_.emplace_back();
            if (!ParseString(member.key) || !SkipTrivia()) {
                return false;
            }
            if (Peek() != ':') {
                return Fail("expected ':'");
            }
            ++pos_;
            if (!SkipTrivia() || !ParseValue(member.value, depth + 1) || !SkipTrivia()) {
                return false;
            }
            if (Peek() == ',') {
                ++pos_;  // a trailing comma before '}' is accepted by the loop above
            } else if (Peek() == '}') {
                ++pos_;
                return true;
            } else {
                return Fail("expected ',' or '}'");
            }
        }
    }

    bool ParseArray(Value& out, int depth) {
        out.type_ = Type::Array;
        ++pos_;  // '['
        for (;;) {
            if (!SkipTrivia()) {
                return false;
            }
            if (Peek() == ']') {
                ++pos_;
                return true;
            }
            Value& item = out.items_.emplace_back();
            if (!ParseValue(item, depth + 1) || !SkipTrivia()) {
                return false;
            }
            if (Peek() == ',') {
                ++pos_;
            } else if (Peek() == ']') {
                ++pos_;
                return true;
            } else {
                return Fail("expected ',' or ']'");
            }
        }
    }

    bool ParseHex4(std::uint32_t& out) {
        if (pos_ + 4 > text_.size()) {
            return Fail("truncated \\u escape");
        }
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') {
                out |= static_cast<std::uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                out |= static_cast<std::uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                out |= static_cast<std::uint32_t>(c - 'A' + 10);
            } else {
                return Fail("invalid \\u escape");
            }
        }
        return true;
    }

    bool ParseString(std::string& out) {
        ++pos_;  // opening quote
        out.clear();
        for (;;) {
            if (AtEnd()) {
                return Fail("unterminated string");
            }
            const char c = text_[pos_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return Fail("control character in string");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (AtEnd()) {
                return Fail("unterminated escape");
            }
            const char e = text_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!ParseHex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        std::uint32_t low = 0;
                        if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                            return Fail("unpaired surrogate");
                        }
                        pos_ += 2;
                        if (!ParseHex4(low)) {
                            return false;
                        }
                        if (low < 0xDC00 || low > 0xDFFF) {
                            return Fail("invalid low surrogate");
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return Fail("unpaired surrogate");
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return Fail("invalid escape");
            }
        }
    }

    bool ParseNumber(Value& out) {
        const std::size_t start = pos_;
        if (Peek() == '-') {
            ++pos_;
        }
        if (!(Peek() >= '0' && Peek() <= '9')) {
            return Fail("unexpected character");
        }
        while (!AtEnd()) {
            const char c = text_[pos_];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                ++pos_;
            } else {
                break;
            }
        }
        double value = 0.0;
        const char* first = text_.data() + start;
        const char* last = text_.data() + pos_;
        const auto [ptr, ec] = std::from_chars(first, last, value);
        if (ec != std::errc() || ptr != last) {
            pos_ = start;
            return Fail("invalid number");
        }
        out.type_ = Type::Number;
        out.number_ = value;
        return true;
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::size_t errorOffset_ = 0;
    std::string errorMessage_;
};

bool Parse(std::string_view utf8, Value& out, ParseError* error) {
    out = Value();
    Parser parser(utf8);
    return parser.ParseDocument(out, error);
}

}  // namespace zelora::overlay::json
