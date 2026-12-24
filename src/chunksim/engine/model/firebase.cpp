#include "model/firebase.hpp"

#include "model/pycompat.hpp"

namespace chunksim::firebase {
namespace {

constexpr std::pair<std::string_view, std::string_view> kSentinels[] = {
    {"%2E", "."}, {"%2F", "#"}, {"%2G", "/"}, {"%2H", "'"},
    {"-2H", "'"}, {"%2I", ","}, {"%2J", "+"}, {"%2Q", "!"}};
constexpr std::string_view kNumericKey = "*fb*_";

std::string sentinels(std::string text) {
  for (const auto& [token, replacement] : kSentinels)
    if (text.find(token) != std::string::npos) text = py::replace_all(text, token, replacement);
  return text;
}
bool alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// `urllib.parse.unquote`: `%XX` to bytes, then UTF-8 with replacement.
std::string unquote(std::string_view text) {
  if (text.find('%') == std::string_view::npos) return std::string(text);
  std::string bytes;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
      bytes += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
      i += 2;
    } else {
      bytes += text[i];
    }
  }
  return py::utf8_replace(bytes);
}

std::optional<Sym> decode_text(Sym raw, const OMap<Sym>* tasks_map) {
  if (tasks_map != nullptr && str(raw).find("t_") != std::string::npos) {
    const Sym* resolved = tasks_map->find(raw);
    if (resolved == nullptr) return std::nullopt;
    raw = *resolved;
  }
  const std::string& text = str(raw);
  if (text.find('%') == std::string::npos && text.find('-') == std::string::npos) return raw;
  return intern(decode_string(text));
}
std::optional<Sym> decode_key(Sym raw, const OMap<Sym>* tasks_map) {
  const std::optional<Sym> key = decode_text(raw, tasks_map);
  if (!key) return key;
  const std::string& text = str(*key);
  const std::size_t at = text.find(kNumericKey);
  return at == std::string::npos ? key : intern(std::string_view(text).substr(at + kNumericKey.size()));
}

}  // namespace

std::string decode_string(std::string_view text) {
  std::string out = sentinels(py::replace_all(py::replace_all(text, "-_-", "%"), "%25", "%"));
  // `%(?![0-9a-zA-Z][0-9a-zA-Z]+)`: a percent that starts no escape.
  std::string escaped;
  for (std::size_t i = 0; i < out.size(); ++i) {
    escaped += out[i];
    if (out[i] == '%' && !(i + 2 < out.size() && alnum(out[i + 1]) && alnum(out[i + 2]))) escaped += "25";
  }
  return sentinels(unquote(escaped));
}

std::string encode_string(std::string_view text) {
  std::string out = py::replace_all(text, "%", "-_-");
  for (const auto& [token, character] : kSentinels)
    if (token.starts_with('%')) out = py::replace_all(out, character, token);
  return out;
}

std::string encode_key(std::string_view key) {
  const bool digits = !key.empty() && key.find_first_not_of("0123456789") == std::string_view::npos;
  return encode_string(digits ? std::string(kNumericKey) + std::string(key) : std::string(key));
}

OMap<Sym> reverse_tasks_map(const Dict& tasks_map) {
  OMap<Sym> out;
  out.reserve(tasks_map.size());
  for (const auto& [name, id] : tasks_map)
    if (id.is_str()) out[id.s] = name;
  return out;
}

Value decode_payload(const Value& payload, const OMap<Sym>* tasks_map, Arena& arena) {
  switch (payload.type) {
    case Value::Type::Str: return Value::string(*decode_text(payload.s, nullptr));
    case Value::Type::List: {
      List* out = arena.list();
      for (const Value& item : *payload.list) out->push_back(decode_payload(item, tasks_map, arena));
      return Value::of(out);
    }
    case Value::Type::Dict: {
      Dict* out = arena.dict();
      for (const auto& [raw, value] : *payload.dict) {
        const std::optional<Sym> key = decode_key(raw, tasks_map);
        if (!key) continue;
        if (value.is_str()) {
          if (const auto text = decode_text(value.s, tasks_map)) (*out)[*key] = Value::string(*text);
        } else {
          (*out)[*key] = decode_payload(value, tasks_map, arena);
        }
      }
      return Value::of(out);
    }
    default: return payload;
  }
}

const Dict& decode_payload(const Dict& payload, Arena& arena) {
  return *decode_payload(Value::of(&payload), nullptr, arena).dict;
}

const Dict& decode_challenge_keyed(const Dict& payload, const OMap<Sym>* tasks_map, Arena& arena) {
  Dict* out = arena.dict();
  for (const auto& [raw, entries] : payload)
    if (entries.as_dict() != nullptr) (*out)[*decode_key(raw, nullptr)] = decode_payload(entries, tasks_map, arena);
  return *out;
}

}  // namespace chunksim::firebase
