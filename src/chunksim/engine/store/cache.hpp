// On-disk cache of fetched map state, kept in the project's `cache/` directory.
//
// The only module that touches disk; raises `CacheMissError`. A map payload is
// stored in an envelope (`map_id`/`fetched_at`/`source`/`kind`/`data`), so readers
// go through the `data` key. `cache/` is found by walking up to the nearest
// `pyproject.toml`, which lets the CLI run from any subdirectory.
//
// Non-map blobs (the chunkinfo export, the tasks map) go through the generic
// `write_blob`/`read_blob` pair instead. `read_chunkinfo` layers an override
// (`--chunkinfo` / the `CHUNKSIM_CHUNKINFO` env var) in front of the cached copy,
// for working from an export you already have locally - note that path reads
// the file directly, with no `["data"]` unwrapping, so it wants a *raw* export
// rather than this module's own envelope.
//
// **`cache/` is sorted by purpose, and `cache/maps/` holds maps and nothing else
// holds maps.** That sentence is the layout's whole point: `list_maps` used to
// glob `cache/*.json` and skip the names it *knew* were not maps, so every new
// blob had to be remembered or it turned up in the picker as a map called
// `wiki_rates` that failed the moment it was chosen. Two were missed exactly that
// way. A directory cannot be forgotten::
//
//     cache/maps/fetched/<id>.json      # from Firebase; only `chunksim fetch` writes one
//     cache/maps/simulated/<batch>/     # rolled by `chunksim simulate`
//     cache/maps/edited/<batch>/        # made by hand: `chunksim unlock --cache-map`, or the GUI
//     cache/reference/                  # chunkinfo, tasks_map, wiki_rates, wiki_recipes,
//                                       # wiki_aliases, tile_version
//     cache/derived/                    # `pipeline.derive` results, content-keyed
//     cache/assets/                     # section masks, skill icons, CA tier icons
//     cache/gui/                        # window.json, settings.json, browser profile
//
// A batch, whichever computed kind::
//
//     <batch>/batch.json          # every run's seed and rolled chunks, plus `batch_id`
//     <batch>/run-001/map.json    # envelope, carrying `kind`
//     <batch>/run-001/rolls.json  # that run's UnlockRecord ledger
//     <batch>/run-001/run.json    # this run's seed/rolls, for listing
//
// `read_cache` resolves every kind, so no subcommand needs to know which it has: a
// fetched map wins, then `<batch>/run-00N`, then a bare `<batch>`
// with exactly one run (which is what makes `--cache-map X` followed by
// `--map X` work). A bare batch name with several runs is an error naming them
// rather than a guess. **A name is claimed across every kind**, so `--map foo`
// never has to guess which directory meant it. Ids are validated before they
// reach the filesystem, so a `--map ../../etc/passwd` cannot escape `cache/`.
//
// `migrate_layout` moves a pre-split cache into this one on first touch, renaming
// rather than re-fetching - the chunk export is a 10MB download and `assets/` is
// fifteen hundred files pulled one at a time.
//
// A third kind of thing lives here: `cache/derived/<key>` holds cached *results*
// of `pipeline.derive` (see `derived_cache.py` for the key and the codec). Those
// are pure derived data - deleting the lot only costs recomputation - which is
// why `chunksim derived clean` needs no guard while `chunksim maps rm` does.
//
// Everything here is written so a batch can be produced by several processes at
// once (see `batch.py`): `claim_sim_batch` uses `mkdir(exist_ok=False)` as an
// atomic claim rather than a check-then-create, and every write lands through a
// temp file in the destination directory followed by `os.replace`, so an
// interrupted run leaves either the old file or the new one and never a
// half-written envelope that later reads as malformed. The derived cache needs no
// lock for the same reason plus one more: two processes that computed the same
// key wrote the same bytes, so either rename winning is correct. Its only mutable
// field is the mtime `read_derived` touches, which is a single atomic syscall.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "model/value.hpp"

namespace chunksim::cache {

namespace fs = std::filesystem;
// Where `cache/` is made under; unset asks `data_root`.
using Root = std::optional<fs::path>;

struct Miss : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// A file read back: one object, and the arena that owns it.
struct Document {
  std::shared_ptr<Arena> arena = std::make_shared<Arena>();
  const Dict* data = &kEmptyDict;
  const Dict& operator*() const { return *data; }
  const Dict* operator->() const { return data; }
};

// The three kinds, one directory each. `fetched` came from Firebase;
// `simulated` was rolled by `chunksim simulate`; `unlocked` is what
// `chunksim unlock --cache-map` writes - a map with one chunk added.
//
// **`unlocked` used to be filed under `simulated`**, and this file argued for
// that: both mean "this project computed it, upstream never saw it", and a
// third kind would have to be taught to every removal path to buy nothing.
// What it buys is being able to *tell them apart*, which is what the picker
// needed and what that argument did not weigh.
inline constexpr const char* kFetched = "fetched";
inline constexpr const char* kSimulated = "simulated";
// A map a person changed by hand and committed under a new name - tasks
// ticked off, chunks unlocked, one at a time or six at once.
inline constexpr const char* kEdited = "edited";
// Everything this project computed, as opposed to fetched. The removal paths
// take this rather than naming `SIMULATED`, so a new kind is one line here
// instead of a hunt.
inline constexpr const char* kComputedKinds[] = {kSimulated, kEdited};
inline constexpr const char* kMapKinds[] = {kFetched, kSimulated, kEdited};

inline constexpr const char* kChunkinfoBlob = "chunkinfo";
inline constexpr const char* kTasksMapBlob = "tasks_map";
inline constexpr const char* kWikiRatesBlob = "wiki_rates";
inline constexpr const char* kRecipesBlob = "wiki_recipes";
inline constexpr const char* kAliasesBlob = "wiki_aliases";
inline constexpr const char* kCourierBlob = "courier_tasks";
inline constexpr const char* kBountyBlob = "bounty_tasks";
inline constexpr const char* kShippedBlobs[] = {kWikiRatesBlob, kRecipesBlob, kAliasesBlob, kCourierBlob, kBountyBlob};
inline constexpr const char* kTileVersionBlob = "tile_version";
inline constexpr const char* kUpdateBlob = "update";
// A batch's `origin`: which *kind* of computed batch it is, within one `kind`.
// A grind batch is `SIMULATED` like any other - the runs in it really are
// simulations, which is what `kind` is for and what the picker says - but it
// answers a different question and opens a different dialog. That is a finer
// fact than the kind, so it rides in the metadata rather than splitting one.
inline constexpr const char* kGrindOrigin = "grind";

inline constexpr const char* kMapFile = "map.json";
inline constexpr const char* kRollsFile = "rolls.json";
inline constexpr const char* kRunFile = "run.json";
inline constexpr const char* kBatchFile = "batch.json";
inline constexpr const char* kTimelineFile = "timeline.json";

// The checked-in blobs this build was shipped with. Found beside the
// executable, else where it was built; the Python binding says where its
// package is.
const fs::path& packaged_heuristics();
fs::path executable();  // the running program's own path
void set_packaged_heuristics(fs::path directory);

// The `chunksim` source checkout `start` sits inside, or `None`.
//
// Walking up means a developer gets the same cache from the repo root and
// from a subdirectory. Requiring `src/chunksim/` beside the `pyproject.toml`
// means an *installed* `chunksim` run from inside an unrelated Python project
// does not decide that project is its home.
Root checkout_root(const fs::path& start = fs::current_path());
// Where an installed `chunksim` keeps its data, per platform.
//
// **Data, not cache**, and the distinction is the point: `cache/` is a
// misleading name for a directory holding simulated batches and hand-edited
// maps, which are the user's own work and cannot be recomputed from anything.
// So this is `%LOCALAPPDATA%` and `XDG_DATA_HOME` rather than
// `XDG_CACHE_HOME`, which a system cleaner is entitled to empty.
//
// **Local rather than roaming on Windows** for the same reason in reverse:
// the fetched export alone is 10 MiB and a batch of fifty runs is far more,
// and none of it is worth pushing across a network at every login.
fs::path user_data_root();
// The directory `cache/` and `heuristics/` hang off, for this invocation.
//
// Three answers in order, and each is a different question being asked:
// `CHUNKSIM_CACHE` is "put it here"; a checkout is "you are working on this,
// so keep the data beside the code you are changing"; and otherwise this is
// an installed program, whose data belongs to the user rather than to
// whatever directory their shell happened to be in.
//
// **That last branch is the one that changed.** It used to be the working
// directory, which is harmless in a checkout and wrong everywhere else - an
// installed `chunksim` scattered a `cache/` wherever it was run from, and on
// Windows would try to write one under `Program Files`.
fs::path data_root();
// `cache/` itself. Everything below is a subdirectory of exactly one kind.
fs::path cache_root(const Root& root = {});
// `cache/maps/`, under which every map and no other thing lives.
fs::path maps_root(const Root& root = {});
// `cache/maps/<kind>/`. Raises rather than inventing a fourth kind.
fs::path kind_root(std::string_view kind, const Root& root = {});
// Return the file a *fetched* map is stored in.
fs::path cache_path(std::string_view map_id, const Root& root = {});
// Where a reference blob lives. Kept as the name every caller already
// uses; `reference_path` is the same thing said in the layout's vocabulary.
fs::path blob_path(std::string_view name, const Root& root = {});
// Where the developer command for `name` writes.
//
// The checkout's own `src/chunksim/heuristics/`, exactly as
// `gathering_path` resolves - derived from the tree rather than from
// `__file__` so a test standing in a throwaway root writes its own file
// instead of the developer's real config.
fs::path blob_write_path(std::string_view name, const Root& root = {});
// The file a reader of `name` will actually open.
//
// The `gathering_path`/`gathering_source` split, with one addition: a
// `cache/reference/` copy is still read when nothing has shipped. That is
// the migration path rather than a second home - a checkout fetched before
// these moved keeps working - and it comes after the checkout's own config,
// so a regenerated file always wins over a stale fetch.
//
// **A checkout is a closed world, and getting that wrong reads the
// developer's real config in every test.** `__file__`-relative is the answer
// only for an *installed* build; a tree that looks like a checkout - which
// is what `conftest.project` builds - must read its own copy, present or
// not. Reaching past an empty fixture tree to the packaged file made three
// simulate tests derive an extra state off rates they were never given.
fs::path blob_source(std::string_view name, const Root& root = {});
// The GUI's own state - window geometry, browser profile.
fs::path gui_root(const Root& root = {});
// `cache/reports/`, where a diagnostic run writes its own output -
// distinct from `cache/maps/`, since a report is not a map.
fs::path reports_root(const Root& root = {});
// Move a pre-`cache/maps/` cache into the current layout, once.
//
// **Renames rather than re-fetches**, because some of what is down there is
// expensive: the chunk export is a 10MB download, the wiki rates are ~18
// requests, and `assets/` is fifteen hundred files pulled one at a time. A
// fetched map is cheap to replace and a *simulated* one is not - its seed is
// in the batch summary being moved.
//
// Idempotent, and tolerant of losing a race: `Path.rename` on a directory is
// atomic within a filesystem, so a second process either finds the source
// gone or the destination present, and both mean the move already happened.
// Anything it cannot move is left exactly where it is rather than deleted.
std::vector<std::string> migrate_layout(const Root& root = {});

// `(name, run)`; the run is empty for a whole batch or a fetched map.
std::pair<std::string, std::string> split_map_id(std::string_view map_id);
// Return the envelope file `map_id` names, whichever kind it is.
//
// A fetched `maps/fetched/<id>.json` wins; then `<batch>/run-00N`; then a
// bare `<batch>` holding exactly one run. Several runs is an error rather
// than a guess, because picking one silently would make
// `chunksim tasks --map <batch>` report a different world each time a run was
// added.
//
// **The computed kinds are searched in turn, and a name belongs to at most
// one of them** - `claim_batch` refuses a name any other kind already owns,
// so `--map foo` never has to be told which directory was meant.
fs::path resolve_map_path(std::string_view map_id, const Root& root = {});
// Which computed kind owns the batch called `name`, if any.
std::optional<std::string> batch_kind(std::string_view name, const Root& root = {});
// Write `data` in an envelope recording when and where it came from.
//
// `kind` is written here as well as by `write_sim_run`, so `_with_kind`'s
// fill-in is only ever reached by a cache written before the field existed.
// An envelope that has to be *inferred* to be understood is one nobody can
// read on its own, which is what `is_simulated` was.
fs::path write_cache(std::string_view map_id, const Dict& data, const Root& root = {});
// Return the cached envelope for `map_id`, fetched or simulated.
//
// The payload itself is under the `data` key; the rest is provenance.
Document read_cache(std::string_view map_id, const Root& root = {});

// Write `data` under `name`, in the same provenance envelope as `write_cache`.
//
// **A shipped blob is written into the checkout, not into `cache/`** - see
// `SHIPPED_BLOB_NAMES`. The commands that produce those are developer tools
// whose output is checked in, exactly as `chunksim gather-tables` already
// was, so writing them to a gitignored cache would put the config somewhere
// a build could not ship it from.
fs::path write_blob(std::string_view name, const Dict& data, std::string_view source, const Root& root = {});
// Return the cached envelope for `name`.
//
// `hint` is the command that would produce it, named in the error. It has a
// default because two of the three blobs come from `chunksim chunkinfo`, and it
// is a parameter because the third does not - a missing wiki blob telling
// you to run `chunksim chunkinfo` sends you to the wrong command entirely.
//
// **A shipped blob is read from wherever it shipped**, not from `cache/`:
// see `SHIPPED_BLOB_NAMES` for why the wiki-derived ones are config rather
// than cache. Everything else is still a fetch a user is expected to refresh.
Document read_blob(std::string_view name, const Root& root = {}, std::string_view hint = {});
// Where a correction is **written**.
//
// In a checkout that is the packaged file itself, which is the checked-in one
// - so editing a knob in the GUI still produces a diff, which is the whole
// reason these are tracked rather than cached.
//
// Installed, the package lives somewhere the user may not be able to write
// and which an upgrade replaces, so writes go to their own data directory
// instead. `read_overrides` looks there first and falls back to the shipped
// copy, so the two behave as one file that the user can shadow.
fs::path overrides_path(const Root& root = {});
// The file `read_overrides` will actually read.
//
// Separate from `overrides_path` because the two differ on an installed
// build that has never had a knob edited: writes go to the user's directory,
// reads come from the shipped copy. **Anything keying a cache on "which
// corrections were these" wants this one** - digesting a path that does not
// exist yet would say the inputs were empty when they were not.
fs::path overrides_source(const Root& root = {});
// Hand-written corrections, or `{}` if there are none.
//
// Absent is normal and not an error: a fresh clone has no corrections yet,
// and the estimator's job is to work from the scrape until someone disagrees
// with it. A *malformed* file does raise - it was written deliberately, so
// silently ignoring it would drop corrections without saying so.
Document read_overrides(const Root& root = {});
// Replace the checked-in corrections, atomically.
//
// **This is the one file in the project that is written *and* tracked by
// git**, which is the point of it: a correction is meant to be diffable and
// to survive a re-scrape. `knobs.written` copies what is there and edits in
// place, so the diff is the correction and nothing else - see
// `_atomic_write_json` for why sorting it is not the way to get that.
//
// Unlike a map's own, an empty config is written rather than deleted: the
// file is checked in, so removing it would be a deletion in someone's
// working tree rather than the absence of data.
fs::path write_overrides(const Dict& overrides, const Root& root = {});
// Where `chunksim gather-tables` writes, which is the checkout's own copy.
//
// Derived from the tree rather than from `__file__` for the same reason
// `overrides_path` is: they are the same directory when this runs out of the
// checkout it is editing, and a test standing in a throwaway tree needs its
// own file rather than the developer's real tables.
fs::path gathering_path(const Root& root = {});
// The file `read_gathering` will actually read.
//
// **The `overrides_path`/`overrides_source` split, for the same reason and
// with the same trap.** `gathering_path` is where `chunksim gather-tables`
// *writes*; on an installed build that has never run it - which is every
// install, since it is a developer command - the file read is the one that
// shipped inside the package. **Anything keying a cache on "which tables
// were these" wants this one**: digesting the write path would say there
// were no tables on precisely the builds that have them, which is how the
// gathering layer came to be missing from `PricingDigests` without anything
// noticing.
fs::path gathering_source(const Root& root = {});
// The scraped gathering tables, or `{}` when the file is not there.
//
// **Absent is a supported state, not an error.** A clone that has never run
// `chunksim gather-tables` still prices every skill the older sources cover;
// what it loses is the computed layer, which `costing/gathering.py` reports as
// no rate rather than as a wrong one. A *malformed* file does raise, on the
// same reasoning as `read_overrides`: it was written deliberately.
//
// Resolution is `gathering_source`'s, not repeated here - one reader, one
// answer, so a cache key and this function cannot disagree about which file
// the tables came from.
Document read_gathering(const Root& root = {});
// Write the scraped gathering tables into the checkout, atomically.
//
// **In `write_blob`'s provenance envelope**, even though this does not live
// under `cache/`: it is a scrape like the other two, and a reader that has to
// remember which blobs are wrapped and which are bare is a reader that will
// get it wrong. `read_gathering` unwraps it.
fs::path write_gathering(const Dict& tables, std::string_view source, const Root& root = {});

struct Player {
  std::string rsn, fetched_at;
  OMap<std::int64_t> linked, set;  // experience by skill
};
// Where one map's linked account and hand-set experience live.
//
// Mirrors `map_overrides_path` - the id goes through `split_map_id`, which
// is the traversal guard the rest of this module already trusts.
fs::path player_path(std::string_view map_id, const Root& root = {});
// The player file `map_id` actually reads, or `None` if it has none.
//
// **A run inherits its batch's account, and that is the whole inheritance
// rule.** `run_batch` copies the base map's link to the batch once rather
// than into forty run directories, so forty runs read one file - and
// linking an account against a batch relinks every run of it, which is what
// somebody comparing forty futures meant. A run with a file of its own
// shadows it, since writing one is a deliberate act.
//
// Its own function because `copy_player` has to follow the same chain: a
// snapshot taken of `batch/run-003` is played by whoever the batch is.
std::optional<fs::path> player_source(std::string_view map_id, const Root& root = {});
// One map's account link, as `{rsn, linked_xp, xp, fetched_at}`.
//
// `linked_xp` is the **last fetched** hiscores, and `xp` is what a user set
// by hand. Both are on disk, which is the whole point of the file - see
// `write_player`.
//
// **Never raises for a missing or malformed file.** A linked account is a
// convenience laid over an answer this project can already give, so a
// corrupt one degrades to the floor rather than taking the estimate down
// with it.
std::optional<Player> read_player(std::string_view map_id, const Root& root = {});
// Write one map's link, its last fetched hiscores and its hand-set
// experience, and return the path.
//
// **The hiscores are stored rather than fetched on demand**, and that is a
// deliberate departure worth stating. Reading them live inside
// `costing/inputs.load_reference` would put a network call under every
// estimate, every test and every simulate worker - and this project's
// estimator makes *no* network call by design, which is the difference
// between a GUI that works offline and one that does not. So the fetch
// happens where a person asks for it - linking, refreshing, or `chunksim
// estimate --refresh-player` - and everything downstream reads this file.
//
// An empty link with nothing set **removes** the file rather than leaving an
// empty one, so "unlinked" is the absence the reader already treats as the
// default rather than a second way of saying it.
fs::path write_player(std::string_view map_id, const Player& player, const Root& root = {});
// Give `target` the account `source` is linked to, and return where.
//
// **A map made from another one inherits who is playing it.** A floor is
// read out of a map's own completions, so a simulated or edited copy of a
// linked map computes a floor and then has nothing to lay over it - every
// hour it prices would be against levels the person does not have, and
// silently lower than the map it was made from.
//
// `None` when there is nothing to copy, and **never overwrites**: an edited
// map is one you keep committing to, and a Commit that replaced the account
// you linked on the copy with the one on the map it forked from would undo
// an edit as a side effect of making one.
std::optional<fs::path> copy_player(std::string_view source, std::string_view target, const Root& root = {});
// Where one map's own heuristic corrections live.
//
// The path mirrors the map id - `<batch>/run-001` becomes
// `cache/overrides/<batch>/run-001.json` - and goes through
// `split_map_id`, which is the traversal guard the rest of this module
// already trusts. A map id is *not* a path fragment until that has run.
fs::path map_overrides_path(std::string_view map_id, const Root& root = {});
// One map's corrections, or `{}` when it has none.
//
// Absent is the normal case and not an error - most maps are priced on the
// site-wide numbers alone. A *malformed* file raises, for the reason
// `read_overrides` gives: it was written deliberately, so ignoring it would
// drop corrections without saying so.
Document read_map_overrides(std::string_view map_id, const Root& root = {});
// Replace one map's corrections, atomically. An empty dict removes it.
//
// Removing rather than writing `{}` keeps "this map has no corrections" a
// single state on disk, so `pricing_digests` cannot report two different
// keys for the same effective inputs.
fs::path write_map_overrides(std::string_view map_id, const Dict& overrides, const Root& root = {});

// Create and return a fresh batch directory for `name`, of `kind`.
//
// `mkdir(exist_ok=False)` *is* the claim: it either creates the directory or
// raises, so two processes racing on the same name cannot both believe they
// won it. On a clash the name gains `-2`, `-3`, ... - including a clash with
// a *fetched* `cache/<name>.json`, so a simulated batch can never shadow a
// fetched map or make `--map <name>` ambiguous.
fs::path claim_batch(std::string_view name, const Root& root = {}, std::string_view kind = kSimulated);
// The directory for run `index` (1-based) of `batch_dir`.
fs::path run_dir(const fs::path& batch, std::size_t index);
struct SimRun {
  std::string map_id;
  const Dict& data;
  const Dict& simulation;
  const List& ledger;
  std::string source;  // empty: `simulated from <base map>`
  std::string_view kind = kSimulated;
  const Dict* timeline = nullptr;
};
// Write one synthetic run: its envelope, its ledger, and its metadata.
//
// `map.json` is what `read_cache` reads; `rolls.json` is the full per-roll
// ledger; `run.json` is the small summary `list_maps` reads, so listing a
// 100-run batch never opens a payload. The envelope mirrors `write_cache`'s,
// with `is_simulated` true and a `simulation` block for provenance.
//
// `kind` says which of the computed kinds this is, and it is written into
// the envelope rather than inferred from where the file sits. This file used
// to argue that `unlocked` need not be its own kind - both mean "this
// project computed it" - and the thing that argument left out is that the
// picker has to *say* which, and "simulated" is a lie about a map made by
// adding one chunk by hand.
//
// `is_simulated` is still written beside `kind`, for one reason only: a
// cache predating the split has it and nothing else, so `read_cache` fills
// `kind` in from it. New readers use `kind`.
fs::path write_sim_run(const fs::path& directory, const SimRun& run);
// Write a batch's `batch.json` summary (the parent process's only write).
fs::path write_sim_batch(const fs::path& directory, const Dict& meta);
// The payload a computed map was rolled *from*, or `None`.
//
// **A simulation is a base and a sequence, and this is the base.** The run
// directory has always held the sequence (`rolls.json`) and the world it
// ended in (`map.json`); what it lacked was the thing those rolls started
// from, which is what anything replaying the run wants to measure against.
//
// Two places are tried, and **both answer the same question - only the odds
// of finding it differ**:
//
// 1. `batch.json`'s own `base_payload`, written since batches started
//    recording it. A name is a pointer that can dangle; the payload is the
//    thing, so a batch carrying it replays with nothing else on disk.
// 2. Failing that, `base_map` read by name - which works until that map is
//    refetched or removed.
//
// `None` means neither was available, and the caller should fall back to the
// run's own payload. That is **slower and not different**: `simulated_payload`
// merges `checkedChallenges` and drops `activeTasks`, so a run's `MapState`
// hashes differently from its base's and reaches none of the derivations the
// simulation already cached - measured at 0 hits against 13. The numbers come
// out the same either way; `tests/test_batch.py` asserts that, because a
// fallback that changed an answer would be a far worse thing to have than a
// slow one.
std::optional<Document> read_base_payload(std::string_view map_id, const Root& root = {});
// Return a batch's summary, rebuilt from its runs if `batch.json` is absent.
//
// An interrupted batch has run directories but no summary, and those runs are
// still perfectly good maps - so this falls back to reading each `run.json`
// rather than pretending the batch isn't there. A rebuilt summary carries
// `batch_id` from the first run that has one, which is what keeps the runs
// of an interrupted batch recognisable as one job.
Document read_batch(std::string_view name, const Root& root = {}, std::string_view kind = kSimulated);
// One run's per-roll ledger, in the order `simulate.py` wrote it.
//
// Every computed map has one and no fetched map does, which is exactly the
// test for "can this be stepped through" - so `CacheMissError` here means
// "not a run", not "something is broken", and `chunksim-gui` reads it that way.
//
// Resolved off the *envelope's* path rather than by rebuilding the
// directory from the kind, so it follows `resolve_map_path`'s rules for
// free: a bare one-run batch name, an explicit `<batch>/run-00N`, and the
// kind search across `simulated` and `unlocked` alike.
Document read_rolls(std::string_view map_id, const Root& root = {});  // `{"rolls": [...]}`, objects only
// Where one run's computed timeline hours live: beside its ledger.
fs::path timeline_path(std::string_view map_id, const Root& root = {});
// One run's cached hours series, or `CacheMissError` if nobody computed it.
//
// **The caller must check `stamp` before believing the numbers.** This does
// not, because it has no way to: the digests that date the answer come from
// the export and the rates, and this module reads neither.
Document read_timeline(std::string_view map_id, const Root& root = {});
// Store one run's hours series beside the ledger it belongs to.
//
// **A derived artefact filed with its inputs**, which is a thing this
// layout otherwise avoids - `cache/derived/` exists precisely so computed
// answers do not sit among the things they were computed from. It earns the
// exception by being per-run rather than content-keyed: it answers "this
// run's timeline" and there is exactly one, so the run directory is the
// only place it could be looked up without an index. `maps rm` takes the
// directory, so it cannot outlive what it describes.
fs::path write_timeline(std::string_view map_id, const Dict& payload, const Root& root = {});

// One row of `chunksim maps`: a fetched map, or a simulated batch/run.
struct MapEntry {
  std::string map_id, kind;
  std::optional<std::string> created_at;
  std::optional<std::int64_t> unlocked_chunks, rolls, runs, seed;
  std::optional<std::string> base_map, batch_id, batch;
  // Stopped before it rolled what it was asked for. **Only the metadata
  // records this** - a partial run's envelope is an ordinary map with
  // fewer chunks, which is the whole reason it stays usable - so a listing
  // is where "you stopped this" has to be said, or the only clue is a
  // rolls count quietly short of the batch's.
  bool cancelled = false;
  // Which kind of computed batch this is, within its `kind` - see
  // `GRIND_ORIGIN`. `None` for an ordinary roll simulation and for every
  // batch written before the field existed, which is the same thing.
  std::optional<std::string> origin;
  Value as_dict(Arena& arena) const;
};
// Every cached map, and **only** maps: fetched, then simulated, then
// unlocked.
//
// `expand_runs` adds a row per run underneath its batch - useful for a
// handful of runs, noise for a hundred, which is why it isn't the default.
std::vector<MapEntry> list_maps(const Root& root = {}, bool expand_runs = false);
// Delete a computed batch, a single run of one, or a fetched map.
//
// A fetched map is upstream state that only `chunksim fetch` can replace, so
// removing one takes an explicit `include_fetched` - a computed map is
// reproducible from what is recorded beside it, and is what routine cleanup
// is for.
fs::path remove_map(std::string_view map_id, const Root& root = {}, bool include_fetched = false);
// Delete every batch this project computed, leaving fetched maps alone.
//
// Takes the kinds rather than naming one, so a fourth is a line in
// `COMPUTED_KINDS` and not a second function nobody remembers to call.
std::vector<std::string> remove_computed(const Root& root = {});
// Bytes one cached map occupies, counting a run's whole directory.
//
// A simulated run is a `map.json` plus its ledger and metadata, and the
// ledger is usually the larger of the three - so reporting only the payload
// would understate what `chunksim maps rm` reclaims. Missing means `0`: this
// answers a tooltip, and a map that vanished between listing and stat is not
// worth an exception.
std::uintmax_t map_size(std::string_view map_id, const Root& root = {});

// The directory cached derivations live in.
fs::path derived_root(const Root& root = {});
// The file a derived-cache key names.
//
// `key` is a hex digest plus its codec's suffix (`derived_cache.py` builds
// it); anything else is rejected before it reaches the filesystem, on the
// same principle as `split_map_id`.
fs::path derived_path(std::string_view key, const Root& root = {});
// Return a cached derivation's bytes, or `None` if there isn't one.
//
// Reading is what "used" means here, so this refreshes the file's mtime -
// one `os.utime`, atomic, needing no lock and no ledger, which is what
// `prune_derived` then reads as last-accessed. `st_atime` would be the
// obvious field and is not usable: `relatime`/`noatime` mounts make it a lie.
//
// A missing entry is `None` rather than an error, because every caller's
// response to one is the same: compute it.
std::optional<std::string> read_derived(std::string_view key, const Root& root = {});
// Store a cached derivation.
//
// Same temp-file-plus-`os.replace` as every other write here, which is what
// makes concurrent writers safe *without* a lock: two workers that computed
// the same key wrote the same bytes, so whichever rename lands last is
// correct either way, and no reader ever sees a partial file.
fs::path write_derived(std::string_view key, std::string_view blob, const Root& root = {});
// One cached derivation on disk: `accessed_at` is its mtime.
struct DerivedEntry {
  std::string key;
  std::uintmax_t size = 0;
  double accessed_at = 0;  // seconds since 1970
};
// Every cached derivation, least recently used first.
std::vector<DerivedEntry> list_derived(const Root& root = {});
// Delete cached derivations untouched for `max_age_days`, or all of them.
//
// Ages on *last access*, not creation: an entry read every day is worth
// keeping however old it is, and one written a month ago and never read
// since is not.
std::vector<DerivedEntry> prune_derived(const Root& root = {}, std::optional<double> max_age_days = {});

// The file `read_chunkinfo` would read: override, env var, then the cache.
fs::path chunkinfo_source(const std::optional<fs::path>& override = {}, const Root& root = {});
// Return the parsed chunkinfo export.
//
// Checks `override`, then the `CHUNKSIM_CHUNKINFO` environment variable, before
// falling back to the copy `chunksim chunkinfo` cached from upstream.
//
// All three routes answer with the *export*: an overridden path may hold
// either a raw export or the envelope `chunksim chunkinfo` wrote around one, and
// `_unwrapped_export` tells them apart. That is why the oracle runs need no
// hand-extracted temp file any more.
Document read_chunkinfo(const std::optional<fs::path>& override = {}, const Root& root = {});
// A content hash of `path`, or `""` if it isn't readable.
//
// Used to key the derived cache on the reference data a derivation was
// computed against. sha256 over the whole ~10MB export measures at 4ms
// (it is hardware-accelerated), so this is cheap enough to do on every
// invocation and far safer than trusting size and mtime.
//
// An unreadable file hashes to `""` rather than raising: the caller is
// building a cache key, and the honest answer for "I could not identify the
// inputs" is a key that matches nothing.
std::string file_digest(const fs::path& path);  // empty where there is none

// One JSON object from a file, or a `Miss` saying what was wrong with it.
Document read_json_object(const fs::path& path);
fs::path write_json(const fs::path& path, const Dict& payload);
std::string text_of(const fs::path& path);

}  // namespace chunksim::cache
