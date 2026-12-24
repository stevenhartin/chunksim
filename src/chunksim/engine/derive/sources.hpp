// Which items, objects, monsters, NPCs and shops the unlocked chunks make
// available. Port of `derive/sources.py`, itself a port of upstream's
// `gatherChunksInfo` (worker.js).
//
// **Entity sources carry `kNoSym` where Python stores `True`.** A challenge
// that builds an object later adds a string tag to the same table, so both
// share one shape.
#pragma once
#include <memory>
#include <stdexcept>

#include "model/chunkinfo.hpp"

namespace chunksim {

// Upstream behaviour nobody has ported: refused, never approximated.
struct NotPorted : std::runtime_error {
  using std::runtime_error::runtime_error;
};

using Sources = OMap<Sym>;           // source -> tag
using SourceTable = OMap<Sources>;   // name -> sources
using RateTable = OMap<OMap<Sym>>;   // monster -> item -> rate
using QuantityTable = OMap<OMap<OMap<Sym>>>;
using TaskTable = Nested;  // category -> name -> value

struct SourceIndex {
  SourceTable items, objects, monsters, npcs, shops;
  RateTable drop_rates;
  QuantityTable drop_quantities;
};

struct GatherInputs {
  const Dict& chunk_ids;
  const Nested& reachable_sections;
  const Dict& rules;
  const Dict& backlogged_sources;
  const Dict& manual_monsters;
  const Dict& manual_equipment;
  const Dict& max_skill;
  const Dict& passive_skill;
  const TaskTable& valid_tasks;
  bool slayer_trainable = true;
};

SourceIndex gather_chunks_info(const ChunkInfo& info, const GatherInputs& in);

// What one loot table gives `entity`: item -> rate, and item -> quantity -> rate.
// Rolled by a skill rather than a kill, so it never reaches a `SourceIndex`.
struct LootTable {
  OMap<Sym> rates;
  OMap<OMap<Sym>> quantities;
};
LootTable loot_table(const ChunkInfo& info, const Dict& rules, const Dict& backlogged_sources,
                     const Dict& table, Sym entity, bool multiply_quantities = true);

// Every `(skill, task)` a `taskUnlocks` gate reads.
std::vector<std::pair<Sym, Sym>> task_unlock_pairs(const ChunkInfo& info);
// Whether any monster's Slayer-only drop table sits behind a level.
bool slayer_gate_can_bite(const ChunkInfo& info);
// Slayer task by the monster it assigns; the first to name one wins.
OMap<Sym> slayer_output_tasks(const ChunkInfo& info);

// Whether `sources` holds one a `taskUnlocks.Items` entry for `unlock` gates.
bool unlock_gates_source(const ItemUnlock& unlock, Sym source);

}  // namespace chunksim
