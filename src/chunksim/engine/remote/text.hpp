#pragma once
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/value.hpp"

// Regular expressions and the string calls the wikitext parsers are written in.
//
// **The patterns are Python's, unchanged**, so a parser can be read against the
// page it was written for rather than translated: PCRE2 in its Unicode mode
// agrees with `re` on every construct used here - lookaround, backreferences,
// lazy quantifiers, `\w` over letters rather than bytes. `\Z` is the exception,
// which PCRE2 spells `\z`.
namespace chunksim::text {

class Match {
 public:
  // A group's text; empty where it took no part, which `has` tells apart.
  std::string_view operator[](std::size_t group) const {
    return has(group) ? text_.substr(spans_[group].first, spans_[group].second - spans_[group].first) : std::string_view{};
  }
  bool has(std::size_t group) const { return group < spans_.size() && spans_[group].first != std::string_view::npos; }
  std::size_t start() const { return spans_[0].first; }
  std::size_t end() const { return spans_[0].second; }

 private:
  friend class Regex;
  std::string_view text_;
  std::vector<std::pair<std::size_t, std::size_t>> spans_;
};

enum Flags : unsigned { kNone = 0, kIgnoreCase = 1, kDotAll = 2, kMultiline = 4 };

class Regex {
 public:
  explicit Regex(std::string_view pattern, unsigned flags = kNone);
  std::optional<Match> search(std::string_view text, std::size_t from = 0) const { return run(text, from, 0); }
  std::optional<Match> match(std::string_view text) const;  // at the start only
  std::vector<Match> all(std::string_view text) const;      // `finditer`
  std::string sub(std::string_view text, std::string_view with) const;  // `with` is taken literally
  template <class Replace>
  std::string sub_with(std::string_view text, Replace&& replace) const {
    std::string out;
    std::size_t at = 0;
    for (const Match& found : all(text)) {
      (out += text.substr(at, found.start() - at)) += replace(found);
      at = found.end();
    }
    return out += text.substr(at);
  }
  std::vector<std::string_view> split(std::string_view text) const;

 private:
  std::optional<Match> run(std::string_view text, std::size_t from, unsigned options) const;
  std::shared_ptr<void> code_;
};

std::string escape(std::string_view literal);  // `re.escape`

std::vector<std::string_view> split(std::string_view text, std::string_view separator);
std::vector<std::string_view> splitlines(std::string_view text);
// `key=value` around the first separator; nothing where there is none.
std::optional<std::pair<std::string_view, std::string_view>> partition(std::string_view text, char separator);
std::string_view lstrip(std::string_view text);
std::string_view lstrip(std::string_view text, char what);
std::string_view rstrip(std::string_view text, char what);
bool is_digits(std::string_view text);  // `str.isdigit`, over ASCII
bool is_file(std::string_view target);  // a `File:`/`Image:` link rather than an article

// `float(text.replace(",", ""))`, and the same where a failure means the page has changed shape.
std::optional<double> grouped(std::string_view text);
double must(std::string_view text);
std::optional<double> loose_number(const Value* value);  // a number, or a string holding one

using Fields = std::map<std::string, std::string, std::less<>>;
std::string field(const Fields& fields, std::string_view key);  // empty where absent
const std::string& needed(const Fields& fields, std::string_view key);  // throws where absent
Fields arguments(std::string_view body);  // a line template's named arguments, the last of a repeated name winning
int whole(std::string_view digits);

std::string unescape_html(std::string_view text);
std::string repr(const Value& value);  // Python's, for a JSON value

}  // namespace chunksim::text
