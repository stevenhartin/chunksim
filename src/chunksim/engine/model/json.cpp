#include "model/json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

#include "model/pycompat.hpp"

namespace chunksim::json {
namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

void utf8(std::string& out, std::uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

class Parser {
 public:
  Parser(std::string_view text, Arena& arena) : text_(text), arena_(arena) {}

  Value document() {
    if (text_.starts_with("\xEF\xBB\xBF")) fail("Unexpected UTF-8 BOM (decode using utf-8-sig)", 0);
    skip();
    const Value found = value();
    skip();
    if (at_ != text_.size()) fail("Extra data", at_);
    return found;
  }

 private:
  // Positions are counted in characters, as Python counts them.
  [[noreturn]] void fail(std::string_view what, std::size_t where) const {
    const auto characters = [](std::string_view part) {
      return std::ranges::count_if(part, [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
    };
    where = std::min(where, text_.size());
    const std::string_view before = text_.substr(0, where);
    const std::size_t line_start = before.rfind('\n') == std::string_view::npos ? 0 : before.rfind('\n') + 1;
    throw Error(std::string(what) + ": line " + std::to_string(std::ranges::count(before, '\n') + 1) + " column " +
                std::to_string(characters(before.substr(line_start)) + 1) + " (char " + std::to_string(characters(before)) + ")");
  }

  char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }
  void skip() {
    while (at_ < text_.size() && is_space(text_[at_])) ++at_;
  }
  bool word(std::string_view expected) {
    if (!text_.substr(at_).starts_with(expected)) return false;
    at_ += expected.size();
    return true;
  }

  Value value() {
    switch (peek()) {
      case '"': return Value::string(string());
      case '{': return object();
      case '[': return array();
      case 'n': if (word("null")) return {}; break;
      case 't': if (word("true")) return Value::boolean(true); break;
      case 'f': if (word("false")) return Value::boolean(false); break;
      case 'N': if (word("NaN")) return Value::real(std::numeric_limits<double>::quiet_NaN()); break;
      case 'I': if (word("Infinity")) return Value::real(std::numeric_limits<double>::infinity()); break;
      case '-': if (word("-Infinity")) return Value::real(-std::numeric_limits<double>::infinity()); return number();
      default: if (is_digit(peek())) return number();
    }
    fail("Expecting value", at_);
  }

  Value number() {
    const std::size_t start = at_;
    std::size_t at = at_ + (text_[at_] == '-');
    if (at >= text_.size() || !is_digit(text_[at])) fail("Expecting value", start);
    if (text_[at] == '0') ++at;
    else while (at < text_.size() && is_digit(text_[at])) ++at;
    bool whole = true;
    if (at + 1 < text_.size() && text_[at] == '.' && is_digit(text_[at + 1])) {
      whole = false;
      for (++at; at < text_.size() && is_digit(text_[at]);) ++at;
    }
    if (at < text_.size() && (text_[at] == 'e' || text_[at] == 'E')) {
      std::size_t power = at + 1;
      if (power < text_.size() && (text_[power] == '+' || text_[power] == '-')) ++power;
      if (power < text_.size() && is_digit(text_[power])) {
        whole = false;
        for (at = power; at < text_.size() && is_digit(text_[at]);) ++at;
      }
    }
    const char *first = text_.data() + start, *last = text_.data() + at;
    at_ = at;
    if (whole) {
      std::int64_t held = 0;
      if (std::from_chars(first, last, held).ec == std::errc()) return Value::integer(held);
      // Python would carry on exactly; nothing here holds an integer this big.
      throw Error("an integer is too large to hold: " + std::string(first, last));
    }
    return Value::real(*py::parse_float({first, last}));
  }

  std::uint32_t hex4(std::size_t escape) {
    std::uint32_t found = 0;
    const char *first = text_.data() + at_, *last = first + 4;
    if (at_ + 4 > text_.size() || std::from_chars(first, last, found, 16).ptr != last) fail("Invalid \\uXXXX escape", escape);
    at_ += 4;
    return found;
  }

  Sym string() {
    const std::size_t begin = at_++;
    const std::size_t start = at_;
    while (at_ < text_.size() && text_[at_] != '"' && text_[at_] != '\\' && static_cast<unsigned char>(text_[at_]) >= 0x20) ++at_;
    if (peek() == '"' && at_ < text_.size()) return intern(text_.substr(start, at_++ - start));  // nothing to unescape
    std::string& out = scratch_;
    out.assign(text_.substr(start, at_ - start));
    while (true) {
      if (at_ >= text_.size()) fail("Unterminated string starting at", begin);
      const char c = text_[at_];
      if (c == '"') {
        ++at_;
        return intern(out);
      }
      if (static_cast<unsigned char>(c) < 0x20) fail("Invalid control character at", at_);
      ++at_;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (at_ >= text_.size()) fail("Unterminated string starting at", begin);
      const char escaped = text_[at_++];
      switch (escaped) {
        case '"': case '\\': case '/': out += escaped; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          std::uint32_t c1 = hex4(at_ - 1);
          if (c1 >= 0xD800 && c1 < 0xDC00 && text_.substr(at_).starts_with("\\u")) {
            const std::size_t back = at_;
            at_ += 2;
            const std::uint32_t c2 = hex4(at_ - 1);
            if (c2 >= 0xDC00 && c2 < 0xE000) c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
            else at_ = back;
          }
          utf8(out, c1);
          break;
        }
        default: fail("Invalid \\escape", at_ - 2);
      }
    }
  }

  Value object() {
    Dict* held = arena_.dict();
    ++at_;
    skip();
    if (peek() == '}') {
      ++at_;
      return Value::of(held);
    }
    while (true) {
      if (peek() != '"') fail("Expecting property name enclosed in double quotes", at_);
      const Sym key = string();
      skip();
      if (peek() != ':') fail("Expecting ':' delimiter", at_);
      ++at_;
      skip();
      const Value found = value();  // before the key: the dict may not move under it
      (*held)[key] = found;
      skip();
      if (peek() == '}') {
        ++at_;
        return Value::of(held);
      }
      if (peek() != ',') fail("Expecting ',' delimiter", at_);
      const std::size_t comma = at_++;
      skip();
      if (peek() == '}') fail("Illegal trailing comma before end of object", comma);
    }
  }

  Value array() {
    List* held = arena_.list();
    ++at_;
    skip();
    if (peek() == ']') {
      ++at_;
      return Value::of(held);
    }
    while (true) {
      held->push_back(value());
      skip();
      if (peek() == ']') {
        ++at_;
        return Value::of(held);
      }
      if (peek() != ',') fail("Expecting ',' delimiter", at_);
      const std::size_t comma = at_++;
      skip();
      if (peek() == ']') fail("Illegal trailing comma before end of array", comma);
    }
  }

  std::string_view text_;
  Arena& arena_;
  std::size_t at_ = 0;
  std::string scratch_;
};

void newline(std::string& out, const Format& format, int depth) {
  out += '\n';
  out.append(static_cast<std::size_t>(format.indent) * static_cast<std::size_t>(depth), ' ');
}

void write(std::string& out, const Value& value, const Format& format, int depth) {
  // One container's entries, however they are spelled.
  const auto each = [&](char open, char close, const auto& entries, auto&& entry) {
    if (entries.empty()) {
      out += open;
      out += close;
      return;
    }
    out += open;
    bool first = true;
    for (const auto& item : entries) {
      if (!first) out += format.indent > 0 ? "," : ", ";
      first = false;
      if (format.indent > 0) newline(out, format, depth + 1);
      entry(item);
    }
    if (format.indent > 0) newline(out, format, depth);
    out += close;
  };
  switch (value.type) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += value.b ? "true" : "false"; break;
    case Value::Type::Int: {
      char digits[24];
      out.append(digits, std::to_chars(digits, digits + sizeof digits, value.i).ptr);
      break;
    }
    case Value::Type::Float:
      if (std::isnan(value.f)) out += "NaN";
      else if (std::isinf(value.f)) out += value.f > 0 ? "Infinity" : "-Infinity";
      else out += py::repr(value.f);
      break;
    case Value::Type::Str: quote(out, str(value.s)); break;
    case Value::Type::List: each('[', ']', *value.list, [&](const Value& item) { write(out, item, format, depth + 1); }); break;
    case Value::Type::Dict: {
      const auto entry = [&](Sym key, const Value& item) {
        quote(out, str(key));
        out += ": ";
        write(out, item, format, depth + 1);
      };
      if (!format.sort_keys) {
        each('{', '}', *value.dict, [&](const Dict::Entry& item) { entry(item.first, item.second); });
        break;
      }
      std::vector<const Dict::Entry*> sorted;
      sorted.reserve(value.dict->size());
      for (const Dict::Entry& item : *value.dict) sorted.push_back(&item);
      std::ranges::sort(sorted, {}, [](const Dict::Entry* item) -> const std::string& { return str(item->first); });
      each('{', '}', sorted, [&](const Dict::Entry* item) { entry(item->first, item->second); });
      break;
    }
  }
}

}  // namespace

Value parse(std::string_view text, Arena& arena) { return Parser(text, arena).document(); }

void quote(std::string& out, std::string_view text) {
  static constexpr char kHex[] = "0123456789abcdef";
  const auto unit = [&](std::uint32_t c) {
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out += kHex[(c >> shift) & 15];
  };
  out += '"';
  for (std::size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c >= 0x80) {
      const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
      std::uint32_t code = c & (0x3Fu >> more);
      for (int k = 1; k <= more && i + static_cast<std::size_t>(k) < text.size(); ++k)
        code = code << 6 | (static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) & 0x3Fu);
      i += static_cast<std::size_t>(more) + 1;
      if (code >= 0x10000) {
        unit(0xD800 + ((code - 0x10000) >> 10));
        unit(0xDC00 + ((code - 0x10000) & 0x3FF));
      } else {
        unit(code);
      }
      continue;
    }
    ++i;
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20 || c == 0x7F) unit(c);
        else out += static_cast<char>(c);
    }
  }
  out += '"';
}

void dump(std::string& out, const Value& value, Format format) { write(out, value, format, 0); }
std::string dump(const Value& value, Format format) {
  std::string out;
  write(out, value, format, 0);
  return out;
}

}  // namespace chunksim::json
