#include <algorithm>
#include <limits>
#include <random>

#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "runs/batch.hpp"

// `chunksim simulate`: roll chunks from a cached map, once to the screen or many times into the cache.
namespace chunksim::cli {
namespace {

derived_cache::Behaviour behaviour_of(const Namespace& args) {
  const auto at = std::ranges::find(derived_cache::kBehaviours, args.required("cache_behaviour"));
  return static_cast<derived_cache::Behaviour>(at - std::begin(derived_cache::kBehaviours));
}

int clamped(std::int64_t value) { return static_cast<int>(std::min<std::int64_t>(value, std::numeric_limits<int>::max())); }

int to_cache(const Namespace& args) {
  const std::string map_id = args.required("map_id"), wanted = args.required("cache_map");
  const cache::Document envelope = cache::read_cache(map_id);
  const Value* fetched = get(*envelope, "fetched_at");
  const bool quiet = json_only(args);
  runs::BatchOptions options;
  options.name = wanted, options.base_map = map_id;
  options.payload = &mapping(*envelope, "data");
  if (fetched != nullptr && fetched->is_str()) options.base_fetched_at = str(fetched->s);
  options.rolls = clamped(*args.integer("rolls")), options.runs = clamped(*args.integer("runs")), options.jobs = clamped(*args.integer("jobs"));
  options.seed = args.integer("seed");
  options.chunkinfo_path = chunkinfo_option(args);
  options.behaviour = behaviour_of(args);
  options.carry_areas = args.flag("carry_areas");
  if (args.has("surrogate") && !std::holds_alternative<std::monostate>(args.values.at("surrogate"))) options.surrogate = args.number("surrogate");
  if (!quiet)
    options.on_complete = [](const runs::RunResult& run) {
      say("  " + run.name + " " + std::to_string(run.rolls.size()) + " rolls -> " + std::to_string(run.unlocked_chunks) + " chunks");
      std::fflush(stdout);
    };
  const runs::BatchResult batch = runs::run_batch(options);
  if (!quiet) {
    if (batch.name != wanted)
      say("name " + py::repr(std::string_view(wanted)) + " was taken; saved as " + py::repr(std::string_view(batch.name)));
    say("batch        " + batch.name + " (" + cache::text_of(batch.directory) + ")");
    say("runs         " + std::to_string(batch.runs.size()) + " x " + std::to_string(*args.integer("rolls")) + " rolls");
    // A batch nothing was rolled in still has a name to read it by.
    say("read with    chunksim tasks --map " + (batch.runs.size() <= 1 ? batch.name : batch.name + "/" + batch.runs.front().name));
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    emit_json(runs::as_dict(batch, arena), *path);
  }
  return 0;
}

int simulate(Namespace& args) {
  const std::int64_t rolls = *args.integer("rolls"), count = *args.integer("runs");
  if (rolls < 1) return error("--rolls must be at least 1");
  if (count < 1) return error("--runs must be at least 1");
  if (*args.integer("jobs") < 0) return error("--jobs must not be negative");
  if (args.text("cache_map")) return to_cache(args);
  if (count > 1) return error("--runs needs --cache-map: without it there is nowhere to put the runs");
  const Loaded loaded = load_state(args);
  const auto seed = args.integer("seed");
  derived_cache::RollCache kept(loaded.state(), loaded.world.digests, behaviour_of(args), {}, args.flag("carry_areas"));
  runs::SimulateOptions options;
  options.rolls = clamped(rolls);
  if (seed) options.seed = *seed < 0 ? -static_cast<std::uint64_t>(*seed) : static_cast<std::uint64_t>(*seed);
  else options.seed = std::uint64_t{std::random_device{}()} << 32 | std::random_device{}();
  options.carry_areas = args.flag("carry_areas");
  options.cache = &kept;
  const auto ledger = runs::simulate_rolls(loaded.state(), SectionGraph(*loaded.world.info), loaded.unlocked(), options);
  const std::string map_id = args.required("map_id");
  if (!json_only(args)) {
    std::size_t tasks = 0, upgrades = 0;
    say("map          " + map_id);
    say("rolls        " + std::to_string(ledger.size()) + " of " + std::to_string(rolls) + " requested" +
        (seed ? " (seed " + std::to_string(*seed) + ")" : ""));
    for (const runs::UnlockRecord& record : ledger) {
      std::size_t added = 0, sections = 0;
      for (const auto& [_, names] : record.delta.new_tasks) added += names.size();
      for (const auto& [_, opened] : record.delta.new_sections) sections += opened.size();
      say("  " + py::rjust(std::to_string(record.order), 3) + " " + py::ljust(str(record.delta.chunk), 8) + " tasks+" + std::to_string(added) +
          " sections+" + std::to_string(sections) + " bis+" + std::to_string(record.delta.bis_upgrades.size()));
      tasks += added, upgrades += record.delta.bis_upgrades.size();
    }
    say("total new tasks " + std::to_string(tasks));
    if (upgrades > 0) say("total bis upgrades " + std::to_string(upgrades));
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    List* rows = arena.list();
    for (const runs::UnlockRecord& record : ledger) rows->push_back(runs::as_dict(record, arena));
    emit_json(Obj(arena)("map_id", text_value(map_id))("seed", seed ? Value::integer(*seed) : Value{})("rolls_requested", Value::integer(rolls))(
                  "rolls", Value::of(rows)), *path);
  }
  return 0;
}

}  // namespace

void add_simulate(Parser& root) {
  using argparse::Kind, argparse::Type;
  Parser& parser = root.command("simulate", "simulate N chunk rolls from the cached map and accumulate their tasks");
  parser.option("--rolls", "number of chunks to roll").of(Type::Int).must();
  parser.option("--seed", "RNG seed, for a reproducible run").of(Type::Int);
  parser.option("--cache-map", "save each run as a cached map under NAME, readable with --map").shown("NAME");
  parser.option("--runs", "number of independent simulations to run (needs --cache-map; default: %(default)s)").of(Type::Int).or_else(std::int64_t{1});
  parser.option("--cache-behaviour", "which derived states to keep in the derivation cache (default: %(default)s)")
      .among({std::begin(derived_cache::kBehaviours), std::end(derived_cache::kBehaviours)}).or_else(std::string("all"));
  parser.option("--carry-areas", "carry each roll's discovered areas into the next roll's derivation, and check the finished run against a cold "
                                 "one (~1.8x faster; --no-carry-areas derives every roll from scratch)", Kind::OnOff)
      .or_else(true);
  parser.option("--surrogate", "grind batches only: price this fraction of the runs exactly, then price the rest from a table of what each chunk "
                               "cost them, falling back to the exact walk wherever the table cannot decide (see runs/surrogate.py; default: off)")
      .of(Type::Float).shown("FRACTION");
  parser.option("--jobs", "worker processes to spread the runs over; 0 uses every core this process may use, 1 runs them inline "
                          "(default: %(default)s)").of(Type::Int).or_else(std::int64_t{0});
  add_map(parser);
  add_derivation(parser);
  parser.func = simulate;
}

}  // namespace chunksim::cli
