#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "model/summary.hpp"

// `chunksim maps`: list, remove and clean what `cache/maps/` holds.
//
// **Removing a fetched map takes `--include-fetched`**, on both verbs: a computed
// one can be rolled again, and a fetched one is somebody's account as it was.
namespace chunksim::cli {
namespace {

int list(Namespace& args) {
  const auto entries = cache::list_maps({}, args.flag("runs"));
  if (!json_only(args)) {
    if (entries.empty()) say("no cached maps; run: chunksim fetch");
    else {
      const auto row = [](const std::string& name, const std::string& kind, const std::string& runs, const std::string& rolls,
                          const std::string& chunks, const std::string& age) {
        say(py::ljust(name, 28) + " " + py::ljust(kind, 10) + " " + py::rjust(runs, 5) + " " + py::rjust(rolls, 6) + " " +
            py::rjust(chunks, 7) + "  " + age);
      };
      const auto number = [](const std::optional<std::int64_t>& held) { return held ? std::to_string(*held) : "-"; };
      row("NAME", "KIND", "RUNS", "ROLLS", "CHUNKS", "AGE");
      for (const cache::MapEntry& entry : entries)
        row((entry.map_id.contains('/') ? "  " : "") + entry.map_id, entry.kind, number(entry.runs), number(entry.rolls),
            number(entry.unlocked_chunks), format_age(entry.created_at.value_or("")) + (entry.cancelled ? " (stopped)" : ""));
    }
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    List* rows = arena.list();
    for (const cache::MapEntry& entry : entries) rows->push_back(entry.as_dict(arena));
    emit_json(Obj(arena)("maps", Value::of(rows)), *path);
  }
  return 0;
}

int remove(Namespace& args) {
  for (const std::string& map_id : args.list("names"))
    say("removed " + map_id + " (" + cache::text_of(cache::remove_map(map_id, {}, args.flag("include_fetched"))) + ")");
  return 0;
}

int clean(Namespace& args) {
  std::size_t removed = 0;
  for (const std::string& name : cache::remove_computed()) say("removed " + name), ++removed;
  if (args.flag("include_fetched"))
    for (const cache::MapEntry& entry : cache::list_maps())
      if (entry.kind == cache::kFetched) {
        cache::remove_map(entry.map_id, {}, true);
        say("removed " + entry.map_id), ++removed;
      }
  if (removed == 0) say("nothing to clean");
  else say("removed " + std::to_string(removed) + " cached map" + (removed == 1 ? "" : "s"));
  return 0;
}

}  // namespace

void add_maps(Parser& root) {
  Parser& maps = root.command("maps", "list, remove or clean cached maps");
  maps.func = list;
  maps.defaults["runs"] = false;
  maps.defaults["export_json"] = std::monostate{};
  maps.subcommands("maps_command", false);
  Parser& listed = maps.command("list", "list cached maps (the default)");
  listed.option("--runs", "also list each batch's individual runs", argparse::Kind::StoreTrue);
  add_export_json(listed, "write the listing as JSON to PATH, or to stdout if PATH is '-'");
  listed.func = list;
  Parser& removed = maps.command("rm", "remove a computed batch, a single run, or a map");
  removed.positional("names", "map id, e.g. Demo or Demo/run-002", argparse::Count::OneOrMore).shown("NAME");
  removed.option("--include-fetched", "allow removing a fetched map, not just computed ones", argparse::Kind::StoreTrue);
  removed.func = remove;
  Parser& cleaned = maps.command("clean", "remove every map this project computed (simulated and unlocked)");
  cleaned.option("--include-fetched", "also remove fetched maps (never the chunkinfo/tasks-map blobs)", argparse::Kind::StoreTrue);
  cleaned.func = clean;
}

}  // namespace chunksim::cli
