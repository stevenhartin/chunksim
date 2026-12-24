// Run N simulations from one starting state and cache each as its own map.
//
// `simulate.py` rolls; `cache.py` writes; this module owns the bit in between -
// seed derivation, the process pool, and what each run leaves on disk. It is the
// only module that spawns processes.
//
// **Why processes.** A roll costs one `pipeline.derive`, measured at ~0.76s on
// the real export (2.7s before `challenges.py`'s gate hoists), and that is
// essentially the whole cost of a run (the ~10MB chunkinfo parse is ~0.1s,
// `unlock.delta_from` is free). The work is pure-Python and CPU-bound, so threads
// would serialise on the GIL; a heatmap-sized batch (100 runs x 50 rolls) is well
// over an hour in one process and minutes across a dozen.
//
// **No shared mutable state, by construction.** Each worker loads its *own*
// `ChunkInfo` from disk rather than receiving the parent's, because at ~0.1s
// against a multi-minute run that is 0.1% overhead and cheaper than pickling
// 10MB - and because Python 3.14 defaults multiprocessing to `forkserver` on
// Linux, so a parent-parsed export would not be copy-on-write shared anyway. Each
// worker writes only its own run directory, and only the parent writes
// `batch.json`. Nothing is passed by reference, so `--jobs` changes which process
// a run executes in and nothing else: a batch is reproducible from its seed
// regardless of how it was scheduled, which `tests/test_batch.py` asserts
// directly by comparing a `--jobs 1` batch against a `--jobs 2` one.
//
// Every run records the seed it was given, so any single run can be reproduced on
// its own with `chunksim simulate --seed <that>` without replaying the batch.
//
// **`save_unlock` is here for the metadata, not for the rolling.** A hand-picked
// unlock does no simulation and spawns no process, but it lands on disk in the
// same batch-of-one shape - and `maps list`, the map picker and `read_batch` all
// read that shape. Two writers of it would be two things to keep in agreement, so
// there is one, and it is the module that already owned the layout.
#pragma once
#include "costing/estimate.hpp"
#include "model/edits.hpp"
#include "runs/pool.hpp"
#include "runs/simulate.hpp"

namespace chunksim::runs {

namespace fs = std::filesystem;

// What every run of a batch reads, opened once and shared by all of them.
struct World {
  std::shared_ptr<const ChunkInfo> info;
  OMap<Sym> tasks_map;
  derived_cache::Digests digests;
};
World open_world(const std::optional<fs::path>& chunkinfo_path = {}, const cache::Root& root = {});

inline constexpr const char* kFinalBasis = "final";
inline constexpr const char* kPerStepBasis = "per-step";

// What prices a step. Null where no rates were ever scraped.
struct Pricer {
  costing::Reference reference;
  derived_cache::PricingDigests digests;
};
std::shared_ptr<const Pricer> open_pricer(const World& world, const cache::Root& root, std::optional<std::string_view> map_id);
Value timeline_stamp(const World& world, const Pricer& pricer, const char* basis, Arena& arena);

// `current` less what `previous` already wanted: what one roll added.
costing::EstimateResult added_estimate(const costing::EstimateResult* previous, const costing::EstimateResult& current);

struct GrindOutcome {
  const char* reason = "stuck";  // or `over`, or `capped`
  std::optional<Sym> chunk;
  std::optional<int> step;
  std::optional<double> hours, total_hours;
};
inline constexpr int kMaxGrindRolls = 200;

// Hours a step added and stood at, and which of them were not walked for.
struct Series {
  std::vector<double> added, totals;
  std::vector<int> provisional, provisional_added;
};

// What a finished run reports back - small, because the payload stayed on
// the worker's disk rather than travelling back through the pool.
struct RunResult {
  std::string name;
  std::int64_t seed = 0;
  std::vector<Sym> rolls;
  std::size_t unlocked_chunks = 0;
  // True when the run was stopped before it had rolled what it was asked
  // for. `written` is false only when it was stopped before rolling at all.
  bool cancelled = false, written = true;
  std::optional<GrindOutcome> grind;
  Series series;  // a grind's
};
Value as_dict(const RunResult& run, Arena& arena);

// A finished batch: where it landed, and every run in run order.
//
// `name` is the directory actually claimed, which is *not* always the name
// asked for - see `cache.claim_sim_batch` for the clash suffixing.
struct BatchResult {
  std::string name;
  fs::path directory;
  int rolls_requested = 0;
  std::optional<std::int64_t> seed;
  std::vector<RunResult> runs;
};
Value as_dict(const BatchResult& batch, Arena& arena);

struct BatchOptions {
  std::string name, base_map;
  const Dict* payload = &kEmptyDict;
  std::optional<std::string> base_fetched_at;
  int rolls = 1, runs = 1;
  int jobs = 1;  // 0 is every core this process may use
  std::optional<std::int64_t> seed;
  std::optional<fs::path> chunkinfo_path;
  cache::Root root;
  derived_cache::Behaviour behaviour = derived_cache::Behaviour::All;
  bool carry_areas = true;
  // Set for a grind: a run ends on the first roll costing more than this.
  std::optional<double> stop_over_hours;
  // A grind's: the share of runs priced exactly before the rest may guess.
  std::optional<double> surrogate;
  const Dict* extra = &kEmptyDict;  // laid over `batch.json`

  // Called one at a time, from whichever thread got there.
  std::function<void(const RunResult&)> on_complete;
  std::function<void(std::size_t run, int order, Sym chunk)> on_roll;
  std::function<void(std::size_t run, const char* phase, int order, Sym chunk)> on_phase;
  std::function<bool()> should_stop;
};
// One seed per run, drawn from `seed` so a batch replays exactly.
//
// Deriving rather than using `seed + i` keeps consecutive batches from
// overlapping (batch seed 1 run 2 vs batch seed 2 run 1). With `seed` unset
// the draw is from entropy, and the results are still recorded per run, so an
// unseeded batch is reproducible after the fact even though it wasn't
// reproducible in advance.
std::vector<std::int64_t> derive_seeds(std::optional<std::int64_t> seed, int runs);
// Claim a batch directory, run `runs` simulations into it, and summarise.
//
// **`body` is what a run *is*; everything else here is how N of them are
// driven.** Keeping those apart is what let a second kind of run -
// `grind.run_grind`, which rolls until a chunk is too expensive rather than a
// fixed number of times - reuse the directory claim, the seed derivation, the
// player copy, the pool and the one-way progress queue without this project
// growing a third `ProcessPoolExecutor`. `stop_over_hours` and `extra` are
// that run kind's own data riding along: onto every `RunSpec`, and into
// `batch.json` respectively.
//
// `jobs` of 1 runs inline - no pool, no worker processes - which keeps the
// common single-run case (and the test suite) in one process. Above 1, runs
// are dispatched to a `ProcessPoolExecutor`; `on_complete` fires in *this*
// process as each finishes, so progress can be reported without any worker
// holding a handle to the caller. `jobs` of 0 means every core this process
// is allowed to use, resolved by `os.process_cpu_count()`.
//
// **This default is 1 while `chunksim simulate`'s is 0, deliberately.** A run is
// ~40s of `derive` and a batch is embarrassingly parallel, so somebody
// typing the command wants their cores used. A *library* default that forks
// sixteen processes is a different matter: the GUI calls this from a job
// thread, and fifteen tests call it with `runs` of two to five and no
// `jobs`, where a real `forkserver` pool would cost more than the batch. So
// the wide default lives at the edge that a person typed, and this one stays
// where a caller can see it.
//
// `batch.json` is written last, by this process alone. An interrupted batch
// therefore has run directories but no summary, and `cache.read_sim_batch`
// rebuilds the summary from the runs in that case rather than treating the
// batch as lost.
//
// **`on_roll` is per roll, pooled or not.** A run's cost is its rolls, so
// that is what a progress bar should count - `2/3 runs` on a 3x100 job is
// three updates across four minutes, and the two in between say nothing.
//
// Pooled, the callback fires in a worker with no way to reach the caller, so
// a `multiprocessing.Manager` queue carries the reports out and a drainer
// thread in this process turns them back into `on_roll` calls. The docstring
// here used to record that as the trade not taken; a batch that appears to do
// nothing for four minutes is what changed the answer.
//
// **It is the only shared state in this module and it is one-way.** Reports
// travel out; nothing travels in, and nothing a worker sends can change what
// a worker computes - so `--jobs` still cannot change a result. The manager
// process is started only when there is an `on_roll` to feed, so the command
// line without a progress bar pays nothing for it.
//
// `should_stop` ends the batch early. Inline it is checked **per roll**, so
// a partial run is kept; pooled it is checked **between runs**, because
// stopping a worker mid-roll needs a signal the pool has no channel for.
// Either way the batch is summarised from what finished.
BatchResult run_batch(const BatchOptions& options);

// --- pricing a stored run again ---

struct PriceOptions {
  std::string map_id;
  std::vector<Dict> held;  // the unlocked set at each step, the start first
  int jobs = 0;
  cache::Root root;
  std::optional<fs::path> chunkinfo_path;
  std::function<void(std::size_t done, std::size_t of)> on_progress;
};
// What each roll of a run cost, and what is outstanding after it, in step
// order.
//
// Two series because they answer different questions and neither recovers
// the other: the bars are `timeline.added_hours` - what this roll newly put
// in front of you - and the totals are the whole estimate for that state,
// which a tooltip wants and the bars deliberately do not sum to. See
// `timeline.series` on why the second one climbs.
//
// **This is the parallel half of what `_Pricer` does inside a run**, and
// since both go through `_priced_series` the two answers are equal rather
// than merely similar - `tests/test_batch.py` pins that. What is left for
// this to do is a *re*price: the reference data moved, the `dps` extra was
// installed since, or the run predates the current `timeline.PRICING_MODEL`.
//
// It is worth spreading because the expensive part is per *slice*, not per
// step: one `priced_heuristics` at ~1.3s, of which ~0.7s is `osrs_dps`
// simulating fights - pure CPU over independent states - against ~7.9ms for
// each step's `estimate`.
//
// **Measured on the real export** (8 physical cores, 16 logical), 16 steps:
// 19.9s sequential, 10.4s at 2, 5.4s at 4, 2.9s at 8, 2.8s at 16 - so it
// **plateaus at the physical core count** and SMT buys 5%. Overshooting is
// free rather than harmful, which is why `jobs=0` can take the logical count
// and not have to guess at the topology. Every one of those job counts
// produced identical totals, which is the property `tests/test_batch.py`
// pins: **`jobs` must never change a result.**
//
// `jobs=0` picks `os.process_cpu_count()` - affinity- and cgroup-aware, which
// `os.cpu_count()` is not, and this can be running inside a container.
// `jobs=1` runs inline with no pool at all, which is what keeps the test
// suite in one process.
//
// `on_progress(done, total)` counts *slices*, not steps: a worker cannot
// report from inside one.
//
// **One slice per job, and never shorter than `_MIN_SLICE`.** Slices are
// contiguous so each can carry its pricing forward (see `_slices`), which
// makes every extra slice another full-price head and another duplicated
// baseline. Twenty-one steps across sixteen workers is two steps a slice and
// no reuse at all - the same wall clock as before for sixteen times the CPU.
// Capping the count keeps slices long enough for the carry to pay, and the
// wall clock barely moves because a slice is one expensive head and a tail
// of near-free steps either way.
//
// ### Overlapping the two rounds was tried and rejected
//
// The barrier between them looks like the obvious waste: `pool.map` over the
// warm groups drains before a single price future is submitted, so on 51
// steps at 16 jobs the pricing round runs nine slices while seven workers do
// nothing. Splitting each slice's warm off separately and submitting its
// price the moment *that* warm lands is a small change, and it cannot even
// be wrong - warming only fills `cache/derived/`, and `price_slice` derives
// what it does not find, so a mis-ordering costs a repeated derivation and
// never an answer.
//
// **It bought nothing, measured** (verf, 8 physical cores / 16 logical, cold
// `cache/derived/` each time): 17 steps went 5.53s -> 6.38s at 4 jobs and
// 4.03s -> 4.15s at 16; 51 steps 9.10s -> 9.87s at 16. Run-to-run noise is
// ±8% - the inline `jobs=1` path, which the change did not touch, moved
// 13.7s -> 14.9s across the same pair of runs - so nothing here clears it.
// The reason is that the staggering it needs does not exist: with sixteen
// workers and a run this length every warm task starts at once and they
// finish together, so no slice is ready appreciably before the rest. The
// idle workers are real and there is nothing to fill them with.
//
// **What the split actually costs, for whoever measures this next**: warming
// is 55-63% of the wall clock (51 steps at 16 jobs: 5.6s warm, 3.2s price)
// and is already spread across every worker, while the price round is
// bounded below by one cold `enrich` head - ~1.35s here, against ~0.09s for
// each step after it in a slice. So the price round cannot go below ~1.35s
// however it is scheduled, and the warm round is the work rather than an
// overhead. The lever is making a derivation cheaper, not arranging them
// differently.
Series price_steps(const PriceOptions& options);
// What the last of `held` added, item by item, on `final_held`'s rates.
costing::EstimateResult price_detail(const World& world, const Pricer& pricer, const Dict& payload,
                                     const std::vector<Dict>& held, const Dict& final_held, const cache::Root& root);

// --- maps made by hand ---

struct Saved {
  std::string name;
  std::size_t ticks = 0;
  std::vector<Sym> chunks;
  std::size_t unlocked_chunks = 0;
};
struct SaveOptions {
  std::string name, base_map;
  const Dict* payload = &kEmptyDict;
  std::optional<std::string> base_fetched_at;
  cache::Root root;
};
// Save one hand-picked unlock as a cached map; returns what was claimed.
//
// **This is a batch of one run and is written as one**, which is the reason
// it lives beside `run_batch` rather than in `cli.py` where it started. Both
// apps save an unlock now - `chunksim unlock --cache-map` and the GUI's chunk
// panel - and the thing they must not disagree about is the *metadata* shape,
// since `maps list`, the picker and `read_batch` all read it. One writer is
// how that is guaranteed rather than hoped for.
//
// Reuses `simulate.py`'s two pieces rather than growing its own: a one-entry
// ledger drives `simulated_payload` (which reads only `chunk_id` from a
// record, plus whether there are any), and the run lands in the batch layout
// so `--map`, `chunksim maps` and the clash suffix all work unchanged.
//
// **It lands under `cache/maps/edited/`, beside a hand-committed map.** It
// had a kind of its own for a while, on the grounds that "one candidate
// chunk, priced" and "six ticked tasks" are different things - which is true
// and decides nothing: both are a map this project made by hand from another
// one, both remove the same way, both browse the same way. What is worth
// keeping is *which* chunk and that it came from `unlock`, and that is in the
// batch metadata rather than in the kind.
Saved save_unlock(const SaveOptions& options, const UnlockDelta& delta);
// Save a hand-edited map; returns what was claimed.
//
// An *edit* is a map a person changed by hand in the GUI - tasks ticked off,
// chunks unlocked - committed under a new name. It is its own kind rather
// than an `unlocked` one because that kind means precisely one thing (one
// candidate chunk, priced by `chunksim unlock`), and calling a map with six
// ticked tasks an unlock is the same wrong that split `unlocked` out of
// `simulated`.
//
// **Its ledger records the chunks and no attribution.** `simulated_payload`
// reads only `chunk_id` from a record, so the records here are synthetic and
// their delta fields are empty - nothing derived them, and inventing a task
// count for a hand edit would manufacture exactly the kind of number this
// project refuses elsewhere. Nothing draws it: an edited map browses, where
// the ledger only pins the step so the view can say which chunks arrived.
//
// **`replace` edits `name` in place**, which is what an already-edited map
// wants: the first change to a fetched map forks it, and every change after
// that is a change to *your* map rather than a new one beside it. The
// accumulated history is what makes that work - the batch keeps the payload
// it was originally forked from and the ledger grows, so the map still
// replays every chunk you have ever added by hand rather than only the last
// click's.
Saved save_edit(const SaveOptions& options, const Ticks& ticked, const std::vector<Sym>& unlocked, bool replace = false);
// Save the world after `len(chunks)` rolls of a run as a map of its own.
//
// **A truncation, not a replay.** `simulated_payload` reads only `chunk_id`
// from a record, so the state after k rolls is the base payload with those k
// chunks applied - no export, no `derive`, the same property `timeline.py`
// leans on. The records handed to it are therefore synthetic, while the
// ledger written out is the run's own, truncated: a snapshot's own timeline
// should be the real history it came from rather than a hollowed-out copy.
//
// Filed as `edited` rather than as a fourth computed kind. What it is is a
// map a person made by hand out of a run, which is the same claim `save_edit`
// files - and a kind exists to be *said* in the picker, where "this came out
// of a timeline" and "I ticked some things" are one answer.
Saved save_snapshot(const SaveOptions& options, const List& ledger, const std::vector<Sym>& chunks);

}  // namespace chunksim::runs
