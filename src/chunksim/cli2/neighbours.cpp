#include "cli2/families.hpp"
#include "cli2/render.hpp"

// `chunksim neighbours`: the chunks a roll could land on next, numbered as upstream's canvas numbers them.
namespace chunksim::cli {
namespace {

int neighbours(Namespace& args) {
  const Loaded loaded = load_state(args);
  const auto entries = eligible_neighbours(loaded.state(), loaded.unlocked(), *derive_cached(args, loaded), SectionGraph(*loaded.world.info));
  const Limit limit = args.integer("limit");
  const std::string map_id = args.required("map_id");
  if (!json_only(args)) {
    say("map             " + map_id);
    say("unlocked chunks " + std::to_string(loaded.unlocked().size()));
    say("eligible chunks " + std::to_string(entries.size()));
    for (std::size_t i = 0; i < capped(limit, entries.size()); ++i) {
      const Neighbour& entry = entries[i];
      say("  " + py::rjust(std::to_string(entry.number), 3) + "  " + py::ljust(str(entry.chunk), 6) + " " +
          py::ljust(entry.nickname == kNoSym ? "" : str(entry.nickname), 32) + " via " + str(entry.via_ref));
    }
    if (limit && static_cast<std::int64_t>(entries.size()) > *limit)
      say("  ... and " + std::to_string(static_cast<std::int64_t>(entries.size()) - *limit) + " more (--limit " +
          std::to_string(entries.size()) + " to see all)");
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    List* rows = arena.list();
    for (const Neighbour& entry : entries) rows->push_back(as_dict(entry, arena));
    emit_json(Obj(arena)("map_id", text_value(map_id))("unlocked_chunks", Value::integer(static_cast<std::int64_t>(loaded.unlocked().size())))(
                  "neighbours", Value::of(rows)), *path);
  }
  return 0;
}

}  // namespace

void add_neighbours(Parser& root) {
  Parser& parser = root.command("neighbours", "chunks eligible to be unlocked next, numbered the way the canvas numbers them");
  parser.option("--limit", "cap the number of neighbours printed").of(argparse::Type::Int);
  add_map(parser);
  add_derivation(parser);
  parser.func = neighbours;
}

}  // namespace chunksim::cli
