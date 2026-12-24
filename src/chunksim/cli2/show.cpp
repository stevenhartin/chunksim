#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "costing/dps_bridge.hpp"
#include "model/summary.hpp"

// `chunksim show`.
namespace chunksim::cli {
namespace {

// `str(value)` for what an envelope holds.
std::string shown(const Value* value) {
  if (value == nullptr || value->type == Value::Type::Null) return "None";
  if (value->is_str()) return str(value->s);
  if (value->type == Value::Type::Int) return std::to_string(value->i);
  return value->type == Value::Type::Float ? py::repr(value->f) : value->truthy() ? "True" : "False";
}

int show(Namespace& args) {
  const std::string map_id = args.required("map_id");
  const cache::Document envelope = cache::read_cache(map_id);
  const Summary summary = summarise(mapping(*envelope, "data"));
  const Value* kind = get(*envelope, "kind");
  const bool simulated = kind != nullptr && !(kind->is_str() && str(kind->s) == cache::kFetched);
  say("map            " + map_id);
  if (simulated) {
    const Dict& from = mapping(*envelope, "simulation");
    const Value* rolls = get(from, "rolls");
    const std::size_t rolled = rolls != nullptr && rolls->as_list() != nullptr ? rolls->list->size() : 0;
    say("simulated      " + std::to_string(rolled) + " rolls from " + shown(get(from, "base_map")) + " (seed " + shown(get(from, "seed")) + ")");
  }
  const Value* at = get(*envelope, "fetched_at");
  say((simulated ? "created        " : "fetched        ") + format_age(at != nullptr && at->is_str() ? str(at->s) : ""));
  say("unlocked       " + std::to_string(summary.unlocked_chunks) + " chunks");
  say("chunk order    " + std::to_string(summary.chunk_order_entries) + " entries");
  say("rules          " + std::to_string(summary.rules_enabled) + " of " + std::to_string(summary.rules_total) + " enabled");
  std::string detail;
  for (const auto& [name, count] : summary.active_tasks) (detail += detail.empty() ? "" : ", ") += name + " " + std::to_string(count);
  say("active tasks   " + (summary.active_tasks.empty() ? "0" : std::to_string(summary.active_task_total()) + " (" + detail + ")"));
  if (summary.slayer_locked)
    say("slayer locked  " + strip_task_markup(summary.slayer_locked->first) + " - capped at " + std::to_string(summary.slayer_locked->second));
  const std::string version = costing::dps_bridge::library_version();
  say(version.empty() ? "dps calc       not built in" : "dps calc       osrs-dps " + version);
  return 0;
}

}  // namespace

void add_show(Parser& root) {
  Parser& shown = root.command("show", "summarise the cached map state");
  add_map(shown);
  shown.func = show;
}

}  // namespace chunksim::cli
