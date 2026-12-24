// Rummaging vale offerings, where the totem you built decides the loot rate.
//
// **A reward table whose action this project already prices.** `Vale offerings`
// states its own mechanic in one sentence - "rummaging the offerings consumes
// **100** of them for one Vale Research Point and **one roll of the loot
// table**" - and `Vale Totems/Strategies` states how many offerings a totem
// leaves, per log tier: 20 for oak up to 105 for redwood. So the cost of one
// `Ent branch` is a chain of published numbers ending in something
// `costing/valetotems.py` already computes: what a totem costs once its five
// logs are charged.
//
//     seconds per item = totem seconds  x  100 / offerings per totem  /  share
//
// ### Why this is a flat cost and not a route
//
// `Ent branch` has three routes in the export and the walk can take none of
// them. The reward table is `65/399` - a non-`Always` member, which
// `estimate._route_hours`' certainty gate refuses by design, and rightly: it is
// the gate that stopped a defaulted pace being multiplied by a real drop chance.
// And the `Vale Research Exchange` route is a shop priced in `points`, a
// currency `DEFAULT_CURRENCY_PER_HOUR` deliberately refuses to invent a rate
// for.
//
// So this is priced the way `costing/yields.py` and `costing/herbs.py` are - a
// flat `{item: seconds}` the walk reads before it tries any route - and for the
// same reason those are: the pace behind it is real and computed, and routing a
// fractional share is what put 2.5 million calls into the fixpoint.
//
// **The pace here is better than a gathering curve, which is what makes the
// flat treatment safe.** `valetotems.seconds_per_totem` is not a default: it is
// the minigame's own 104 totems an hour plus the *item walk's own* cost of five
// logs, so a map that must chop redwood pays for chopping redwood.
//
// ### The tier is chosen by what an Ent branch costs, not by what a totem pays
//
// Offerings rise with the log - 20 to 105 - and so does the chopping, so which
// tier is cheapest per branch is a property of the map. `costing/valetotems.
// fletching_rate` makes the same choice for experience and can land somewhere
// else entirely; both are `max`/`min` over the same `affordable` list, which is
// why that helper is shared rather than duplicated.
//
// ### The shop is the same price and is not modelled
//
// A rummage pays one research point as well as one roll, and the exchange sells
// an `Ent branch` for **20** points - twenty rummages, against the roll's
// `399/65` = **6.14**. So the drop is 3.3x cheaper and a `points` rate could
// never be spent on a branch. The mask is the interesting one: 500 points is 500
// rummages and the pre-roll gives one every 500, so the wiki has priced the two
// routes identically and this takes the roll for both.
//
// ### Two items, hand-picked, because two is what the export needs
//
// `Ent branch` blocks four Fletching methods and `Greenman mask` two of the same
// four. The rest of the table - dirty arrowtips, bales of flax, blessed bone
// shards, feathers, roots, nests, seeds - is either already routable or wanted
// by nothing, and every one carries a *quantity range* (26-32, 400-500) where
// these two are flat singles. Adding one is a line; a rule over the table would
// be inventing a mean for eleven ranges nobody asked about.
//
// Pure: the valid set, the levels and the item walk come in as arguments.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::valeoffering {
namespace {

// Offerings one rummage consumes. **Stated**: "rummaging the offerings
// consumes 100 of them for one Vale Research Point and one roll".
constexpr double kOfferingsPerRummage = 100.0;
// `{item: rolls per rummage}` off `Vale offerings`' own tables. Both are
// quantity-1 rows, which is why only these two are here - see the module
// docstring.
const Lut<double> kShares = {
  // The Resources table, whose six rows are stated out of 399.
  {"Ent branch", 65.0 / 399.0},
  // The pre-roll, whose three rows sum to the 1/100 the page names.
  {"Greenman mask", 2.0 / 1000.0},
};



// How many rummages one of `item` takes, or nothing for what the table does not hold.
std::optional<double> rummages_for(Sym item) {
  const double* share = kShares.find(item);
  if (share == nullptr || *share == 0) return std::nullopt;
  return 1.0 / *share;
}

// Seconds one `item` costs, on whichever affordable totem buys it cheapest.
std::optional<double> seconds_for(Sym item, int level, const Collect& collect) {
  const auto rummages = rummages_for(item);
  if (!rummages) return std::nullopt;
  std::optional<double> best;
  for (const auto& [offerings, seconds] : valetotems::offerings(level, collect)) {
    if (offerings <= 0) continue;
    const double cost = seconds * kOfferingsPerRummage * *rummages / offerings;
    if (!best || cost < *best) best = cost;
  }
  return best;
}

}  // namespace

// `{item: seconds}` for the rewards a map can actually rummage for.
//
// **Gated on upstream's own Fletching challenge**, exactly as
// `valetotems.methods` is: what opens the minigame is Fletching 20 and the
// miniquest, and the derivation has already decided whether this map has
// them.
OMap<double> costs(const Nested& valid, const SkillLevels& levels, const Collect& collect) {
  OMap<double> found;
  if (!offered(valid, "Fletching", valetotems::kFletchingTask)) return found;
  // Floored at the minigame's own level rather than refused below it: the
  // challenge being valid is the statement that this map can play.
  const int level = std::max(level_in(levels, "Fletching"), valetotems::kOpensAt);
  for (const auto& [item, _] : kShares)
    if (const auto seconds = seconds_for(item, level, collect); seconds && *seconds > 0) found[item] = *seconds;
  return found;
}

}  // namespace chunksim::costing::valeoffering
