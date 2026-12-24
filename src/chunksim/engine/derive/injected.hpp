// The challenges upstream *builds* at runtime rather than reading from the
// export.
//
// `chunkpicker-chunkinfo-export.json` is not the whole challenge list. Several
// of upstream's rules construct challenges while `calcChallengesWork` runs and
// write them straight into `chunkInfo['challenges']` and `valids` - past
// `checkChallenge` entirely, so they are valid the moment they are made. Read
// the export alone and those tasks simply do not exist, with no error to say so.
//
// **The definition goes in; the validity does not.** Upstream seeds `valids`
// with the name as it writes the definition, but the definition lands in
// `chunkInfo['challenges']` *before* the scan at worker.js:3673, so the
// challenge is then checked like any other - and both capes are gated on a
// running total, `QuestPointsNeeded`/`TotalLevelNeeded`
// (`challenges._aggregate_gates_met`). Forcing them valid *here* made `Quest
// point cape (t)` a reachable item and `Perform the Quest point cape emote` an
// active Lumbridge Elite task on a map where upstream lists neither - the
// oracle caught it, before either gate was implemented for real. **Both gates
// are now genuinely evaluated rather than refused**, and the quest point
// cape's own threshold - `_total_quest_points`, the sum of every `QuestPoints`
// in the whole export - is what keeps the result the same: no real chunk map
// reaches every quest in the game, so `_quest_point_total`'s own sum over just
// the *valid* ones falls short. So the definitions are overlaid and nothing
// else: the ordinary evaluation still refuses the gate on any map that has
// not, in fact, completed every quest, and does so honestly rather than by
// `unsupported` no longer being able to say so.
//
// The definition is what downstream needs regardless, because `other_tasks`'
// grouping, the panel's `Label` and `cli/listing` all look a name back up in
// the export.
//
// Upstream gets the definition there by mutating the parsed export in place.
// This module cannot: that dict is shared across processes and read-only by
// this project's own rule. `ChunkInfo.with_challenges` builds a shallow overlay
// instead - one merged `challenges` branch over the same 10MB of data - and
// `pipeline.derive` threads the overlaid `ChunkInfo` through the run, so every
// consumer that already takes one sees the injected entries with no change.
// `Derived.injected` carries the definitions out to the callers that hold only
// a `MapState`, which re-apply the overlay themselves.
//
// What is here so far:
//
// - **`Buy the ~|Max cape|~`** (worker.js:3609), `Extra`, gated on
//   `rules['Skillcape']` *and* holding chunk `11063` - Mac's hut on Falador's
//   rooftop. Neither cached map holds it.
// - **`Buy the quest point cape*`** (worker.js:3630), `Nonskill`, gated on
//   chunk `12338` alone: **no rule guards it**, and both cached maps hold that
//   chunk, so this one is a task both of them were missing. Its
//   `QuestPointsNeeded` is computed rather than constant - the sum of every
//   `QuestPoints` in the export's `Quest` branch, which moves whenever upstream
//   adds a quest.
//
// Chunk membership is tested the way upstream tests it, with
// `hasOwnProperty`: a chunk id present in the payload counts whatever its
// value, and this project's decoded `unlocked` maps an id to itself rather than
// to `True` anyway.
//
// `synthesised_challenges` is the other half, for the rules that build in
// *bulk* from what the map can already reach - a task per shop line, per
// droptable row, per monster. Those cannot be settled before the fixed point
// the way the capes can, because their input **is** the fixed point's answer:
// the seeded item index. `pipeline.derive` recomputes them at the end of each
// pass, re-overlays, and refuses to converge until they stop moving. That
// terminates because none of them carries an `Output` - they consume what is
// already reachable and add nothing to it, so the item index cannot chase its
// own tail through them.
//
// Unlike the capes these *are* re-judged, and want to be: upstream writes them
// after its own scan, so they are checked on the following pass like anything
// else, and their `Items` requirement is satisfied by construction. Letting the
// ordinary machinery do it is both simpler and the same answer.
//
// All eight bulk rules are ported. What is *not* ported, and shows only in
// `All Droptables`, is upstream's re-keying of `dropTablesGlobal` when an item
// gains or loses its `*` secondary marker (worker.js:906-1022) and the pass
// that prunes emptied branches (worker.js:1112-1138); nothing here writes an
// entry those would move, but a future `skillItems` route might.
//
// (`Skilling Pets` is the odd one out and lives in `challenges.py` instead: it
// builds no challenge at all, it seeds seven pet *items*. It belongs to this
// family only in that the same kind of rule switch turns it on.)
#pragma once
#include "derive/challenges.hpp"

namespace chunksim {

// Definitions that depend only on which chunks are held.
Nested injected_challenges(const ChunkInfo& info, const Dict& unlocked, const Dict& rules, Arena& arena);

struct SynthesisInputs {
  const SourceTable& items;  // `ChallengeResult::available_items`
  const SourceIndex& index;
  const Dict& completed_extra;
  const Dict& backlogged_sources;
  const Dict& backlog;  // the `Extra` half
  bool slayer_trainable = false, slayer_has_tasks = false;
  std::optional<double> slayer_cap, passive_slayer;
  double best_slayer_boost = 0;
};

// Definitions read off an answer, so the area loop rebuilds them every pass.
class Synthesiser {
 public:
  // `info` is held: the loop replaces its own overlay while this one is read.
  Synthesiser(std::shared_ptr<const ChunkInfo> info, const Dict& rules, Arena& arena);
  bool active() const { return shops_ || nests_ || tables_ || drops_ || kills_; }
  Nested build(const SynthesisInputs& in);

 private:
  const Challenge* output_of(Sym category, Sym source, Sym& output) const;
  void all_shops(const SynthesisInputs& in);
  void nest_loot(const SynthesisInputs& in);
  void all_droptables(const SynthesisInputs& in);
  void every_drop(const SynthesisInputs& in);
  void kill_x(const SynthesisInputs& in);
  Sym slayer_task_for(Sym monster);
  Dict* entry(std::string_view label, std::string_view items_key, std::string_view details_key, Sym name);

  std::shared_ptr<const ChunkInfo> owner_;
  const ChunkInfo& info_;
  const Dict& rules_;
  Arena& arena_;
  bool shops_, nests_, tables_, drops_, kills_;
  Dict built_;
  OMap<Sym> assignments_;  // monster -> Slayer task, or `kNoSym`
};

// What `calc_challenges` is told to take as valid: every synthesised name.
Dict forced_valid_from(const Nested& definitions, Arena& arena);

}  // namespace chunksim
