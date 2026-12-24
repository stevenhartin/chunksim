#include "store/cache.hpp"
#include "store/build_info.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>

#include "model/build.hpp"
#include "model/json.hpp"
#include "model/pycompat.hpp"
#include "model/sha256.hpp"
#include "model/summary.hpp"
#include "remote/api.hpp"

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <pwd.h>
#include <unistd.h>
#endif

namespace chunksim::cache {
namespace {

constexpr const char* kCacheDir = "cache";
constexpr const char* kRunPrefix = "run-";
constexpr const char* kCacheEnv = "CHUNKSIM_CACHE";
constexpr const char* kChunkinfoEnv = "CHUNKSIM_CHUNKINFO";

std::string shown(std::string_view text) { return py::repr(text); }

fs::path path_of(std::string_view text) {
  return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string environment(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr ? value : "";
}

fs::path home() {
#ifdef _WIN32
  return path_of(environment("USERPROFILE"));
#else
  if (const std::string named = environment("HOME"); !named.empty()) return path_of(named);
  const passwd* entry = getpwuid(getuid());
  return entry != nullptr ? fs::path(entry->pw_dir) : fs::path("/");
#endif
}

long process_id() {
#ifdef _WIN32
  return _getpid();
#else
  return getpid();
#endif
}

bool is_file(const fs::path& path) {
  std::error_code ignored;
  return fs::is_regular_file(path, ignored);
}
bool is_dir(const fs::path& path) {
  std::error_code ignored;
  return fs::is_directory(path, ignored);
}
bool present(const fs::path& path) {
  std::error_code ignored;
  return fs::exists(path, ignored);
}

fs::path base_of(const Root& root) { return root ? *root : data_root(); }

// A directory's entries, by name.
std::vector<fs::path> entries_of(const fs::path& directory) {
  std::vector<fs::path> found;
  if (is_dir(directory))
    for (const auto& entry : fs::directory_iterator(directory)) found.push_back(entry.path());
  std::ranges::sort(found, {}, [](const fs::path& path) { return text_of(path.filename()); });
  return found;
}

// The bytes of a file, or nothing where there is no such file.
std::optional<std::string> slurp(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in || is_dir(path)) return std::nullopt;
  std::string out;
  std::error_code unknown;
  if (const auto size = fs::file_size(path, unknown); !unknown) out.resize(static_cast<std::size_t>(size));
  in.read(out.data(), static_cast<std::streamsize>(out.size()));
  out.resize(static_cast<std::size_t>(in.gcount()));
  char more[4096];
  while (in.read(more, sizeof more) || in.gcount() > 0) out.append(more, static_cast<std::size_t>(in.gcount()));
  return out;
}

// Beside the target and renamed over it, so a reader sees the old file or the
// new one. The counter is for threads, which share a process id.
fs::path replace_file(const fs::path& path, std::string_view bytes) {
  static std::atomic<unsigned> serial = 0;
  fs::create_directories(path.parent_path());
  const fs::path temp = path.parent_path() / path_of("." + text_of(path.filename()) + "." + std::to_string(process_id()) +
                                                     "-" + std::to_string(++serial) + ".tmp");
  {
    std::ofstream out(temp, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
      std::error_code ignored;
      fs::remove(temp, ignored);
      throw std::runtime_error("could not write " + text_of(path));
    }
  }
  fs::rename(temp, path);
  return path;
}

// The object in `text`, or a complaint: `wrong(what)` words it.
template <class Wrong>
Document object_in(std::string_view text, Wrong&& wrong) {
  Document out;
  Value value;
  try {
    value = json::parse(text, *out.arena);
  } catch (const json::Error& error) {
    wrong(std::string("json"), std::string(error.what()));
  }
  if (value.as_dict() == nullptr) {
    static constexpr const char* kTypes[] = {"NoneType", "bool", "int", "float", "str", "list", "dict"};
    wrong(std::string("shape"), std::string(kTypes[static_cast<std::size_t>(value.type)]));
  }
  out.data = value.dict;
  return out;
}

bool named_like(std::string_view text, auto&& allowed) { return !text.empty() && std::ranges::all_of(text, allowed); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool alnum(char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool is_run_name(std::string_view text) { return text.starts_with(kRunPrefix) && named_like(text.substr(4), digit); }

// `[0-9a-f]{16,64}\.[a-z0-9.]{1,12}`
bool is_derived_key(std::string_view key) {
  const std::size_t dot = key.find('.');
  if (dot == std::string_view::npos || dot < 16 || dot > 64) return false;
  const std::string_view suffix = key.substr(dot + 1);
  return std::ranges::all_of(key.substr(0, dot), [](char c) { return digit(c) || (c >= 'a' && c <= 'f'); }) &&
         suffix.size() <= 12 &&
         named_like(suffix, [](char c) { return digit(c) || (c >= 'a' && c <= 'z') || c == '.'; });
}

// Every run directory in `batch_dir`, in run order.
std::vector<fs::path> run_dirs(const fs::path& batch) {
  std::vector<fs::path> found;
  for (const fs::path& entry : entries_of(batch))
    if (is_run_name(text_of(entry.filename())) && is_dir(entry) && is_file(entry / kMapFile)) found.push_back(entry);
  return found;
}

// The batch directory called `name`, in whichever kind owns it.
std::optional<fs::path> find_batch(std::string_view name, const Root& root) {
  for (const char* kind : kComputedKinds)
    if (fs::path directory = kind_root(kind, root) / path_of(name); is_dir(directory)) return directory;
  return std::nullopt;
}

// Old path to new, under `cache/`. **Moving anything needs a row here**: a
// directory relocated without one reads as an empty cache, not as an error.
constexpr std::pair<const char*, const char*> kMoves[] = {
    {"sims", "maps/simulated"},
    {"chunkinfo.json", "reference/chunkinfo.json"},
    {"tasks_map.json", "reference/tasks_map.json"},
    {"wiki_rates.json", "reference/wiki_rates.json"},
    {"tile_version.json", "reference/tile_version.json"},
    {"gui-window.json", "gui/window.json"},
    {"gui-profile", "gui/profile"},
};

bool move_into(const fs::path& from, const fs::path& to) {
  if (present(to)) return false;
  std::error_code failed;
  fs::create_directories(to.parent_path());
  fs::rename(from, to, failed);
  return !failed;
}

std::optional<std::int64_t> int_or_none(const Dict& from, const char* key) {
  const Value* value = get(from, key);
  return value != nullptr && value->type == Value::Type::Int ? std::optional(value->i) : std::nullopt;
}
std::optional<std::string> str_or_none(const Dict& from, const char* key) {
  const Value* value = get(from, key);
  return value != nullptr && value->is_str() ? std::optional(str(value->s)) : std::nullopt;
}

// A `{skill: experience}` mapping, ignoring anything that is not one.
OMap<std::int64_t> experience(const Value* raw) {
  OMap<std::int64_t> found;
  if (raw != nullptr && raw->as_dict() != nullptr)
    for (const auto& [skill, value] : *raw->dict)
      if (value.is_strict_num() && value.num() >= 0) found[skill] = static_cast<std::int64_t>(value.num());
  return found;
}

fs::path sidecar(const char* directory, std::string_view map_id, const Root& root) {
  const auto [name, run] = split_map_id(map_id);
  const fs::path base = base_of(root) / kCacheDir / directory;
  return run.empty() ? base / path_of(name + ".json") : base / path_of(name) / path_of(run + ".json");
}

void remove_file(const fs::path& path) {
  std::error_code ignored;
  fs::remove(path, ignored);
}

// Drop the files that belong to a map but do not live beside it.
//
// **A name is reclaimable, so what was keyed by it has to go with it.**
// `cache/overrides/` and `cache/players/` are addressed by map id rather
// than stored in the map's own directory, so removing a batch and rolling a
// new one under the same name used to hand the new one the old one's
// corrections and the old one's linked account - a map inheriting from a map
// that no longer exists, with nothing on screen saying so.
void remove_sidecars(std::string_view map_id, const Root& root) {
  const bool run = !split_map_id(map_id).second.empty();
  for (const fs::path& path : {map_overrides_path(map_id, root), player_path(map_id, root)}) {
    remove_file(path);
    std::error_code ignored;
    if (run) fs::remove(path.parent_path(), ignored);  // only an empty one goes
    else fs::remove_all(fs::path(path).replace_extension(), ignored);
  }
}

// A checkout's own copy of a shipped file, which a developer command writes.
fs::path heuristics_file(const std::string& file, const Root& root) {
  const fs::path base = base_of(root);
  if (is_dir(base / "src" / "chunksim")) return base / "src" / "chunksim" / "heuristics" / file;
  return base / "heuristics" / file;
}
// What a reader opens. **A checkout is a closed world**: one that is missing a
// file is missing it, and is never quietly handed the installed copy.
fs::path heuristics_source(const std::string& file, const Root& root) {
  fs::path written = heuristics_file(file, root);
  if (is_file(written) || root || is_dir(data_root() / "src" / "chunksim")) return written;
  return packaged_heuristics() / file;
}

Document optional_object(const fs::path& path) {
  const auto raw = slurp(path);
  if (!raw) return {};
  return object_in(*raw, [&](const std::string& kind, const std::string& what) {
    throw Miss(kind == "json" ? text_of(path) + " is not valid JSON: " + what
                              : text_of(path) + " should hold an object, got " + what);
  });
}

std::optional<fs::path>& packaged_override() {
  static std::optional<fs::path> held;
  return held;
}

}  // namespace

std::string text_of(const fs::path& path) {
  const std::u8string text = path.u8string();
  return {reinterpret_cast<const char*>(text.data()), text.size()};
}

fs::path executable() {
#ifdef _WIN32
  std::wstring name(32768, L'\0');
  name.resize(GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
  return name;
#else
  std::error_code ignored;
  return fs::read_symlink("/proc/self/exe", ignored);
#endif
}

const fs::path& packaged_heuristics() {
  static const fs::path found = [] {
    const fs::path shipped = build_info::read_build().package / "heuristics";
    return is_file(shipped / "wiki_rates.json") ? shipped : fs::path(CHUNKSIM_PACKAGE_DIR) / "heuristics";
  }();

  return packaged_override() ? *packaged_override() : found;
}
void set_packaged_heuristics(fs::path directory) { packaged_override() = std::move(directory); }

Root checkout_root(const fs::path& start) {
  std::error_code ignored;
  fs::path candidate = fs::weakly_canonical(start, ignored);
  while (true) {
    if (is_file(candidate / "pyproject.toml") && is_dir(candidate / "src" / "chunksim")) return candidate;
    if (candidate == candidate.parent_path()) return std::nullopt;
    candidate = candidate.parent_path();
  }
}

fs::path user_data_root() {
#ifdef _WIN32
  const std::string local = environment("LOCALAPPDATA");
  return (local.empty() ? home() / "AppData" / "Local" : path_of(local)) / "chunksim";
#elif defined(__APPLE__)
  return home() / "Library" / "Application Support" / "chunksim";
#else
  const fs::path xdg = path_of(environment("XDG_DATA_HOME"));
  return (xdg.is_absolute() ? xdg : home() / ".local" / "share") / "chunksim";
#endif
}

fs::path data_root() {
  std::string named = environment(kCacheEnv);
  if (!named.empty()) {
    fs::path path = path_of(named);
    if (named == "~") path = home();
    else if (named.starts_with("~/")) path = home() / path_of(std::string_view(named).substr(2));
    std::error_code ignored;
    return fs::weakly_canonical(fs::absolute(path), ignored);
  }
  if (Root checkout = checkout_root()) return *checkout;
  return user_data_root();
}

fs::path cache_root(const Root& root) { return base_of(root) / kCacheDir; }
fs::path maps_root(const Root& root) {
  migrate_layout(root);
  return cache_root(root) / "maps";
}
fs::path kind_root(std::string_view kind, const Root& root) {
  if (!std::ranges::contains(kMapKinds, kind))
    throw std::invalid_argument("unknown map kind " + shown(kind) + " (expected one of ('fetched', 'simulated', 'edited'))");
  return maps_root(root) / path_of(kind);
}
fs::path cache_path(std::string_view map_id, const Root& root) {
  return kind_root(kFetched, root) / path_of(std::string(map_id) + ".json");
}
fs::path blob_path(std::string_view name, const Root& root) {
  migrate_layout(root);
  return cache_root(root) / "reference" / path_of(std::string(name) + ".json");
}
fs::path blob_write_path(std::string_view name, const Root& root) { return heuristics_file(std::string(name) + ".json", root); }
fs::path blob_source(std::string_view name, const Root& root) {
  if (fs::path written = blob_write_path(name, root); is_file(written)) return written;
  if (fs::path cached = blob_path(name, root); is_file(cached)) return cached;
  return heuristics_source(std::string(name) + ".json", root);
}
fs::path gui_root(const Root& root) {
  migrate_layout(root);
  return cache_root(root) / "gui";
}
fs::path reports_root(const Root& root) {
  migrate_layout(root);
  return cache_root(root) / "reports";
}

std::vector<std::string> migrate_layout(const Root& root) {
  static std::mutex guard;
  static std::set<fs::path> migrated;
  const fs::path base = cache_root(root);
  const std::scoped_lock lock(guard);
  if (!migrated.insert(base).second || !is_dir(base)) return {};
  std::vector<std::string> moved;
  if (const fs::path legacy = base / "maps" / "unlocked"; is_dir(legacy)) {
    for (const fs::path& batch : entries_of(legacy)) {
      const std::string name = text_of(batch.filename());
      if (move_into(batch, base / "maps" / kEdited / batch.filename()))
        moved.push_back("unlocked/" + name + " -> edited/" + name);
    }
    std::error_code ignored;
    fs::remove(legacy, ignored);
  }
  std::set<std::string> known;
  for (const auto& [before, after] : kMoves) {
    known.insert(text_of(fs::path(after).filename()));
    if (present(base / before) && move_into(base / before, base / after))
      moved.push_back(std::string(before) + " -> " + after);
  }
  for (const fs::path& path : entries_of(base)) {
    const std::string name = text_of(path.filename());
    if (!name.ends_with(".json") || known.contains(name)) continue;
    if (move_into(path, base / "maps" / kFetched / path.filename())) moved.push_back(name + " -> maps/fetched/" + name);
  }
  return moved;
}

fs::path write_json(const fs::path& path, const Dict& payload) {
  return replace_file(path, json::dump(Value::of(&payload), {.indent = 2}) + "\n");
}
Document read_json_object(const fs::path& path) {
  const auto raw = slurp(path);
  if (!raw) throw Miss(text_of(path) + " not found");
  return object_in(*raw, [&](const std::string& kind, const std::string&) {
    throw Miss(text_of(path) + (kind == "json" ? " is not valid JSON" : " is not a JSON object"));
  });
}

fs::path write_cache(std::string_view map_id, const Dict& data, const Root& root) {
  Arena arena;
  const Value envelope = Obj(arena)("map_id", text_value(map_id))("fetched_at", text_value(now_stamp()))(
      "source", text_value(api::map_url(map_id)))("kind", text_value(kFetched))("is_simulated", Value::boolean(false))(
      "data", Value::of(&data));
  return write_json(cache_path(map_id, root), *envelope.dict);
}

std::pair<std::string, std::string> split_map_id(std::string_view map_id) {
  const std::size_t slash = map_id.find('/');
  const std::string_view name = map_id.substr(0, slash);
  const std::string_view run = slash == std::string_view::npos ? std::string_view() : map_id.substr(slash + 1);
  if (!named_like(name, [](char c) { return alnum(c) || c == '_' || c == '.' || c == '-'; }) || name == "." || name == "..")
    throw Miss("invalid map id " + shown(map_id));
  if (!run.empty() && !is_run_name(run)) throw Miss("invalid map id " + shown(map_id) + ": expected '<name>/run-<n>'");
  return {std::string(name), std::string(run)};
}

fs::path resolve_map_path(std::string_view map_id, const Root& root) {
  const bool plain = !map_id.contains('/');
  if (plain)
    if (fs::path fetched = cache_path(map_id, root); is_file(fetched)) return fetched;
  const auto [name, run] = split_map_id(map_id);
  const auto batch = find_batch(name, root);
  if (!run.empty()) {
    if (batch && is_file(*batch / run / kMapFile)) return *batch / run / kMapFile;
    throw Miss("no run " + shown(map_id) + "; run: chunksim maps list");
  }
  const std::vector<fs::path> runs = batch ? run_dirs(*batch) : std::vector<fs::path>{};
  if (runs.size() == 1) return runs[0] / kMapFile;
  if (!runs.empty()) {
    std::string names;
    for (const fs::path& path : runs) names += (names.empty() ? "" : ", ") + name + "/" + text_of(path.filename());
    throw Miss("map " + shown(name) + " holds " + std::to_string(runs.size()) + " runs; name one of: " + names);
  }
  throw Miss("no cached data for map " + shown(map_id) +
             (plain ? "; run: chunksim fetch --map " + std::string(map_id) : "; run: chunksim maps list"));
}

std::optional<std::string> batch_kind(std::string_view name, const Root& root) {
  for (const char* kind : kComputedKinds)
    if (is_dir(kind_root(kind, root) / path_of(name))) return kind;
  return std::nullopt;
}

Document read_cache(std::string_view map_id, const Root& root) {
  const auto raw = slurp(resolve_map_path(map_id, root));
  if (!raw) throw Miss("no cached data for map " + shown(map_id));
  Document out = object_in(*raw, [&](const std::string& kind, const std::string&) {
    throw Miss("cache for map " + shown(map_id) + (kind == "json" ? " is not valid JSON" : " is malformed"));
  });
  const Value* data = get(*out, "data");
  if (data == nullptr || data->as_dict() == nullptr) throw Miss("cache for map " + shown(map_id) + " is malformed");
  if (const Value* kind = get(*out, "kind"); kind == nullptr || !kind->is_str()) {
    Dict* named = out.arena->dict();
    *named = *out;
    (*named)[intern("kind")] = text_value(flag(*out, "is_simulated") ? kSimulated : kFetched);
    out.data = named;
  }
  return out;
}

fs::path write_blob(std::string_view name, const Dict& data, std::string_view source, const Root& root) {
  Arena arena;
  const Value envelope = Obj(arena)("name", text_value(name))("fetched_at", text_value(now_stamp()))(
      "source", text_value(source))("data", Value::of(&data));
  return write_json(std::ranges::contains(kShippedBlobs, name) ? blob_write_path(name, root) : blob_path(name, root),
                    *envelope.dict);
}

Document read_blob(std::string_view name, const Root& root, std::string_view hint) {
  const fs::path path = std::ranges::contains(kShippedBlobs, name) ? blob_source(name, root) : blob_path(name, root);
  const std::string advice = "; " + std::string(hint.empty() ? "run: chunksim chunkinfo" : hint);
  const auto raw = slurp(path);
  if (!raw) throw Miss("no cached data for " + shown(name) + advice);
  Document out = object_in(*raw, [&](const std::string& kind, const std::string&) {
    throw Miss("cache for " + shown(name) + (kind == "json" ? " is not valid JSON" : " is malformed") + advice);
  });
  if (const Value* data = get(*out, "data"); data == nullptr || data->as_dict() == nullptr)
    throw Miss("cache for " + shown(name) + " is malformed" + advice);
  return out;
}

fs::path overrides_path(const Root& root) { return heuristics_file("overrides.json", root); }
fs::path overrides_source(const Root& root) { return heuristics_source("overrides.json", root); }
Document read_overrides(const Root& root) { return optional_object(overrides_source(root)); }
fs::path write_overrides(const Dict& overrides, const Root& root) { return write_json(overrides_path(root), overrides); }
fs::path gathering_path(const Root& root) { return heuristics_file("gathering.json", root); }
fs::path gathering_source(const Root& root) { return heuristics_source("gathering.json", root); }
Document read_gathering(const Root& root) {
  Document out = optional_object(gathering_source(root));
  out.data = &mapping(*out, "data");
  return out;
}
fs::path write_gathering(const Dict& tables, std::string_view source, const Root& root) {
  Arena arena;
  const Value envelope = Obj(arena)("name", text_value("gathering.json"))("fetched_at", text_value(now_stamp()))(
      "source", text_value(source))("data", Value::of(&tables));
  return write_json(gathering_path(root), *envelope.dict);
}

fs::path player_path(std::string_view map_id, const Root& root) { return sidecar("players", map_id, root); }
std::optional<fs::path> player_source(std::string_view map_id, const Root& root) {
  if (fs::path own = player_path(map_id, root); is_file(own)) return own;
  const auto [name, run] = split_map_id(map_id);
  if (!run.empty())
    if (fs::path shared = player_path(name, root); is_file(shared)) return shared;
  return std::nullopt;
}
std::optional<Player> read_player(std::string_view map_id, const Root& root) {
  const auto found = player_source(map_id, root);
  if (!found) return std::nullopt;
  try {
    const Document raw = read_json_object(*found);
    return Player{str_or_none(*raw, "rsn").value_or(""), str_or_none(*raw, "fetched_at").value_or(""),
                  experience(get(*raw, "linked_xp")), experience(get(*raw, "xp"))};
  } catch (const Miss&) {
    return std::nullopt;
  }
}
fs::path write_player(std::string_view map_id, const Player& player, const Root& root) {
  const fs::path path = player_path(map_id, root);
  const std::string rsn(py::strip(player.rsn));
  if (rsn.empty() && player.set.empty() && player.linked.empty()) {
    remove_file(path);
    return path;
  }
  Arena arena;
  const auto table = [&](const OMap<std::int64_t>& held) {
    Obj out(arena);
    for (const auto& [skill, xp] : held)
      if (xp >= 0) out(skill, Value::integer(xp));
    return Value(out);
  };
  const Value payload = Obj(arena)("rsn", text_value(rsn))("fetched_at", text_value(player.fetched_at))(
      "linked_xp", table(player.linked))("xp", table(player.set));
  return write_json(path, *payload.dict);
}
std::optional<fs::path> copy_player(std::string_view source, std::string_view target, const Root& root) {
  const auto origin = source.empty() ? std::nullopt : player_source(source, root);
  const fs::path destination = player_path(target, root);
  if (!origin || present(destination)) return std::nullopt;
  return write_json(destination, *read_json_object(*origin));
}

fs::path map_overrides_path(std::string_view map_id, const Root& root) { return sidecar("overrides", map_id, root); }
Document read_map_overrides(std::string_view map_id, const Root& root) {
  return optional_object(map_overrides_path(map_id, root));
}
fs::path write_map_overrides(std::string_view map_id, const Dict& overrides, const Root& root) {
  const fs::path path = map_overrides_path(map_id, root);
  if (!overrides.empty()) return write_json(path, overrides);
  remove_file(path);
  return path;
}

fs::path claim_batch(std::string_view name, const Root& root, std::string_view kind) {
  split_map_id(name);
  const fs::path base = kind_root(kind, root);
  fs::create_directories(base);
  for (int suffix = 1;; ++suffix) {
    const std::string candidate = suffix == 1 ? std::string(name) : std::string(name) + "-" + std::to_string(suffix);
    const bool taken = present(cache_path(candidate, root)) || std::ranges::any_of(kComputedKinds, [&](const char* other) {
      return other != kind && present(kind_root(other, root) / path_of(candidate));
    });
    // `create_directory` is the claim: it answers false to whoever came second.
    std::error_code in_the_way;
    if (!taken && fs::create_directory(base / path_of(candidate), in_the_way)) return base / path_of(candidate);
  }
}

fs::path run_dir(const fs::path& batch, std::size_t index) {
  std::string number = std::to_string(index);
  if (number.size() < 3) number.insert(0, 3 - number.size(), '0');
  return batch / (kRunPrefix + number);
}

fs::path write_sim_run(const fs::path& directory, const SimRun& run) {
  Arena arena;
  std::string source = run.source;
  if (source.empty()) {
    const Value* base = get(run.simulation, "base_map");
    source = "simulated from " + (base != nullptr && base->is_str() ? shown(str(base->s)) : std::string("None"));
  }
  const Value envelope = Obj(arena)("map_id", text_value(run.map_id))("fetched_at", text_value(now_stamp()))(
      "source", text_value(source))("kind", text_value(run.kind))("is_simulated", Value::boolean(true))(
      "simulation", Value::of(&run.simulation))("data", Value::of(&run.data));
  const Value rolls = Obj(arena)("rolls", Value::of(&run.ledger));
  write_json(directory / kRollsFile, *rolls.dict);
  write_json(directory / kRunFile, run.simulation);
  if (run.timeline != nullptr) write_json(directory / kTimelineFile, *run.timeline);
  return write_json(directory / kMapFile, *envelope.dict);  // last: a run is there once its map is
}
fs::path write_sim_batch(const fs::path& directory, const Dict& meta) { return write_json(directory / kBatchFile, meta); }

std::optional<Document> read_base_payload(std::string_view map_id, const Root& root) {
  const auto directory = find_batch(split_map_id(map_id).first, root);
  if (!directory) return std::nullopt;
  Document stored;
  try {
    stored = read_json_object(*directory / kBatchFile);
  } catch (const Miss&) {
    return std::nullopt;
  }
  if (const Value* payload = get(*stored, "base_payload"); payload != nullptr && payload->as_dict() != nullptr) {
    stored.data = payload->dict;
    return stored;
  }
  const auto base = str_or_none(*stored, "base_map");
  if (!base || base->empty()) return std::nullopt;
  try {
    Document envelope = read_cache(*base, root);
    envelope.data = get(*envelope, "data")->dict;
    return envelope;
  } catch (const Miss&) {
    return std::nullopt;
  }
}

Document read_batch(std::string_view name, const Root& root, std::string_view kind) {
  split_map_id(name);
  const fs::path directory = kind_root(kind, root) / path_of(name);
  if (!is_dir(directory)) throw Miss("no " + std::string(kind) + " map " + shown(name) + "; run: chunksim maps list");
  Document out;
  Arena& arena = *out.arena;
  const auto keep = [&](const fs::path& path) -> Dict* {
    Dict* held = arena.dict();
    try {
      *held = *deep_copy(Value::of(read_json_object(path).data), arena).dict;
    } catch (const Miss&) {
      return nullptr;
    }
    return held;
  };
  List* runs = arena.list();
  for (const fs::path& path : run_dirs(directory)) {
    Dict* meta = keep(path / kRunFile);
    if (meta == nullptr) meta = arena.dict();
    if (!meta->contains(intern("run"))) (*meta)[intern("run")] = text_value(text_of(path.filename()));
    runs->push_back(Value::of(meta));
  }
  Dict* summary = arena.dict();
  *summary = *Value(Obj(arena)("name", text_value(name))("kind", text_value(kind))("runs", Value::of(runs))(
                        "complete", Value::boolean(false))).dict;
  for (const Value& run : *runs)
    if (const Value* id = get(*run.dict, "batch_id"); id != nullptr && id->truthy()) {
      (*summary)[intern("batch_id")] = *id;
      break;
    }
  if (const Dict* stored = keep(directory / kBatchFile)) {
    for (const auto& [key, value] : *stored) (*summary)[key] = value;
    const Value* listed = get(*stored, "runs");
    (*summary)[intern("runs")] = runs->empty() && listed != nullptr ? *listed : Value::of(runs);
    (*summary)[intern("complete")] = Value::boolean(true);
  }
  out.data = summary;
  return out;
}

Document read_rolls(std::string_view map_id, const Root& root) {
  const std::string none = shown(map_id) + " has no roll ledger";
  const fs::path directory = resolve_map_path(map_id, root).parent_path();
  Document out;
  try {
    out = read_json_object(directory / kRollsFile);
  } catch (const Miss&) {
    throw Miss(none);
  }
  const Value* rolls = get(*out, "rolls");
  if (rolls == nullptr || rolls->as_list() == nullptr) throw Miss(none);
  List* kept = out.arena->list();
  for (const Value& entry : *rolls->list)
    if (entry.as_dict() != nullptr) kept->push_back(entry);
  out.data = Value(Obj(*out.arena)("rolls", Value::of(kept))).dict;
  return out;
}

fs::path timeline_path(std::string_view map_id, const Root& root) {
  return resolve_map_path(map_id, root).parent_path() / kTimelineFile;
}
Document read_timeline(std::string_view map_id, const Root& root) { return read_json_object(timeline_path(map_id, root)); }
fs::path write_timeline(std::string_view map_id, const Dict& payload, const Root& root) {
  return write_json(timeline_path(map_id, root), payload);
}

Value MapEntry::as_dict(Arena& arena) const {
  const auto text = [](const std::optional<std::string>& held) { return held ? text_value(*held) : Value{}; };
  const auto number = [](const std::optional<std::int64_t>& held) { return held ? Value::integer(*held) : Value{}; };
  return Obj(arena)("map_id", text_value(map_id))("kind", text_value(kind))("cancelled", Value::boolean(cancelled))(
      "created_at", text(created_at))("unlocked_chunks", number(unlocked_chunks))("rolls", number(rolls))(
      "runs", number(runs))("seed", number(seed))("base_map", text(base_map))("batch_id", text(batch_id))(
      "batch", text(batch))("origin", text(origin));
}

std::vector<MapEntry> list_maps(const Root& root, bool expand_runs) {
  std::vector<MapEntry> entries;
  for (const fs::path& path : entries_of(kind_root(kFetched, root))) {
    if (path.extension() != ".json") continue;
    try {
      const Document envelope = read_json_object(path);
      const Value* held = get(mapping(mapping(*envelope, "data"), "chunks"), "unlocked");
      MapEntry entry;
      entry.map_id = text_of(path.stem()), entry.kind = kFetched;
      entry.created_at = str_or_none(*envelope, "fetched_at");
      if (held != nullptr && held->as_dict() != nullptr) entry.unlocked_chunks = static_cast<std::int64_t>(held->dict->size());
      entries.push_back(std::move(entry));
    } catch (const Miss&) {
    }
  }
  for (const char* kind : kComputedKinds)
    for (const fs::path& directory : entries_of(kind_root(kind, root))) {
      if (!is_dir(directory)) continue;
      const std::string name = text_of(directory.filename());
      Document summary;
      try {
        summary = read_batch(name, root, kind);
      } catch (const Miss&) {
        continue;
      }
      const Value* listed = get(*summary, "runs");
      static const List kNone;
      const List& runs = listed != nullptr && listed->as_list() != nullptr ? *listed->list : kNone;
      MapEntry batch;
      batch.map_id = name, batch.kind = kind;
      batch.created_at = str_or_none(*summary, "created_at");
      batch.rolls = int_or_none(*summary, "rolls_requested");
      batch.cancelled = flag(*summary, "cancelled");
      batch.runs = static_cast<std::int64_t>(runs.size());
      batch.seed = int_or_none(*summary, "seed");
      batch.base_map = str_or_none(*summary, "base_map");
      batch.batch_id = str_or_none(*summary, "batch_id");
      batch.origin = str_or_none(*summary, "origin");
      const auto origin = batch.origin;
      entries.push_back(std::move(batch));
      if (!expand_runs) continue;
      for (const Value& row : runs) {
        if (row.as_dict() == nullptr) continue;
        const Dict& run = *row.dict;
        const Value* rolled = get(run, "rolls");
        MapEntry entry;
        entry.map_id = name + "/" + str_or_none(run, "run").value_or("None"), entry.kind = kind;
        entry.created_at = str_or_none(run, "created_at");
        entry.unlocked_chunks = int_or_none(run, "unlocked_chunks");
        if (rolled != nullptr && rolled->as_list() != nullptr) entry.rolls = static_cast<std::int64_t>(rolled->list->size());
        entry.cancelled = flag(run, "cancelled");
        entry.seed = int_or_none(run, "seed");
        entry.base_map = str_or_none(run, "base_map");
        entry.batch_id = str_or_none(run, "batch_id");
        const auto inside = str_or_none(run, "batch");
        entry.batch = inside && !inside->empty() ? *inside : name;
        entry.origin = origin;
        entries.push_back(std::move(entry));
      }
    }
  return entries;
}

fs::path remove_map(std::string_view map_id, const Root& root, bool include_fetched) {
  const auto [name, run] = split_map_id(map_id);
  if (const fs::path fetched = cache_path(name, root); run.empty() && is_file(fetched)) {
    if (!include_fetched)
      throw Miss(shown(map_id) + " is a fetched map, not a computed one; pass --include-fetched to remove it");
    fs::remove(fetched);
    remove_sidecars(map_id, root);
    return fetched;
  }
  auto directory = find_batch(name, root);
  if (directory && !run.empty()) *directory /= run;
  if (!directory || !is_dir(*directory)) throw Miss("no cached map " + shown(map_id) + "; run: chunksim maps list");
  fs::remove_all(*directory);
  remove_sidecars(map_id, root);
  return *directory;
}

std::vector<std::string> remove_computed(const Root& root) {
  std::vector<std::string> removed;
  for (const char* kind : kComputedKinds)
    for (const fs::path& directory : entries_of(kind_root(kind, root)))
      if (is_dir(directory)) {
        fs::remove_all(directory);
        removed.push_back(text_of(directory.filename()));
        remove_sidecars(removed.back(), root);
      }
  return removed;
}

std::uintmax_t map_size(std::string_view map_id, const Root& root) {
  try {
    const fs::path path = resolve_map_path(map_id, root);
    if (path.filename() != kMapFile) return fs::file_size(path);
    std::uintmax_t total = 0;
    for (const auto& entry : fs::directory_iterator(path.parent_path()))
      if (entry.is_regular_file()) total += entry.file_size();
    return total;
  } catch (const Miss&) {
    return 0;
  } catch (const fs::filesystem_error&) {
    return 0;
  }
}

fs::path derived_root(const Root& root) { return cache_root(root) / "derived"; }
fs::path derived_path(std::string_view key, const Root& root) {
  if (!is_derived_key(key)) throw Miss("invalid derived-cache key " + shown(key));
  return derived_root(root) / path_of(key);
}
std::optional<std::string> read_derived(std::string_view key, const Root& root) {
  const fs::path path = derived_path(key, root);
  auto blob = slurp(path);
  // The time says when an entry was last *used*, which is what pruning goes by.
  std::error_code ignored;
  if (blob) fs::last_write_time(path, fs::file_time_type::clock::now(), ignored);
  return blob;
}
fs::path write_derived(std::string_view key, std::string_view blob, const Root& root) {
  return replace_file(derived_path(key, root), blob);
}
std::vector<DerivedEntry> list_derived(const Root& root) {
  std::vector<DerivedEntry> found;
  if (!is_dir(derived_root(root))) return found;
  for (const auto& entry : fs::directory_iterator(derived_root(root))) {
    std::string key = text_of(entry.path().filename());
    if (!entry.is_regular_file() || !is_derived_key(key)) continue;
    const auto when = std::chrono::file_clock::to_sys(entry.last_write_time()).time_since_epoch();
    found.push_back({std::move(key), entry.file_size(), std::chrono::duration<double>(when).count()});
  }
  std::ranges::stable_sort(found, {}, &DerivedEntry::accessed_at);
  return found;
}
std::vector<DerivedEntry> prune_derived(const Root& root, std::optional<double> max_age_days) {
  std::vector<DerivedEntry> removed;
  const double now = now_seconds();
  for (DerivedEntry& entry : list_derived(root)) {
    if (max_age_days && entry.accessed_at >= now - *max_age_days * 86400.0) continue;
    std::error_code failed;
    if (fs::remove(derived_path(entry.key, root), failed)) removed.push_back(std::move(entry));
  }
  return removed;
}

fs::path chunkinfo_source(const std::optional<fs::path>& override, const Root& root) {
  if (override) return *override;
  const std::string named = environment(kChunkinfoEnv);
  return named.empty() ? blob_path(kChunkinfoBlob, root) : path_of(named);
}
Document read_chunkinfo(const std::optional<fs::path>& override, const Root& root) {
  if (!override && environment(kChunkinfoEnv).empty()) {
    Document out = read_blob(kChunkinfoBlob, root);
    out.data = get(*out, "data")->dict;
    return out;
  }
  const fs::path path = chunkinfo_source(override, root);
  Document out = read_json_object(path);
  const Value* data = get(*out, "data");
  if (data == nullptr || data->as_dict() == nullptr) return out;
  const auto has = [&](const char* key) { return get(*out, key) != nullptr; };
  if (out->size() == 4 && has("name") && has("fetched_at") && has("source")) out.data = data->dict;
  else if (has("map_id"))
    throw Miss(text_of(path) + " is a cached map, not a chunk export - point --chunkinfo (or CHUNKSIM_CHUNKINFO) at chunkinfo.json");
  return out;
}

std::string file_digest(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in || is_dir(path)) return "";
  Sha256 hash;
  std::string part(1 << 18, '\0');
  while (in.read(part.data(), static_cast<std::streamsize>(part.size())) || in.gcount() > 0)
    hash.update({part.data(), static_cast<std::size_t>(in.gcount())});
  return hash.hexdigest();
}

}  // namespace chunksim::cache
