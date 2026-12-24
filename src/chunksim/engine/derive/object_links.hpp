// A second, narrower departure from "port only": chunks linked by a shared
// physical `Object` - a portal, not a quest step - that upstream's own
// `Connect`/`sections`/`ConnectsSections` data has no way to express because
// the two ends are nowhere near each other on the grid.
//
// **Why this is not `quest_jumps.py`.** `quest_jumps.py`'s own entries are all
// gated on a quest step becoming valid - a narrative "you are taken somewhere".
// An object link has no such gate: the export's own `Object` data already says
// two chunks share a named, walk-through structure (`Bounty Hunter portal`
// being the first confirmed case - present at `12600`, East Ferox Enclave, and
// `13631`, Daimon's Crater Center, and nowhere else), and a real player can
// walk through either end the moment they can reach the other, with no quest
// prerequisite at all. Folding this into `KNOWN_QUEST_JUMPS` would have forced
// a fake `trigger_name` onto something that isn't quest-gated; a second small
// registry says exactly what is true instead.
//
// **Why the linked set is computed, not hand-listed.** `KNOWN_OBJECT_LINKS`
// names only the `Object` string; `_linked_chunks` scans the live export for
// every walkable chunk (`chunk_info.sections` membership - the same "1,172 of
// 2,234" restriction `neighbours.py` itself applies) carrying it, every call.
// Hand-listing `12600`/`13631` directly would go stale the moment a re-fetch
// added or renamed a chunk carrying the same object; scanning cannot.
//
// **Symmetric, not directed.** Unlike a quest jump's `anchor` -> `target`,
// either linked chunk unlocks the other - there is no "trigger" side. Confirmed
// against the real `chunkman-stuck` export state without a full simulation
// rerun: `12600` (East Ferox Enclave) is already ordinarily reachable there,
// and adding this entry alone makes `13631` (Daimon's Crater Center, previously
// a genuine dead end - see `quest_jumps.py`'s own note on why it was left
// unresolved) appear as a roll candidate; the reverse (unlocking `13631` first)
// offers `12600` back, confirmed the same way with the two chunk_ids swapped.
//
// Only the candidacy half is needed here, unlike `quest_jumps.py`: both known
// members are bare chunks (no `Sections` map), so the landing section is free
// the instant either is unlocked - the same convention `graph.py`'s own
// `WHOLE_CHUNK_SECTION` documents - and there is nothing for
// `pipeline.derive`'s loop to force open. A future entry linking a *sectioned*
// chunk would need the same `landing_section`-forcing half `quest_jumps.py`
// carries; add it once a real one is confirmed, not speculatively.
#pragma once
#include "derive/quest_jumps.hpp"

namespace chunksim {

// Every `Object` that physically links the walkable chunks carrying it.
const std::vector<const char*>& known_object_links();

OMap<Edge> object_link_candidates(const Dict& unlocked, const ChunkInfo& info,
                                  const std::vector<const char*>& links = known_object_links());

}  // namespace chunksim
