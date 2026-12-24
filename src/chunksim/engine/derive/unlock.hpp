// What a single chunk unlock adds, attributed to the unlock that caused it.
//
// `ChallengeResult.valid` (`challenges.py`) very nearly only grows as chunks
// are added: almost every requirement this project checks is a *presence*
// check (an item/object/monster/npc/chunk/prerequisite-task existing), so a
// larger unlocked set can only add sources, never remove them. That makes
// `derive(unlocked ∪ {chunk_id}).valid` minus `derive(unlocked).valid` a clean
// partition - each task is attributed to exactly the one unlock that first
// made it valid, and a later unlock can never retroactively change an earlier
// one's recorded delta.
//
// **One exception, `BackupParent`** (`challenges._drop_superseded_backups`):
// a barehanded-catch challenge is deleted once the proper method it backs up
// becomes valid, so an unlock that supplies a butterfly net *removes* 11
// challenges on the real map. The diff is a set difference and simply won't
// list them, so nothing breaks mechanically - but a task attributed to an
// earlier unlock can later stop being valid, and that record is not revisited.
// The alternative, re-diffing every prior record on each roll, would trade a
// rare stale credit for a ledger that changes under you retroactively; the
// project's semantics already prefer the former (see `bis.py`'s note below).
// 17 challenges in the whole export carry `BackupParent`, all `Hunter`.
//
// The *panel*'s active-task selection (`calcCurrentChallenges2`, now ported in
// `active_tasks.py`) would still be the wrong thing to diff for attribution,
// even though it's computed: it picks only the single highest challenge per
// skill from whatever's currently valid, and a later chunk can promote a
// *different* (higher) challenge into that role, so what counts as "active"
// for a skill is not monotonic - a later chunk genuinely does change what an
// earlier one would display. That's exactly why this project's simulation
// ledger (`simulate.py`) is built on `calc_challenges`'s `valid` directly, not
// `active_tasks.py`'s classification.
//
// **One boolean off that classification is read anyway, and the distinction is
// the point.** `newly_trainable_backlog` takes `SkillClassification.primary` -
// `checkPrimaryMethod`, one flag per skill - and not the winner it chose. The
// flag is monotonic in the same way validity is (a chunk supplies a training
// method; a later chunk does not take it away), so diffing it keeps the
// partition argument above intact, where diffing the winner would not. What it
// buys is the one kind of addition a validity diff cannot express: a skill
// whose whole standing backlog becomes eligible at once, with no task's
// validity changing. Its docstring carries the measurement.
//
// `bis.py`'s output is exactly that non-monotonic panel-like case, deliberately
// exempted from the partition argument above: a later unlock can make a
// *better* item available for a slot an earlier unlock already filled, so
// `UnlockDelta.bis_upgrades` records which (style, slot) picks changed between
// `before`/`after` - not "new" tasks attributed to one unlock, but a per-unlock
// snapshot of what improved, as agreed with the project's BiS semantics
// (recompute the best achievable set fresh per state, per chunk roll).
//
// **Everything above is why this module's diffs are one-directional**, and it
// holds only for the one pair it builds: a single `MapState` with one extra
// chunk. Comparing two *arbitrary* cached maps is `delta.py` - symmetric,
// across all six `Derived` branches, claiming no attribution. Three of the four
// helpers here are projections of its primitives (the added half, `after`-side
// only), so the two views of the same diff cannot drift apart; the fourth,
// `newly_trainable_backlog`, has no counterpart there because a symmetric
// comparison of two arbitrary maps has no "became" to report. They stay projections
// rather than calls to `delta.compare`: `simulate.py` runs `delta_from` once
// per roll, and a six-branch comparison there would be a new cost in the loop
// `--jobs` exists to make finish.
#pragma once
#include "derive/delta.hpp"

namespace chunksim {

using Levels = OMap<OMap<double>>;  // skill -> task -> level

struct UnlockDelta {
  Sym chunk = kNoSym;
  Nested new_sections;
  Nested new_tasks;
  PickChanges bis_upgrades;  // only where something is now worn
  Nested newly_trainable;    // valid before, but nothing could train the skill
  Levels boosted_levels;     // the level a boost brings each of those down to
  Levels proven_levels;      // and the one finishing it proves
  std::size_t task_count() const;
};

Nested newly_trainable_backlog(const Derived& before, const Derived& after);
// Without a `state` the two level tables stay empty.
UnlockDelta delta_from(const Derived& before, const Derived& after, Sym chunk, const MapState* state);

}  // namespace chunksim
