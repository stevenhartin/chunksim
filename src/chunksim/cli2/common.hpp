#pragma once
#include <filesystem>
#include <memory>
#include <string>

#include "cli2/argparse.hpp"
#include "derive/as_dict.hpp"
#include "store/derived_cache.hpp"

// What every subcommand family shares: loading a map, deriving it through the
// cache, and saying things. A handler takes its parsed arguments and returns an
// exit code; anything it throws is reported by `app.cpp`.
namespace chunksim::cli {

using argparse::Namespace;
using argparse::Parser;

// One line to stdout, buffered.
void say(const std::string& line = {});
// `error: <message>` to stderr, and exit code 1.
int error(const std::string& message);

// `--export-json`: to a file, or to stdout for `-`.
void emit_json(const Value& data, const std::string& destination);
// Whether this answer goes to stdout as JSON, which leaves no room for a table.
bool json_only(const Namespace& args);

struct MapAmbiguity : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// The one fetched map, where no other was named.
std::string resolve_map();

std::optional<std::filesystem::path> chunkinfo_option(const Namespace& args);

// The export and what goes with it, and one map read against it.
struct World {
  std::shared_ptr<const ChunkInfo> info;
  OMap<Sym> tasks_map;
  derived_cache::Digests digests;
};
World open_world(const Namespace& args);

struct Loaded {
  World world;
  LoadedMap map;
  const MapState& state() const { return map.state; }
  const Dict& unlocked() const { return *map.unlocked; }
};
Loaded load_state(const Namespace& args, const std::string& map_id, const World* world = nullptr);
inline Loaded load_state(const Namespace& args) { return load_state(args, args.required("map_id")); }

std::shared_ptr<const Derived> derive_cached(const Namespace& args, const Loaded& loaded, const Dict& unlocked);
inline std::shared_ptr<const Derived> derive_cached(const Namespace& args, const Loaded& loaded) {
  return derive_cached(args, loaded, loaded.unlocked());
}

// The options most of them carry, worded once.
void add_map(Parser& parser);
void add_chunkinfo(Parser& parser);
void add_derivation(Parser& parser);  // `--chunkinfo`, `--export-json` and `--recompute`
argparse::Argument& add_export_json(Parser& parser, const char* what = "write the full result as JSON to PATH, or to stdout if PATH is '-'");

}  // namespace chunksim::cli
