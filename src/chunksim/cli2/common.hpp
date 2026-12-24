#pragma once
#include <array>
#include <filesystem>
#include <memory>
#include <string>

#include "cli2/argparse.hpp"
#include "derive/as_dict.hpp"
#include "runs/batch.hpp"

// What every subcommand family shares: loading a map, deriving it, and saying things. A handler takes its parsed arguments and returns an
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
using World = runs::World;
World open_world(const Namespace& args);

struct Loaded {
  World world;
  LoadedMap map;
  const MapState& state() const { return map.state; }
  const Dict& unlocked() const { return *map.unlocked; }
};
Loaded load_state(const Namespace& args, const std::string& map_id, const World* world = nullptr);
inline Loaded load_state(const Namespace& args) { return load_state(args, args.required("map_id")); }

// **Worked out every time, and never written down.** It takes about 45 ms, which
// is what the files a stored answer needs reading beside it cost anyway.
inline Derived derived_of(const Loaded& loaded) { return derive(loaded.state(), loaded.unlocked()); }
// Two of them at once, neither having anything to say to the other.
std::array<Derived, 2> derived_of(const MapState& one, const Dict& held, const MapState& other, const Dict& also_held);

// The options most of them carry, worded once.
void add_map(Parser& parser);
void add_chunkinfo(Parser& parser);
void add_derivation(Parser& parser);  // `--chunkinfo` and `--export-json`
argparse::Argument& add_export_json(Parser& parser, const char* what = "write the full result as JSON to PATH, or to stdout if PATH is '-'");

}  // namespace chunksim::cli
