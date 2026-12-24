// Which sections of the unlocked chunks can be walked to, and which named
// areas a valid challenge opens.
//
// Port of `derive/sections.py`, itself a port of upstream's
// `findConnectedSections`. A fixed point: a section opens because a connected
// one is open, until a whole sweep opens nothing. **Sweep order is the
// export's**, so the answer's insertion order is too.
#pragma once
#include "model/chunkinfo.hpp"

namespace chunksim {

struct SectionOptions {
  bool opt_out = false;        // `optOutSections`: every dry section is open
  bool opt_out_water = false;  // `optOutSectionsWater`: every section is
  bool unresolved_open = true; // a section whose only links are `???`
};

// Manual areas switched on or off over the unlocked chunks.
Dict expand_chunk_areas(const Dict& chunk_ids, const Dict& manual_areas);

Nested unlocked_sections(const Dict& expanded, const ChunkInfo& info, const Nested& manual_sections,
                         const SectionOptions& options);

// Named area -> the held chunks that connect to it.
OMap<std::vector<Sym>> area_connections(const Dict& chunk_ids, const ChunkInfo& info);

// Areas a valid `UnlocksArea` challenge opens that are not held yet.
Dict unlockable_areas(const Nested& valid, const Dict& chunk_ids, const Nested& reachable,
                      const ChunkInfo& info, const Dict& manual_areas, const Dict& max_skill,
                      const Dict& passive_skill);

// Sections a valid `ConnectsSections` challenge opens that are not open yet.
Nested connected_sections(const Nested& valid, const Dict& chunk_ids, const Nested& reachable,
                          const ChunkInfo& info, const Dict& manual_sections);

struct SectionReport {  // one line of `chunksim sections`
  Sym chunk = kNoSym;
  Sym name = kNoSym;
  std::vector<Sym> reachable, locked;
};
std::vector<SectionReport> describe_sections(const Dict& chunk_ids, const Nested& reachable,
                                             const ChunkInfo& info);

// `reachable.get(chunk, {}).get(section)`, as a truth value.
inline bool section_open(const Nested& reachable, Sym chunk, Sym section) {
  const Dict* held = reachable.find(chunk);
  if (held == nullptr) return false;
  const Value* open = held->find(section);
  return open != nullptr && open->truthy();
}

// Numeric ids by number, then everything else by name.
bool chunk_id_less(Sym a, Sym b);

}  // namespace chunksim
