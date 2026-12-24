// Cutting a leechfin, which the wiki times in prose and never in a recipe.
//
// **A knife action whose output upstream names as a loot table.** `Cut up a
// ~|leechfin|~` states `Output: "Leechfin loot"` - a bundle the wiki has no page
// for - so `recipe_rates`' `Output` join cannot land, which is the shape
// `costing/fishcutting.py` describes for a marlin. Unlike the marlin there is no
// `{{Recipe}}` to fall back to either: cutting a leechfin makes a *chance* of a
// blood sac rather than a product, so the wiki files it as prose on the fish's
// own page.
//
// That prose states both halves outright: "after initiating the cutting,
// subsequent leechfins will be automatically cut **once per tick** (which cannot
// be sped up), providing **20 Cooking experience** each".
//
// ### The fish is the whole cost, and it is charged in full
//
// A leechfin is a level-78 big-net catch that `costing/gathering.py` already
// models, and `derive/search.build_world_index` routes it properly because
// upstream states `Output: "Leechfin"` on the Fishing challenge - which is the
// difference from the bream beside it (`search.HAND_TASK_SOURCES`). So the cut
// is declared through `Heuristics.material_seconds_per_xp` and the walk answers
// for the catch, `costing/tarnished.py`'s arrangement.
//
// **Charged in full, which is the conservative reading.** The page says cutting
// "interrupts the fishing and reduces experience rates by about 40% when fishing
// and cutting a full inventory", so a player doing both loses part of a catch
// rather than all of one - and modelling that would need to know how the two
// activities interleave, which nothing states. Billing the whole catch is the
// same call `costing/stated.py` makes for the moss lizard's cook.
//
// **The headline is 120,000/hr and is not the answer**: one tick for 20
// experience. What a leechfin costs to catch is what decides this.
//
// Pure: the valid set and an item-walk callable come in.
#include "costing/activities.hpp"

namespace chunksim::costing::leechfin {
namespace {

constexpr const char* kSkill = "Cooking";
constexpr double kTickSeconds = 0.6;
constexpr double kSecondsPerHour = 3600.0;
// "Providing 20 Cooking experience each."
constexpr double kExperience = 20.0;
// "Automatically cut once per tick (which cannot be sped up)."
constexpr double kCutTicks = 1.0;
// Upstream's own challenge, and the item it eats.
constexpr const char* kTask = "Cut up a ~|leechfin|~";
constexpr const char* kFish = "Leechfin";
// Upstream states `Level: 1` - the fish is what gates this, not a Cooking
// level, and holding one means having reached Fishing 78 already.
constexpr int kOpensAt = 1;

// The cut alone, before the fish is charged.
double xp_per_hour() { return kExperience * kSecondsPerHour / (kCutTicks * kTickSeconds); }

}  // namespace

// `{"Cooking": (band,)}` where a map can reach the fish.
Methods methods(const Nested& valid) {
  Offers out;
  if (offered(valid, kSkill, kTask))
    out.add(kSkill, "leechfin", xp_per_hour(), kOpensAt, confirmed(), kTask);
  return std::move(out.found);
}

// `{task: seconds of fishing per experience}` for the cut.
//
// Nothing else fills this in: there is no `{{Recipe}}` for the cut, so
// `inputs.recipe_priced` never sees it - the same gap `costing/salvage.py`
// and `costing/tarnished.py` fill for their own families.
OMap<double> material_seconds_per_xp(const Nested& valid, const Collect& collect) {
  OMap<double> out;
  if (!offered(valid, kSkill, kTask)) return out;
  if (const auto seconds = collect(intern(kFish), 1.0); seconds && *seconds > 0)
    out[intern(kTask)] = *seconds / kExperience;
  return out;
}

}  // namespace chunksim::costing::leechfin
