// The Gauntlet and the Corrupted Gauntlet: a preparation phase that dwarfs
// the boss fight, and a reward chest the export has no table for.
//
// **Why the boss's own time-to-kill is not this activity's kill rate.** Both
// variants are "the player is given a limited amount of time to explore a
// randomly generated dungeon layout, gather various resources and supplies...
// all in preparation to defeat the [[Crystalline Hunllef]]" - up to a
// published cap (`[[The Gauntlet]]`: "The player has 10 minutes to prepare...
// If the timer runs out, the player will automatically get teleported into
// the boss room") before the fight this project's own damage model prices even
// starts. A model that only asked `dps_bridge` "how long does Crystalline
// Hunllef take" and multiplied would be answering the same question
// `costing/tzhaar.py`'s own docstring names for the Fight Caves: right about
// the fight, silent about everything that has to happen before it.
//
// ### `PREP_SECONDS` is this project's own figure, not the wiki's
//
// The 10-minute (600s) and 7-minute-30 (450s) numbers on `[[The Gauntlet]]`
// are the **caps** the timer enforces, not how long an efficient player
// actually spends - most of that budget is slack for a player still gathering
// what they need, and a model spending the whole cap every run would
// overstate the common case badly. Nothing on the wiki states a typical
// efficient prep duration for either variant, so `PREP_SECONDS` here is
// stated as this project's own accepted estimate: **2-3 minutes for the
// regular Gauntlet, 5-6 minutes for the Corrupted Gauntlet**, and the
// midpoint of each band (150s, 330s) is what `plans()` spends. This is the
// same shape `costing/tzhaar.py`'s `PER_WAVE_SECONDS` and `RUN_SECONDS` are -
// an invented number standing in because nothing published one - and every
// rate this module produces is therefore a `GUESS` by the same rule.
//
// ### The boss needs no `FightScript`
//
// Both `Crystalline Hunllef` and `Corrupted Hunllef` carry **uniform defence
// across every damage type** in `osrs_dps` - `20` against stab/slash/crush/
// magic/ranged alike, for both - so unlike Perilous Moons there is no style a
// generic loadout gets wrong: whichever of Melee/Ranged/Magic the map's own
// BiS search prefers is exactly as good against either Hunllef as any other,
// numerically. The shield that forces a player to alternate between two
// attack styles mid-fight is real but is a *player-execution* mechanic, not a
// static defence differential `osrs_dps`'s own stat block encodes or a
// published downtime duration this project could cite - so, matching the
// refusal already stated for Araxxor, Cerberus and Sol Heredit, this module
// prices the fight as a plain damage race and states the omission rather than
// inventing a switch-overhead constant nothing publishes.
//
// ### The chest, and why one module answers for both variants
//
// `Reward chest The Gauntlet loot*`'s own `Output` is `Reward Chest (The
// Gauntlet)`, absent from `drops` entirely - the same gap `costing/raids.py`,
// `costing/barrows.py`, `costing/colosseum.py` and `costing/moons.py` each
// close for their own chest. **There is only one `(The Gauntlet)`
// collection-log category, not two** - the export gates `Crystal armour
// seed`, `Crystal weapon seed`, `Enhanced crystal weapon seed` and `Youngllef`
// under it regardless of which Hunllef gave them, matching `[[The
// Gauntlet]]`'s own tables: both variants can drop all four, at different
// rates. `item_seconds` therefore takes the **faster of the two variants per
// item**, the same "offer the best available" choice `costing/raids.best_for`
// makes for a named unique - `Gauntlet cape` is the one exception, guaranteed
// on a Corrupted completion and entirely absent from the regular table.
//
// **Every seed and the pet are independent per-completion rolls, not
// multiplied by how many times the main table is rolled.** `[[Reward Chest
// (The Gauntlet)]]`: "roll twice on the regular loot table" / "roll three
// times on the corrupted loot table" describes the ordinary
// weapons/runes/gems/other pool; "each item on the tertiary tables is rolled
// independently" is the seeds and the pet, and the money-making guide's own
// `Output` fields confirm it - `1*(1/2000)`, not `2*(1/2000)`.
//
// ### Corrupted needs a regular completion first
//
// "After completing the Gauntlet once, players may try the Corrupted
// Gauntlet" - a one-time prerequisite, exactly the shape
// `costing/tzhaar.py`'s `INFERNO_ENTRY_COST` is for the Inferno's fire cape,
// and priced the same way: one regular run, added once rather than per run.
//
// Pure: `FightPlan`/`PuzzlePlan` construction only, no `osrs_dps` import.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::gauntlet {
namespace {

// Upstream's own challenge for the chest's loot - one category, both
// variants. See the module docstring.
constexpr const char* kLootTask = "Reward chest The Gauntlet loot*";
// `{item: chance one completion gives it}`, per variant - `[[Reward Chest
// (The Gauntlet)]]`'s own tertiary tables, matching the money-making
// guides' `Output` fields exactly. `Gauntlet cape` is corrupted-only,
// "awarded if the player does not already have" one - priced as guaranteed
// here, matching every other guaranteed-once reward in this subpackage
// (`costing/colosseum.py`'s quiver, `costing/tzhaar.py`'s capes).
const Lut<Lut<double>> kUniqueChance = {
  {kRegular, {
      {"Crystal weapon seed", 1.0 / 120},
      {"Crystal armour seed", 1.0 / 120},
      {"Enhanced crystal weapon seed", 1.0 / 2000},
      {"Youngllef", 1.0 / 2000},
  }},
  {kCorrupted, {
      {"Crystal weapon seed", 1.0 / 50},
      {"Crystal armour seed", 1.0 / 50},
      {"Enhanced crystal weapon seed", 1.0 / 400},
      {"Youngllef", 1.0 / 800},
      {"Gauntlet cape", 1.0},
  }},
};

double run_seconds(std::string_view variant, const OMap<double>& overrides) {
  const double* got = overrides.find(intern(variant));
  return got != nullptr && *got > 0 ? *got : variant == kCorrupted ? kCorruptedSeconds : kPublishedSeconds;
}

}  // namespace

// Seconds for **one** kill of `monster`, one of the two Hunllefs, or
// `None`.
//
// A run's boss is the run - `costing/instanced.py`'s own reason for
// existing - so this is `total_seconds` plus, for the Corrupted Hunllef,
// one regular completion's published total, matching
// `costing/tzhaar.kill_seconds`'s own shape for the Inferno's entry fee.
std::optional<double> kill_seconds(std::string_view monster, const OMap<double>& overrides) {
  if (monster == kHunllef) return run_seconds(kRegular, overrides);
  // The crystalline one has to be beaten before the corrupted one opens.
  if (monster == kCorruptedHunllef) return run_seconds(kCorrupted, overrides) + run_seconds(kRegular, overrides);
  return std::nullopt;
}

// `{item: seconds}` for the item walk, at `PUBLISHED_SECONDS` - see
// `costing/raids.item_seconds` for the shape and the reason it is
// published rather than modelled at this point in the pipeline.
//
// **The Corrupted Gauntlet's own entries carry a regular completion**, its
// published unlock condition, matching `costing/tzhaar.item_seconds`'s
// own Inferno entries carrying a Fight Caves run.
OMap<double> item_seconds() {
  const Lut<double>& regular = *kUniqueChance.find(intern(kRegular));
  const Lut<double>& corrupted = *kUniqueChance.find(intern(kCorrupted));
  OMap<double> found;
  for (const Lut<double>* table : {&regular, &corrupted})
    for (const auto& [item, _] : *table) {
      const double *often = regular.find(item), *better = corrupted.find(item);
      const bool hard = better != nullptr && (often == nullptr || *better > *often);
      const double chance = hard ? *better : *often;
      if (chance > 0) found[item] = (hard ? kCorruptedSeconds + kPublishedSeconds : kPublishedSeconds) / chance;
    }
  return found;
}

}  // namespace chunksim::costing::gauntlet
