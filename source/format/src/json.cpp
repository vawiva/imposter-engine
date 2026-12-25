#include "ie/format/json.h"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace ie::format {
namespace {

using base::fail;

bool isUnsafeKey(std::string_view k) { return k == "__proto__" || k == "constructor" || k == "prototype"; }

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(char(cp));
  } else if (cp < 0x800) {
    out.push_back(char(0xc0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3f)));
  } else if (cp < 0x10000) {
    out.push_back(char(0xe0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(char(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(char(0xf0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(char(0x80 | (cp & 0x3f)));
  }
}

class Parser {
 public:
  Parser(std::string_view text, int maxDepth) : t_(text), maxDepth_(maxDepth) {}

  Result<Json> run() {
    Json out;
    IE_TRY(value(0, out));
    ws();
    if (i_ != t_.size()) return err("trailing characters");
    return out;
  }

 private:
  Error err(const std::string& msg) const { return Error{"invalid JSON at offset " + std::to_string(i_) + ": " + msg}; }
  char peek() const { return i_ < t_.size() ? t_[i_] : '\0'; }
  void ws() {
    while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) ++i_;
  }

  Result<void> value(int depth, Json& out) {
    if (depth > maxDepth_) return err("nesting too deep");
    ws();
    switch (peek()) {
      case '{': return object(depth, out);
      case '[': return array(depth, out);
      case '"': out.type = Json::Type::String; return string(out.string);
      case 't': return literal("true", out, Json::Type::Bool, true);
      case 'f': return literal("false", out, Json::Type::Bool, false);
      case 'n': return literal("null", out, Json::Type::Null, false);
      default: return number(out);
    }
  }

  Result<void> literal(std::string_view word, Json& out, Json::Type type, bool v) {
    if (t_.substr(i_, word.size()) != word) return err("unexpected token");
    i_ += word.size();
    out.type = type;
    out.boolean = v;
    return {};
  }

  static bool digit(char c) { return c >= '0' && c <= '9'; }

  Result<void> number(Json& out) {
    const size_t start = i_;
    size_t j = i_;
    if (j < t_.size() && t_[j] == '-') ++j;
    if (j < t_.size() && t_[j] == '0') {
      ++j;
    } else if (j < t_.size() && t_[j] >= '1' && t_[j] <= '9') {
      while (j < t_.size() && digit(t_[j])) ++j;
    } else {
      return err("unexpected token");
    }
    if (j + 1 < t_.size() && t_[j] == '.' && digit(t_[j + 1])) {
      j += 2;
      while (j < t_.size() && digit(t_[j])) ++j;
    }
    bool negExp = false;
    if (j < t_.size() && (t_[j] == 'e' || t_[j] == 'E')) {
      size_t k = j + 1;
      if (k < t_.size() && (t_[k] == '+' || t_[k] == '-')) negExp = t_[k++] == '-';
      if (k < t_.size() && digit(t_[k])) {
        while (k < t_.size() && digit(t_[k])) ++k;
        j = k;
      } else {
        negExp = false;
      }
    }
    double v = 0;
    const auto r = std::from_chars(t_.data() + start, t_.data() + j, v);
    if (r.ec == std::errc::result_out_of_range) {
      // shortcut: underflow only happens with a negative exponent (JS gives ±0); anything else overflowed.
      if (!negExp) return err("number out of range");
      v = t_[start] == '-' ? -0.0 : 0.0;
    } else if (r.ec != std::errc() || r.ptr != t_.data() + j || !std::isfinite(v)) {
      return err("number out of range");
    }
    i_ = j;
    out.type = Json::Type::Number;
    out.number = v;
    return {};
  }

  Result<uint32_t> hex4() {
    if (i_ + 4 > t_.size()) return err("bad unicode escape");
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = t_[i_ + k];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
      else return err("bad unicode escape");
    }
    i_ += 4;
    return v;
  }

  Result<void> string(std::string& out) {
    ++i_;  // opening quote
    for (;;) {
      if (i_ >= t_.size()) return err("unterminated string");
      const char ch = t_[i_++];
      if (ch == '"') return {};
      if (ch != '\\') {
        if (static_cast<unsigned char>(ch) < 0x20) return err("control character in string");
        out.push_back(ch);
        continue;
      }
      const char e = i_ < t_.size() ? t_[i_++] : '\0';
      switch (e) {
        case '"': case '\\': case '/': out.push_back(e); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          IE_TRY_ASSIGN(uint32_t cp, hex4());
          if (cp >= 0xdc00 && cp <= 0xdfff) return err("lone surrogate in unicode escape");
          if (cp >= 0xd800 && cp <= 0xdbff) {
            if (t_.substr(i_, 2) != "\\u") return err("lone surrogate in unicode escape");
            i_ += 2;
            IE_TRY_ASSIGN(uint32_t lo, hex4());
            if (lo < 0xdc00 || lo > 0xdfff) return err("lone surrogate in unicode escape");
            cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
          }
          appendUtf8(out, cp);
          break;
        }
        default: return err("bad escape");
      }
    }
  }

  Result<void> array(int depth, Json& out) {
    ++i_;
    out.type = Json::Type::Array;
    ws();
    if (peek() == ']') { ++i_; return {}; }
    for (;;) {
      out.array.emplace_back();
      IE_TRY(value(depth + 1, out.array.back()));
      ws();
      if (peek() == ',') { ++i_; continue; }
      if (peek() == ']') { ++i_; return {}; }
      return err("expected , or ]");
    }
  }

  Result<void> object(int depth, Json& out) {
    ++i_;
    out.type = Json::Type::Object;
    ws();
    if (peek() == '}') { ++i_; return {}; }
    for (;;) {
      ws();
      if (peek() != '"') return err("expected string key");
      std::string key;
      IE_TRY(string(key));
      if (out.find(key)) return err("duplicate key \"" + key + "\"");
      if (isUnsafeKey(key)) return err("unsafe key \"" + key + "\"");
      ws();
      if (peek() != ':') return err("expected :");
      ++i_;
      out.object.emplace_back(std::move(key), Json{});
      IE_TRY(value(depth + 1, out.object.back().second));
      ws();
      if (peek() == ',') { ++i_; continue; }
      if (peek() == '}') { ++i_; return {}; }
      return err("expected , or }");
    }
  }

  std::string_view t_;
  int maxDepth_;
  size_t i_ = 0;
};

// JavaScript Number.prototype.toString for finite doubles (ECMA-262 Number::toString).
void appendNumber(std::string& out, double v) {
  if (v == 0) { out += '0'; return; }
  char buf[64];
  const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);  // shortest round-trip
  std::string_view s(buf, size_t(r.ptr - buf));
  if (s.front() == '-') { out += '-'; s.remove_prefix(1); }
  const size_t e = s.find('e');
  std::string digits;
  for (char c : s.substr(0, e))
    if (c != '.') digits += c;
  int exp10 = 0;
  std::from_chars(s.data() + e + (s[e + 1] == '+' ? 2 : 1), s.data() + s.size(), exp10);
  const int k = int(digits.size());
  const int n = exp10 + 1;  // value = 0.digits × 10^n
  if (k <= n && n <= 21) {
    out += digits;
    out.append(size_t(n - k), '0');
  } else if (0 < n && n <= 21) {
    out += digits.substr(0, size_t(n));
    out += '.';
    out += digits.substr(size_t(n));
  } else if (-6 < n && n <= 0) {
    out += "0.";
    out.append(size_t(-n), '0');
    out += digits;
  } else {
    out += digits[0];
    if (k > 1) { out += '.'; out += digits.substr(1); }
    out += 'e';
    out += n - 1 >= 0 ? '+' : '-';
    out += std::to_string(std::abs(n - 1));
  }
}

void appendString(std::string& out, const std::string& s) {
  out += '"';
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char esc[8];
          std::snprintf(esc, sizeof esc, "\\u%04x", unsigned(static_cast<unsigned char>(c)));
          out += esc;
        } else {
          out += c;
        }
    }
  }
  out += '"';
}

void write(std::string& out, const Json& j, int indent) {
  const auto newline = [&](int level) {
    out += '\n';
    out.append(size_t(level * 2), ' ');
  };
  switch (j.type) {
    case Json::Type::Null: out += "null"; break;
    case Json::Type::Bool: out += j.boolean ? "true" : "false"; break;
    case Json::Type::Number: appendNumber(out, j.number); break;
    case Json::Type::String: appendString(out, j.string); break;
    case Json::Type::Array:
      if (j.array.empty()) { out += "[]"; break; }
      out += '[';
      for (size_t k = 0; k < j.array.size(); ++k) {
        if (k) out += ',';
        newline(indent + 1);
        write(out, j.array[k], indent + 1);
      }
      newline(indent);
      out += ']';
      break;
    case Json::Type::Object:
      if (j.object.empty()) { out += "{}"; break; }
      out += '{';
      for (size_t k = 0; k < j.object.size(); ++k) {
        if (k) out += ',';
        newline(indent + 1);
        appendString(out, j.object[k].first);
        out += ": ";
        write(out, j.object[k].second, indent + 1);
      }
      newline(indent);
      out += '}';
      break;
  }
}

}  // namespace

const Json* Json::find(std::string_view key) const {
  if (type != Type::Object) return nullptr;
  for (const auto& [k, v] : object)
    if (k == key) return &v;
  return nullptr;
}

Json& Json::add(std::string key, Json value) {
  object.emplace_back(std::move(key), std::move(value));
  return object.back().second;
}

Result<std::string_view> decodeUtf8Strict(std::span<const uint8_t> b) {
  if (b.size() >= 3 && b[0] == 0xef && b[1] == 0xbb && b[2] == 0xbf) return fail("JSON must not start with a byte-order mark");
  for (size_t i = 0; i < b.size();) {
    const uint8_t c = b[i];
    if (c < 0x80) { ++i; continue; }
    int n;
    uint32_t cp;
    if (c >= 0xc2 && c <= 0xdf) { n = 1; cp = c & 0x1fu; }
    else if (c >= 0xe0 && c <= 0xef) { n = 2; cp = c & 0x0fu; }
    else if (c >= 0xf0 && c <= 0xf4) { n = 3; cp = c & 0x07u; }
    else return fail("JSON is not valid UTF-8");
    if (i + size_t(n) >= b.size()) return fail("JSON is not valid UTF-8");  // truncated sequence
    for (int k = 1; k <= n; ++k) {
      if ((b[i + size_t(k)] & 0xc0) != 0x80) return fail("JSON is not valid UTF-8");
      cp = (cp << 6) | (b[i + size_t(k)] & 0x3fu);
    }
    if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff))
      return fail("JSON is not valid UTF-8");
    i += size_t(n) + 1;
  }
  return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
}

Result<Json> parseStrictJson(std::string_view text, int maxDepth) { return Parser(text, maxDepth).run(); }

std::string toJsonText(const Json& value) {
  std::string out;
  write(out, value, 0);
  return out;
}

size_t utf16Length(std::string_view s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xc0) != 0x80) ++n;  // lead byte of a code point
    if ((c & 0xf8) == 0xf0) ++n;  // astral code point: a surrogate pair in UTF-16
  }
  return n;
}

}  // namespace ie::format
