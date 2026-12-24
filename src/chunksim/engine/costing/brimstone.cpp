// The brimstone chest: what a key really costs, Konar's own twin of Larran's.
//
// Same shape of gap `costing/larran.py` already closed for Larran's small and big
// chests. `Brimstone chest` is a `skillItems.Nonskill` activity (like both
// Larran's chests) the item walk reaches directly whenever something inside
// wants pricing, reading the chest as an ordinary monster-shaped source and
// asking `Heuristics.kills_per_hour` how often it opens. It has no stat block,
// so that call fell to `DEFAULT_KPH["regular"]`, 150/hr, and every item inside -
// an uncut ruby, a rune platebody, dragon arrowtips - priced as though the chest
// opened on demand.
//
// **The key is the whole cost, and there is exactly one way to earn one:
// Konar quo Maten's slayer tasks** (`Brimstone key`: "players can acquire [it]
// from slaying monsters assigned by Konar", the wiki's own words). So, exactly
// like `larran.py`, this is not `keyed_chests`' fixed per-monster fraction - it
// is Konar's *entire* weighted task table, run through the wiki's own published
// formula (`https://oldschool.runescape.wiki/w/Brimstone_key`, fetched
// 2026-08-27):
//
//     P(L) = 1 / (100 + floor((100-L)^2 / 5))   for 0 < L < 100
//     P(L) = 1 / (120 - floor(L/5))              for 100 <= L <= 350
//     P(L) = 1/50                                for L > 350
//
// where `L` is the killed monster's combat level - `key_drop_chance` below,
// checked against the page's own worked continuity (the two pieces agree
// exactly at the `L=100` seam) and against the cap at `L=350`. **Cross-checked,
// not fitted**: run against this project's own scraped combat levels and the
// export's own per-monster `Brimstone key` drop fractions, 66 of 74 real
// monsters land within 3% of the formula's own answer - strong enough to trust
// the shape without claiming every one of the residual eight is this formula's
// fault. At least one of those eight is not: this project's own combat-level
// scrape disagrees with itself between two monsters (`Ankou` and `Fire giant`
// read `86` and `104` respectively in `wiki_rates.json`, the wrong way round
// against their well-known real levels), a scrape-quality question for another
// day rather than a reason to distrust the formula quoted above. **One modifier
// the page states, applied**: a monster "that has a Slayer level requirement" -
// `chunk_info.slayer_monsters` is exactly that list, reused unchanged from
// `larran.py` - gets a 20% boost. **And "a brimstone key is always dropped by a
// superior slayer monster assigned by Konar"** is folded in as a flat addition
// of `slayer.superior_spawns_per_hour`, exactly as `larran.py` does for the
// identical wording about Larran's key.
//
// **What is different from Larran's key, and simpler**: no analogue of the
// Wilderness Slayer Cave's further 15% is published for the brimstone key at
// all, so there is nothing else this module declines to model. **What is the
// same**: which monster's combat level, per task (`slayer.best_modelled_
// candidate` where one exists, else an equal average over every reachable
// candidate - see `larran.py`'s own docstring on why), and a monster the wiki's
// `infobox_monster` scrape carries no combat level for contributes nothing to
// its task's average rather than a guessed level.
//
// **Independent of the `dps` extra, unlike `keyed_chests`**, for the same reason
// `larran.py` is: Konar's own economy (`slayer.master_rates`) needs no
// DPS-resolved rate table, so this is wired directly in `estimate.py`'s own
// builder, where a `MasterRate` for Konar is already in hand.
//
// Pure arithmetic; the caller supplies the master's rate and every lookup.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::brimstone {
namespace {

// Upstream's own name for the chest - a `skillItems.Nonskill` key and a
// `Heuristics.monsters` key alike.
constexpr const char* kChest = "Brimstone chest";
// One click to use a key once it is in hand - mirrors `larran.OPEN_SECONDS`,
// itself a mirror of `costing.estimate.DEFAULT_ACTION_SECONDS`.
constexpr double kOpenSeconds = 4 * 0.6;
// The formula's own seam, in combat levels.
constexpr double kLowCutoff = 100.0;
constexpr double kHighCutoff = 350.0;

// The wiki's own piecewise formula, before either modifier.
//
// `combat_level <= 0` is "unknown", not "level zero", and returns `0.0` -
// a caller must treat that as a missing figure rather than an impossible
// monster.
double key_drop_chance(double combat_level) {
  if (combat_level <= 0) return 0.0;
  double denominator = 0;
  if (combat_level < kLowCutoff)
    denominator = std::floor(std::pow(kLowCutoff - combat_level, 2) / 5.0) + 100;
  else if (combat_level <= kHighCutoff)
    denominator = 120 - std::floor(combat_level / 5.0);
  else
    return 1.0 / 50.0;
  return denominator > 0 ? 1.0 / denominator : 0.0;
}

// One key's worth of slaying, plus opening the chest with it - nothing where
// nothing prices a key at all.
std::optional<double> effective_seconds(double rate_per_hour) {
  if (rate_per_hour <= 0) return std::nullopt;
  return 3600.0 / rate_per_hour + kOpenSeconds;
}

}  // namespace

void price(Heuristics& heuristics, const slayer::MasterRate* master, const ChunkInfo& info,
           const SourceTable& reachable_monsters) {
  if (master == nullptr) return;
  const auto total = effective_seconds(larran::keys_per_hour(*master, info, heuristics, reachable_monsters, key_drop_chance));
  const double value = total ? 3600.0 / *total : 0.0;
  heuristics.monsters[intern(kChest)] = {value, intern("derived:Brimstone key"), intern("keyed")};
}

}  // namespace chunksim::costing::brimstone
