// Which challenges are valid, given what the unlocked chunks provide.
//
// Port of `derive/challenges.py`, itself a port of the core of upstream's
// `calcChallenges`/`calcChallengesWork` (worker.js): a fixed point in which a
// valid challenge's `Output` becomes an item source that may validate more.
//
// **Same passes, same order, different representation.** A valid set is a byte
// per challenge plus the order names were added; nothing about which pass runs
// when has moved, because the pruning sweeps are order-sensitive and a
// reordering would settle somewhere else.
//
// `_PROCESSING_SKILLS` was a Python `frozenset`, so the order its categories
// came out in varied from run to run. Here it is the declared order. Nothing
// downstream may depend on it.
#pragma once
#include <memory>

#include "derive/sources.hpp"
#include "model/chunkinfo.hpp"

namespace chunksim {

struct ChallengeInputs {
  const Dict& chunk_ids;
  const Nested& reachable_sections;
  const SourceIndex& index;
  const Dict& rules;
  const Dict& max_skill;
  const Dict& backlogged_sources;
  const Dict& passive_skill;
  const Dict& backlog;
  const Dict& manual_tasks;
  const Dict& completed_challenges;
  const Dict& forced_valid;
  const std::vector<Sym>& locked_equipment;
  bool construction_locked = false;
  std::optional<double> slayer_locked_level;
  int max_iterations = 15;
};

struct ChallengeResult {
  TaskTable valid;
  SourceTable available_items;
  SourceTable available_objects;
  // Whether each skill has a primary method in this answer, with the objects
  // the *chunks* hold: what the active-task panel asks.
  OMap<bool> primary;
  // The same for Slayer counting objects a challenge built, which is what the
  // next pass of the area loop is told.
  bool slayer_trainable = false;
};

// `Primary`, less what a rule the map leaves off takes away.
bool effective_primary(const Challenge& challenge, const Dict& rules);
bool is_processing_skill(Sym skill);
// The 24 skills plus `Combat`.
bool is_skill(Sym skill);

ChallengeResult calc_challenges(const ChunkInfo& info, const ChallengeInputs& in);

}  // namespace chunksim
