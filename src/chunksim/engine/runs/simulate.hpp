// Simulate chunk rolls and accumulate the tasks/sections they unlock.
//
// Dispatches between the two roll-eligibility mechanisms in index.js:
//
// - **Bootstrap roll** (nothing unlocked yet): uniform over `walkableChunks`
//   (or `walkableChunksF2P` under the `F2P` rule), restricted to whichever
//   regions `settings.rollingChunksOptions` selects (all of them, if none are
//   checked), further intersected with the `bank`/`noquest` pools if those
//   toggles are on. Port of the "Random Start" branch of `pickCanvas`
//   (index.js:3345-3393). There is no neighbour concept yet, so region
//   filtering only ever applies here - which is exactly why this pool lives in
//   this module and the other one does not.
// - **Neighbour roll**: the eligible-neighbour set, owned by `neighbours.py`.
//   Read its docstring for the port of `selectAllNeighborsCanvas`, the
//   `sectionsLimits` gate and the canvas numbering. Region filters do *not*
//   apply to it - `selectAllNeighborsCanvas` never references them.
//
// Both pools are picked from uniformly at random via a seeded `random.Random`,
// over a *sorted* candidate list, so the same seed reproduces the same run
// regardless of set/dict iteration order. The numbering `neighbours.py` computes
// does not bias the pick: upstream picks uniformly over the selected key set
// (index.js:3396-3398) and only reads the number back for the roll modal.
//
// Each roll's record is built via `unlock.delta_from` and never revisited by a
// later roll - `bis_upgrades` included, so a later roll's improvement doesn't
// get folded back into an earlier record. See `unlock.py` for why that is the
// agreed semantics rather than an approximation.
//
// Which of a run's derived states get cached is `derived_cache.py`'s call, not
// this module's: `StateCache` is the seam, and this module only says whether a
// state is the one it started from, passed through, or finished on.
//
// `simulated_payload` turns a finished ledger back into a *map payload*, so a
// simulated future can be cached and read by every other subcommand (see
// `cache.py`'s layout and `batch.py`'s driver). It is pure - it never mutates the
// payload it is given - and it touches exactly four branches; its docstring says
// why each one, including the two it deliberately deletes.
//
// Not modelled: manual chunk selection/blacklisting and the `roll2`/`roll5`
// bonus rerolls - user-interaction features orthogonal to a pure roll
// simulation, not part of eligibility itself.
#pragma once
#include <functional>

#include "derive/neighbours.hpp"
#include "derive/unlock.hpp"
#include "model/pycompat.hpp"
#include "store/derived_cache.hpp"

namespace chunksim::runs {

struct CarryDiverged : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// One roll's result: the delta it produced, snapshotted at roll time
// and never revisited by a later roll - see the module docstring's
// attribution note (shared with `unlock.py`).
struct UnlockRecord {
  int order = 0;
  UnlockDelta delta;
};
Value as_dict(const UnlockRecord& record, Arena& arena);

// The payload a run ends in. `start_ms` is what the first roll is logged at;
// unset is now.
const Dict& simulated_payload(const Dict& base, const std::vector<UnlockRecord>& records, Arena& arena,
                              std::optional<std::int64_t> start_ms = {});

// The chunk ids eligible to be rolled next, sorted for determinism.
//
// Which pool applies is the roll's question, so the dispatch lives here;
// the neighbour pool itself is `neighbours.py`'s. Pass `graph` to reuse one
// across rolls.
std::vector<Sym> roll_pool(const MapState& state, const Dict& unlocked, const Derived& current, const SectionGraph& graph);
inline Sym choice(const std::vector<Sym>& pool, py::Random& random) {
  return pool[static_cast<std::size_t>(random.randbelow(pool.size()))];
}

struct RolledState {
  Dict unlocked;
  std::shared_ptr<const Derived> derived;
};

// One sequence of rolls, taken a step at a time.
class Roller {
 public:
  // `cache` unset derives everything and stores nothing.
  Roller(const MapState& state, const SectionGraph& graph, const Dict& unlocked, py::Random random,
         derived_cache::RollCache* cache, bool carry_areas);
  std::optional<UnlockRecord> roll();  // nothing where no chunk can be rolled
  const RolledState& now() const { return now_; }
  // End the run after its first `kept` rolls, at `at`: check the carried answer
  // against a cold one, then store what waited on that.
  void finish(std::size_t kept, const RolledState& at);

 private:
  const MapState& state_;
  const SectionGraph& graph_;
  py::Random random_;
  derived_cache::RollCache* cache_;
  bool carry_;
  int order_ = 0;
  RolledState now_;
};

struct SimulateOptions {
  int rolls = 0;
  std::uint64_t seed = 0;
  bool carry_areas = true;
  derived_cache::RollCache* cache = nullptr;
  std::function<void(int, const RolledState&)> on_state;  // the start is 0
  std::function<void(int, Sym)> on_roll;
  std::function<bool()> should_stop;
};
// Simulate up to `rolls` chunk unlocks from `unlocked`, stopping early
// if the roll pool is ever empty. Each record's delta is computed against
// the state immediately before that roll and never recomputed afterwards.
//
// Every derived state is offered to `cache` (see `StateCache`); with none
// supplied nothing is stored and this is a plain sequence of `derive` calls.
// The finishing state is offered *separately*, after the loop, because
// whether a roll is the last one is not knowable when it is derived: the run
// ends either at `rolls` or the first time the pool comes up empty, and the
// second of those is only visible one iteration later. Deriving it twice to
// find out would cost a second per run, which is the whole saving.
//
// `on_roll` is told each roll as it lands, which is what a progress bar
// wants: a run's cost is its rolls, so `2/3 runs` on a 3x100 job is three
// updates across four minutes. It is separate from `on_state` because that
// one also reports the baseline the run started on, which is not a roll and
// would make the count start at one before anything had happened.
//
// `should_stop` is checked once per roll and ends the run early, leaving a
// short ledger - **the same shape an exhausted pool already leaves**, which
// is why `simulated_payload` needs no special case for a cancelled run.
//
// `on_state` sees every state the run passes through, numbered from 0 for
// the one it starts on. **It exists so a caller can measure a state without
// this module learning how**: `batch.py` prices each one for the timeline,
// which is free there because the derivation has already been paid for, and
// would be a second a roll if the timeline were rebuilt afterwards. Nothing
// here knows what an hour is, and nothing it does depends on the callback.
//
// **`rng` is how a run is *resumed*, and it exists for one reason:
// `--jobs` must never change a result.** A caller that stops a run part-way
// and continues it in another process has to carry on drawing from exactly
// where it left off - a fresh `Random(seed)` would replay the same draws and
// a differently-seeded one would take a different path, and either way the
// resumed run would diverge from the unresumed one. Since `random.Random`
// carries its own position and `getstate()` is picklable, the honest fix is
// to let the caller own the generator: pass one in, snapshot it, hand the
// snapshot to whoever continues. `runs/grind.py` is that caller.
//
// Owning it is the caller's whole responsibility, though: this advances the
// generator it is given and never resets it, so passing one that has already
// been drawn from mid-sequence is how you get a run nobody can reproduce.
// `seed` remains the ordinary way in and builds a fresh one.
std::vector<UnlockRecord> simulate_rolls(const MapState& state, const SectionGraph& graph, const Dict& unlocked,
                                         const SimulateOptions& options);

}  // namespace chunksim::runs
