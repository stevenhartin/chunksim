// Forestry events: nine of them, and you do not choose which.
//
// **An hour of forestry is a share of all nine**, so no single event is a
// training method and pricing them separately would be the wrong shape twice
// over - it would let a reader pick the best one, and it would understate every
// skill that only one event pays.
//
// The arithmetic is three published numbers and one stated one:
//
// - *how many events an hour*, which is the stated one. Force-spawning is the
//   fastest way to meet them and `EVENTS_PER_HOUR` is what that is worth.
// - *how often each event comes up*, which is evenly: all nine are equally
//   likely, so each occurs `EVENTS_PER_HOUR / 9` times an hour.
// - *how many actions an event holds*, from `Forestry/Strategies`.
// - *what an action pays*, from the same table's formulas - which carry the
//   player's level, so the whole thing is a curve rather than a number.
//
// `remote/gathering.py` does the reading and the summing, because the level is
// written into each formula and evaluating wikitext is not this layer's job. What
// arrives here is `skill -> level -> experience from one of each event`, and all
// this module does is divide by nine and multiply by thirty.
//
// **It pays six skills at once**, which is what makes it worth modelling at all:
// Woodcutting reaches 110,794/hr at 99 and is the headline, but the same hour
// pays Construction, Thieving, Hunter, Fletching and Farming - none of them large,
// all of them otherwise invisible.
//
// The reachability gate is upstream's: every event challenge carries
// `Category: ["ForestryXp"]` and the export lists them per skill, so a map that
// cannot reach one never offers it.
//
// Pure: the table and the level come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::forestry {
namespace {

// Events met in an hour, by force-spawning them - the fastest way there is.
//
// **The one number here that is not read off a page.** Everything else is the
// wiki's own arithmetic; this is what a player can actually make happen, and
// it scales every skill's rate linearly.
constexpr double kEventsPerHour = 30.0;
// The category upstream tags an event challenge with.
constexpr const char* kForestryCategory = "ForestryXp";
// Only the challenges that are about *gaining experience* in an event, rather
// than the felling axes that share the category.
constexpr const char* kForestryPrefix = "Gain xp in the ";

// Experience an hour of forestry events pays `skill` at `level`.
//
// Each of the nine comes up `EVENTS_PER_HOUR / 9` times, so the sum over all
// nine is scaled once rather than each event being counted separately.
double rate_at(const Tables& tables, Sym skill, int level) {
  if (tables.forestry_events <= 0) return 0.0;
  const auto* by_level = tables.forestry.find(skill);
  if (by_level == nullptr) return 0.0;
  const auto paid = by_level->find(level);
  return (paid == by_level->end() ? 0.0 : paid->second) * (kEventsPerHour / tables.forestry_events);
}

}  // namespace

// `{skill: (...)}` for every skill a reachable event pays.
//
// One rate per skill, named for the activity rather than for whichever event
// the challenge happens to be about - a reader picking `Poacher` out of a
// tooltip would be picking an hour of all nine.
Methods methods(const Tables& tables, const ChunkInfo& info, const Nested& valid) {
  Offers out;
  const Sym category = intern(kForestryCategory);
  for (const auto& [skill, _] : valid) {
    std::string first;  // by name, which is the one the knob carries
    for (const Challenge* c : known_tasks(info, valid, str(skill)))
      if (const std::string& name = str(c->name); name.starts_with(kForestryPrefix) &&
          std::ranges::contains(names_in(*c, "Category"), category) && (first.empty() || name < first))
        first = name;
    if (first.empty() || !tables.forestry.contains(skill)) continue;
    for (const int level : levels_from(1))
      if (const double rate = rate_at(tables, skill, level); rate > 0)
        out.add(str(skill), "Forestry events", rate, level, confirmed(), first);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::forestry
