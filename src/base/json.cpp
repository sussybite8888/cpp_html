#include "base/json.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "base/string_utils.h"
#include "base/utf.h"

namespace web {

namespace {
const JsonValue& nullValue() {
  static const JsonValue v;
  return v;
}
}  // namespace

const JsonValue& JsonValue::get(std::string_view key) const {
  for (const auto& kv : object_)
    if (kv.first == key) return kv.second;
  return nullValue();
}

bool JsonValue::has(std::string_view key) const {
  for (const auto& kv : object_)
    if (kv.first == key) return true;
  return false;
}

JsonValue& JsonValue::set(std::string key, JsonValue v) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_.clear();
  }
  for (auto& kv : object_)
    if (kv.first == key) {
      kv.second = std::move(v);
      return kv.second;
    }
  object_.emplace_back(std::move(key), std::move(v));
  return object_.back().second;
}

const JsonValue& JsonValue::operator[](size_t i) const { return i < array_.size() ? array_[i] : nullValue(); }

bool operator==(const JsonValue& a, const JsonValue& b) {
  if (a.type_ != b.type_) return false;
  switch (a.type_) {
    case JsonValue::Type::Null: return true;
    case JsonValue::Type::Bool: return a.bool_ == b.bool_;
    case JsonValue::Type::Number: return a.number_ == b.number_;
    case JsonValue::Type::String: return a.string_ == b.string_;
    case JsonValue::Type::Array: return a.array_ == b.array_;
    case JsonValue::Type::Object: return a.object_ == b.object_;
  }
  return false;
}

std::string jsonQuote(std::string_view s) {
  std::string out = "\"";
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    switch (c) {
      case '"': out += "\\\""; ++i; break;
      case '\\': out += "\\\\"; ++i; break;
      case '\n': out += "\\n"; ++i; break;
      case '\r': out += "\\r"; ++i; break;
      case '\t': out += "\\t"; ++i; break;
      case '\b': out += "\\b"; ++i; break;
      case '\f': out += "\\f"; ++i; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
          ++i;
        } else if (c < 0x80) {
          out.push_back(static_cast<char>(c));
          ++i;
        } else {
          size_t start = i;
          CodePoint cp = decodeUtf8(s, i);
          if (cp == kReplacementCharacter && !(i - start == 3 && s.substr(start, 3) == "\xEF\xBF\xBD")) {
            out += "\\ufffd";
          } else {
            out.append(s.substr(start, i - start));
          }
        }
    }
  }
  out.push_back('"');
  return out;
}

namespace {

void serializeTo(const JsonValue& v, std::string& out, int indent, int depth) {
  auto newline = [&](int d) {
    if (indent <= 0) return;
    out.push_back('\n');
    out.append(static_cast<size_t>(d * indent), ' ');
  };
  switch (v.type()) {
    case JsonValue::Type::Null: out += "null"; break;
    case JsonValue::Type::Bool: out += v.asBool() ? "true" : "false"; break;
    case JsonValue::Type::Number: {
      double d = v.asNumber();
      if (!std::isfinite(d)) {
        out += "null";
      } else if (d == std::floor(d) && std::fabs(d) < 1e15) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.0f", d);
        out += buf;
      } else {
        out += ecmaScriptNumberToString(d);
      }
      break;
    }
    case JsonValue::Type::String: out += jsonQuote(v.asString()); break;
    case JsonValue::Type::Array: {
      const auto& a = v.asArray();
      if (a.empty()) {
        out += "[]";
        break;
      }
      out.push_back('[');
      for (size_t i = 0; i < a.size(); ++i) {
        if (i) out.push_back(',');
        newline(depth + 1);
        serializeTo(a[i], out, indent, depth + 1);
      }
      newline(depth);
      out.push_back(']');
      break;
    }
    case JsonValue::Type::Object: {
      const auto& o = v.asObject();
      if (o.empty()) {
        out += "{}";
        break;
      }
      out.push_back('{');
      for (size_t i = 0; i < o.size(); ++i) {
        if (i) out.push_back(',');
        newline(depth + 1);
        out += jsonQuote(o[i].first);
        out += indent > 0 ? ": " : ":";
        serializeTo(o[i].second, out, indent, depth + 1);
      }
      newline(depth);
      out.push_back('}');
      break;
    }
  }
}

class Parser {
 public:
  Parser(std::string_view text, std::string* error) : s_(text), error_(error) {}

  std::optional<JsonValue> run() {
    if (s_.substr(0, 3) == "\xEF\xBB\xBF") pos_ = 3;
    skipWs();
    JsonValue v;
    if (!parseValue(v, 0)) return std::nullopt;
    skipWs();
    if (pos_ != s_.size()) {
      fail("trailing characters");
      return std::nullopt;
    }
    return v;
  }

 private:
  bool fail(const char* msg) {
    if (error_ && error_->empty()) {
      int line = 1, col = 1;
      for (size_t i = 0; i < pos_ && i < s_.size(); ++i) {
        if (s_[i] == '\n') {
          ++line;
          col = 1;
        } else {
          ++col;
        }
      }
      *error_ = std::to_string(line) + ":" + std::to_string(col) + ": " + msg;
    }
    return false;
  }
  void skipWs() {
    while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
  }
  bool consume(std::string_view lit) {
    if (s_.substr(pos_, lit.size()) != lit) return false;
    pos_ += lit.size();
    return true;
  }
  bool parseValue(JsonValue& out, int depth) {
    if (depth > 512) return fail("nesting too deep");
    if (pos_ >= s_.size()) return fail("unexpected end of input");
    char c = s_[pos_];
    if (c == '{') return parseObject(out, depth);
    if (c == '[') return parseArray(out, depth);
    if (c == '"') {
      std::string str;
      if (!parseString(str)) return false;
      out = JsonValue(std::move(str));
      return true;
    }
    if (consume("true")) {
      out = JsonValue(true);
      return true;
    }
    if (consume("false")) {
      out = JsonValue(false);
      return true;
    }
    if (consume("null")) {
      out = JsonValue();
      return true;
    }
    if (c == '-' || isASCIIDigit(static_cast<unsigned char>(c))) return parseNumber(out);
    return fail("unexpected character");
  }
  bool parseNumber(JsonValue& out) {
    size_t start = pos_;
    if (s_[pos_] == '-') ++pos_;
    if (pos_ >= s_.size() || !isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) return fail("bad number");
    if (s_[pos_] == '0') {
      ++pos_;
    } else {
      while (pos_ < s_.size() && isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    if (pos_ < s_.size() && s_[pos_] == '.') {
      ++pos_;
      if (pos_ >= s_.size() || !isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) return fail("bad fraction");
      while (pos_ < s_.size() && isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
      if (pos_ >= s_.size() || !isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) return fail("bad exponent");
      while (pos_ < s_.size() && isASCIIDigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    auto v = parseDouble(s_.substr(start, pos_ - start));
    if (!v) return fail("bad number");
    out = JsonValue(*v);
    return true;
  }
  bool parseHex4(uint32_t& v) {
    if (pos_ + 4 > s_.size()) return fail("bad \\u escape");
    v = 0;
    for (int i = 0; i < 4; ++i) {
      int d = hexDigitValue(static_cast<unsigned char>(s_[pos_ + i]));
      if (d < 0) return fail("bad \\u escape");
      v = (v << 4) | static_cast<uint32_t>(d);
    }
    pos_ += 4;
    return true;
  }
  bool parseString(std::string& out) {
    ++pos_;  // opening quote
    while (true) {
      if (pos_ >= s_.size()) return fail("unterminated string");
      unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == '"') {
        ++pos_;
        return true;
      }
      if (c < 0x20) return fail("control character in string");
      if (c != '\\') {
        out.push_back(static_cast<char>(c));
        ++pos_;
        continue;
      }
      ++pos_;
      if (pos_ >= s_.size()) return fail("bad escape");
      char e = s_[pos_++];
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
          uint32_t cp;
          if (!parseHex4(cp)) return false;
          if (isLeadSurrogate(cp) && pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
            size_t save = pos_;
            pos_ += 2;
            uint32_t lo;
            if (parseHex4(lo) && isTrailSurrogate(lo)) {
              cp = combineSurrogates(cp, lo);
            } else {
              pos_ = save;
              if (error_) error_->clear();
            }
          }
          // Lone surrogates are encoded WTF-8 style so test data round-trips.
          if (isSurrogate(cp)) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
          } else {
            appendUtf8(out, cp);
          }
          break;
        }
        default: return fail("bad escape");
      }
    }
  }
  bool parseArray(JsonValue& out, int depth) {
    ++pos_;
    JsonValue::Array arr;
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == ']') {
      ++pos_;
      out = JsonValue(std::move(arr));
      return true;
    }
    while (true) {
      skipWs();
      JsonValue v;
      if (!parseValue(v, depth + 1)) return false;
      arr.push_back(std::move(v));
      skipWs();
      if (pos_ >= s_.size()) return fail("unterminated array");
      if (s_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (s_[pos_] == ']') {
        ++pos_;
        out = JsonValue(std::move(arr));
        return true;
      }
      return fail("expected , or ]");
    }
  }
  bool parseObject(JsonValue& out, int depth) {
    ++pos_;
    JsonValue::Object obj;
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == '}') {
      ++pos_;
      out = JsonValue(std::move(obj));
      return true;
    }
    while (true) {
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != '"') return fail("expected string key");
      std::string key;
      if (!parseString(key)) return false;
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != ':') return fail("expected :");
      ++pos_;
      skipWs();
      JsonValue v;
      if (!parseValue(v, depth + 1)) return false;
      obj.emplace_back(std::move(key), std::move(v));
      skipWs();
      if (pos_ >= s_.size()) return fail("unterminated object");
      if (s_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (s_[pos_] == '}') {
        ++pos_;
        out = JsonValue(std::move(obj));
        return true;
      }
      return fail("expected , or }");
    }
  }

  std::string_view s_;
  size_t pos_ = 0;
  std::string* error_;
};

}  // namespace

std::string JsonValue::serialize(int indent) const {
  std::string out;
  serializeTo(*this, out, indent, 0);
  return out;
}

std::optional<JsonValue> JsonValue::parse(std::string_view text, std::string* error) {
  if (error) error->clear();
  return Parser(text, error).run();
}

}  // namespace web
