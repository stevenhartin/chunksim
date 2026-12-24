// Classify each skill's valid challenges into active/obsolete/completed.
//
// `challenges.calc_challenges` presence-checks every requirement, so once a
// skill has several tiered challenges available (e.g. "Chop with a bronze axe"
// *and* "Chop with a rune axe"), every tier stays in `ChallengeResult.valid`
// simultaneously - there's no notion of a lower tier being superseded. This
// module adds that on top, for the ~25 real skill categories only
// (`DISPLAY_SKILLS` - Quest/Diary/Extra/Nonskill/BiS are structurally
// flat lists with no tier progression, and BiS gets its own completed/active
// split in `bis.py` instead, since its own argmax already discards lower-tier
// candidates before a task is ever generated).
//
// `DISPLAY_SKILLS` is `challenges._SKILL_NAMES` **less `Combat`**. `Combat` is
// in upstream's `skillNames` because `Skills: {Combat: N}` requirements and its
// own `universalPrimary` line need it there, but it is not a levelled skill and
// upstream's own per-skill view filters it out (index.js:9570). Its 14
// challenges are 13 slayer-master assignments plus a quest requirement, all
// existing to satisfy *other* categories; left in, it produced a phantom
// `Receive a Slayer assignment from ~|Vannaka|~` pick whose only distinguishing
// requirement, `Skills: {Slayer: 1}`, Slayer's own Level 92 pick had long since
// exceeded.
//
// Port of `calcCurrentChallenges2`'s selection (worker.js:8383-8727) - a
// different mechanism from `challenges._group_processing_skill_challenges`
// ("Highest Level" grouping), which governs *fixed-point membership* for the 9
// processing skills only. This module runs after that fixed point, over
// whatever ended up valid for *any* skill, and picks a single *display*
// winner - it never changes `ChallengeResult.valid` itself.
//
// Verified against upstream and real map data before porting:
// - There is no "obsolete" bookkeeping anywhere upstream (`grep -i
//   "obsolete\|supersed"` across index.js/worker.js: zero hits). "Only show
//   the highest" is a pure per-recompute display choice; a lower tier is never
//   flagged, deleted, or retroactively completed - it just stops winning the
//   comparison once a higher one qualifies. So `obsolete` here is computed
//   fresh every call, not read from any stored field.
// - `completedChallenges` is never auto-derived from "a higher task became
//   valid" - its only writer (`completeChallenges()`, index.js:12718) bulk-
//   migrates whatever the user manually ticked (`checkedChallenges`) into it,
//   triggered by unlocking/rolling a chunk or a manual button. It's a real,
//   independent ledger, not something this module could reproduce from chunk
//   state - it must be read from `MapState.completed_challenges`.
// - `Primary` (32% of real challenges) and `Priority` (30%) are real fields
//   the tie-break needs; getting them wrong changes which challenge "wins" for
//   a meaningful fraction of skills. Note `Primary` is **not** the eligibility
//   gate (that is the skill-wide `checkPrimaryMethod` - see `_is_eligible`); it
//   is a tie-breaker, via `_wins_tie`'s second branch.
// - `ForcedSecondary` plays no part in this selection at all. Its only three
//   upstream uses (worker.js:2971/2976/3008) are in the `skillItems` drop-rate
//   classification, deciding whether an activity's item counts as a primary or
//   secondary source - a distinction `challenges._seed_items_with_outputs`
//   deliberately flattens. A `ForcedSecondary` challenge is superseded here by
//   the ordinary `BackupParent`/`Priority`/ceiling machinery, not by the flag.
//
// The completed-level ceiling (`_completed_level_ceiling`) is upstream's
// `highestChallengeLevelArr` (worker.js:8392): the highest `Level` among the
// skill's *completed* challenges, which a candidate must **strictly exceed**
// (`realLevel > highestChallengeLevelArr`, worker.js:8438) to compete. So a
// candidate at or below it is settled and lands in `obsolete`. Completing a
// task proves the level it needs, so everything no harder is done with,
// whatever order it happened in - which matters because a temporary boost lets
// a task be completed above the player's natural level. Four reported bugs
// were this one mechanism, two of them equal-level (the reason `<=` and not
// `<` is load-bearing):
// - `Agility`: `Revenant Caves jump (hard)` (89, boosted) completed, yet the
//   Level 81 ivy shortcut was proposed.
// - `Woodcutting`/`Mining`: a 99 skillcape completed, yet Level 75/85 tasks
//   proposed.
// - `Firemaking`: `Burn magic logs` (75) completed, yet `Burn magic logs at a
//   fire` - also 75 - proposed.
// - `Smithing`: `rune platebody` (99) completed, yet `rune plateskirt` - also
//   99, and only a worse `Priority` - proposed.
//
// When it rules out every candidate the skill simply has no active pick, which
// is the honest answer and common on a maxed account.
//
// Scoped to *selection*: the ceiling is not fed back as an implied skill level
// into `challenges.py`'s `Level` gate, which would change what is `valid` and
// cascade well beyond this module.
//
// **A recorded completion is proof, whatever the export says now.** Two
// divergences from upstream follow from that, both requested deliberately after
// a real mismatch:
// - `completed` lists every entry in the skill's ledger, not just those still
//   in `valid`. A requirement added by a later game update must not erase the
//   fact that the task was done - and the map recorded three `Thieving`
//   completions while this reported two.
// - `_level_proven_elsewhere`: a completion the skill's own challenge table
//   doesn't carry still proves whatever `Skills: {<skill>: N}` its definition
//   states, wherever that definition lives. Real data files a task under the
//   skill it exercises: `completedChallenges.Thieving` holds `~|Wilderness
//   Diary#Elite|~ Task 5`, defined in `challenges.Diary` as "Steal from the
//   Chest (Rogues' Castle)" with `Skills: {Thieving: 84}`. Upstream's ceiling
//   loop reads only `challenges[skill][name]['Level']` and so sees nothing;
//   counting it settles the equal-level `Loot a ~|chest (Rogues' Castle)|~
//   without the diary`, which was being proposed as the active task.
//
// Every level this module compares is a *boosted* level (`boosts.py`): the
// ceiling uses `boosts.completed_ceiling`, each candidate `boosts.real_level`,
// and `_is_eligible`'s `level == 1` test therefore fires on the boosted value
// too, exactly as upstream's `realLevel === 1` does. That last one is not a
// technicality - it is how a skill `checkPrimaryMethod` calls untrainable can
// still have an active task: on the real map `Clean a ~|grimy guam leaf|~`
// (Level 3) boosts to 1 via `Greenman's ale(m)` and becomes `Herblore`'s pick.
//
// Not ported, documented rather than silently wrong:
// - The `tempAlwaysGlobal` backlog-alternate promotion: upstream, when the
//   winning candidate is backlogged, promotes a same-item alternate recorded
//   by the "Highest Level"-off grouping path. This module doesn't track that
//   alternates list, so a backlogged winner simply means no active pick for
//   that skill - backlogged and ordinary superseded entries both land in
//   `obsolete` undifferentiated (backlog had exactly one real-data entry when
//   this was built, so the cost of this simplification is low).
// - Sub-skill `Skills`-requirement cross-propagation (a winning challenge also
//   promoting itself as the pick for a sub-skill it requires) and the
//   `Multi Step Processing` self-recursion. The related *filter* on the winner
//   (worker.js:8472 - every sub-skill in a winner's `Skills` must be trainable,
//   or covered by `passiveSkill`, and never above `maxSkill`) is also unported;
//   it was checked against the real map and rejects nothing there.
//
// The `Herblore Unlocked`/`Herblore Unlocked Snake Weed` rules need no code of
// their own: they are ordinary `Category` values on the seven `Unlock
// ~|Herblore|~ ...` challenges, so `challenges._category_gate_met` already
// handles them, and the `Druidic Ritual` gate is that unlock challenge's own
// `Tasks` requirement. Nothing anywhere references those challenges in turn -
// grepped both upstream files and the whole export - so an unreachable
// `Druidic Ritual` makes `Herblore` untrainable via `checkPrimaryMethod` (no
// `Level == 1` `Primary` route survives) but does **not** invalidate the
// skill's other challenges. A Level 3 herb clean boosted to `realLevel == 1`
// is therefore still eligible, which is upstream's own rule, not a gap here.
//
// `_never_show` recomputes upstream's `NeverShow` flag from the `Shortcut
// Task`/`Combat and Teleport Spells`/`Cleaning Herbs` rules. Upstream sets it
// dynamically in `calcChallengesWork` and it is never present statically in the
// export, so there is nothing to read - but it is display-only and so gates the
// pick here rather than validity in `challenges.py`.
//
// **`activeTasks[skill]` is a real oracle for the computed `active` pick**
// whenever the map carries one - only `BiS`/`Diary`/`Extra`/`Slayer` do on the
// map this was built against. `Slayer`'s is load-bearing, not the "unrelated
// slayer-master assignment" an earlier stage of this project recorded it as: it
// stores `{'Slay an ~|araxyte#Level 96|~': '92{5}'}` (Level 92 less a 5-point
// `Wild pie` boost), it was failing, and chasing it is what surfaced the
// `checkPrimaryMethod` bug above. `tests/test_active_tasks.py`'s opt-in oracle
// test asserts it; treat a mismatch there as a defect, not as staleness.
#pragma once
#include "derive/boosts.hpp"
#include "derive/challenges.hpp"

namespace chunksim {

struct SkillTasks {
  Sym active = kNoSym;
  std::vector<Sym> obsolete, completed;  // sets: the order is nobody's answer
  bool primary = false;
};
using TaskClassification = OMap<SkillTasks>;

// `name in ledger`, in either of the two spellings upstream writes.
bool recorded(Sym name, const Dict& ledger);
// Whether `challenger` displaces an incumbent at the same level.
bool wins_tie(const Challenge& challenger, const Challenge& incumbent, const Dict& rules);
// The level a finished task of another category proves in `skill`.
std::optional<double> level_proven_elsewhere(const ChunkInfo& info, Sym skill, Sym name);

struct ClassifyInputs {
  const Dict& completed_challenges;
  const Dict& manual_tasks;
  const Dict& backlog;
  const Dict& passive_skill;
  const Dict& rules;
  const SourceIndex& index;
};
TaskClassification classify_tasks(const ChunkInfo& info, const ChallengeResult& challenges,
                                  const ClassifyInputs& in);

}  // namespace chunksim
