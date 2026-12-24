#include <algorithm>
#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "runs/batch.hpp"

// `chunksim unlock`: what one candidate chunk would add, and optionally the map it leaves.
namespace chunksim::cli {
namespace {

std::string save(const Namespace& args, const UnlockDelta& delta) {
  const cache::Document envelope = cache::read_cache(args.required("map_id"));
  const Value* fetched = get(*envelope, "fetched_at");
  return runs::save_unlock({args.required("cache_map"), args.required("map_id"), &mapping(*envelope, "data"),
                            fetched != nullptr && fetched->is_str() ? std::optional(str(fetched->s)) : std::nullopt, {}},
                           delta).name;
}

int unlock(Namespace& args) {
  const Loaded loaded = load_state(args);
  const std::string map_id = args.required("map_id");
  const Sym chunk = intern(args.required("chunk_id"));
  Dict with = loaded.unlocked();
  with[chunk] = Value::boolean(true);
  const auto [before, after] = derived_of(loaded.state(), loaded.unlocked(), loaded.state(), with);
  const UnlockDelta delta = delta_from(before, after, chunk, &loaded.state());
  const auto wanted = args.text("cache_map");
  const auto saved = wanted ? std::optional(save(args, delta)) : std::nullopt;
  if (!json_only(args)) {
    say("map          " + map_id);
    say("chunk        " + str(delta.chunk));
    say("new tasks    " + std::to_string(delta.task_count()));
    std::vector<Sym> skills;
    for (const auto& [skill, _] : delta.new_tasks) skills.push_back(skill);
    std::ranges::sort(skills, {}, [](Sym skill) { return std::string_view(str(skill)); });
    for (const Sym skill : skills) say("  " + py::ljust(str(skill), 12) + " " + std::to_string(delta.new_tasks.find(skill)->size()));
    std::size_t sections = 0;
    for (const auto& [_, opened] : delta.new_sections) sections += opened.size();
    say("new sections " + std::to_string(sections));
    if (!delta.bis_upgrades.empty()) {
      say("bis upgrades " + std::to_string(delta.bis_upgrades.size()));
      PickChanges upgrades = delta.bis_upgrades;
      std::ranges::sort(upgrades, {}, [](const auto& change) { return std::string_view(str(change.first)); });
      for (const auto& [slot, change] : upgrades)
        say("  " + py::ljust(str(slot), 20) + " " + (change.first == kNoSym ? "(none)" : str(change.first)) + " -> " + str(change.second));
    }
    if (saved) {
      if (*saved != *wanted)
        say("name " + py::repr(std::string_view(*wanted)) + " was taken; saved as " + py::repr(std::string_view(*saved)));
      say("saved as     " + *saved);
      say("read with    chunksim tasks --map " + *saved);
    }
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    Dict* out = arena.dict();
    (*out)[intern("map_id")] = text_value(map_id);
    for (const auto& [key, value] : *as_dict(delta, arena).dict) (*out)[key] = value;
    if (saved) (*out)[intern("cached_map")] = text_value(*saved);
    emit_json(Value::of(out), *path);
  }
  return 0;
}

}  // namespace

void add_unlock(Parser& root) {
  Parser& parser = root.command("unlock", "tasks/sections a candidate chunk would add, on top of the cached map");
  parser.option("--chunk", "candidate chunk id").to("chunk_id").must();
  parser.option("--cache-map", "save the post-unlock state as a cached map under NAME, readable with --map").shown("NAME");
  add_map(parser);
  add_derivation(parser);
  parser.func = unlock;
}

}  // namespace chunksim::cli
