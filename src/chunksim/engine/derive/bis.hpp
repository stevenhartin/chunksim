// Best-in-slot equipment synthesis per combat style and slot.
//
// Port of `calcBIS` (worker.js:5232-8381, ~3,150 lines) - upstream's runtime
// synthesis of `BiS` challenges, which have no static definition anywhere in
// `chunkinfo.json` (see `challenges.py`'s module docstring for why
// `calc_challenges` never populates `valid['BiS']`).
//
// Per this project's semantics (agreed with the user, since BiS is inherently
// non-monotonic - a later chunk can make a *better* item available for a slot
// someone already filled): this module recomputes the best achievable item per
// (style, slot) fresh from a given state, rather than accumulating task
// history. `unlock.py`/`simulate.py` diff two `compute_bis` calls to report
// which slots improved, kept separate from their monotonic `new_tasks` set.
//
// For each (style, slot) this maximizes a style-specific stat (the scoring
// functions collected in `StyleSpec`) over items that are both reachable
// (present in the passed-in item index) and wearable - the "candidate gates"
// section below: `_requirements_ok` for skill requirements, `_task_unlocks_ok`,
// `_consumable_ok`, and `_source_reachable`, the same "don't require training a
// skill just to wield its output" gate `challenges.py` applies to combat
// `Items` requirements. Ties are first-seen-wins; it then resolves
// 2H-vs-(1H+shield) and emits an "Obtain a/an X" task name/label per winner.
//
// **Set effects are scored, not ignored** (worker.js:6444-8182). Upstream ranks
// the whole loadout as a synthetic DPS and lets a worn set *replace* the slots it
// claims when that wins, so a strictly worse item can be the right pick: the
// second cached map records `toktz-xil-ak` for Melee weapon over an abyssal whip that beats it 82/82
// against 38/49, and `berserker necklace` over the stronger amulet of strength -
// the necklace being what lifts the set's multiplier. See `SetEffect`. **Only the
// Obsidian entry is populated**, because it is the only one a real map exercises
// and so the only one an oracle can check; the other seven are named in that
// table and none of them is ported.
//
// Deliberately not ported (documented, not silently wrong):
// - Ties-as-alternates (`bestEquipmentAlts`) and the greedy set-cover dedup
//   pass (worker.js:8321-8379) that lets one item cover several styles - this
//   module picks a single first-seen winner per (style, slot) instead. The
//   *ordering* half of that is modelled though: already-obtained equipment is
//   iterated first (`_order_completed_first`), so a tie resolves to gear you
//   already have rather than proposing an identical item you don't.
// - The `ammo (2h)` pseudo-slot: with `Show Best in Slot 1H and 2H` on, upstream
//   also splits *ammo* when the 1H and 2H launchers take different kinds. The
//   weapon half of that rule is modelled (see `_finalize_slots`'s `dual`); the
//   ammo half is not.
// - Full `checkPrimaryMethod` (see `sources.py`'s
//   `_slayer_skill_items_for` docstring). `slayerLocked` *is* honoured, as a cap
//   on `max_skill['Slayer']` that `pipeline.slayer_capped_max_skill` applies
//   before `_requirements_ok` ever sees the mapping - which is upstream's own
//   `slayerLocked` clause at worker.js:5331. Skill-requirement gating here is
//   `_has_any_valid` - "the skill has *a* valid challenge". Note this is
//   **weaker than `challenges.py`'s own gate**, which stopped sharing it once
//   `_check_primary_method` was ported: a skill that is untrainable but still
//   holds valid `Level 1` challenges passes here and fails there, so an
//   equipment candidate can be admitted whose `Items` requirement the same
//   skill would refuse.
// - `ProcessingSource` (zero uses in the real export this was built against)
//   and `Multi Step Processing`. Upstream keeps a separate ammo variant of the
//   source-quality gate differing only in the `ProcessingSource` clause; since
//   that flag is unused in practice, one shared `_source_reachable` suffices.
// - The `Wield Crafted Items Override` re-entry fixpoint (worker.js:355), where
//   a fresh `calcBIS` result feeds back into re-running `calcChallenges`.
//
// One upstream bug is reproduced rather than "fixed", since fixing it would be
// an undocumented behaviour change: the ammo tie-break upstream uses compares
// `ability_damage`, a field present on 0 of 2,247 real `equipment` entries, so
// it is always `undefined === undefined`. This module doesn't score ammo ties
// at all (first-seen-wins via `>`, not `>=`, on `ranged_strength`), which
// produces the same winner upstream's always-true tie-break would, without
// needing to replicate the bug's alt-registration side effect (which this
// module doesn't track anyway - see "ties-as-alternates" above).
//
// Three details that each cost a wrong answer before they were right:
//
// - **Candidates come from `ChallengeResult.available_items`, not
//   `SourceIndex.items`.** The narrow index omits anything obtainable only by
//   *making* it - `Granite ring (i)` exists solely as an imbue challenge's
//   `Output`. Feeding challenge outputs in moved 19 of 43 picks and took the
//   oracle from 4/6 to 5/6. (`boosts.py` hit the identical trap.)
// - **2H-vs-(1H+shield) scores both sides with the *weapon* formula**, the
//   shield's offensive stats summed into the 1H side and the weapon's own
//   `attack_speed` retained; ties go to 1H+shield. Scoring the shield with the
//   *armour* formula instead compares a DPS-scale number against one scaled by
//   100000, so 1H+shield won unconditionally and every 2H pick was wrongly
//   deleted - which is what made this module miss `Webweaver bow (u)` and
//   invent an `Odium ward` pick for a slot a 2H bow should have removed.
// - **The `ammo` slot is set from whatever pairs with the *winning launcher***,
//   not picked independently, and is deleted when that weapon takes no ammo -
//   otherwise a Melee build is told to go and obtain javelins.
//
// Multiple styles picking the same item join their labels with upstream's
// literal `_STYLE_SEPARATOR` (a slash plus U+200B).
//
// **The oracle is real and load-bearing.** The cached map's
// `chunkinfo.activeTasks.BiS` records upstream's own last-computed picks, and
// `tests/test_bis.py`'s opt-in oracle test asserts **all six** of them
// (including the Melee weapon `Abyssal whip`, reached via the
// `skillItems.Slayer` route in `sources.py`). Every one of the six started out
// mismatched, and each mismatch turned out to be a distinct real bug - unported
// area unlocks, challenge `Output` items not reaching BiS, unported
// `skillItems`-via-`Output`, and unhonoured `backloggedSources`. Treat a
// mismatch there as a defect, not as oracle staleness; an earlier stage of this
// project wrongly explained five of them away that way.
//
// `BisResult` splits `tasks` into `completed` (already obtained, cross-
// referenced against `completedChallenges.BiS` merged with
// `checkedChallenges.BiS`, whose task-name keys match `bis_task_name`'s own
// output format) and `active` (not yet obtained), plus `outdated`: a completed
// pick whose slot has since been beaten by something better, resolved back to
// an item via `_formatted_name_index` (`formatted_name -> (item, slot)`, built
// from `equipment`). For *display* it also carries `slots` (task name -> slot,
// covering `tasks` and `outdated` alike, since `picks`' packed
// `"{style}-{slot}"` keys can't be reached from a task name) and
// `current_chunk` - the subset of `completed`/`outdated` still sitting in
// `checkedChallenges`, i.e. banked during the chunk in play rather than an
// earlier one. `bis_display_name` renders the pair as `[<slot>] Obtain a
// granite ring (i)`, suffixed `CURRENT_CHUNK_SUFFIX` for the current chunk, and
// `display_sorted` floats those to the top. `current_chunk` is intersected with
// what the result actually shows, so a checked entry naming neither a current
// pick nor a resolvable outdated one is left out rather than sitting unmatched.
//
// `_formatted_name_index` lowercases both sides on purpose: the same item can
// be stored under two spellings over time (`Craw's bow (u)` interned vs. a
// literal `craw's bow (u)`), so real data can carry an apparent duplicate for
// one item. Two bugs here were found only by checking against live data rather
// than fixtures - a completed 2H-slot item was never flagged outdated
// (`_finalize_slots` folds a 2H winner into the `weapon` key in `picks`, and
// the lookup wasn't normalised the same way), and `completed` came back empty
// entirely because `BiS` was wrongly skipping `t_N` resolution.
#pragma once
#include "derive/challenges.hpp"

namespace chunksim {

struct BisResult {
  OMap<Sym> picks;      // `Style-slot` -> item
  OMap<Sym> tasks;      // task -> `Melee/Ranged BiS head`
  OMap<Sym> completed;  // the ticked ones
  OMap<Sym> active;     // and the rest
  OMap<Sym> outdated;   // ticked, but beaten since: task -> what by
  OMap<Sym> slots;
  std::vector<Sym> current_chunk;
};

struct BisInputs {
  const Dict& rules;
  const Dict& max_skill;
  const Dict& passive_skill;
  const Dict& completed_bis;
  const Dict& checked_bis;
};
BisResult compute_bis(const ChunkInfo& info, const SourceTable& items, const Nested& valid,
                      const BisInputs& in);

// `" a "`, `" an "` or `" "`, as upstream words it.
std::string article_for(std::string_view name);
std::string bis_display_name(std::string_view task, std::string_view slot = {}, bool current_chunk = false);

}  // namespace chunksim
