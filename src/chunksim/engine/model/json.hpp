// JSON in and out, byte for byte what Python's `json` reads and writes.
//
// Every file under `cache/` is written by one and read by the other for as
// long as both exist, and `--export-json` is compared as text, so the output
// follows `json.dumps`: ASCII only with surrogate pairs, `repr` floats, keys
// sorted by code point. A bad file is reported in the words `json.loads` used,
// because those reach a user through `CacheMissError`.
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>

#include "model/value.hpp"

namespace chunksim::json {

// `JSONDecodeError`, its message included.
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// `json.loads(text)`, its containers owned by `arena`.
Value parse(std::string_view text, Arena& arena);

struct Format {
  int indent = 0;  // 0 is one line, `", "` and `": "` between parts
  bool sort_keys = false;
};
// `json.dumps(value, ...)`.
std::string dump(const Value& value, Format format = {});
void dump(std::string& out, const Value& value, Format format);
// One string, quoted and escaped.
void quote(std::string& out, std::string_view text);

}  // namespace chunksim::json
