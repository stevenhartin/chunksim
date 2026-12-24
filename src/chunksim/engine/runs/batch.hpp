// Run N simulations from one starting state and cache each as its own map.
//
// `simulate` rolls; `cache` writes; this module owns the bit in between - seed
// derivation, what each run leaves on disk, and spreading the work over a `Pool`.
//
// **Every thread reads one export and one set of rates, and writes nothing they
// share.** A run writes only its own directory and the calling thread alone writes
// `batch.json`, so `--jobs` changes which thread a run executes on and nothing
// else: a batch is reproducible from its seed regardless of how it was scheduled,
// which `tests/test_batch.py` and `tests/test_grind.py` assert by comparing one
// width against another.
//
// **What limits a wide batch is its longest run.** Rolls are a chain - each is
// taken from the world the last one made - so a run cannot be split the way a batch
// can. Pricing them is not, and that half goes to whichever threads are idle.
//
// Every run records the seed it was given, so any single run can be reproduced on
// its own with `chunksim simulate --seed <that>` without replaying the batch.
//
// **`save_unlock` is here for the metadata, not for the rolling.** A hand-picked
// unlock does no simulation, but it lands on disk in the
// same batch-of-one shape - and `maps list`, the map picker and `read_batch` all
// read that shape. Two writers of it would be two things to keep in agreement, so
// there is one, and it is the module that already owned the layout.
#pragma once
#include "costing/estimate.hpp"
#include "model/edits.hpp"
#include "runs/pool.hpp"
#include "runs/recent.hpp"
#include "runs/simulate.hpp"
#include "store/cache.hpp"

namespace chunksim::runs {

namespace fs = std::filesystem;

// What every run of a batch reads, opened once and shared by all of them.
struct World {
  std::shared_ptr<const ChunkInfo> info;
  OMap<Sym> tasks_map;
};
World open_world(const std::optional<fs::path>& chunkinfo_path = {}, const cache::Root& root = {});

inline constexpr const char* kFinalBasis = "final";
inline constexpr const char* kPerStepBasis = "per-step";

// What prices a step. Null where no rates were ever scraped.
using Pricer = std::shared_ptr<const costing::Reference>;
Pricer open_pricer(const World& world, const cache::Root& root, std::optional<std::string_view> map_id);
// Content hashes of the files a stored series was computed from, which is how
// a reader knows it for an old one.
struct Digests {
  std::string chunkinfo, tasks_map, rates, overrides;
};
Digests digests_of(const std::optional<fs::path>& chunkinfo_path, const cache::Root& root);
Value timeline_stamp(const Digests& digests, const char* basis, Arena& arena);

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
// **Both kinds of run are driven from here**: a fixed number of rolls, or with
// `stop_over_hours` a grind, which rolls until a chunk is too expensive. They
// share the directory claim, the seed derivation, the player copy and the pool.
//
// `jobs` is threads over one read-only export, this one among them, so 1 starts
// none and 0 is every core this process may use. **This default is 1 while
// `chunksim simulate`'s is 0, deliberately**: somebody typing the command wants
// their cores used, and a library's caller should have to say so.
//
// `batch.json` is written last, by the calling thread alone. An interrupted batch
// therefore has run directories but no summary, and `cache.read_sim_batch`
// rebuilds the summary from the runs in that case rather than treating the
// batch as lost.
//
// **`on_roll` is per roll, however many threads there are.** A run's cost is its
// rolls, so that is what a progress bar should count - `2/3 runs` on a 3x100 job
// is three updates and the two in between say nothing. Reports travel out and
// nothing travels in, so watching a batch cannot change it.
//
// `should_stop` ends the batch early and is checked per roll, so a partial run is
// kept. The batch is summarised from what finished.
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
// Both this and a run price through one `priced_series`, so the two answers are
// equal rather than merely similar - `tests/test_batch.py` pins that. What is left
// for this to do is a *re*price: the reference data moved, or the run predates the
// current `kTimelineModel`.
//
// `on_progress(done, total)` counts each step twice: derived, then priced.
Series price_steps(const PriceOptions& options);
// What the last of `held` added, item by item, on `final_held`'s rates.
//
// Three worlds to derive and two to estimate, none of which waits on its
// neighbour, so each set goes out to several threads at once.
costing::EstimateResult price_detail(const World& world, const Pricer& pricer, const Dict& payload,
                                     const std::vector<Dict>& held, const Dict& final_held, Answers& answers);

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
// Reuses `simulate`'s two pieces rather than growing its own: a one-entry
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
