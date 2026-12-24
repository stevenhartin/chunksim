// Decode source-chunk's Firebase-safe string encoding.
//
// Object/array keys and values in the raw map payload are passed through
// `encodeRFC5987ValueChars`/`encodeObject` (index.js) before being written to
// Firebase, so nested payloads read back encoded: `.` `#` `/` `'` `,` `+` `!`
// become sentinel tokens (`%2E`, `%2F`, ...), the result is percent-encoded and
// `%` is rewritten to `-_-` (Firebase keys can't contain `.`, `#`, `$`, `[`, `]`,
// or `/`), purely-numeric keys gain a `*fb*_` prefix (Firebase would otherwise
// treat them as array indices), and task names are interned to `t_N` ids via
// `tasksMap.json`. This module ports the inverse, `decodeQueryParam` and
// `decodeObject`.
//
// Upstream additionally runs decoded strings through `DOMPurify.sanitize` to
// strip HTML before they reach the DOM. That defence has no purpose here — this
// data is never rendered as HTML — so it's omitted.
#pragma once
#include <optional>
#include <string>

#include "model/value.hpp"

namespace chunksim::firebase {

std::string decode_string(std::string_view text);
std::string encode_string(std::string_view text);
std::string encode_key(std::string_view key);

// `t_N` ids to the names they stand for: `reverse_tasks_map`.
OMap<Sym> reverse_tasks_map(const Dict& tasks_map);

// Every key and string decoded. With a map, an id it does not hold drops its
// entry; with none, ids are left as they are.
Value decode_payload(const Value& payload, const OMap<Sym>* tasks_map, Arena& arena);
const Dict& decode_payload(const Dict& payload, Arena& arena);
// The two-level form, whose categories are never ids.
const Dict& decode_challenge_keyed(const Dict& payload, const OMap<Sym>* tasks_map, Arena& arena);

}  // namespace chunksim::firebase
