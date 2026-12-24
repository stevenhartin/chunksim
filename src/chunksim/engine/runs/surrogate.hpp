// A per-batch table of what each chunk cost, learned from exact runs and used
// to price the rest.
//
// **Why a batch can afford to guess, when a single run cannot.** A grind prices
// the whole world every roll to make one binary decision, and a batch of a
// thousand grinds from one base map repeats that pricing across paths that are
// mostly the same chunks in a different order. Measured on the real map: 97% of
// all added hours are skill climbs, each attributed to whichever chunk
// *introduces* the requirement; the small costs are properties of the chunk
// alone (`13104` added 2.018h in six of six runs); and **15 of 33 chunks added
// nothing in every run they appeared in**. So a table keyed on the chunk and on
// which requirement-introducing chunks are already held predicts the rest -
// with 10% of a batch as ground truth, **99.0% of threshold decisions right**
// and 96% of costs within 25%, on the 62% of rolls it had seen at all.
//
// **Per batch, never offline.** A chunk's cost is a property of the base map:
// the rules a player set, the account's levels, what is already completed and
// held. The same Construction chunk that adds 357.9 hours on one map adds nothing
// on an account already past the level. So the table is built from this batch's
// own exact runs and thrown away with it, which holds every one of those inputs
// fixed by construction. See `batch._schedule` for where it is built and
// `grind._StepPricer.price` for where it is consulted.
//
// **A guess is only ever used where it cannot change the decision.** The stopping
// question is `added > limit`, so a chunk is priced from the table only when
// every sample of it lands on the same side of the limit; a chunk whose samples
// straddle it, or that the table has not seen, goes to the exact path. That is
// what keeps the *stopping step* honest while the recorded cost on a guessed
// roll is a median rather than a walk - and every such roll is flagged
// provisional, as a carried total already is.
//
// **Only exact rolls teach.** A roll priced from the table never feeds back into
// it, or the table would drift towards its own guesses. A roll skipped because
// it wanted nothing new *is* exact - its cost is zero by construction - and does
// teach. See `batch._learn`.
//
// **Measured on a real batch**, forty grinds against a 25-hour wall with 10%
// priced exactly, and the same forty seeds priced exactly throughout: every one
// of the forty stopped at the same step on the same chunk, 66 of 292 rolls were
// priced from the table, and the batch took 42.8s against 60.2s. A batch that
// small barely warms the table; coverage grows with every exact roll, so the
// guessed share rises with the batch: at 160 runs, 160 of 160 decisions the
// same, 508 of 1,204 rolls from the table, and 221.9s against 108.2s.
//
// Pure: samples in, a picklable table out, and a lookup over it.
#pragma once
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "model/value.hpp"

namespace chunksim::runs::surrogate {

// One exact roll: the chunk, what was held before it, what it added.
struct Sample {
  Sym chunk = kNoSym;
  std::vector<Sym> held;  // what was already unlocked
  double added = 0;
};

enum class Verdict { Over, Under, Uncertain };
// What the table says a chunk costs here, and how sure it is.
struct Guess {
  double median = 0, low = 0, high = 0;
  std::size_t samples = 0;
  // `"over"`, `"under"`, or `"uncertain"` against the stopping limit.
  //
  // Every sample on one side is the only way to a decision; a spread that
  // straddles the limit is the case the exact walk exists for.
  Verdict verdict(double limit) const;
};

// What each chunk cost the runs that were priced exactly.
class Table {
 public:
  explicit Table(const std::vector<Sample>& samples);
  // What the table knows about rolling `chunk` from a state holding `held`.
  //
  // The context-keyed entry first - it is what resolves a chunk that costs 904
  // hours or nothing depending on whether its sibling came first - falling
  // back to the chunk alone, which is right for the many chunks whose cost is
  // theirs regardless. `None` for a chunk the batch has not yet priced.
  std::optional<Guess> lookup(Sym chunk, const Dict& held) const;

 private:
  std::vector<Sym> big_;  // chunks that once cost more than `kBigHours`, by name
  OMap<std::map<std::vector<Sym>, Guess>> by_context_;
  OMap<Guess> by_chunk_;
};

// One run's exact rolls. `added` holds the start's zero first.
std::vector<Sample> samples_from(const std::vector<Sym>& base, const std::vector<Sym>& rolled,
                                 const std::vector<double>& added, const std::vector<int>& guessed);

}  // namespace chunksim::runs::surrogate
