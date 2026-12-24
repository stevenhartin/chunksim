// What level the player is at, and which monsters they can actually reach.
//
// Lifted out of `estimate.py` because of who imports it: `dps_bridge`, the two
// apps and `runs/batch.py` all want exactly these names and were pulling in the
// whole 1,100-line estimator to get them. Nothing here prices anything.
//
// **The map records no skill levels.** `maxSkill` is a declared cap and
// `passiveSkill` is what is reachable untrained, so `infer_levels` reads a *floor*
// out of the completed challenges instead - a ticked `Buy the Defence cape` proves
// 99 Defence. `goal_levels` then answers the other question: the level the chunk
// *ends* at, which is what `slayer.py` judges a master by.
//
// `reachable_providers` is the gate `dps_bridge` prices against - 188 of the
// export's 872 monsters on the real map - and it is **imported** there rather than
// reimplemented, so the gate cannot drift from the thing it gates.
#pragma once
#include <unordered_set>

#include "costing/heuristics.hpp"
#include "derive/search.hpp"

namespace chunksim::costing {

using SkillLevels = OMap<int>;
using SkillXp = OMap<std::int64_t>;

// The assignment a monster demands, **and where it demands it**.
//
// **The place is not decoration.** `Konar quo Maten` assigns by location and
// every one of his 93 task keys carries a ` - <place>` suffix, so a gate
// naming the bare `Hydras` matched none of them: on a map where he is the
// only master, every task-gated monster's drops went unpriced and any item
// with a second route was silently priced by the worse one.
//
// Carrying the place is what lets `slayer.MasterRate` join the two exactly
// rather than by prefix. Prefix alone would have been worse than the miss it
// fixes: 23 of Konar's task families span up to six locations, and summing
// their weights would shorten the wait for an assignment that only one of
// them satisfies - a boss reading *faster* than it is, which is this
// project's most productive bug shape.
struct TaskGate {
  Sym task = kNoSym;
  // The `taskUnlocks` location that demanded it, as the export spells it -
  // `Karuulm Slayer Dungeon`, `Slayer Tower#Basement`.
  Sym place = kNoSym;
};

// Monsters you must be *on a slayer task* to fight, and which task.
//
// Read out of `taskUnlocks['Monsters']`, whose entries are **per location**::
//
//     "Grotesque Guardians": {"Grotesque Guardians' Lair":
//                                 [{"Gargoyle task": "Nonskill"}]}
//     "Aberrant spectre":    {"Stronghold Slayer Cave":
//                                 [{"Aberrant spectre task": "Nonskill"}]}
//
// **Per location is the whole point, and reading it as per monster is
// wrong.** Aberrant spectres need a task in the Stronghold Slayer Cave and
// nowhere else - the Slayer Tower and three other chunks place them freely -
// so gating the monster outright made a 1/512 drop off them cost 1,707 hours
// instead of 8. A monster is gated here only when *every* reachable place
// that holds it demands a task; one open door is enough to walk through.
// Grotesque Guardians stay gated because their lair is the only place they
// exist.
//
// A `Nonskill` requirement named `<something> task` is the export's way of
// saying "only while assigned"; the other gates there are quests and are
// ordinary validity requirements `challenges.py` already enforces. The name
// maps back to a `codeItems.slayerTasks` key - `Gargoyle task` to the
// `Gargoyles` assignment - because that is where the weight lives.
OMap<TaskGate> task_gated_monsters(const ChunkInfo& info, const WorldIndex& world,
                                   const std::unordered_set<Sym>& reachable_places);

// The levels this chunk will *end* at: its floor raised to its goals.
//
// **What a chunk is working towards is as much a fact as what it has
// done.** The active goal for a skill carries the level it needs, and
// finishing the chunk means reaching it - Slayer here is inferred at 45 and
// aiming at 92, so 92 is the level that describes most of the chunk.
//
// Used for what a slayer master will *offer*, because that list is the one
// that holds for the tail of the chunk, and the tail is where the time
// goes. Not used for the XP still to earn: that is measured from the floor
// up, which is the whole point of the climb.
//
// Preferred over `maxSkill`, which is a cap the player declared rather than
// work they are committed to - Slayer's cap says 99 where the outstanding
// task says 92, and 92 is the number with a reason behind it.
SkillLevels goal_levels(const MapState& state, const Derived& derived, const SkillLevels& floor);

// What the player's levels must be *at least*, from what they have done.
//
// **A completed challenge is proof of its own level requirement.** The map
// records no skill levels, but it does record what has been ticked off, and
// `Buy the ~|Defence cape|~` is not something a player under 99 Defence has
// done. Taking the highest `Level` among each skill's completions turns the
// ledger into a floor: on the real map that is Defence 99, Attack 75,
// Strength 70 - none of which `passiveSkill` mentions at all.
//
// Better evidence than the alternatives, and the reason this exists.
// `maxSkill` is a *cap* the player declared, not a level they hold;
// `passiveSkill` is what a level is reachable without training, which on
// the real map names five skills. Both are taken into account - the highest
// of the three wins - because each is a floor and the best floor is the
// highest one.
//
// Still a floor, not a level: a player at 99 Attack who has ticked nothing
// above 75 reads as 75. `levels` in `heuristics/overrides.json` replaces it
// outright where that matters.
SkillLevels infer_levels(const MapState& state);

// What decided a skill's level, for a reader and for the interface.
inline constexpr const char* kFloor = "floor";
inline constexpr const char* kLinked = "linked";
inline constexpr const char* kSet = "set";
// A figure below the floor, which is refused rather than spent - see
// `resolve_levels`.
inline constexpr const char* kBelowFloor = "below-floor";

// One skill's level and where it came from.
struct SkillLevel {
  int level = 1;
  const char* source = kFloor;
  // The floor, carried so a caller can say what a refused figure fell under.
  int floor = 1;
  // The experience behind `level`, or `0` where the floor decided it.
  std::int64_t experience = 0;
};

// Every skill's level, and which of the three layers decided it.
//
// **Three sources, most specific first**: experience set by hand for this
// map, then the experience of the account linked to it, then the floor -
// `infer_levels` raised by any hand-set *level* in `overrides.json`, which
// is what this project answered with before an account could be linked.
//
// **No layer may lower a skill**, which is the rule that makes the whole
// thing safe to bolt on. A floor is a proof: a ticked `Buy the ~|Defence
// cape|~` is 99 Defence whatever an account says, and a linked account
// reading lower is a different account, a reset, or a typo. So every layer
// is `max`ed against the floor rather than trusted, and a figure that
// *would* have lowered one is reported as `BELOW_FLOOR` rather than quietly
// raised - the interface paints those red, because silently agreeing with a
// number you refused is the worse failure.
//
// Experience rather than levels, because that is what the hiscores publish
// and what a curve change survives. `model/experience.level_for_xp` is the
// one conversion.
OMap<SkillLevel> resolve_levels(const MapState& state, const SkillLevels& overrides, const SkillXp& linked = {},
                                const SkillXp& set = {});

// Just the numbers, for every caller that wants what it always wanted.
SkillLevels levels_from(const OMap<SkillLevel>& resolved);

// Everything on this map that can *hand you an item*, not just kill you.
//
// Monsters, objects and NPCs of `SourceIndex` together, all past their
// `taskUnlocks` gates. Monsters alone is the tempting wrong answer and was
// the first one: a `skillItems` activity is only *usually* a monster, so a
// monsters-only gate refused `Larran's big chest` - an Object - and with it
// the 34 drops behind it.
//
// **This is `_Walk.available`, and it is also the set worth pricing.**
// Every `Heuristics.kills_per_hour` lookup in this module is gated on it -
// `_kill_hours` takes a provider from it, `_superior_hours` refuses a base
// that is not in it, `_required_kills` skips a monster that is not - so a
// kill rate for anything outside it can never be spent. `dps_bridge.enrich`
// imports this rather than keeping its own copy, because the two agreeing
// is what makes restricting the pricing safe rather than lossy, and
// `tests/test_dps_bridge.py` pins them together.
std::unordered_set<Sym> reachable_providers(const Derived& derived);

}  // namespace chunksim::costing
