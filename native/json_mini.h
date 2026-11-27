#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace gamemate::json {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;

struct Value {
  std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data = nullptr;

  Value() = default;
  Value(std::nullptr_t) : data(nullptr) {}
  Value(bool v) : data(v) {}
  Value(int v) : data(static_cast<double>(v)) {}
  Value(int64_t v) : data(static_cast<double>(v)) {}
  Value(double v) : data(v) {}
  Value(const char* v) : data(std::string(v ? v : "")) {}
  Value(std::string v) : data(std::move(v)) {}
  Value(std::string_view v) : data(std::string(v)) {}
  Value(Array v) : data(std::move(v)) {}
  Value(Object v) : data(std::move(v)) {}

  bool IsNull() const { return std::holds_alternative<std::nullptr_t>(data); }
  bool IsBool() const { return std::holds_alternative<bool>(data); }
  bool IsNumber() const { return std::holds_alternative<double>(data); }
  bool IsString() const { return std::holds_alternative<std::string>(data); }
  bool IsArray() const { return std::holds_alternative<Array>(data); }
  bool IsObject() const { return std::holds_alternative<Object>(data); }

  bool AsBool(bool fallback = false) const { return IsBool() ? std::get<bool>(data) : fallback; }
  double AsNumber(double fallback = 0.0) const { return IsNumber() ? std::get<double>(data) : fallback; }
  int AsInt(int fallback = 0) const { return IsNumber() ? static_cast<int>(std::get<double>(data)) : fallback; }
  const std::string& AsString() const {
    static const std::string kEmpty;
    return IsString() ? std::get<std::string>(data) : kEmpty;
  }
  const Array* AsArray() const { return std::get_if<Array>(&data); }
  const Object* AsObject() const { return std::get_if<Object>(&data); }

  const Value* Get(std::string_view key) const {
    const auto* obj = AsObject();
    if (!obj) return nullptr;
    const auto it = obj->find(key);
    return it == obj->end() ? nullptr : &it->second;
  }

  std::string GetString(std::string_view key, std::string_view fallback = "") const {
    const auto* value = Get(key);
    return value && value->IsString() ? value->AsString() : std::string(fallback);
  }
};

namespace detail {
inline void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0x10FFFF) {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

class Parser {
 public:
  explicit Parser(std::string_view input) : input_(input) {}
  std::optional<Value> ParseAll() {
    SkipWs();
    auto value = ParseValue(0);
    if (!value) return std::nullopt;
    SkipWs();
    if (pos_ != input_.size()) return std::nullopt;
    return value;
  }

 private:
  static constexpr int kMaxDepth = 64;
  void SkipWs() {
    while (pos_ < input_.size()) {
      const char c = input_[pos_];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
      else break;
    }
  }
  bool Consume(std::string_view lit) {
    if (input_.substr(pos_).starts_with(lit)) { pos_ += lit.size(); return true; }
    return false;
  }
  std::optional<uint32_t> ParseHex4() {
    if (pos_ + 4 > input_.size()) return std::nullopt;
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = input_[pos_++];
      value <<= 4;
      if (c >= '0' && c <= '9') value |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') value |= static_cast<uint32_t>(10 + c - 'a');
      else if (c >= 'A' && c <= 'F') value |= static_cast<uint32_t>(10 + c - 'A');
      else return std::nullopt;
    }
    return value;
  }
  std::optional<std::string> ParseString() {
    if (pos_ >= input_.size() || input_[pos_] != '"') return std::nullopt;
    ++pos_;
    std::string out;
    while (pos_ < input_.size()) {
      const unsigned char c = static_cast<unsigned char>(input_[pos_++]);
      if (c == '"') return out;
      if (c < 0x20) return std::nullopt;
      if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
      if (pos_ >= input_.size()) return std::nullopt;
      const char esc = input_[pos_++];
      switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          auto first = ParseHex4();
          if (!first) return std::nullopt;
          uint32_t cp = *first;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (!Consume("\\u")) return std::nullopt;
            auto second = ParseHex4();
            if (!second || *second < 0xDC00 || *second > 0xDFFF) return std::nullopt;
            cp = 0x10000 + (((cp - 0xD800) << 10) | (*second - 0xDC00));
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return std::nullopt;
          }
          AppendUtf8(out, cp);
          break;
        }
        default: return std::nullopt;
      }
    }
    return std::nullopt;
  }
  std::optional<Value> ParseNumber() {
    const size_t start = pos_;
    if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
    if (pos_ >= input_.size()) return std::nullopt;
    if (input_[pos_] == '0') {
      ++pos_;
    } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
      while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
    } else {
      return std::nullopt;
    }
    if (pos_ < input_.size() && input_[pos_] == '.') {
      ++pos_;
      if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') return std::nullopt;
      while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
    }
    if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
      if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') return std::nullopt;
      while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') ++pos_;
    }
    double number = 0.0;
    const auto [ptr, ec] = std::from_chars(input_.data() + start, input_.data() + pos_, number);
    if (ec != std::errc{} || ptr != input_.data() + pos_ || !std::isfinite(number)) return std::nullopt;
    return Value(number);
  }
  std::optional<Value> ParseValue(int depth) {
    if (depth > kMaxDepth || pos_ >= input_.size()) return std::nullopt;
    const char c = input_[pos_];
    if (c == 'n') return Consume("null") ? std::optional<Value>(Value(nullptr)) : std::nullopt;
    if (c == 't') return Consume("true") ? std::optional<Value>(Value(true)) : std::nullopt;
    if (c == 'f') return Consume("false") ? std::optional<Value>(Value(false)) : std::nullopt;
    if (c == '"') {
      auto str = ParseString();
      return str ? std::optional<Value>(Value(std::move(*str))) : std::nullopt;
    }
    if (c == '[') {
      ++pos_;
      Array array;
      SkipWs();
      if (pos_ < input_.size() && input_[pos_] == ']') { ++pos_; return Value(std::move(array)); }
      while (true) {
        SkipWs();
        auto item = ParseValue(depth + 1);
        if (!item) return std::nullopt;
        array.push_back(std::move(*item));
        SkipWs();
        if (pos_ >= input_.size()) return std::nullopt;
        if (input_[pos_] == ']') { ++pos_; return Value(std::move(array)); }
        if (input_[pos_] != ',') return std::nullopt;
        ++pos_;
      }
    }
    if (c == '{') {
      ++pos_;
      Object object;
      SkipWs();
      if (pos_ < input_.size() && input_[pos_] == '}') { ++pos_; return Value(std::move(object)); }
      while (true) {
        SkipWs();
        auto key = ParseString();
        if (!key) return std::nullopt;
        SkipWs();
        if (pos_ >= input_.size() || input_[pos_] != ':') return std::nullopt;
        ++pos_;
        SkipWs();
        auto item = ParseValue(depth + 1);
        if (!item) return std::nullopt;
        object[std::move(*key)] = std::move(*item);
        SkipWs();
        if (pos_ >= input_.size()) return std::nullopt;
        if (input_[pos_] == '}') { ++pos_; return Value(std::move(object)); }
        if (input_[pos_] != ',') return std::nullopt;
        ++pos_;
      }
    }
    if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
    return std::nullopt;
  }
  std::string_view input_;
  size_t pos_ = 0;
};

inline void WriteEscaped(std::string& out, std::string_view text) {
  out.push_back('"');
  for (const unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          constexpr char kHex[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(kHex[(c >> 4) & 0xF]);
          out.push_back(kHex[c & 0xF]);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

inline void Serialize(std::string& out, const Value& value) {
  if (value.IsNull()) {
    out += "null";
  } else if (value.IsBool()) {
    out += value.AsBool() ? "true" : "false";
  } else if (value.IsNumber()) {
    const double number = value.AsNumber();
    if (!std::isfinite(number)) { out += "null"; return; }
    if (std::floor(number) == number && number >= -9007199254740991.0 && number <= 9007199254740991.0) {
      out += std::to_string(static_cast<int64_t>(number));
    } else {
      char buffer[64]{};
      const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), number);
      if (ec == std::errc{}) out.append(buffer, ptr);
      else out += "0";
    }
  } else if (value.IsString()) {
    WriteEscaped(out, value.AsString());
  } else if (const auto* array = value.AsArray()) {
    out.push_back('[');
    for (size_t i = 0; i < array->size(); ++i) {
      if (i > 0) out.push_back(',');
      Serialize(out, (*array)[i]);
    }
    out.push_back(']');
  } else if (const auto* object = value.AsObject()) {
    out.push_back('{');
    bool first = true;
    for (const auto& [key, item] : *object) {
      if (!first) out.push_back(',');
      first = false;
      WriteEscaped(out, key);
      out.push_back(':');
      Serialize(out, item);
    }
    out.push_back('}');
  }
}
}  // namespace detail

inline std::optional<Value> Parse(std::string_view input) { return detail::Parser(input).ParseAll(); }
inline std::string Dump(const Value& value) {
  std::string out;
  detail::Serialize(out, value);
  return out;
}

}  // namespace gamemate::json
