// The export's `sections` branch as a directed graph over `(chunk, section)` nodes.
//
// `chunkinfo['sections']` is 1,172 entries - *exactly* the `walkableChunks` key
// set - of the form `{chunk: {section: [ref, ...]}}`.
//
// **Upstream is live, so the counts below are measurements with a date on them**
// (2026-08-14), not constants. What each one is quoted *for* is the claim beside
// it, and that is what `tests/test_graph.py` asserts: the shape is pinned exactly
// and the magnitudes only where reaching zero would kill the argument. Two edges
// and one `"???"` appeared between two fetches a week apart; neither meant this
// module was wrong, and a test that failed on them would have said it was. Two upstream passes consume
// it: `findConnectedSections` (worker.js, ported in `sections.py`) and
// `selectAllNeighborsCanvas` (index.js:3033-3079, ported in `neighbours.py`).
// This module is the shared substrate, and is shaped for a third consumer that
// does not exist yet: a search answering "fewest chunk unlocks to reach X".
//
// **Direction is real, not decorative.** `sections[S]` lists what must already be
// reachable for you to get *into* `S`, so reachability flows from a listed node
// back to the node that lists it. `requirements(n)` is what `n` declares;
// `dependents(n)` is the reverse index - the edges naming `n`, whose `source` is
// the node `n` opens up. A frontier expansion from the unlocked set walks
// `dependents`; `neighbours.py`'s eligibility test walks `requirements`. **125 of
// the real export's 6,016 edges have no declared reverse**, so collapsing the two
// into one undirected adjacency would invent 125 crossings the game lacks.
//
// Nodes are `(chunk, section)` because that is the export's own `"4651-1"` id
// form. A **bare ref means section `0`** - upstream's "the chunk itself", not a
// declared section: 660 chunks have only `{"0": [...]}`, the other 512 have 2-9
// sections and *never* a `"0"` key. So the node set is declared nodes **union**
// referenced nodes, which is how `("11047","0")` and `("11300","0")` get in:
// those two chunks are section-split (`1`, `W1`) yet their neighbours reference
// them plainly. Upstream reads a bare ref as "that chunk is in the unlocked set"
// (index.js:3070), never as "its section 0 is reachable", so those nodes are
// correct and simply have no requirements. `sections_of` returns only *declared*
// sections, matching `Object.keys(chunkInfo['sections'][id])`, because that is
// what upstream iterates.
//
// **`parse_ref` must never be pointed at an arbitrary chunk id.** It splits on the
// first `-`, exactly as upstream does (`connection.split('-')[0]`,
// index.js:3062-3063), which is only safe because every chunk id in `sections` is
// numeric. The export also has 315 *named* chunk keys, 7 of them hyphenated
// (`Dorgesh-Kaan`, `Player-owned house`, `Puro-Puro`), and
// `parse_ref("Dorgesh-Kaan")` would yield the nonsense node `("Dorgesh","Kaan")`.
// Use `chunk_node` for chunk ids; `parse_ref` is for `sections` refs only. Two
// functions so the hazard is unrepresentable rather than merely documented.
//
// `"???"` (56 refs) is the export's unresolved-neighbour placeholder. It produces
// no edge, and the node carrying it is recorded in `unresolved`. Every one of the
// 56 has `"???"` as its **only** ref, so those sections have no connection-based
// way in at all - only `manualSections` or a `Connect` link opens them. That
// "every one" is the claim; the 56 is this week's count of it.
//
// **Nothing is filtered to grid adjacency here.** 37 of the 6,016 edges are not
// `±1`/`±256` steps (deltas up to 4,857 - boats, stairs, teleports), and one is a
// same-chunk self-loop. `selectAllNeighborsCanvas` only ever *proposes* grid-
// adjacent candidates, so `neighbours.py` applies that filter itself; a path
// search needs the rest, so the graph is a deliberate superset of what the
// neighbour walk traverses.
//
// **Every edge binds its `sectionsLimits` entry at build time.** The gate lives at
// the *top level* of the export (`chunkInfo['sectionsLimits']`, read at
// index.js:3055), keyed `"<source-node> to <raw ref>"`, and holds only two entries
// on the real export. An earlier port read it from `chunkInfo['codeItems']`
// instead, where it has never existed - `codeItems` has 32 keys and none is
// `sectionsLimits` - so the gate silently evaluated to `{}` and never fired. That
// wrong location is recorded rather than quietly dropped because it is the
// tempting one: `codeItems` is where most of the export's odds and ends live.
// Resolving the gate here, once, at the only place that knows the key format, is
// what makes that class of mistake structurally unrepeatable. This module
// deliberately does **not** interpret a limit - that is `neighbours.py`'s `Tasks`
// check; it only knows *where* the gate is.
//
// **Shaped for the later search.** The intended cost model is 0 to move within a
// chunk you already have and 1 to enter a locked one, so "fewest chunk unlocks"
// falls out of a 0-1 BFS. Four things that needs, and why each is a field here
// rather than work in the search's inner loop: `dependents`, so the frontier
// expands in the direction of travel; `Node.chunk` as a plain attribute, so the
// cost is an O(1) lookup and no ref string is re-parsed per relaxation;
// `Edge.limit` pre-bound, so a gated crossing costs a truthiness test rather than
// a dict probe into `sectionsLimits`; and edges stored as **tuples in export
// declaration order**, not sets, so ties break identically on every run.
// **Caveat to settle before writing that search:** the cost is per *chunk*, not
// per edge, so a path leaving a locked chunk and re-entering through a different
// section would be double-charged by a naive edge-cost formulation. The standard
// fix is a per-chunk super-node (0-cost internal edges to each of its sections,
// 1-cost into the entry node); this shape supports it, but baking it in now would
// change the node set and leak into `neighbours.py`.
//
// **Seams, deliberately not implemented.** (i) `chunks[id].Connect` and
// `chunks[id].Sections[n].Connect` (835 top-level + 228 nested) are the
// cave/dungeon/instance entrances. They are *not* part of upstream's neighbour
// eligibility - `selectAllNeighborsCanvas` never reads them - but they are how a
// path reaches a named area, so a future pass adds them as a second edge kind:
// construct `Edge` with keyword arguments so a `kind` field is additive. Note the
// hazard above - `Connect` targets are chunk ids and must go through `chunk_node`,
// and named-area nodes would enter the node set for the first time. (ii)
// `questSections` (1,345 entries) is **node**-keyed (`"4656-1"`), not edge-keyed,
// and upstream's only consumer is `checkQuestChunks` (index.js:9844-9860), which
// warns that an *already-unlocked* chunk needs a quest - it never gates unlocking
// or connectivity. If it ever becomes a gate here it is node metadata, not edge
// metadata.
//
// `sections.py` is deliberately unchanged by this module's introduction. Its
// `_any_connection_open` parses the same ref format and is honest duplication, and
// `unlocked_sections`' fixed point is a reachability closure over `dependents` -
// but rewiring `findConnectedSections`, which every other derivation module sits
// on, is a behaviour-risking refactor that belongs in its own commit with the
// opt-in oracle suite run either side.
#pragma once
#include <array>

#include "derive/quest_jumps.hpp"

namespace chunksim {

// The four orthogonally adjacent chunk ids: a column of the world is 256 of them (index.js:3040-3044).
constexpr std::array<std::int64_t, 4> grid_neighbours(std::int64_t chunk) {
  return {chunk - 1, chunk + 1, chunk - 256, chunk + 256};
}

class SectionGraph {
 public:
  struct Node {
    Sym section = kNoSym;
    std::vector<Edge> requirements;  // in the export's order
    bool unresolved = false;         // carries a `???`
  };
  struct Dependent {  // an edge naming a node, by who declares it
    Sym chunk, section;
    std::uint16_t edge;  // a place in its `requirements`
  };
  explicit SectionGraph(const ChunkInfo& info);
  // Only *declared* sections, as upstream iterates them.
  const std::vector<Node>& sections_of(Sym chunk) const;
  const std::vector<Dependent>& dependents(Sym chunk, Sym section) const;

 private:
  OMap<std::vector<Node>> chunks_;
  OMap<OMap<std::vector<Dependent>>> dependents_;
};

}  // namespace chunksim
