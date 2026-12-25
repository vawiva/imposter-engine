#pragma once
// Strict JSON for untrusted manifests (docs/03 §1): UTF-8 without BOM, standard JSON only, finite
// numbers, no duplicate keys, no prototype-polluting keys ("__proto__", "constructor", "prototype",
// rejected like packages/core/src/json.ts), bounded nesting. Plus a deterministic serializer that
// formats like JSON.stringify(value, null, 2). Pure and thread-safe.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ie/base/result.h"

namespace ie::format {

using base::Error;
using base::Result;

/// A parsed JSON value. Objects keep their key order.
struct Json {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type = Type::Null;
  bool boolean = false;
  double number = 0;
  std::string string;  ///< UTF-8
  std::vector<Json> array;
  std::vector<std::pair<std::string, Json>> object;

  static Json makeNumber(double v) { Json j; j.type = Type::Number; j.number = v; return j; }
  static Json makeString(std::string v) { Json j; j.type = Type::String; j.string = std::move(v); return j; }
  static Json makeBool(bool v) { Json j; j.type = Type::Bool; j.boolean = v; return j; }
  static Json makeArray() { Json j; j.type = Type::Array; return j; }
  static Json makeObject() { Json j; j.type = Type::Object; return j; }

  /// Member `key` of an object, or nullptr (also for non-objects).
  const Json* find(std::string_view key) const;
  /// Appends a member to an object (no duplicate check; for building output).
  Json& add(std::string key, Json value);
};

/// Checks that `bytes` are UTF-8 without a byte-order mark and returns them as text.
Result<std::string_view> decodeUtf8Strict(std::span<const uint8_t> bytes);

/// Parses strict JSON. Errors name the byte offset. Lone UTF-16 surrogates in \u escapes are rejected.
Result<Json> parseStrictJson(std::string_view text, int maxDepth = 64);

/// Serializes like JSON.stringify(value, null, 2) (numbers in JavaScript's shortest form).
std::string toJsonText(const Json& value);

/// Length of a UTF-8 string in UTF-16 code units (JavaScript's String.length).
size_t utf16Length(std::string_view utf8);

}  // namespace ie::format
