#include "cli2/common.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "model/firebase.hpp"
#include "model/json.hpp"
#include "store/cache.hpp"

namespace chunksim::cli {

namespace fs = std::filesystem;

void say(const std::string& line) {
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fputc('\n', stdout);
}

int error(const std::string& message) {
  std::fflush(stdout);
  std::fputs(("error: " + message + "\n").c_str(), stderr);
  return 1;
}

void emit_json(const Value& data, const std::string& destination) {
  std::string text = json::dump(data, {.indent = 2, .sort_keys = true});
  if (destination == "-") return say(text);
  std::ofstream file(fs::path(std::u8string(destination.begin(), destination.end())), std::ios::binary);
  file << text << '\n';
  if (!file.flush()) throw std::runtime_error("could not write " + destination);
}

bool json_only(const Namespace& args) { return args.text("export_json") == "-"; }

std::string resolve_map() {
  std::vector<std::string> fetched;
  for (const cache::MapEntry& entry : cache::list_maps())
    if (entry.kind == cache::kFetched) fetched.push_back(entry.map_id);
  std::ranges::sort(fetched);
  if (fetched.empty())
    throw MapAmbiguity("no maps cached; run: chunksim fetch --map <id>  (the id is the `?<id>` part of your chunk-picker URL)");
  if (fetched.size() == 1) return fetched.front();
  std::string all;
  for (const std::string& name : fetched) all += (all.empty() ? "" : ", ") + name;
  throw MapAmbiguity("several maps cached, so --map is required; choose one of: " + all);
}

std::optional<fs::path> chunkinfo_option(const Namespace& args) {
  const auto given = args.text("chunkinfo");
  if (!given) return std::nullopt;
  return fs::path(std::u8string(given->begin(), given->end()));
}

World open_world(const Namespace& args) {
  const auto override = chunkinfo_option(args);
  const cache::Document data = cache::read_chunkinfo(override);
  World out{std::make_shared<const ChunkInfo>(data.arena, data.data), {}, {}};
  try {
    out.tasks_map = firebase::reverse_tasks_map(mapping(*cache::read_blob(cache::kTasksMapBlob), "data"));
  } catch (const cache::Miss&) {  // names stay as they are interned
  }
  out.digests = {cache::file_digest(cache::chunkinfo_source(override)), cache::file_digest(cache::blob_path(cache::kTasksMapBlob))};
  return out;
}

Loaded load_state(const Namespace& args, const std::string& map_id, const World* world) {
  const cache::Document envelope = cache::read_cache(map_id);
  Loaded out;
  out.world = world != nullptr ? *world : open_world(args);
  out.map = load_map_state(mapping(*envelope, "data"), out.world.info, &out.world.tasks_map);
  return out;
}

std::shared_ptr<const Derived> derive_cached(const Namespace& args, const Loaded& loaded, const Dict& unlocked) {
  return derived_cache::derive(loaded.state(), unlocked, derived_cache::Keys(loaded.state(), loaded.world.digests),
                               {.refresh = args.flag("recompute")});
}

void add_map(Parser& parser) { parser.option("--map", "map id (default: the sole cached map)").to("map_id"); }
void add_chunkinfo(Parser& parser) {
  parser.option("--chunkinfo", "path to a chunkinfo export, overriding the cache and CHUNKSIM_CHUNKINFO");
}
argparse::Argument& add_export_json(Parser& parser, const char* what) { return parser.option("--export-json", what).shown("PATH"); }
void add_derivation(Parser& parser) {
  add_chunkinfo(parser);
  add_export_json(parser);
  parser.option("--recompute", "ignore any cached derivation and compute (and re-store) a fresh one", argparse::Kind::StoreTrue);
}

}  // namespace chunksim::cli
