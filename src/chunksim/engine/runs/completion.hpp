// Run one account from a fixed, known-good start to the game's own
// completion state, auto-completing every valid Skills/Sailing/Combat/Quest/
// Diary/Extra task before each roll, and report exactly where and why it
// stopped.
//
// Framed as a diagnostic, not a Monte-Carlo sample: `run_chunkman` starts on
// chunk `12850` (Lumbridge) - never a random bootstrap roll, since `unlocked`
// is never empty here - under a **fixed** rules mapping the caller supplies
// (`maxed_account_state`'s own docstring says why the real cached map `fray`'s
// rules, not `default_rules()`, is the one this project's own regression test
// pins), with every skill already at 99 and nothing completed. One seed, one
// run: multi-seed sampling was considered and set aside in favour of fixing
// the start point, which is the actual source of the "got stuck for reasons
// that don't generalise" failure mode this exists to catch.
//
// **The start also seeds a spawn-point `manual_sections` override
// (`start_section`, see `run_chunkman`'s own docstring) - without it the run
// is stuck on step 0.** Chunk `12850` alone reaches no neighbour in any
// direction under the ordinary `Connect` graph: its own sections all require
// another chunk's section to already be open, and none of its neighbours'
// declared connections target its section `0` (the one every unlocked chunk
// gets for free) either. This is a real property of the export, not a bug -
// it reflects a teleport placing the account inside a *specific* section
// (`12850-1`) that the `Connect` graph has no vocabulary for, since that
// graph only ever describes walking between already-reachable places.
//
// **Why `completed_challenges` is mutated and re-derived, not left as
// bookkeeping.** `challenges.calc_challenges` reads `completed_challenges`
// through `_highest_completed_levels`/`_level_attainable`: for a real Skill
// category whose primary training method is not yet reachable, having already
// completed a task at level L lets other <=L tasks in that skill validate
// anyway. `Quest`/`Diary`/`Extra`/`Nonskill`/`Sailing`/`Combat` never read
// this (their `trainable` lookup always defaults `True`), so only the Skills
// half of the auto-complete step can change what rolls next - but it can, so
// the loop re-derives after applying a step's completions rather than
// deferring the effect to the following roll. The re-derive is skipped
// whenever a step found nothing new, which is the common case once every
// skill has found a trainable route.
//
// **What "auto-complete" covers.** Every one of the 23 real skills, plus
// `Sailing` and `Combat` (both real, distinct `chunk_info.challenges`
// categories - `Sailing` alone is 243 entries), plus `Quest`/`Diary`/`Extra`.
// Deliberately **not** `Nonskill` - it houses structural `UnlocksArea`/
// `ConnectsSections`/shooting-star/clue entries, not player tasks, and
// completing one has no derivation effect anyway (see the correction above:
// only a Skill category's own untrainable-skill escape hatch reads
// `completed_challenges` at all).
//
// **A second, narrower auto-completion runs alongside it: location-summoned
// bosses.** `_auto_grant_summoned_bosses` grants `manual_monsters['Monsters']`
// entries the moment `KNOWN_LOCATION_SUMMONED_BOSSES`' chunk/section is
// reachable - a boss like The Mimic has no chunk-resident `Monster` entry at
// all (it's summoned by an item, not standing in the world), so nothing
// `sources.gather_chunks_info` reads can ever grant it, and `manual_monsters`
// is upstream's own real escape hatch for exactly this. See that registry's
// own comment for why this stays scoped to chunkman's ceiling account rather
// than joining `quest_jumps`/`object_links` in core derivation.
//
// Terminates two ways: the neighbour pool comes up empty (**stuck** - the
// failure case this project wants recorded, not just noticed) or every one of
// the export's rollable chunks (`len(chunk_info.sections)`) is unlocked
// (**complete**). Persistence is in-memory only while the simulation runs -
// no `cache/maps/edited/` writes per step, matching how this project's own
// oracle tests already build `MapState` objects directly and loop `derive()`.
// A report is written once, at the end, by `write_report`/`summarize`.
//
// **The one exception, and it is deliberate: a *stuck* run's final state gets
// persisted as a real cached map, via `persist_stuck_state`.** A successful
// run never does - the whole point is a broken state is worth loading with
// this project's own CLI/GUI (`chunksim show --map chunkman-stuck`,
// `chunksim tasks --map chunkman-stuck`, the GUI's chunk panel) to dig into
// *why*, and a run that finished cleanly has nothing to dig into.
// `persist_stuck_state` is never called automatically by `run_chunkman` -
// the caller decides, and does so only on `outcome.stuck`.
//
// Reuses `simulate.roll_pool` rather than reimplementing chunk selection -
// there is exactly one uniform-random-pick mechanism in this project and this
// module is a second caller of it, not a second copy. Reuses `batch.save_edit`
// for the one persisted artifact, for the same reason.
#pragma once
#include "runs/simulate.hpp"

namespace chunksim::runs::completion {

struct Step {
  int order = 0;
  std::size_t pool_size = 0;  // before the roll
  std::vector<std::pair<std::string, std::vector<Sym>>> completed;  // category -> names, sorted
  std::optional<UnlockDelta> delta;  // unset where the pool was empty
};
struct Tally {
  std::string category;
  std::size_t valid = 0, completed = 0;
};
struct Outcome {
  bool stuck = false;
  std::vector<Step> steps;
  Dict unlocked;
  std::vector<std::pair<Sym, std::string>> rejected;  // a stuck run's neighbours, and why each is not one
  bool every_chunk = false;
  std::vector<Sym> quests, diaries, combat_achievements, bosses;  // what was never reached, sorted
  std::vector<Tally> tallies;
  Dict summoned;  // monsters granted by hand
  bool met() const {
    return every_chunk && quests.empty() && diaries.empty() && combat_achievements.empty() && bosses.empty();
  }
};
Value as_dict(const Outcome& outcome, Arena& arena);

// A boss with no chunk of its own, met the moment a place is reachable.
struct SummonedBoss {
  std::string monster, chunk, section;
};
const std::vector<SummonedBoss>& summoned_bosses();

struct Options {
  std::string start_chunk = "12850";
  std::optional<std::string> start_section = "1";
  std::uint64_t seed = 12850;
  bool carry_areas = true;
  std::vector<SummonedBoss> bosses = summoned_bosses();
};
// Play a maxed account from one chunk until nothing is left to roll.
Outcome run(std::shared_ptr<const ChunkInfo> info, const Dict& rules, const Options& options = {});

}  // namespace chunksim::runs::completion
