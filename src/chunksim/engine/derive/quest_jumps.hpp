// One of two places this project departs from "port only" (the other is
// `object_links.py`): a small, hand-authored registry of quest-narrative
// shortcuts upstream's own connectivity data cannot express, and the two
// functions that fold each entry into the ordinary derivation.
//
// **Why this exists at all.** Building `runs/completion.py` (an end-to-end
// simulation of a maxed account playing the real random chunk-roll mechanism
// from a fixed start) found that the export is genuinely, permanently
// uncompletable without it - not a bug in this project's port, confirmed by
// reading upstream's own real source directly. `neighbours.py`'s
// `eligible_neighbours` is a faithful port of `selectAllNeighborsCanvas`
// (index.js:3035-3084), which does exactly three things per candidate:
// grid-adjacency to something unlocked, F2P walkability, and a declared
// `Connect` reference satisfying `sectionsLimits` - no reference to quest or
// challenge state anywhere. `sections.connected_sections` is an equally
// faithful port of the `ConnectsSections` handling inside `calcChallenges`
// (worker.js:2112-2121), which requires *every* chunk named in a crossing to
// already be a member of the unlocked set before it does anything at all - it
// can open a section of a chunk you already have, never discover a brand-new
// one. Neither mechanism, upstream or ported, has any way to say "a quest
// step transports you somewhere the ordinary map graph cannot reach" - and
// for two real quests, that is exactly what happens.
//
// **Both entries below were verified against a real cached export via direct
// `derive()` calls, not assumed** - see each entry's own comment for the
// measurement behind it. Adding a third entry should meet the same bar:
// confirm the target has no other path in (grep every `chunkinfo['sections']`
// entry for a reference to it), confirm the trigger is non-circular (does the
// quest step chosen as the trigger, or anything the target's own reachability
// would need to prove, depend on the target already being reachable?), and
// write down what was checked - a bare entry with no justification is exactly
// the "guessed rather than measured" shape CLAUDE.md warns against elsewhere
// in this project.
//
// **The two shapes an entry can take**, and why both are needed:
//
// - A **section-level jump** (`anchor=None`): the target chunk is already
//   ordinarily, independently unlocked - there is nothing to roll, only a
//   section of it that no `Connect`/`ConnectsSections` data ever opens.
//   `quest_jump_sections` forces it reachable once the trigger is valid,
//   folding into `pipeline.derive`'s existing `connected` accumulator exactly
//   alongside `connected_sections`' own contribution.
// - A **chunk-level jump** (`anchor` set): the target chunk has never been
//   independently rollable at all. `quest_jump_candidates` offers it as a
//   roll candidate once the trigger is valid *and* the anchor - the
//   chunk-section you must already be standing in for the game to "teleport"
//   you - is reachable, folding into `neighbours.eligible_neighbours`'s own
//   candidate set as a fallback, tried only when ordinary connectivity does
//   not already qualify the chunk.
//
// See CLAUDE.md's "Quest jumps" section for the project-level statement of
// why this is here and the discipline expected of any addition.
#pragma once
#include <string>

#include "model/chunkinfo.hpp"

namespace chunksim {

// Why a chunk is offered as a roll: the section it lands in, and the open one
// that reaches it.
struct Edge {
  Sym chunk = kNoSym, section = kNoSym;              // where it lands
  Sym target_chunk = kNoSym, target_section = kNoSym;  // what is already open
  Sym ref = kNoSym;                                    // as the export wrote it
  const Dict* limit = nullptr;                         // its `sectionsLimits` entry
};

struct QuestJump {
  // The category the trigger is judged under, and its raw, markup-bearing name.
  const char* trigger_category;
  const char* trigger_name;
  const char* target_chunk;
  // Forced reachable once the target is held and the trigger valid; null when
  // the export's own `ConnectsSections` data already opens it.
  const char* landing_section;
  // The chunk and section to be standing in for the target to be a candidate;
  // null when the target is already independently unlockable.
  const char* anchor_chunk;
  const char* anchor_section;
};
const std::vector<QuestJump>& known_quest_jumps();

Nested quest_jump_sections(const Nested& valid, const Dict& chunk_ids, const Nested& reachable,
                           const std::vector<QuestJump>& jumps = known_quest_jumps());
OMap<Edge> quest_jump_candidates(const Dict& unlocked, const Nested& reachable, const Nested& valid,
                                 const std::vector<QuestJump>& jumps = known_quest_jumps());

}  // namespace chunksim
