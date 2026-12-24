// Everything `chunksim estimate` and the Estimate tab must agree about.
//
// **Two apps computed this twice and had already drifted.** `gui/server.py`'s
// `_heuristics_for` said in its own docstring that it "mirrors
// `cli._load_heuristics`", which is the shape of a bug rather than a design: the
// CLI passed `pinned_slayer` to `dps_bridge.enrich` and the GUI did not, so the
// same map priced differently depending on which app you asked.
//
// **And the divergence would not have stayed on screen.** `enrichment_key` hashes
// `PricingDigests{rates, overrides, library}`, where `overrides` is a digest of
// the *file* `heuristics/overrides.json` - identical for both apps. Nothing in the
// key records whether the pins inside that file were actually applied, so the two
// apps computed the same key and stored different values under it in a shared
// `cache/derived/`, last writer winning. Opening the Estimate tab could change
// what `chunksim estimate` printed for the same map, and the wrong number is a
// perfectly plausible one.
//
// It was latent rather than live: `heuristics/overrides.json` ships with `slayer`
// and `monsters` both empty, so the two agreed until someone used the file for
// what it is checked in for. Fixing the drift by unifying the code is what stops
// it recurring - a shared module cannot mirror itself out of step.
//
// Composition, not logic: every function here is the two apps' existing bodies
// moved verbatim. It touches disk through `cache.py` and reads the optional DPS
// extra through `dps_bridge`, which is why it sits beside them rather than in
// the pure layer - `cli.py` and `gui/server.py` are its only callers.
#pragma once
#include "costing/dps_bridge.hpp"
#include "costing/gathering.hpp"
#include "costing/item_walk.hpp"
#include "costing/levels.hpp"
#include "costing/recipe_rates.hpp"
#include "store/cache.hpp"

namespace chunksim::costing {

// The reference files, read once and carried.
//
// **One invocation, one read of each.** `heuristics/overrides.json` was read
// four times to answer a single `chunksim estimate` - by `load_heuristics`, by
// `level_overrides`, by `pinned_keys` and by `recipe_priced` - and the rate
// scrape three times to answer one `/api/roll`. None of them is expensive
// alone; what they were was a habit of asking disk for something the caller
// already had, which is also how the two apps came to answer differently.
//
// Nothing here needs the export, which is what lets a long-running
// `chunksim-gui` build it before it has parsed one. The half that does need the
// export is `Heuristics`, which `load_heuristics` still assembles, because
// `bossMonsters` and `slayerMonsters` come off the `ChunkInfo`.
//
// Frozen and passed as an argument, never a module global - a stale copy of
// this is a wrong number rather than a slow one, so the GUI's memo of it is
// validated against the files' own mtimes (`gui/derivation.py`).
//
// **Which map is being priced is part of what this holds**, because one of
// the layers belongs to a map. `overrides` is the *effective* corrections -
// the checked-in file with that map's own laid over it - so everything
// downstream (`load_heuristics`, `levels`, `pinned`, `recipe_priced`) gets
// the fourth layer without being told about it, which is the only way four
// readers of one merge stay agreed. The cost is that a `ReferenceBlobs` is
// now about one map, and `map_id` says which.
struct ReferenceBlobs {
  std::shared_ptr<const Arena> arena;  // owns the dicts below
  // `cache/reference/wiki_rates.json`, or `{}` when never fetched.
  const Dict *scraped = &kEmptyDict, *overrides = &kEmptyDict;
  // Whether that scrape was there at all - see `load_heuristics`.
  bool scraped_found = false;
  // `src/chunksim/heuristics/wiki_recipes.json`, parsed back into `Recipe`s.
  Recipes recipes;
  // `src/chunksim/heuristics/wiki_aliases.json` merged with
  // `recipe_rates.HAND_ALIASES`: upstream item names the wiki now files
  // elsewhere, so a rename reads as a rename rather than as a method with
  // no recipe. The fetched half is empty when never run, which prices
  // exactly as it did before the blob existed; the hand half never is.
  OMap<Sym> aliases;
  // `src/chunksim/heuristics/gathering.json`, indexed for lookup. **Not a
  // cache blob** - it ships with the package and only `chunksim
  // gather-tables` writes it - but it is read here with the rest because it
  // is the same kind of thing to every reader downstream: numbers the
  // estimator spends, read once per invocation and threaded.
  gathering::Tables gathering;
  // `src/chunksim/heuristics/courier_tasks.json`'s `data`: the wiki's 432
  // courier deliveries and the coordinates that place their thirty ports.
  // Read here with the rest for `gathering`'s reason - it is numbers the
  // estimator spends. Empty when never fetched, which prices courier tasks
  // exactly as they were before the blob existed, which is not at all.
  const Dict *courier = &kEmptyDict, *bounty = &kEmptyDict;
  // The last-fetched experience of the account linked to this map, and any
  // experience set by hand for it - `cache/players/<map>.json`, read from
  // disk. **Not fetched here**: see `cache.write_player` on why an estimate
  // makes no network call.
  SkillXp linked_experience;
  SkillXp set_experience;
  // The account's name, for anything that reports which one answered.
  Sym rsn = kNoSym;

  // The hand-set skill levels; see `level_overrides`.
  SkillLevels levels() const;                // the overrides' own
  std::unordered_set<Sym> pinned_training() const;
  std::unordered_set<Sym> pinned_monsters() const;
  OMap<std::unordered_set<Sym>> pinned_slayer() const;
};

// `load_recipes` over bytes already read.
Recipes recipes_from(const Dict& blob);
// Every layer, read from disk: the shipped scrapes, the corrections over them,
// and where `map_id` is given that map's own corrections and linked account.
std::shared_ptr<const ReferenceBlobs> load_reference(const cache::Root& root = {},
                                                     std::optional<std::string_view> map_id = {});

// The level to count each skill from, across all three layers.
//
// **One answer, because seven callers asked it.** Every one of them wrote
// `effective_levels(state, blobs)`, which was right while a level
// could only be raised by a hand-set override - and is wrong the moment a
// linked account can supply one, because a dict merge *replaces* where this
// has to `max`. See `costing/levels.resolve_levels` for the ordering and for
// why no layer may lower a skill.
SkillLevels effective_levels(const MapState& state, const ReferenceBlobs& blobs);

// The two layers merged, and whether the scraped one was there at all.
//
// Returns the flag rather than swallowing it: an estimate with no scrape
// still produces a plausible-looking total, and the difference is not small.
// Without it there are no superior mappings and no slayer assignment sizes,
// so every superior drop and every task-gated boss drop goes unpriced - on
// the real map, 19 unpriced items against 3, and a total ~3,000 hours light.
// Printing that quietly would be the worst of both.
Heuristics load_heuristics(const ChunkInfo& info, const ReferenceBlobs& blobs);

struct Gathered {
  Heuristics heuristics;
  Methods banded;
  gathering::Coverage coverage;
};
// `heuristics` with `costing/gathering`'s answers laid on.
//
// Three things go on, and they land in three different places because they
// answer three different questions:
//
// - **The rate at the method's opening level** replaces whatever the scrape
//   had, in `training`. See `gathering.apply` for why this layer wins where
//   `recipe_rates`' loses.
// - **The rest of the curve** goes into `computed`, which carries a level per
//   entry so `training_bands` can open each point where it belongs. A
//   gathering rate is a function of level and one number cannot be it.
// - **The seconds one resource costs** goes into `action_seconds`, which is
//   what `estimate._route_hours` charges for performing a challenge. That is
//   the join between this model and the production half: a log costs what
//   chopping one costs, rather than the four ticks
//   `estimate.DEFAULT_ACTION_SECONDS` stands in with.
//
// **The walk is charged the un-banked figure.** `NodeRate.seconds_per_item`
// drops the bank share deliberately: `estimate._route_hours` already charges
// a trip for the production action that consumes the material, and
// `recipe_rates.trip_seconds` is where. Charging both bills one walk to the
// bank twice, which is the error `training._material_cost` exists to prevent
// in the other direction.
Gathered gathered(const MapState& state, const Derived& derived, Heuristics heuristics, const ReferenceBlobs& blobs);

struct Reference;  // `estimate.hpp`
std::pair<Heuristics, RecipeCoverage> recipe_priced(const Reference& reference, const MapState& state, const Derived& derived);
struct PricedState {
  Heuristics heuristics;
  std::optional<dps_bridge::Coverage> coverage;     // unset without the calculator
  std::shared_ptr<const dps_bridge::Fights> fights;  // for the next state's `previous`
};
// `recipe_priced` with the combat layer on top: what an estimate is given.
//
// `previous` is an earlier state's fights. It changes how long this takes and
// not what it says. Nor does `spread`, which is threads for the fights.
PricedState priced_heuristics(const Reference& reference, const MapState& state, const Derived& derived,
                         std::shared_ptr<const dps_bridge::Fights> previous = {}, const dps_bridge::Spread& spread = {});

}  // namespace chunksim::costing
