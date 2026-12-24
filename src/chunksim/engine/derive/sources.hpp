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
using TaskTable = OMap<OMap<Value>>;  // category -> name -> value

struct SourceIndex {
  SourceTable items, objects, monsters, npcs, shops;
  RateTable drop_rates;
  QuantityTable drop_quantities;
};

struct GatherInputs {
  const Dict& chunk_ids;
  const Dict& reachable_sections;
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

// Whether `sources` holds one a `taskUnlocks.Items` entry for `unlock` gates.
bool unlock_gates_source(const ItemUnlock& unlock, Sym source);

}  // namespace chunksim
