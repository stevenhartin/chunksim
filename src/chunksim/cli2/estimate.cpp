#include <algorithm>
#include "cli2/families.hpp"
#include "cli2/pricing.hpp"
#include "cli2/render.hpp"

// `chunksim estimate`: roughly how long the outstanding active tasks would take.
namespace chunksim::cli {
namespace {

using costing::EstimateResult;

std::string bucket_names() {
  std::string out;
  for (const char* name : costing::kBuckets) (out += out.empty() ? "" : ", ") += name;
  return out;
}

std::string grouped(double value, int digits) { return py::fixed(value, digits, true); }
std::string hours(double value, std::size_t width) { return py::rjust(grouped(value, 1), width) + "h"; }
std::string whole(std::int64_t value) { return comma(static_cast<std::size_t>(value)); }

// A source as the walk names it, less the prefix saying what sort of route it is.
std::string display_source(const std::string& source) {
  for (const std::string_view prefix : {"currency:", "spawn:", "shop:", "recipe:", "make:"})
    if (source.starts_with(prefix)) return source.substr(prefix.size());
  return source;
}

void print_masters(const EstimateResult& result) {
  if (result.slayer_masters.empty()) return;
  say("\n  " + py::ljust("slayer master", 18) + " " + py::rjust("xp/hr", 9) + " " + py::rjust("skip", 5) + " " +
      py::rjust("pts/task", 9) + " " + py::rjust("no data", 8) + "  sup. unique");
  const auto percent = [](double share) { return py::fixed(share * 100, 0) + "%"; };
  for (const auto& rate : result.slayer_masters) {
    const double* held = result.superior_rolls.find(rate.master);
    const double rolls = held != nullptr ? *held : 0.0;
    const bool chosen = result.slayer && result.slayer->master == rate.master;
    std::string points = py::fixed(rate.points_delta, 1);
    if (!points.starts_with('-')) points.insert(0, "+");
    say(std::string(chosen ? "  *" : "   ") + py::ljust(str(rate.master), 18) + " " + py::rjust(grouped(rate.xp_per_hour, 0), 9) + " " +
        py::rjust(percent(rate.skip_rate), 5) + " " + py::rjust(points, 9) + " " + py::rjust(percent(rate.unpriced), 8) + "  " +
        (rolls > 0 ? "1 per " + grouped(1 / rolls, 0) + "h" : "none"));
  }
  say("  * used by the estimate (fastest); the others are shown to compare");
  say("  skip = share of *offered* tasks whose monsters this map cannot reach");
  say("  pts/task = points earned, less points paid skipping those; negative bleeds points");
  say("  sup. unique = how often the shared superior table rolls - imbued heart,");
  say("  eternal gem, dust and mist battlestaff. A superior itself spawns far");
  say("  more often; the unique off one is what the hours are spent on");
  say("  all four assume this chunk's end levels - the task list you will");
  say("  spend most of it on - not the levels you hold today");
}

void print_warnings(const EstimateResult& result, bool scraped_found) {
  if (!scraped_found)
    say("\nno cached wiki rates: every rate below is a default.\n  run: chunksim heuristics   (superior and task-gated drops cannot be priced "
        "without it)");
  std::vector<std::string> defaulted;
  for (const auto& skill : result.skills)
    if (skill.defaulted) defaulted.push_back(str(skill.skill));
  if (!defaulted.empty()) {
    std::ranges::sort(defaulted);
    std::string names;
    for (const std::string& name : defaulted) (names += names.empty() ? "" : ", ") += name;
    say("\n" + std::to_string(defaulted.size()) + " skill(s) using the default training rate: " + names);
    say("  correct them in heuristics/overrides.json - see heuristics.py");
  }
  if (!result.slayer) return;
  const auto& slayer = *result.slayer;
  if (slayer.coverage < 0.5)
    say("\nslayer: only " + py::fixed(slayer.coverage * 100, 0) + "% of " + str(slayer.master) +
        "'s task weight is reachable, so its rate is optimistic (see slayer.py)");
  if (slayer.unpriced > 0.05) {
    say("\nslayer: " + py::fixed(slayer.unpriced * 100, 0) + "% of " + str(slayer.master) +
        "'s task weight has no rate data - reachable, but not costed");
    say("  add them under `slayer` in heuristics/overrides.json");
  }
}

std::string climb(int from, bool raised, int to, std::int64_t xp) {
  return py::rjust(std::to_string(from), 3) + (raised ? "*" : "") + " -> " + py::ljust(std::to_string(to), 3) + " " + py::rjust(whole(xp), 10) + " xp";
}

void print_skilling(const EstimateResult& result) {
  std::vector<const costing::SkillEstimate*> skills;
  for (const auto& skill : result.skills) skills.push_back(&skill);
  std::ranges::stable_sort(skills, {}, [](const auto* skill) { return -skill->hours; });
  for (const auto* skill : skills) {
    say("  " + py::ljust(str(skill->skill), 13) + " " +
        climb(skill->effective_level, skill->effective_level != skill->current_level, skill->target_level, skill->xp) + " @ " +
        py::rjust(grouped(skill->xp_per_hour, 0), 9) + "/hr = " + hours(skill->hours, 7) + "  " + skill->method +
        (skill->defaulted ? " (default rate)" : ""));
    double gathering = 0;
    std::vector<double> parts;
    for (const auto& band : skill->bands) {
      parts.push_back(band.material_hours());
      if (skill->bands.size() == 1) continue;
      say("      " + climb(band.level_from, false, band.level_to, band.xp) + " @ " + py::rjust(grouped(band.xp_per_hour, 0), 9) +
          "/hr = " + hours(band.hours(), 7) + "  " + band.method + (band.method.empty() ? "  (no rate known)" : "") + "  [" + str(band.match) +
          "]");
    }
    gathering = py::sum(parts);
    if (gathering > 0.05)
      say("      * " + grouped(gathering, 1) + "h of that is gathering what the method consumes, which published rates assume you have");
    if (skill->xp_from_quests != 0) say("      * " + whole(skill->xp_from_quests) + " xp of that climb is paid by quests this map can finish");
    if (skill->days != 0)
      say("      * " + grouped(skill->days, 0) + " days of calendar time at that schedule - the hours above are clicking, not waiting");
  }
  for (const auto& refused : result.unpriced_skills)
    say("  " + py::ljust(str(refused.skill), 13) + " " + climb(refused.current_level, false, refused.target_level, refused.xp) +
        "   not priced: " + refused.reason);
  for (const auto& lamp : result.unallocated_quest_xp) {
    std::string where;
    for (const std::string& name : lamp.skills) (where += where.empty() ? "" : ", ") += name;
    say("  unspent      " + std::to_string(lamp.count) + " x " + whole(lamp.xp) + " xp from " + lamp.quest + " -> " +
        (where.empty() ? "any skill" : where));
  }
  print_masters(result);
}

void more_line(Limit limit, std::size_t count) {
  if (limit && static_cast<std::int64_t>(count) > *limit)
    say("  ... and " + std::to_string(static_cast<std::int64_t>(count) - *limit) + " more (--limit " + std::to_string(count) + " to see all)");
}

void print_sources(const EstimateResult& result, const std::string& bucket, Limit limit) {
  const auto groups = result.sources_in(bucket);
  const auto covers = [](const costing::ItemEstimate& item) { return item.tasks.size() > 1 ? " x" + std::to_string(item.tasks.size()) : ""; };
  for (std::size_t i = 0; i < capped(limit, groups.size()); ++i) {
    const auto& [source, spent, items] = groups[i];
    if (items.size() == 1) {
      say("  " + hours(spent, 8) + " " + display_source(source) + covers(*items.front()));
      continue;
    }
    const bool together = std::ranges::all_of(items, [&](const auto* item) { return item->source == items.front()->source; });
    say("  " + hours(spent, 8) + " " + display_source(source) + "  (" + std::to_string(items.size()) + " items, " +
        (together ? "earned together)" : "priced separately)"));
    for (const auto* item : items) say("      " + hours(item->hours, 8) + " " + item->item + covers(*item));
  }
  more_line(limit, groups.size());
}

void print_estimate(const PricedMap& priced, const EstimateResult& result, const std::string& map_id, const std::optional<std::string>& bucket,
                    Limit limit) {
  say("map          " + map_id);
  if (const auto& found = priced.pricing.coverage; found && (found->monsters > 0 || found->slayer_tasks > 0)) {
    std::string styles;
    for (const std::string& style : found->styles) (styles += styles.empty() ? "" : "/") += style;
    say("dps calc     " + std::to_string(found->monsters) + " of " + std::to_string(found->offered) + " reachable monsters, " +
        std::to_string(found->slayer_tasks) + " slayer tasks (" + styles +
        (found->pinned > 0 ? ", " + std::to_string(found->pinned) + " pinned" : "") + ")");
  }
  for (const auto& [name, spent] : result.buckets())
    if (!bucket || *bucket == name) say(py::ljust(name, 12) + " " + hours(spent, 9));
  if (!bucket) {
    say(py::ljust("total", 12) + " " + hours(result.total_hours(), 9));
    if (!result.unpriced.empty()) say("unpriced     " + std::to_string(result.unpriced.size()) + " (no priceable route - see estimate.py)");
    print_warnings(result, priced.reference->blobs->scraped_found);
  } else if (*bucket == "skilling") {
    print_skilling(result);
  } else if (*bucket == "quests") {
    const auto rows = result.in_bucket(*bucket);
    for (std::size_t i = 0; i < capped(limit, rows.size()); ++i)
      say("  " + hours(rows[i]->hours, 8) + " " + py::ljust(strip_task_markup(rows[i]->task), 48) + " " + rows[i]->detail);
    more_line(limit, rows.size());
  } else {
    print_sources(result, *bucket, limit);
  }
}

int estimate(Namespace& args) {
  const auto bucket = args.text("bucket");
  if (bucket && !std::ranges::contains(costing::kBuckets, std::string_view(*bucket)))
    return error("unknown bucket " + py::repr(std::string_view(*bucket)) + " (expected one of " + bucket_names() + ")");
  const std::string map_id = args.required("map_id");
  RatesAhead rates(map_id);
  const Loaded loaded = load_state(args);
  rates.meet(loaded.world);
  const auto derived = derive_cached(args, loaded);
  const PricedMap priced = price_map(loaded, loaded.unlocked(), *derived, rates, args.flag("recompute"));
  const EstimateResult result = costing::estimate(*priced.reference, loaded.state(), *derived, priced.pricing.heuristics,
                                                  costing::effective_levels(loaded.state(), *priced.reference->blobs));
  if (!json_only(args)) print_estimate(priced, result, map_id, bucket, args.integer("limit"));
  if (const auto path = args.text("export_json")) {
    Arena arena;
    Dict* out = arena.dict();
    (*out)[intern("map_id")] = text_value(map_id);
    (*out)[intern("scraped_rates")] = Value::boolean(priced.reference->blobs->scraped_found);
    (*out)[intern("dps")] = priced.pricing.coverage ? costing::as_dict(*priced.pricing.coverage, arena) : Value{};
    for (const auto& [key, value] : *costing::as_dict(result, arena).dict) (*out)[key] = value;
    emit_json(Value::of(out), *path);
  }
  return 0;
}

}  // namespace

void add_estimate(Parser& root) {
  Parser& parser = root.command("estimate", "roughly how long the outstanding active tasks would take");
  parser.positional("bucket", "drill into one bucket, one of: " + bucket_names()).shown("BUCKET");
  parser.option("--limit", "cap the tasks listed for BUCKET").of(argparse::Type::Int);
  add_map(parser);
  add_derivation(parser);
  parser.func = estimate;
}

}  // namespace chunksim::cli
