// Compare two derived map states, symmetrically.
//
// `unlock.py` diffs two derivations too, but only ever the one pair
// `derive(unlocked)` / `derive(unlocked ∪ {chunk})`: a single `MapState`, one
// extra chunk, and additions only. That is sound there and stays there - read
// its docstring for the monotonicity argument its attribution rule rests on.
//
// This module is the general case, where none of that holds. Two cached maps
// have *different `MapState`s* - their own `completedChallenges`, `rules`,
// `settings`, `manualTasks` - and neither unlocked set need contain the other,
// so a task can be valid on one side and not the other in either direction.
// Every branch here is two-sided: `BranchDelta` carries `added` and `removed`,
// and `compare(a, b)`'s `added` is `compare(b, a)`'s `removed`.
//
// **All six `Derived` branches, deliberately.** `UnlockDelta` covers four and
// skips `source_index`, `task_classification` and `other_tasks` because those
// are non-monotonic display state, and so are the wrong thing to *attribute* to
// one unlock (`unlock.py`'s docstring, third paragraph). No attribution is
// claimed here - a `StateDelta` is a snapshot comparison of two worlds, not a
// ledger entry crediting one of them - so they are in scope, and are most of
// what "what changed between these maps" actually means.
//
// **`sources` is `SourceIndex`, not `ChallengeResult.available_items`.** That
// makes this branch agree with what `chunksim sources` prints, which is the point
// of it, but it inherits `SourceIndex`'s known understatement: an item
// obtainable only by *making* it (`Granite ring (i)`, the output of an imbue
// challenge) is absent from `SourceIndex.items` and present in
// `available_items`. Read `challenges.py`'s note on the two before using this
// branch for anything but display - `bis.py` and `boosts.py` both got that
// distinction wrong first.
//
// `unlock.py` keeps its own cheap, one-directional path over the three
// primitives below rather than projecting a `StateDelta` down to `UnlockDelta`:
// `simulate.py` calls `unlock.delta_from` once per roll and `batch.py` counts
// it as free next to `derive`, so a six-branch comparison there - `sources`
// included, which is the only expensive one - would put a new cost inside the
// one loop `--jobs` exists to make finish. The two share the primitives, which
// is what stops them drifting; `tests/test_delta.py` asserts they agree.
#pragma once
#include <array>

#include "derive/pipeline.hpp"

namespace chunksim {

struct BranchDelta {
  Dict added;                // name -> its value, or `true`
  std::vector<Sym> removed;  // sorted
  bool empty() const { return added.empty() && removed.empty(); }
};
struct SkillDelta {
  std::optional<std::pair<Sym, Sym>> active;  // before and after, when it moved
  BranchDelta obsolete, completed;
  bool empty() const { return !active && obsolete.empty() && completed.empty(); }
};
using PickChanges = std::vector<std::pair<Sym, std::pair<Sym, Sym>>>;  // slot -> before, after
using Deltas = std::vector<std::pair<Sym, BranchDelta>>;               // sorted by name

struct StateDelta {
  std::string before_map, after_map;
  BranchDelta chunks;
  Deltas sections, tasks, sources, bis_tasks;
  PickChanges bis_picks;
  std::vector<std::pair<Sym, SkillDelta>> skills;
  std::vector<std::pair<Sym, Deltas>> other;
  // Added and removed per branch, in the order the report prints them.
  std::vector<std::pair<std::string_view, std::pair<std::size_t, std::size_t>>> counts() const;
  bool empty() const;
};
inline constexpr std::array<std::string_view, 8> kDeltaBranches{
    "chunks", "sections", "tasks", "unsupported", "sources", "bis", "skills", "other"};

BranchDelta diff_names(const Dict& before, const Dict& after, bool truthy_only = false,
                       bool keep_values = false);
Deltas diff_nested(const Nested& before, const Nested& after, bool truthy_only = false,
                   bool keep_values = false);
PickChanges diff_picks(const OMap<Sym>& before, const OMap<Sym>& after);

// `branches` empty means every one; an unknown name throws `invalid_argument`.
StateDelta compare(const Derived& before, const Derived& after, const Dict& before_unlocked,
                   const Dict& after_unlocked, std::string before_map = {}, std::string after_map = {},
                   const std::vector<std::string>& branches = {});

}  // namespace chunksim
