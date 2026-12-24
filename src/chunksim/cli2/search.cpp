#include <algorithm>
#include "cli2/families.hpp"
#include "cli2/render.hpp"

// `chunksim search`: a fuzzy lookup over the whole world, saying which hits this map can reach.
namespace chunksim::cli {
namespace {

const char* status(bool available) { return available ? "available" : "locked"; }

void print_places(const std::vector<LocationHit>& places) {
  std::string line;
  for (const LocationHit& at : places) (line += line.empty() ? "    " : ", ") += str(at.place);
  say(places.empty() ? "    (no known location)" : line);
}

int run(Namespace& args) {
  const Loaded loaded = load_state(args);
  const auto world = build_world_index(loaded.world.info);
  const auto derived = derive_cached(args, loaded);
  const std::string query = args.required("query");
  const auto hits = search(world, query, {&loaded.unlocked(), derived.get(), args.list("type"), *args.integer("limit")});
  if (!json_only(args)) {
    say("query " + py::repr(std::string_view(query)));
    say("hits  " + std::to_string(hits.size()));
    for (const SearchHit& hit : hits) {
      std::string type(hit.type);
      for (char& c : type) c = static_cast<char>(c - 'a' + 'A');
      say(py::ljust(type, 8) + " " + (hit.type == "task" ? plain(hit.name) : str(hit.name)) + "  [" + status(hit.available) + "]");
      if (hit.type == "item") {
        for (const SourceHit& source : hit.sources) {
          const std::string& route = str(source.source.route);
          say("  " + route + ": " + (route.starts_with("task:") ? plain(source.source.name) : str(source.source.name)) + "  [" +
              status(source.available) + "]");
          print_places(source.locations);
        }
      } else if (hit.type == "task") {
        say("  category: " + str(hit.category));
      } else {
        print_places(hit.locations);
        if (hit.boss) say("    boss");
        if (!hit.provides.empty()) say("    provides: " + joined(hit.provides));
      }
    }
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    List* rows = arena.list();
    for (const SearchHit& hit : hits) rows->push_back(as_dict(hit, arena));
    emit_json(Obj(arena)("query", text_value(query))("hits", Value::of(rows)), *path);
  }
  return 0;
}

}  // namespace

void add_search(Parser& root) {
  Parser& parser = root.command("search", "fuzzy-search items/monsters/npcs/objects/shops/tasks across the whole map");
  parser.positional("query", "text to search for", argparse::Count::One);
  parser.option("--type", "restrict to one entity type (repeat --type to combine); default: search all", argparse::Kind::Append)
      .among({kSearchTypes.begin(), kSearchTypes.end()});
  parser.option("--limit", "max results (default: %(default)s)").of(argparse::Type::Int).or_else(std::int64_t{10});
  add_map(parser);
  add_derivation(parser);
  parser.func = run;
}

}  // namespace chunksim::cli
