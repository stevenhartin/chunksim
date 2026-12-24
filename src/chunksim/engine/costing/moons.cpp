// Perilous Moons: three solo bosses, each weak to a melee style the other
// two resist, feeding one shared chest.
//
// **Why this needs `costing/dps_bridge.SCRIPTS`, not just `costing/encounter.py`.**
// `[[Perilous Moons]]`: "each Moon is weak to different melee styles... they
// all have low Defence level (60)... very high ranged and magic defence." The
// library's own stat blocks say exactly how much: Blue Moon carries
// `defence_crush=0` against `defence_stab=100`/`defence_slash=100`, Blood
// Moon `defence_slash=0` against the other two at `100`, the Eclipse Moon
// `defence_stab=0` the same way - and all three carry `defence_magic=500`/
// `defence_ranged=500`, ruling those out entirely. That is Zulrah's magma-form
// shape (one style takes nothing) repeated across a *melee substyle* axis
// `dps_bridge.build_loadouts` never resolved before this module: an ordinary
// `Melee` loadout is one weapon, ranked on the best of stab/slash/crush
// combined, so it is right for exactly one of the three Moons and wrong for
// the other two - a scythe (slash) would price the Blue Moon and the Eclipse
// Moon as if fought with a weapon two of their three melee defences actively
// resist.
//
// **The fix is `dps_bridge.MELEE_SUBSTYLES`**, added alongside this module:
// `Stab`/`Slash`/`Crush` loadouts, ranked on their own attack bonus rather
// than the best of the three, built from BiS picks `derived.bis.picks` has
// carried all along. Each Moon is registered here as its own one-phase
// `FightScript` - `hp_share=1.0`, no reduction window, `styles={the one
// substyle that actually damages it}` - so `dps_bridge.best_kill` resolves it
// through `_scripted_kill`, which filters `loadouts` down to that one style
// before the ordinary search ever runs. **One phase is still a script, not a
// plain kill**, for the same reason `costing/nightmare.py`'s single phase is:
// the style restriction has nowhere else to live.
//
// Ranged and Magic are excluded from every Moon's `styles` outright rather
// than left for the ordinary search to discover on its own - `defence_ranged`/
// `defence_magic=500` would already make either style look catastrophically
// slow, but "catastrophically slow" and "refused" are different answers, and
// this project refuses rather than approximates a fight nothing here has
// evidence anyone actually has.
//
// ### Why this is a chest, not three separate drop tables
//
// **The export carries none of it.** `Blue Moon`/`Blood Moon`/`Eclipse Moon`
// are absent from `drops` entirely - `chunksim chunkinfo`'s data has no table
// for any of the three - and the twelve unique armour/weapon pieces are gated
// behind `Lunar Chest`'s `Output`, itself equally absent. That is exactly the
// shape `costing/raids.py`'s module docstring describes for Chambers, Theatre
// and Tombs: a reward the export files under something with no table, priced
// at whatever `Heuristics.kills_per_hour` falls back to unless a module says
// otherwise.
//
// ### Where the numbers come from
//
// **Twelve items, one uniform chance.** `Money making guide/Moons of Peril`'s
// own `Output` fields are `1/224` for every one of the twelve pieces - four
// per Moon (`Eclipse atlatl`/helm/chestplate/tassets, `Dual macuahuitl`/helm/
// chestplate/tassets, `Blue moon spear`/helm/chestplate/tassets) - so
// `UNIQUE_CHANCE` is quoted from the guide rather than derived, the same way
// `costing/theatre.py`'s `TEAM_UNIQUE_CHANCE` is.
//
// **`kph = 10` at "kills all 3 bosses"** is the guide's own completion unit: one
// run is one full clear, matching `costing/theatre.py`'s "twenty minutes for a
// raid" reading rather than a per-boss rate. No party division applies - this
// is solo content, and the guide's own gear ("Bandos armour and a Zamorakian
// hasta" for the baseline 10kph, "maxed... Scythe of Vitur" for 14) is a single
// melee loadout throughout, unlike the Hydra's or Nightmare's ranged/magic
// oracle comparisons.
//
// ### What stays unmodelled
//
// Each Moon's special attacks (Blue Moon's weapon freeze, Blood Moon's jaguar
// swarm, Eclipse Moon's mimics) are avoidable per the wiki's own strategy
// sections and are not costed, matching every other boss module in this
// project. The order the three are fought in does not matter to this model,
// matching the wiki's own "the Moons can be fought in any order."
//
// Pure: `FightScript`/`Phase` construction only, no `osrs_dps` import - the
// Moons are registered into `dps_bridge.SCRIPTS` by that module, exactly as
// `hydra.py`/`nightmare.py`/`zulrah.py`/`sire.py`/`grotesque_guardians.py` are.
#include "costing/activities.hpp"
#include "costing/fightscripts.hpp"

namespace chunksim::costing::moons {
namespace {

const std::vector<const char*> kUniques{
    "Blue moon spear",  "Blue moon helm",    "Blue moon chestplate",    "Blue moon tassets",
    "Dual macuahuitl",  "Blood moon helm",   "Blood moon chestplate",   "Blood moon tassets",
    "Eclipse atlatl",   "Eclipse moon helm", "Eclipse moon chestplate", "Eclipse moon tassets",
};

// Upstream's own challenge for the raid's loot.
constexpr const char* kLootTask = "Perilous Moons loot*";
// Guide's own figure: `Money making guide/Moons of Peril`, `kph = 10` "at
// kills all 3 bosses" - one completion is one full clear, not one boss.
constexpr double kPublishedRunsPerHour = 10.0;
constexpr double kPublishedSeconds = 3600.0 / kPublishedRunsPerHour;
// The twelve uniques, split by which Moon awards them. Every one shares the
// guide's own `1/224` - see the module docstring.
constexpr double kUniqueChance = 1.0 / 224.0;



}  // namespace

// Each moon, met only in the style it is weak to: Ranged and Magic are refused
// outright rather than priced against a defence of 500.
std::vector<FightScript> scripts() {
  return {{"Blue Moon", {{.target = "Blue Moon", .hp_share = 1.0, .styles = only({Style::Crush})}}},
          {"Blood Moon", {{.target = "Blood Moon", .hp_share = 1.0, .styles = only({Style::Slash})}}},
          {"Eclipse Moon", {{.target = "Eclipse Moon#Regular", .hp_share = 1.0, .styles = only({Style::Stab})}}}};
}

// `{item: seconds}` for the item walk, at `PUBLISHED_SECONDS` - see
// `costing/raids.item_seconds` for the shape and the reason it is
// published rather than modelled: the goal walk runs before any
// DPS-derived rate exists, so there is no map-driven run duration to
// divide by yet.
OMap<double> item_seconds() {
  OMap<double> found;
  for (const char* item : kUniques) found[intern(item)] = kPublishedSeconds / kUniqueChance;
  found[intern("Atlatl dart")] = kPublishedSeconds / 1.0;
  return found;
}

}  // namespace chunksim::costing::moons
