/**
 * FLEET APEX v0.7.7 - Minimal JSON reader/writer
 *
 * Import validation has to run on the device, so it cannot depend on a
 * Geode-provided parser (there is none that is guaranteed across the supported
 * versions) and the project does not add a dependency for one file format.
 * This is a small, strict recursive-descent parser:
 *
 *   - bounded input size and nesting depth, so a hostile or corrupt file cannot
 *     exhaust memory or the stack;
 *   - rejects trailing garbage, control characters inside strings, `NaN`,
 *     `Infinity` and a leading `+`, because a benchmark file that contains them
 *     is not a benchmark file;
 *   - no allocation per token beyond the values it builds, no recursion in the
 *     writer.
 *
 * It is host-tested against valid and malformed documents. It is NOT a general
 * purpose JSON library: no streaming, no comments, no duplicate-key policy
 * beyond "last one wins for lookup, duplicates are preserved in the object".
 */

#ifndef FLEET_APEX_BENCHMARK_JSON_H
#define FLEET_APEX_BENCHMARK_JSON_H

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace fleetapex {
namespace json {

/// Hard limits. A benchmark export is a text file a person can read; anything
/// larger than this is rejected instead of parsed.
constexpr size_t kMaxImportBytes = 2u * 1024u * 1024u;
constexpr int kMaxDepth = 32;

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    bool isNull() const { return type == Type::Null; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }
    bool isBool() const { return type == Type::Bool; }

    /// The member with this key, or nullptr. Last duplicate wins.
    const Value* find(const std::string& key) const;
    /// A string member, or `fallback` when absent or not a string.
    std::string stringOr(const std::string& key, const std::string& fallback = std::string()) const;
    /// A finite number member, or `fallback` when absent or not a number.
    double numberOr(const std::string& key, double fallback = 0.0) const;
    /// A boolean member, or `fallback` when absent or not a bool.
    bool boolOr(const std::string& key, bool fallback = false) const;
    /// An integer member with range checks. Returns false when absent or out of
    /// range, so a corrupt count cannot silently become zero.
    bool integerOr(const std::string& key, long long& out) const;
};

/// Parse `text`. On failure returns false, fills `error` with a one-line reason
/// that includes the byte offset, and leaves `out` in a null state.
bool parse(const std::string& text, Value& out, std::string& error);
bool parse(const std::string& text, Value& out, std::string& error, size_t maxBytes,
           int maxDepth);

/// Escape a string for JSON output (quotes, backslashes, control characters).
std::string escape(const std::string& text);

/// A JSON number, or `null` for a non-finite value. Never emits NaN/Infinity,
/// which are not valid JSON.
std::string number(double value, int precision = 3);

/// `true`/`false`.
const char* boolean(bool value);

} // namespace json
} // namespace fleetapex

#endif // FLEET_APEX_BENCHMARK_JSON_H
