#define PCRE2_CODE_UNIT_WIDTH 8
#include "remote/text.hpp"

#include <pcre2.h>

#include <algorithm>
#include <stdexcept>

#include "model/pycompat.hpp"

namespace chunksim::text {
namespace {

const pcre2_code* code_of(const std::shared_ptr<void>& code) { return static_cast<const pcre2_code*>(code.get()); }
PCRE2_SPTR units(std::string_view text) { return reinterpret_cast<PCRE2_SPTR>(text.data()); }

[[noreturn]] void refuse(int code, std::string_view about) {
  PCRE2_UCHAR message[160];
  pcre2_get_error_message(code, message, sizeof message);
  throw std::runtime_error("pattern " + std::string(about) + ": " + reinterpret_cast<const char*>(message));
}

std::string utf8(std::uint32_t code) {
  std::string out;
  if (code < 0x80) return std::string(1, static_cast<char>(code));
  const int extra = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
  static constexpr int kLead[] = {0, 0xC0, 0xE0, 0xF0};
  out += static_cast<char>(kLead[extra] | (code >> (6 * extra)));
  for (int at = extra - 1; at >= 0; --at) out += static_cast<char>(0x80 | ((code >> (6 * at)) & 0x3F));
  return out;
}

}  // namespace

Regex::Regex(std::string_view pattern, unsigned flags) {
  std::uint32_t options = PCRE2_UTF | PCRE2_UCP | PCRE2_MATCH_INVALID_UTF;
  if (flags & kIgnoreCase) options |= PCRE2_CASELESS;
  if (flags & kDotAll) options |= PCRE2_DOTALL;
  if (flags & kMultiline) options |= PCRE2_MULTILINE;
  // `.` and `$` know one line ending, as Python's do, whatever the library was built to think.
  const std::unique_ptr<pcre2_compile_context, decltype(&pcre2_compile_context_free)> context(
      pcre2_compile_context_create(nullptr), &pcre2_compile_context_free);
  pcre2_set_newline(context.get(), PCRE2_NEWLINE_LF);
  int error = 0;
  PCRE2_SIZE at = 0;
  pcre2_code* code = pcre2_compile(units(pattern), pattern.size(), options, &error, &at, context.get());
  if (code == nullptr) refuse(error, pattern);
  pcre2_jit_compile(code, PCRE2_JIT_COMPLETE);  // where there is none, matching interprets
  code_ = std::shared_ptr<void>(code, [](void* held) { pcre2_code_free(static_cast<pcre2_code*>(held)); });
}

std::optional<Match> Regex::run(std::string_view text, std::size_t from, unsigned options) const {
  if (text.data() == nullptr) text = "";
  const std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> data(
      pcre2_match_data_create_from_pattern(code_of(code_), nullptr), &pcre2_match_data_free);
  const int found = pcre2_match(code_of(code_), units(text), text.size(), from, options, data.get(), nullptr);
  if (found == PCRE2_ERROR_NOMATCH) return std::nullopt;
  if (found < 0) refuse(found, "failed to run");
  Match out;
  out.text_ = text;
  const PCRE2_SIZE* spans = pcre2_get_ovector_pointer(data.get());
  const std::uint32_t groups = pcre2_get_ovector_count(data.get());
  for (std::uint32_t group = 0; group < groups; ++group)
    if (group < static_cast<std::uint32_t>(found) && spans[2 * group] != PCRE2_UNSET)
      out.spans_.emplace_back(spans[2 * group], spans[2 * group + 1]);
    else
      out.spans_.emplace_back(std::string_view::npos, 0);
  return out;
}

std::optional<Match> Regex::match(std::string_view text) const { return run(text, 0, PCRE2_ANCHORED); }

std::vector<Match> Regex::all(std::string_view text) const {
  std::vector<Match> out;
  std::size_t at = 0;
  unsigned options = 0;
  while (at <= text.size()) {
    auto found = run(text, at, options);
    if (!found) break;
    // An empty match is taken once, and then only something longer from there on.
    options = found->start() == found->end() ? PCRE2_NOTEMPTY_ATSTART : 0;
    at = found->end();
    out.push_back(std::move(*found));
  }
  return out;
}

std::string Regex::sub(std::string_view text, std::string_view with) const {
  return sub_with(text, [with](const Match&) { return with; });
}

std::vector<std::string_view> Regex::split(std::string_view text) const {
  std::vector<std::string_view> out;
  std::size_t at = 0;
  for (const Match& found : all(text)) {
    out.push_back(text.substr(at, found.start() - at));
    at = found.end();
  }
  out.push_back(text.substr(at));
  return out;
}

std::string escape(std::string_view literal) {
  std::string out;
  for (const char c : literal) {
    if (std::string_view("()[]{}?*+-|^$\\.&~# \t\n\r\v\f").contains(c)) out += '\\';
    out += c;
  }
  return out;
}

std::vector<std::string_view> split(std::string_view text, std::string_view separator) {
  std::vector<std::string_view> out;
  std::size_t at = 0;
  for (std::size_t next; (next = text.find(separator, at)) != std::string_view::npos; at = next + separator.size())
    out.push_back(text.substr(at, next - at));
  out.push_back(text.substr(at));
  return out;
}

std::vector<std::string_view> splitlines(std::string_view text) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  for (std::size_t at = 0; at < text.size();) {
    const char c = text[at];
    std::size_t length = 0;
    if (c == '\r') length = text.substr(at + 1).starts_with('\n') ? 2 : 1;
    else if ((c >= '\n' && c <= '\f') || (c >= '\x1c' && c <= '\x1e')) length = 1;
    else if (text.substr(at).starts_with("\xC2\x85")) length = 2;
    else if (text.substr(at).starts_with("\xE2\x80\xA8") || text.substr(at).starts_with("\xE2\x80\xA9")) length = 3;
    if (length == 0) {
      ++at;
      continue;
    }
    out.push_back(text.substr(start, at - start));
    start = at += length;
  }
  if (start < text.size()) out.push_back(text.substr(start));
  return out;
}

std::optional<std::pair<std::string_view, std::string_view>> partition(std::string_view text, char separator) {
  const std::size_t at = text.find(separator);
  if (at == std::string_view::npos) return std::nullopt;
  return std::pair{text.substr(0, at), text.substr(at + 1)};
}

std::string_view lstrip(std::string_view text) {
  const std::string_view all = py::strip(text);
  return all.empty() ? all : text.substr(static_cast<std::size_t>(all.data() - text.data()));
}
std::string_view lstrip(std::string_view text, char what) {
  while (text.starts_with(what)) text.remove_prefix(1);
  return text;
}
std::string_view rstrip(std::string_view text, char what) {
  while (text.ends_with(what)) text.remove_suffix(1);
  return text;
}
bool is_digits(std::string_view text) {
  return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}
bool is_file(std::string_view target) {
  const std::string name = py::lower(target);
  return name.starts_with("file:") || name.starts_with("image:");
}

std::optional<double> grouped(std::string_view text) { return py::parse_float(py::replace_all(text, ",", "")); }
double must(std::string_view text) {
  if (const auto found = grouped(text)) return *found;
  throw std::runtime_error("could not convert string to float: " + py::repr(text));
}
std::optional<double> loose_number(const Value* value) {
  if (value == nullptr) return std::nullopt;
  if (value->is_strict_num()) return value->num();
  return value->is_str() ? grouped(str(value->s)) : std::nullopt;
}

std::string field(const Fields& fields, std::string_view key) {
  const auto found = fields.find(key);
  return found == fields.end() ? std::string() : found->second;
}
const std::string& needed(const Fields& fields, std::string_view key) {
  const auto found = fields.find(key);
  if (found == fields.end()) throw std::runtime_error("a wiki row carries no " + py::repr(key));
  return found->second;
}

Fields arguments(std::string_view body) {
  Fields out;
  for (const std::string_view part : split(body, "|"))
    if (const auto pair = partition(part, '=')) out[std::string(py::strip(pair->first))] = py::strip(pair->second);
  return out;
}
int whole(std::string_view digits) { return static_cast<int>(must(digits)); }

// **Numeric references and the names an item's title could plausibly hold**, not HTML5's 2,231:
// an unknown one is left as it was written, which is also what Python does with a name it does
// not know. The pages read today carry `&#39;` and nothing else.
std::string unescape_html(std::string_view text) {
  static const Regex reference("&(?:#(\\d{1,7})|#[xX]([0-9a-fA-F]{1,6})|(amp|lt|gt|quot|apos|nbsp|ndash|mdash|lsquo|rsquo));");
  static const std::map<std::string_view, std::uint32_t> names = {
      {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0},
      {"ndash", 0x2013}, {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019}};
  return reference.sub_with(text, [](const Match& found) {
    if (found.has(3)) return utf8(names.at(found[3]));
    const auto code = static_cast<std::uint32_t>(std::stoul(std::string(found.has(1) ? found[1] : found[2]), nullptr, found.has(1) ? 10 : 16));
    return code == 0 || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000) ? std::string("\xEF\xBF\xBD") : utf8(code);
  });
}

std::string repr(const Value& value) {
  switch (value.type) {
    case Value::Type::Null: return "None";
    case Value::Type::Bool: return value.b ? "True" : "False";
    case Value::Type::Int: return std::to_string(value.i);
    case Value::Type::Float: return py::repr(value.f);
    case Value::Type::Str: return py::repr(std::string_view(str(value.s)));
    case Value::Type::List: {
      std::string out = "[";
      for (const Value& item : *value.list) (out += out.size() > 1 ? ", " : "") += repr(item);
      return out + "]";
    }
    case Value::Type::Dict: break;
  }
  std::string out = "{";
  for (const auto& [key, item] : *value.dict) (((out += out.size() > 1 ? ", " : "") += py::repr(std::string_view(str(key)))) += ": ") += repr(item);
  return out + "}";
}

}  // namespace chunksim::text
