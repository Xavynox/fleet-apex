#include "BenchmarkJson.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace fleetapex {
namespace json {

namespace {

class Parser {
public:
    Parser(const std::string& text, int maxDepth) : m_text(text), m_maxDepth(maxDepth) {}

    bool run(Value& out, std::string& error) {
        skipWhitespace();
        if (!parseValue(out, 0)) {
            error = m_error.empty() ? "invalid JSON" : m_error;
            return false;
        }
        skipWhitespace();
        if (m_pos != m_text.size()) {
            fail("trailing characters after the document");
            error = m_error;
            return false;
        }
        return true;
    }

private:
    const std::string& m_text;
    size_t m_pos = 0;
    int m_maxDepth = kMaxDepth;
    std::string m_error;

    bool atEnd() const { return m_pos >= m_text.size(); }
    char peek() const { return atEnd() ? '\0' : m_text[m_pos]; }

    void skipWhitespace() {
        while (!atEnd()) {
            const char c = m_text[m_pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool fail(const char* reason) {
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer), "%s at byte %zu", reason, m_pos);
        m_error = buffer;
        return false;
    }

    bool parseValue(Value& out, int depth) {
        skipWhitespace();
        if (atEnd()) return fail("unexpected end of document");
        if (depth > m_maxDepth) return fail("nesting too deep");

        const char c = peek();
        switch (c) {
            case '{': return parseObject(out, depth);
            case '[': return parseArray(out, depth);
            case '"': {
                out.type = Value::Type::String;
                return parseString(out.text);
            }
            case 't': {
                if (!consumeLiteral("true")) return false;
                out.type = Value::Type::Bool;
                out.boolean = true;
                return true;
            }
            case 'f': {
                if (!consumeLiteral("false")) return false;
                out.type = Value::Type::Bool;
                out.boolean = false;
                return true;
            }
            case 'n': {
                if (!consumeLiteral("null")) return false;
                out.type = Value::Type::Null;
                return true;
            }
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
                return fail("unexpected character");
        }
    }

    bool consumeLiteral(const char* literal) {
        const size_t length = std::char_traits<char>::length(literal);
        if (m_text.compare(m_pos, length, literal) != 0) return fail("invalid literal");
        m_pos += length;
        return true;
    }

    bool parseNumber(Value& out) {
        const size_t start = m_pos;
        if (peek() == '-') ++m_pos;
        if (atEnd()) return fail("truncated number");

        // Integer part: "0" or a non-zero digit followed by digits.
        if (peek() == '0') {
            ++m_pos;
            if (!atEnd() && peek() >= '0' && peek() <= '9') {
                return fail("number has a leading zero");
            }
        } else if (peek() >= '1' && peek() <= '9') {
            while (!atEnd() && peek() >= '0' && peek() <= '9') ++m_pos;
        } else {
            return fail("invalid number");
        }

        if (!atEnd() && peek() == '.') {
            ++m_pos;
            if (atEnd() || peek() < '0' || peek() > '9') return fail("invalid fraction");
            while (!atEnd() && peek() >= '0' && peek() <= '9') ++m_pos;
        }

        if (!atEnd() && (peek() == 'e' || peek() == 'E')) {
            ++m_pos;
            if (!atEnd() && (peek() == '+' || peek() == '-')) ++m_pos;
            if (atEnd() || peek() < '0' || peek() > '9') return fail("invalid exponent");
            while (!atEnd() && peek() >= '0' && peek() <= '9') ++m_pos;
        }

        const std::string token = m_text.substr(start, m_pos - start);
        char* end = nullptr;
        const double value = std::strtod(token.c_str(), &end);
        if (end == nullptr || *end != '\0') return fail("invalid number");
        // A non-finite result is not representable in JSON and the parser
        // rejects it rather than letting an infinity into a statistic.
        if (!std::isfinite(value)) return fail("number is not finite");
        out.type = Value::Type::Number;
        out.number = value;
        return true;
    }

    bool parseString(std::string& out) {
        if (peek() != '"') return fail("expected a string");
        ++m_pos;
        out.clear();
        while (true) {
            if (atEnd()) return fail("unterminated string");
            const unsigned char c = static_cast<unsigned char>(m_text[m_pos]);
            if (c == '"') {
                ++m_pos;
                return true;
            }
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                out += static_cast<char>(c);
                ++m_pos;
                continue;
            }
            ++m_pos;   // consume the backslash
            if (atEnd()) return fail("truncated escape");
            const char escapeChar = m_text[m_pos++];
            switch (escapeChar) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned int code = 0;
                    if (!parseHex4(code)) return false;
                    // A surrogate pair is decoded when both halves are present;
                    // a lone surrogate is encoded as the replacement character
                    // rather than producing invalid UTF-8.
                    if (code >= 0xD800 && code <= 0xDBFF && m_pos + 1 < m_text.size() &&
                        m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u') {
                        const size_t saved = m_pos;
                        m_pos += 2;
                        unsigned int low = 0;
                        if (parseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            const unsigned int combined =
                                0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                            appendUtf8(out, combined);
                        } else {
                            m_pos = saved;
                            appendUtf8(out, 0xFFFDu);
                        }
                    } else if (code >= 0xD800 && code <= 0xDFFF) {
                        appendUtf8(out, 0xFFFDu);
                    } else {
                        appendUtf8(out, code);
                    }
                    break;
                }
                default:
                    return fail("invalid escape");
            }
        }
    }

    bool parseHex4(unsigned int& out) {
        if (m_pos + 4 > m_text.size()) return fail("truncated \\u escape");
        unsigned int value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = m_text[m_pos++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned int>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned int>(c - 'A' + 10);
            else return fail("invalid hex digit");
        }
        out = value;
        return true;
    }

    static void appendUtf8(std::string& out, unsigned int code) {
        if (code <= 0x7Fu) {
            out += static_cast<char>(code);
        } else if (code <= 0x7FFu) {
            out += static_cast<char>(0xC0u | (code >> 6));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        } else if (code <= 0xFFFFu) {
            out += static_cast<char>(0xE0u | (code >> 12));
            out += static_cast<char>(0x80u | ((code >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        } else {
            out += static_cast<char>(0xF0u | (code >> 18));
            out += static_cast<char>(0x80u | ((code >> 12) & 0x3Fu));
            out += static_cast<char>(0x80u | ((code >> 6) & 0x3Fu));
            out += static_cast<char>(0x80u | (code & 0x3Fu));
        }
    }

    bool parseObject(Value& out, int depth) {
        out.type = Value::Type::Object;
        ++m_pos;   // '{'
        skipWhitespace();
        if (!atEnd() && peek() == '}') {
            ++m_pos;
            return true;
        }
        while (true) {
            skipWhitespace();
            if (atEnd() || peek() != '"') return fail("expected an object key");
            std::string key;
            if (!parseString(key)) return false;
            skipWhitespace();
            if (atEnd() || peek() != ':') return fail("expected ':' after a key");
            ++m_pos;
            Value member;
            if (!parseValue(member, depth + 1)) return false;
            out.object.emplace_back(std::move(key), std::move(member));
            skipWhitespace();
            if (atEnd()) return fail("unterminated object");
            const char c = m_text[m_pos++];
            if (c == '}') return true;
            if (c != ',') return fail("expected ',' or '}' in an object");
        }
    }

    bool parseArray(Value& out, int depth) {
        out.type = Value::Type::Array;
        ++m_pos;   // '['
        skipWhitespace();
        if (!atEnd() && peek() == ']') {
            ++m_pos;
            return true;
        }
        while (true) {
            Value element;
            if (!parseValue(element, depth + 1)) return false;
            out.array.push_back(std::move(element));
            skipWhitespace();
            if (atEnd()) return fail("unterminated array");
            const char c = m_text[m_pos++];
            if (c == ']') return true;
            if (c != ',') return fail("expected ',' or ']' in an array");
        }
    }
};

} // namespace

const Value* Value::find(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    const Value* found = nullptr;
    for (const auto& entry : object) {
        if (entry.first == key) found = &entry.second;
    }
    return found;
}

std::string Value::stringOr(const std::string& key, const std::string& fallback) const {
    const Value* value = find(key);
    if (value == nullptr || !value->isString()) return fallback;
    return value->text;
}

double Value::numberOr(const std::string& key, double fallback) const {
    const Value* value = find(key);
    if (value == nullptr || !value->isNumber()) return fallback;
    return value->number;
}

bool Value::boolOr(const std::string& key, bool fallback) const {
    const Value* value = find(key);
    if (value == nullptr || !value->isBool()) return fallback;
    return value->boolean;
}

bool Value::integerOr(const std::string& key, long long& out) const {
    const Value* value = find(key);
    if (value == nullptr || !value->isNumber()) return false;
    if (!std::isfinite(value->number)) return false;
    const double rounded = std::floor(value->number);
    if (rounded != value->number) return false;
    if (rounded < static_cast<double>(std::numeric_limits<long long>::min()) ||
        rounded > static_cast<double>(std::numeric_limits<long long>::max())) {
        return false;
    }
    out = static_cast<long long>(rounded);
    return true;
}

bool parse(const std::string& text, Value& out, std::string& error) {
    return parse(text, out, error, kMaxImportBytes, kMaxDepth);
}

bool parse(const std::string& text, Value& out, std::string& error, size_t maxBytes,
           int maxDepth) {
    out = Value();
    error.clear();
    if (text.empty()) {
        error = "empty document";
        return false;
    }
    if (text.size() > maxBytes) {
        error = "document is larger than the import limit";
        return false;
    }
    Parser parser(text, maxDepth);
    return parser.run(out, error);
}

std::string escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                  static_cast<unsigned int>(static_cast<unsigned char>(c)));
                    out += buffer;
                } else {
                    out += c;
                }
                break;
        }
    }
    return out;
}

std::string number(double value, int precision) {
    if (!std::isfinite(value)) return "null";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
    return buffer;
}

const char* boolean(bool value) {
    return value ? "true" : "false";
}

} // namespace json
} // namespace fleetapex
