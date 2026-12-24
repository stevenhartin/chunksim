// Cache the two expensive per-state computations on disk, keyed by their inputs.
//
// `pipeline.derive` is one; `dps_bridge.enrich` is the other, and the second was
// added after measuring where an estimate actually goes. The tempting thing to
// cache is the `EstimateResult`, and it would be pointless: on the real map
// `estimate` is **7.9ms** and `enrich` is **699ms**, so caching the answer saves
// 3ms and caching the *pricing* saves 662. An `EstimateResult` is also only valid
// for one set of level overrides, where an enriched `Heuristics` serves anything
// that needs a kill rate.
//
// The two share `cache/derived/` and one `chunksim derived clean` ages out both, but
// they are keyed separately: `derivation_key` and `enrichment_key`, the latter
// carrying a `kind` tag so a collision is impossible by construction rather than
// merely unlikely. **An enrichment's key is a strict superset of a derivation's**,
// because `enrich` reads the derived state *and* the scraped rates, the
// hand-written overrides and the calculator itself - see `PricingDigests`.
//
// `derive` costs ~0.76s on the real map and is ~100% of every derivation command's
// runtime, while its inputs change only when you fetch, roll, or update the
// chunkinfo export. Storing the result turns a repeat command into ~0.12s, the
// floor being the chunkinfo parse and interpreter start `chunksim show` already pays
// at 0.05s.
//
// **The key is the inputs, not a version number.** `derive(state, unlocked)`
// reads exactly two things, so `derivation_key` hashes exactly two things: every
// data field of `MapState` (canonically serialised - *not* the raw payload, so
// editing an unrelated branch like `topbarSelection` doesn't needlessly
// invalidate) and the `unlocked` set, plus content digests of the chunkinfo
// export and the tasks map, since those decide what `load_map_state` produced in
// the first place. Two more components exist only to make a *stale-but-loadable*
// entry impossible, that being the single way a cache like this can be silently
// wrong rather than merely useless:
//
// - `_structure_digest()` hashes the field names of all six result dataclasses.
//   Add, rename or drop a field and every existing entry becomes unreachable,
//   instead of unpickling into an object missing an attribute that blows up
//   somewhere unrelated much later.
// - the running Python's `major.minor` and `_FORMAT`, a manual tag to bump if the
//   encoding itself ever changes.
//
// **Storage is one file per key and no ledger** (`cache.py` owns the bytes).
// Nothing here needs a lock: two workers computing the same key produce the same
// bytes, and the write is an atomic rename, so a concurrent double-write is
// harmless. That matters because `chunksim simulate --jobs N` has several processes
// live at once, and a shared index would be the project's first piece of mutable
// shared state.
//
// **Pickle, compressed with zstd.** Pickle round-trips `Derived` exactly, with no
// hand-written `from_dict` per result class to drift out of step with the classes
// themselves - the structural digest above is what makes that safe. zstd was
// picked on measurement, over the real map's 0.473MB pickle:
//
//     zstd-3   0.118MB (25%)   compress 1.1ms   decompress 0.3ms
//     gzip-6   0.118MB (25%)   compress 9.6ms   decompress 0.8ms
//     lzma     0.088MB (19%)   compress 55.7ms  decompress 2.0ms
//
// Same ratio as gzip at nine times the write speed, and decompressing costs less
// than reading the 355KB it saves. It is stdlib in Python 3.14 (PEP 784), which
// this project already requires, so it adds no dependency - but a CPython built
// without `_zstd` falls back to plain pickle, and the suffix in the key records
// which was used so the two can never be confused for one another.
//
// **Scope.** `cli.py`'s commands and `unlock` read and write, always. A
// simulation's states are governed by `CacheBehaviour` (`--cache-behaviour`),
// which defaults to keeping every one of them; `RollCache` is the implementation
// of `simulate.StateCache` that applies it. The sizing to keep in mind is
// ~118KiB per state, so a 50-roll, 100-run batch can reach ~600MB under `all` -
// reclaimed with `chunksim derived clean`, and avoided with `extremities`.
#pragma once
#include <functional>

#include "costing/inputs.hpp"
#include "derive/pipeline.hpp"
#include "store/cache.hpp"

namespace chunksim::derived_cache {

inline constexpr const char* kSuffix = "bin.zst";

// Content hashes of the reference data a derivation was computed against.
//
// Carried alongside `MapState` rather than inside it because `MapState` holds
// the *parsed* export, and hashing 10MB of parsed dicts costs far more than
// hashing the file it came from (`cache.file_digest`: 4ms).
struct Digests {
  std::string chunkinfo, tasks_map;
};
// What an *enrichment* was computed against, beyond the derivation.
//
// **Deliberately not folded into `Digests`.** A derivation does not depend on
// any of this - `derive` has never heard of a kill rate - so adding these
// fields there would throw away every stored derivation whenever the rates
// were re-scraped, for nothing.
//
// `library` is the part that is easy to get wrong. `osrs-dps` is installed
// editable during development, so its *version* is `0.0.1` and stays there
// however much of the calculator changes underneath. A content digest of its
// 16 source files costs 3ms and actually moves - see `dps_library_digest`.
struct PricingDigests {
  std::string rates, overrides, map_overrides, player, library, recipes, aliases, gathering;
};
// What this machine would price an enrichment against, right now.
//
// One builder for all three callers - `chunksim estimate`, the GUI's estimate
// panel and `batch.price_slice` - because a key computed two ways is a
// cache that misses for no reason, or worse, hits when it should not.
//
// A missing rate scrape or overrides file digests as `""` rather than
// raising: both are optional inputs, and "the file that is not there" is a
// perfectly good thing for a key to describe. `map_id` is `None` for a
// caller pricing nothing in particular, which digests the same as a map with
// no corrections - correctly, since the two price identically.
PricingDigests pricing_digests(const cache::Root& root = {}, std::optional<std::string_view> map_id = {});

// What a state answers to, less the chunks it holds: one of these prices or
// derives any number of unlocked sets without hashing the state again.
class Keys {
 public:
  Keys(const MapState& state, const Digests& digests);
  std::string derivation(const Dict& unlocked) const;
  std::string enrichment(const Dict& unlocked, const PricingDigests& pricing) const;

 private:
  std::string stem_;
};

// Serialise a derivation for storage.
std::string encode(const Derived& derived);
// Deserialise a stored derivation, or `None` if it is unusable.
std::shared_ptr<const Derived> decode(std::string_view blob);  // null for anything unreadable

struct Pricing {
  costing::Heuristics heuristics;
  std::optional<costing::dps_bridge::Coverage> coverage;
};
std::string encode(const Pricing& priced);
// Deserialise an enrichment, or `None` if it is unusable.
//
// The coverage half is typed `Any` because it is `dps_bridge.DpsCoverage`,
// and this module must not import that: `dps_bridge` is the seam to an
// optional extra, so importing it here to name a type would make the whole
// cache depend on something that may not be installed.
std::optional<Pricing> decode_pricing(std::string_view blob);

struct Use {
  cache::Root root;
  bool refresh = false;  // compute it again, whatever is stored
  bool store = true;
};
std::shared_ptr<const Derived> derive(const MapState& state, const Dict& unlocked, const Keys& keys, const Use& use = {});
Pricing enrich(const std::function<Pricing()>& compute, const std::string& key, const Use& use = {});

enum class Behaviour { All, Extremities, None };
inline constexpr const char* kBehaviours[] = {"all", "extremities", "none"};

// One run's use of the cache.
class RollCache {
 public:
  RollCache(const MapState& state, const Digests& digests, Behaviour behaviour, cache::Root root, bool carry_areas);
  // Where every run of a batch opens, once somebody has worked it out.
  void begin_with(std::shared_ptr<const Derived> opening) { opening_ = std::move(opening); }
  std::shared_ptr<const Derived> start(const MapState& state, const Dict& unlocked);
  // A rolled state. `before` is unset where nothing is carried.
  std::shared_ptr<const Derived> rolled(const MapState& state, const Dict& unlocked, const Derived* before);
  // Forget every rolled state but the first `kept`, none of which was reached.
  void keep_only(std::size_t kept);
  // The run was verified: write what waited on it.
  void keep_final(const Dict& unlocked, const Derived& derived);

 private:
  Keys keys_;
  Behaviour behaviour_;
  cache::Root root_;
  bool carry_;
  std::shared_ptr<const Derived> opening_;
  std::vector<std::pair<std::string, std::string>> pending_;  // key, bytes; empty bytes were already stored
};

}  // namespace chunksim::derived_cache
