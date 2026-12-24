// Run the full sections -> sources -> challenges pipeline for a chunk set.
//
// `MapState` bundles the per-map inputs that stay fixed across a single `chunksim`
// invocation (the chunkinfo export, decoded rules/settings, manual overrides);
// `derive` runs the pipeline for a given *set of unlocked chunk ids*, so
// `unlock.py` and `simulate.py` can call it twice - once for the current
// state, once for a candidate chunk added - without duplicating the
// `unlocked_sections` -> `gather_chunks_info` -> `calc_challenges` -> `compute_bis` ->
// `classify_tasks` wiring that `cli.py`'s `sections`/`sources`/`tasks` subcommands also share.
//
// `derive` runs that chain in a **loop**, while newly-valid challenges keep
// unlocking further named areas. This is where upstream's circularity lives: an
// `UnlocksArea` challenge only becomes valid once its requirements are met, and
// the area it unlocks adds *new sources* that can validate more challenges
// (upstream re-runs `gatherChunksInfo` mid-`calcChallenges` for the same
// reason). Keeping the loop here is what lets `sections.py`, `sources.py` and
// `challenges.py` each stay one-directional and separately testable. The same
// loop feeds each pass's challenge validity back into `gather_chunks_info` as
// `valid_tasks`, which `sources.py`'s `taskUnlocks` gating needs.
//
// **`ConnectsSections` is the same circularity a section down.** A
// `Nonskill` challenge can carry `ConnectsSections: true` - an Agility
// shortcut, a minigame crossing, a quest-built passage - and once it is
// valid, `sections.connected_sections` opens the section(s) it names, which
// can validate further challenges, which can open further sections. This
// was entirely unported until now: `sections.unlocked_sections`'s own fixed
// point only ever reads `chunkinfo['sections']`'s ordinary `Connect` data,
// which is not where a `ConnectsSections` shortcut lives, so a section
// whose *only* real path in was one of these read as permanently
// unreachable - `11317-2` (a Catherby fishing spot two Agility shortcuts
// deep) among them, confirmed against the real `verf` oracle. `connected`
// accumulates pass over pass exactly as `expanded` does, folded into
// `manual_sections` (never mutated - `_merge_sections` layers it on top)
// for the next pass's `unlocked_sections` call, since that function has no
// memory of its own between calls.
//
// `load_map_state` decodes a raw cached-map payload into a `MapState` once,
// including `passive_skill` for `bis.py`'s skill-requirement gate and
// `completed_challenges`/`manual_tasks`/`backlog`/`active_tasks` for
// `active_tasks.py` and `bis.py`'s completed split.
//
// `completed_challenges` **merges `checkedChallenges` into
// `completedChallenges`**. Upstream keeps those apart only as a commit step:
// ticking a task writes `checkedChallenges`, and rolling the next chunk
// migrates the lot and clears it (`completeChallenges`, index.js:12718).
// Anything obtained during the *current* chunk therefore sits only in
// `checkedChallenges`, and ignoring it reported items you already hold as still
// to get. `MapState.checked_challenges` keeps that half addressable un-merged
// as well, feeding `compute_bis`'s `checked_bis` - but it is a **display view,
// not a second source of truth**: every completion *test* reads the merged
// `completed_challenges`, of which it is a strict subset.
//
// **Slayer can be blocked, and that is a cap rather than a special case.**
// `chunkinfo.slayerLocked` records a player stuck on an assignment they cannot
// complete and cannot afford to skip. Upstream reads it at eleven sites and ten
// of them are the `maxSkill` test written a second time, so
// `slayer_capped_max_skill` folds it into `max_skill['Slayer']` once and every
// module below inherits the gate unchanged - no new argument, no new branch in
// `sources.py`, `challenges.py`, `bis.py` or `sections.py`, all four of which
// already cap on that mapping. The eleventh site is the escape: reach a monster
// that satisfies the blocked task and the lock lifts entirely
// (`slayer_unblocked`). Neither cached map sets the branch, so **this changes no
// number today and has no oracle** - it is ported because the alternative is a
// map that derives Slayer as though nothing were wrong.
//
// Those fields need the optional `tasks_map` argument (the reverse map from
// `firebase.reverse_tasks_map`) to resolve `t_N` ids. Without one, every
// `t_N`-keyed entry is *dropped* rather than kept raw, so they decode empty -
// except `BiS` and `manualTasks`, which never need it.
#pragma once
#include "derive/active_tasks.hpp"
#include "derive/bis.hpp"
#include "derive/other_tasks.hpp"

namespace chunksim {

// `chunkinfo.slayerLocked`: a Slayer assignment that can be neither finished
// nor skipped, so Slayer stops at `level`. `monster` is a key of
// `codeItems.slayerTasks`: the *task's* name rather than any one monster's.
struct SlayerLock {
  long long level = 0;
  Sym monster = kNoSym;
};

// The decoded, per-map inputs that do not change as chunks are added.
struct MapState {
  std::shared_ptr<const ChunkInfo> info;
  std::shared_ptr<const Arena> arena;  // owns every branch below
  const Dict *rules = &kEmptyDict, *settings = &kEmptyDict, *manual_sections = &kEmptyDict,
             *manual_areas = &kEmptyDict, *manual_monsters = &kEmptyDict,
             *manual_equipment = &kEmptyDict, *backlogged_sources = &kEmptyDict,
             *max_skill = &kEmptyDict, *passive_skill = &kEmptyDict;
  // `completedChallenges` merged with `checkedChallenges`: what every
  // completion *test* reads.
  const Dict* completed_challenges = &kEmptyDict;
  // The checked half alone: a display view, never a second source of truth.
  const Dict* checked_challenges = &kEmptyDict;
  const Dict *manual_tasks = &kEmptyDict, *backlog = &kEmptyDict, *active_tasks = &kEmptyDict;
  bool construction_locked = false;
  bool unresolved_sections_open = true;
  std::optional<SlayerLock> slayer_locked;
};

struct Derived {
  Nested reachable;  // chunk -> section
  Dict expanded;     // the unlocked chunks, and every area opened from them
  SourceIndex index;
  ChallengeResult challenges;
  BisResult bis;
  TaskClassification tasks;
  OtherTasks other;
  Nested injected;                      // definitions the export does not hold
  std::shared_ptr<const Arena> arena;   // owns `injected`
};

struct ConvergenceError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Carry {  // what an earlier, smaller answer already proved
  const Dict* areas = nullptr;
  const Nested* valid = nullptr;
};
inline constexpr int kMaxAreaPasses = 32;

Derived derive(const MapState& state, const Dict& unlocked, const Carry& carry = {},
               int max_passes = kMaxAreaPasses);

struct LoadedMap {
  MapState state;
  const Dict* unlocked = &kEmptyDict;  // lives in `state.arena`
};
LoadedMap load_map_state(const Dict& payload, std::shared_ptr<const ChunkInfo> info, const OMap<Sym>* tasks_map);

// The same answer, whatever order either was built in.
bool same_answer(const Derived& a, const Derived& b);
bool slayer_unblocked(const MapState& state, const Dict& unlocked);

}  // namespace chunksim
