// Which chunks are eligible to be unlocked next, and the number each carries.
//
// Port of `selectAllNeighborsCanvas` (index.js:3033-3079) plus
// `sortSelectedChunks` (index.js:3086-3090), on top of `graph.py`. Upstream
// reaches it two ways: automatically after a roll when
// `chunkNeighboursOptions.autoWalkableRollable` is on, and from the clipboard
// menu's "assign" action (index.js:4652) - the "assign numbers to neighbouring
// chunks" button this module is named for. Both `chunkNeighboursOptions` flags are
// `false` on the real map.
//
// A chunk is eligible if it is orthogonally grid-adjacent to *any* unlocked chunk
// (`id ± 1`, `id ± 256`), is "gray" (`checkIfGray`, index.js:2735 - absent from
// `unlocked`/`selected`/`potential`/`blacklisted`), passes the `F2P` walkability
// test when that rule is on, has a `chunkinfo['sections']` entry at all (only the
// 1,172 walkable chunks do), and has **one of its own sections declaring a
// connection to something already reachable**, subject to that connection's
// `sectionsLimits` gate - or qualifies through one of the two fallbacks this
// project adds on top, tried only where that ordinary test fails:
// `quest_jumps.py`'s narrative shortcuts and `object_links.py`'s portal-object
// pairs.
//
// **Numbering is by descending numeric chunk id, 1-based: number 1 is the
// *highest* id.** `sortSelectedChunks` re-sorts the whole selected array on every
// rebuild, so the push order the walk happens to produce is irrelevant. The number
// is **display only** - the roll picks uniformly over
// `Object.keys(tempChunks['selected'])` (index.js:3396-3398) and reads the number
// back afterwards purely for the modal (`sNum = tempSelectedChunks.indexOf(...) +
// 1`, index.js:3400). `neighbour_pool` therefore returns ids in ascending order
// and the numbering does not bias the roll.
//
// **`sectionsLimits` is a *top-level* export key** (`chunkInfo['sectionsLimits']`,
// index.js:3055). An earlier version of this port read
// `chunkInfo['codeItems']['sectionsLimits']`, which has never existed - `codeItems`
// has 32 keys and none is that - so the gate always evaluated to `{}` and never
// blocked anything. That wrong location is recorded here rather than quietly
// deleted because it is the tempting one: `codeItems` is where most of the
// export's odds and ends live. `ChunkInfo.sections_limits` has exposed the right
// branch all along, and `graph.py` now binds it to the edge, so the lookup cannot
// be got wrong again. The fix changes no answer for *this* map, and the reason is
// worth recording because it is not "the gate is harmless": the export's only two
// entries gate the crossing between `14646-1` (Port Phasmatys) and `14902` (the
// School Boat), and **both chunks are already unlocked**, so neither can ever be a
// candidate. The gate is unobservable from the map's own state, and the
// regression test therefore has to hold `{14902}` alone and watch `14646` - where
// the unfixed code returned `["14646"]` and this one returns `[]`.
//
// **A failed gate abandons the whole section, not just that connection.** Upstream
// iterates a section's connection list with `.some(...)`, and the failed-gate
// branch does `return true` (index.js:3060), which terminates `.some()` for that
// entire section - the section's remaining connections are never tested. An
// earlier version of this port used `continue` and kept testing them.
// Abandonment is per-*section*: the `forEach` over the candidate's sections is
// unaffected, so another section can still qualify the chunk. The success branch,
// by contrast, returns `undefined`, so `.some()` does keep going after a push -
// but the `!selected.hasOwnProperty(newChunkId)` guard (index.js:3070) makes every
// further push a no-op, so returning at the first qualifying connection is
// behaviourally identical and is what `_qualifying_edge` does. On the current
// export the difference is unobservable, because both `sectionsLimits` entries
// gate the **last** connection in their section's list (`14646-1 ->
// ["14647-1","14902"]`, `14902-0 -> ["14646-1"]`), so `continue` and abandon agree.
// It is recorded and tested anyway: it is a genuine control-flow divergence, and
// one added ref would expose it.
//
// The reachability test branches on **`edge.ref`, not on the target's section
// id**. Upstream tests `connection.includes('-')` (index.js:3065), not "is this
// section 0". The two are equivalent on today's export - zero refs end in `-0` -
// but they diverge the moment a `"4139-0"` ref appears: upstream would probe
// `unlockedSections['4139']['0']`, which `findConnectedSections` never sets
// because it skips section `0` outright (`sections.py`), so it would read false,
// whereas a section-based branch would fall through to the unlocked-membership
// test and could read true.
//
// **The `via_*` attribution is this project's addition** - upstream records only
// *that* a chunk qualified, never why. It is not an arbitrary tiebreak: it is the
// `(section, connection)` upstream's own `.some()` fires on, i.e. the first
// qualifying pair in export declaration order, respecting section abandonment. It
// is independent of which unlocked chunk proposed the candidate, because the
// eligibility test scans the *candidate's own* refs against the whole reachable
// set rather than against the chunk you came from - so the answer does not depend
// on the iteration order of the `unlocked` mapping.
//
// **`selectNeighborsCanvas` (index.js:3009-3029) is deliberately not ported.** It
// is the per-roll UI convenience under `chunkNeighboursOptions.neighbors`; it
// early-returns entirely when `autoWalkableRollable` is on (the two are mutually
// exclusive); and its gating is *strictly weaker* - `checkIfGray` plus, optionally,
// a bare `walkableRollable` list membership test, and **no sections, connections
// or `sectionsLimits` check whatsoever** - so it can mark chunks selected that are
// not actually reachable. It also never calls `sortSelectedChunks`, so the numbers
// it writes are push order, not descending id. A different, looser answer to a
// different question.
//
// `checkIfGray`'s `potential` and `blacklisted` branches are not modelled because
// nothing can populate them: a fetched payload's `chunks` holds only `unlocked`
// (plus the sticker branches), and `settings.chunkNeighboursOptions` is all-false,
// so upstream never writes the others for this map. Manual chunk selection and
// blacklisting, and the `roll2`/`roll5` bonus rerolls, stay out for the same
// reason `simulate.py` leaves them out - they are user-interaction features, not
// part of eligibility.
//
// Region filters (`rollingChunksOptions`) do **not** apply here -
// `selectAllNeighborsCanvas` never references them. They only ever gate the
// bootstrap "Random Start" pool, which stays in `simulate.py`.
#pragma once
#include "derive/graph.hpp"
#include "derive/pipeline.hpp"

namespace chunksim {

struct Neighbour {
  long long number = 0;
  Sym chunk = kNoSym;
  Sym nickname = kNoSym;
  Sym via_section = kNoSym;
  Sym via_ref = kNoSym;
};

std::vector<Neighbour> eligible_neighbours(const MapState& state, const Dict& unlocked,
                                           const Derived& current, const SectionGraph& graph);
// The ids a roll picks from, in ascending text order.
std::vector<Sym> neighbour_pool(const MapState& state, const Dict& unlocked, const Derived& current,
                                const SectionGraph& graph);

}  // namespace chunksim
