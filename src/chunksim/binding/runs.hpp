// `runs/` as Python calls it: options in, plain data out, and the GIL let go
// for as long as the engine is working.
#pragma once
#include <nanobind/stl/function.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include "binding/convert.hpp"
#include "runs/batch.hpp"
#include "runs/completion.hpp"

namespace chunksim::binding {

using namespace nb::literals;

template <class T>
std::optional<T> option(const nb::dict& given, const char* name) {
  if (!given.contains(name) || given[name].is_none()) return std::nullopt;
  return nb::cast<T>(given[name]);
}

inline runs::BatchOptions batch_options(const nb::dict& given, Arena& arena) {
  runs::BatchOptions out;
  out.name = nb::cast<std::string>(given["name"]);
  out.base_map = nb::cast<std::string>(given["base_map"]);
  out.payload = &dict_arg(given["payload"], arena);
  out.base_fetched_at = option<std::string>(given, "base_fetched_at");
  out.rolls = option<int>(given, "rolls").value_or(1);
  out.runs = option<int>(given, "runs").value_or(1);
  out.jobs = option<int>(given, "jobs").value_or(1);
  out.seed = option<std::int64_t>(given, "seed");
  if (const auto path = option<std::string>(given, "chunkinfo_path")) out.chunkinfo_path = *path;
  if (const auto root = option<std::string>(given, "root")) out.root = *root;
  const std::string behaviour = option<std::string>(given, "cache_behaviour").value_or("all");
  const auto at = std::ranges::find(derived_cache::kBehaviours, behaviour);
  if (at == std::end(derived_cache::kBehaviours)) throw std::invalid_argument("unknown cache behaviour");
  out.behaviour = static_cast<derived_cache::Behaviour>(at - std::begin(derived_cache::kBehaviours));
  out.carry_areas = option<bool>(given, "carry_areas").value_or(true);
  out.stop_over_hours = option<double>(given, "stop_over_hours");
  out.surrogate = option<double>(given, "surrogate");
  if (given.contains("extra") && !given["extra"].is_none()) out.extra = &dict_arg(given["extra"], arena);
  using Phase = std::function<void(std::size_t, std::string, int, std::optional<std::string>)>;
  if (auto told = option<std::function<void(std::size_t, int, std::string)>>(given, "on_roll"))
    out.on_roll = [told](std::size_t run, int order, Sym chunk) { (*told)(run, order, str(chunk)); };
  if (auto told = option<Phase>(given, "on_phase"))
    out.on_phase = [told](std::size_t run, const char* phase, int order, Sym chunk) {
      (*told)(run, phase, order, chunk == kNoSym ? std::nullopt : std::optional(str(chunk)));
    };
  if (auto told = option<std::function<void(nb::object)>>(given, "on_complete"))
    out.on_complete = [told](const runs::RunResult& run) {
      const nb::gil_scoped_acquire gil;
      Arena made;
      (*told)(from_value(runs::as_dict(run, made)));
    };
  if (auto asked = option<std::function<bool()>>(given, "should_stop")) out.should_stop = *asked;
  return out;
}

inline void bind_runs(nb::module_& m) {
  m.def("run_batch", [](nb::dict given) {
    Arena arena;
    const runs::BatchOptions options = batch_options(given, arena);
    runs::BatchResult batch;
    {
      const nb::gil_scoped_release free;
      batch = runs::run_batch(options);
    }
    nb::dict out = nb::cast<nb::dict>(from_value(runs::as_dict(batch, arena)));
    out["directory"] = cache::text_of(batch.directory);
    return out;
  }, "options"_a);
  m.def("price_steps", [](const std::string& map_id, const std::vector<std::vector<std::string>>& held, int jobs,
                          std::optional<std::string> root, std::optional<std::string> chunkinfo_path,
                          std::optional<std::function<void(std::size_t, std::size_t)>> on_progress) {
    runs::PriceOptions options;
    options.map_id = map_id, options.jobs = jobs;
    for (const auto& step : held) {
      Dict unlocked;
      for (const std::string& chunk : step) unlocked[intern(chunk)] = Value::boolean(true);
      options.held.push_back(std::move(unlocked));
    }
    if (root) options.root = *root;
    if (chunkinfo_path) options.chunkinfo_path = *chunkinfo_path;
    if (on_progress) options.on_progress = *on_progress;
    const nb::gil_scoped_release free;
    runs::Series series = runs::price_steps(options);
    return std::pair(std::move(series.added), std::move(series.totals));
  }, "map_id"_a, "held"_a, "jobs"_a = 0, "root"_a.none() = nb::none(), "chunkinfo_path"_a.none() = nb::none(),
     "on_progress"_a.none() = nb::none());
  m.def("run_completion", [](std::shared_ptr<ChunkInfo> info, nb::handle rules, const std::string& start_chunk,
                             std::optional<std::string> start_section, std::uint64_t seed, bool carry_areas) {
    Arena arena;
    const Dict& given = dict_arg(rules, arena);
    runs::completion::Outcome outcome;
    {
      const nb::gil_scoped_release free;
      outcome = runs::completion::run(info, given, {start_chunk, start_section, seed, carry_areas, runs::completion::summoned_bosses()});
    }
    return from_value(runs::completion::as_dict(outcome, arena));
  }, "info"_a, "rules"_a, "start_chunk"_a = "12850", "start_section"_a.none() = "1", "seed"_a = 12850, "carry_areas"_a = true);
}

}  // namespace chunksim::binding
