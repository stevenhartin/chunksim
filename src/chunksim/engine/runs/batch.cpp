#include "runs/batch.hpp"

#include <algorithm>
#include <array>
#include <future>
#include <cmath>
#include <random>

#include "derive/as_dict.hpp"
#include "model/firebase.hpp"
#include "model/summary.hpp"
#include "runs/surrogate.hpp"

namespace chunksim::runs {
namespace {

// Bump for a change to what a stored series means.
constexpr int kTimelineModel = 3;
// A grind never rolls further ahead of its prices than this: what lies past
// the roll that ends it is thrown away.
constexpr unsigned kDeepest = 8;

Value text_or_none(const std::optional<std::string>& text) { return text ? text_value(*text) : Value{}; }
Value count_value(std::size_t count) { return Value::integer(static_cast<std::int64_t>(count)); }
template <class T>
Value list_of(const std::vector<T>& items, Arena& arena) {
  List* out = arena.list();
  for (const T& item : items) {
    if constexpr (std::is_same_v<T, double>) out->push_back(Value::real(item));
    else out->push_back(Value::integer(item));
  }
  return Value::of(out);
}
std::vector<Sym> chunks_of(const Dict& unlocked) {
  std::vector<Sym> out;
  for (const auto& [chunk, _] : unlocked) out.push_back(chunk);
  return out;
}
const Dict& held_in(const Dict& payload) { return mapping(mapping(payload, "chunks"), "unlocked"); }

std::string new_id() {
  std::random_device entropy;
  std::string out;
  for (int word = 0; word < 4; ++word)
    for (std::uint32_t bits = entropy(), i = 0; i < 8; ++i, bits >>= 4) out += "0123456789abcdef"[bits & 15];
  out[12] = '4';  // uuid4's version and variant
  out[16] = "89ab"[(out[16] >= 'a' ? out[16] - 'a' + 10 : out[16] - '0') & 3];
  return out;
}

double hours_in(const costing::EstimateResult& result) { return result.total_hours(); }

// An estimate as a run asks for one: at the levels its overrides pin, and with
// no recipes to route an item through.
costing::EstimateResult step_estimate(const Pricer& pricer, const MapState& state, const Derived& derived,
                                      const costing::Heuristics& rates) {
  return costing::estimate(pricer.reference, state, derived, rates, pricer.reference.blobs->levels(), false);
}

// Every state priced on one set of rates, the pieces shared out.
Series priced_series(Pool& pool, const Pricer& pricer, const MapState& state, const costing::Heuristics& rates,
                     std::size_t count, const std::function<std::shared_ptr<const Derived>(std::size_t)>& derived,
                     const std::function<void()>& landed = {}) {
  std::vector<costing::EstimateResult> results(count);
  pool.each(count, [&](std::size_t i) {
    results[i] = step_estimate(pricer, state, *derived(i), rates);
    if (landed) landed();
  });
  Series out;
  for (std::size_t i = 0; i < count; ++i) {
    out.added.push_back(py::round(hours_in(added_estimate(i > 0 ? &results[i - 1] : nullptr, results[i])), 4));
    out.totals.push_back(hours_in(results[i]));
  }
  return out;
}

costing::Heuristics final_rates(const World& world, const Pricer& pricer, const MapState& state, const Dict& unlocked,
                                const Derived& derived, const cache::Root& root) {
  const derived_cache::Keys keys(state, world.digests);
  return derived_cache::enrich(
             [&] {
               costing::PricedState priced = costing::priced_heuristics(pricer.reference, state, derived);
               return derived_cache::Pricing{std::move(priced.heuristics), std::move(priced.coverage)};
             },
             keys.enrichment(unlocked, pricer.digests), {.root = root})
      .heuristics;
}

// One run's complete input. Picklable, self-contained, and read-only.
//
// It carries the *base payload* (~25KB) rather than any parsed state: the
// worker builds everything else itself, so nothing is shared between runs.
struct RunSpec {
  fs::path directory;
  std::string name;
  std::int64_t seed = 0;
};

class Batch {
 public:
  Batch(const BatchOptions& options, Pool& pool, const fs::path& directory, std::string batch_id)
      : options_(options), pool_(pool), directory_(directory), batch_(cache::text_of(directory.filename())),
        batch_id_(std::move(batch_id)), world_(open_world(options.chunkinfo_path, options.root)),
        pricer_(open_pricer(world_, options.root, batch_)),
        loaded_(load_map_state(*options.payload, world_.info, &world_.tasks_map)), graph_(*world_.info) {
    if (options.stop_over_hours && pricer_ == nullptr)
      throw cache::Miss("no cached wiki rates; run: chunksim heuristics");
  }

  std::vector<RunResult> run(const std::vector<RunSpec>& specs) {
    std::vector<std::optional<RunResult>> found(specs.size());
    // Every run opens on the same world, so it is derived and priced once.
    start_ = cache().start(loaded_.state, *loaded_.unlocked);
    if (options_.stop_over_hours) opening_ = exact(nullptr, *start_, nullptr);
    const auto go = [&](std::size_t from, std::size_t to) {
      pool_.each(to - from, [&](std::size_t i) {
        const std::size_t index = from + i;
        if (stopping()) return;
        found[index] = options_.stop_over_hours ? grind(specs[index], index) : roll(specs[index], index);
        if (options_.on_complete) tell([&] { options_.on_complete(*found[index]); });
      });
    };
    // **The table is learned from the first runs by number, all of them, before
    // any other begins.** Learning from whichever finished first would make the
    // answer depend on how many threads there were.
    std::size_t taught = 0;
    if (options_.stop_over_hours && options_.surrogate && *options_.surrogate > 0 && specs.size() >= 2) {
      const double share = std::ceil(static_cast<double>(specs.size()) * std::min(*options_.surrogate, 1.0));
      taught = std::min(specs.size(), std::max<std::size_t>(2, static_cast<std::size_t>(share)));
      go(0, taught);
      std::vector<surrogate::Sample> samples;
      const std::vector<Sym> base = chunks_of(held_in(*options_.payload));
      for (std::size_t i = 0; i < taught; ++i)
        if (found[i] && found[i]->series.added.size() >= 2)
          std::ranges::move(surrogate::samples_from(base, found[i]->rolls, found[i]->series.added, found[i]->series.provisional_added),
                            std::back_inserter(samples));
      if (!samples.empty()) table_.emplace(samples);
    }
    go(taught, specs.size());
    std::vector<RunResult> out;
    for (auto& result : found)
      if (result && result->written) out.push_back(std::move(*result));
    std::ranges::sort(out, {}, &RunResult::name);
    return out;
  }

 private:
  bool stopping() const { return options_.should_stop && options_.should_stop(); }
  template <class F>
  void tell(F&& say) {
    const std::scoped_lock lock(telling_);
    say();
  }
  void rolled(std::size_t index, int order, Sym chunk) {
    if (options_.on_roll) tell([&] { options_.on_roll(index, order, chunk); });
  }
  void phase(std::size_t index, const char* name, int order, Sym chunk) {
    if (options_.on_phase) tell([&] { options_.on_phase(index, name, order, chunk); });
  }
  derived_cache::RollCache cache() const {
    derived_cache::RollCache out(loaded_.state, world_.digests, options_.behaviour, options_.root, options_.carry_areas);
    out.begin_with(start_);
    return out;
  }

  RunResult roll(const RunSpec& spec, std::size_t index) {
    derived_cache::RollCache cache = this->cache();
    std::vector<std::shared_ptr<const Derived>> states;
    Dict ended = *loaded_.unlocked;
    SimulateOptions how;
    how.rolls = options_.rolls;
    how.seed = static_cast<std::uint64_t>(spec.seed);
    how.carry_areas = options_.carry_areas;
    how.cache = &cache;
    how.should_stop = options_.should_stop;
    how.on_state = [&](int, const RolledState& now) {
      if (pricer_ != nullptr) states.push_back(now.derived);
      ended = now.unlocked;
    };
    how.on_roll = [&](int order, Sym chunk) { rolled(index, order, chunk); };
    const std::vector<UnlockRecord> ledger = simulate_rolls(loaded_.state, graph_, *loaded_.unlocked, how);
    Series series;
    if (states.size() >= 2) {
      const costing::Heuristics rates = final_rates(world_, *pricer_, loaded_.state, ended, *states.back(), options_.root);
      series = priced_series(pool_, *pricer_, loaded_.state, rates, states.size(), [&](std::size_t i) { return states[i]; });
    }
    return write(spec, ledger, series, std::nullopt, stopping());
  }

  struct Price {
    double cost = 0, total = 0;
    std::shared_ptr<const costing::dps_bridge::Fights> fights;
  };
  // One roll on the rates of the state it reached, both sides of it.
  Price exact(const Derived* before, const Derived& after, std::shared_ptr<const costing::dps_bridge::Fights> fights) const {
    const costing::PricedState priced =
        costing::priced_heuristics(pricer_->reference, loaded_.state, after, std::move(fights), pool_.spread());
    const Derived* const states[] = {&after, before};
    std::array<costing::EstimateResult, 2> worth;
    pool_.each(before != nullptr ? 2 : 1, [&](std::size_t i) {
      worth[i] = step_estimate(*pricer_, loaded_.state, *states[i], priced.heuristics);
    });
    Price out{0.0, hours_in(worth[0]), priced.fights};
    if (before != nullptr) out.cost = py::round(hours_in(added_estimate(&worth[1], worth[0])), 4);
    return out;
  }

  // **What a step is worth never depends on when it was priced.** Which steps
  // need the exact walk is settled from the states alone, so a run with idle
  // threads beside it goes on rolling while they price what it has rolled, and
  // reads the same as one that took them in turn. Steps are settled strictly in
  // order, and what was rolled past the one that ends the run is thrown away.
  RunResult grind(const RunSpec& spec, std::size_t index) {
    const int cap = std::min(options_.rolls, kMaxGrindRolls);
    const double limit = *options_.stop_over_hours;
    derived_cache::RollCache cache = this->cache();
    Roller roller(loaded_.state, graph_, *loaded_.unlocked, py::Random(static_cast<std::uint64_t>(spec.seed)), &cache,
                  options_.carry_areas);
    RolledState at = roller.now();
    phase(index, "pricing", 0, kNoSym);
    auto fights = opening_.fights;
    Series series{{0.0}, {opening_.total}, {}, {}};
    costing::WantedNames wanted = costing::wanted_names(pricer_->reference, *at.derived, pricer_->reference.heuristics);

    struct Step {
      UnlockRecord record;
      RolledState state;
      enum class How { Exact, Unchanged, Guessed } how = How::Exact;
      Price price;
      std::shared_ptr<const Derived> before;
      Pool::Ticket pricing;  // last, so that nothing it reads goes first
    };
    std::vector<UnlockRecord> ledger;
    std::optional<GrindOutcome> ended;
    bool exhausted = false;
    std::deque<Step> ahead;  // rolled and not yet settled
    while (!ended) {
      const bool more = !exhausted && ledger.size() + ahead.size() < static_cast<std::size_t>(cap) && !stopping();
      if (more && (ahead.empty() || (!ahead.front().pricing.done() && ahead.size() < 1 + std::min(pool_.idle(), kDeepest - 1)))) {
        phase(index, "rolling", static_cast<int>(ledger.size() + ahead.size()) + 1, kNoSym);
        const RolledState& before = ahead.empty() ? at : ahead.back().state;
        auto record = roller.roll();
        if (!record) {
          exhausted = true;
          continue;
        }
        costing::WantedNames now = costing::wanted_names(pricer_->reference, *roller.now().derived, pricer_->reference.heuristics);
        Price price;
        auto how = Step::How::Exact;
        if (now == wanted) {
          how = Step::How::Unchanged;
        } else if (table_) {
          const auto guess = table_->lookup(record->delta.chunk, before.unlocked);
          if (guess && guess->verdict(limit) != surrogate::Verdict::Uncertain) {
            how = Step::How::Guessed;
            price.cost = guess->median;
          }
        }
        wanted = std::move(now);
        std::shared_ptr<const Derived> was = before.derived;
        ahead.emplace_back(std::move(*record), roller.now(), how, std::move(price), std::move(was), Pool::Ticket());
        if (how == Step::How::Exact) {
          Step& step = ahead.back();
          step.pricing = pool_.post([this, &step, index, fights] {
            phase(index, "pricing", step.record.order, step.record.delta.chunk);
            step.price = exact(step.before.get(), *step.state.derived, fights);
          });
        }
        continue;
      }
      if (ahead.empty()) break;
      Step& step = ahead.front();
      step.pricing.finish();
      const int order = step.record.order;
      const Sym chunk = step.record.delta.chunk;
      if (step.how != Step::How::Exact) {
        step.price.total = series.totals.back() + step.price.cost;
        if (step.how == Step::How::Guessed) series.provisional_added.push_back(order);
        series.provisional.push_back(order);
      } else {
        fights = step.price.fights;
      }
      series.added.push_back(step.price.cost);
      series.totals.push_back(step.price.total);
      rolled(index, order, chunk);
      if (step.price.cost > limit) ended = GrindOutcome{"over", chunk, order, step.price.cost, py::round(step.price.total, 4)};
      else if (order >= cap) ended = GrindOutcome{"capped", {}, order, {}, {}};
      ledger.push_back(std::move(step.record));
      at = std::move(step.state);
      ahead.pop_front();
    }
    ahead.clear();
    roller.finish(ledger.size(), at);
    return write(spec, ledger, series, ended.value_or(GrindOutcome{}), stopping());
  }

  RunResult write(const RunSpec& spec, const std::vector<UnlockRecord>& ledger, const Series& series,
                  const std::optional<GrindOutcome>& outcome, bool cancelled) const {
    Arena arena;
    const Dict& payload = simulated_payload(*options_.payload, ledger, arena);
    RunResult out;
    out.name = spec.name, out.seed = spec.seed, out.cancelled = cancelled, out.written = !ledger.empty();
    for (const UnlockRecord& record : ledger) out.rolls.push_back(record.delta.chunk);
    out.unlocked_chunks = held_in(payload).size();
    out.grind = outcome;
    if (outcome) out.series = series;
    if (ledger.empty()) return out;

    Obj meta(arena);
    meta("run", text_value(spec.name))("seed", Value::integer(spec.seed))("rolls", name_list(out.rolls, arena))(
        "rolls_requested", Value::integer(options_.rolls))("cancelled", Value::boolean(cancelled))(
        "base_map", text_value(options_.base_map))("base_fetched_at", text_or_none(options_.base_fetched_at))(
        "created_at", text_value(now_stamp()))("unlocked_chunks", count_value(out.unlocked_chunks))(
        "batch", text_value(batch_))("batch_id", text_value(batch_id_))("runs_in_batch", Value::integer(options_.runs));
    if (outcome) meta("grind", as_dict_of(*outcome, arena))("threshold_hours", Value::real(*options_.stop_over_hours));
    List* rolls = arena.list();
    for (const UnlockRecord& record : ledger) rolls->push_back(runs::as_dict(record, arena));
    const Dict* timeline = nullptr;
    if (series.totals.size() >= 2) {
      Obj stored(arena);
      stored("stamp", timeline_stamp(world_, *pricer_, outcome ? kPerStepBasis : kFinalBasis, arena))(
          "added", list_of(series.added, arena))("totals", list_of(series.totals, arena));
      if (outcome)
        stored("provisional", list_of(series.provisional, arena))("provisional_added", list_of(series.provisional_added, arena));
      timeline = Value(stored).dict;
    }
    cache::write_sim_run(spec.directory, {.map_id = batch_ + "/" + spec.name, .data = payload, .simulation = *Value(meta).dict,
                                          .ledger = *rolls, .source = "", .timeline = timeline});
    return out;
  }

 public:
  static Value as_dict_of(const GrindOutcome& outcome, Arena& arena) {
    const auto real = [](const std::optional<double>& v) { return v ? Value::real(*v) : Value{}; };
    return Obj(arena)("reason", text_value(outcome.reason))("chunk", outcome.chunk ? Value::string(*outcome.chunk) : Value{})(
        "step", outcome.step ? Value::integer(*outcome.step) : Value{})("hours", real(outcome.hours))(
        "total_hours", real(outcome.total_hours));
  }

 private:
  const BatchOptions& options_;
  Pool& pool_;
  fs::path directory_;
  std::string batch_, batch_id_;
  World world_;
  std::shared_ptr<const Pricer> pricer_;
  LoadedMap loaded_;
  SectionGraph graph_;
  std::optional<surrogate::Table> table_;
  std::shared_ptr<const Derived> start_;  // the world every run opens on
  Price opening_;                         // and what a grind makes of it
  std::mutex telling_;
};

struct OneRun {
  const char* origin;
  const Dict& data;
  const List& ledger;
  std::vector<Sym> rolls;
  std::string source;
  std::vector<std::pair<const char*, Value>> extra;
  bool replace = false;
  std::string batch_id;
};
std::pair<std::string, std::size_t> write_one_run(const SaveOptions& options, const OneRun& run, Arena& arena) {
  const fs::path directory = run.replace ? cache::kind_root(cache::kEdited, options.root) / options.name
                                         : cache::claim_batch(options.name, options.root, cache::kEdited);
  if (run.replace && !fs::is_directory(directory))
    throw cache::Miss("no edited map " + py::repr(std::string_view(options.name)) + " to update; run: chunksim maps list");
  const fs::path into = cache::run_dir(directory, 1);
  const std::string batch = cache::text_of(directory.filename()), name = cache::text_of(into.filename());
  const std::size_t held = held_in(run.data).size();
  const Value id = text_value(run.batch_id.empty() ? new_id() : run.batch_id), made = text_value(now_stamp());
  const Value base = text_value(options.base_map), fetched = text_or_none(options.base_fetched_at);
  Obj meta(arena);
  meta("run", text_value(name))("batch", text_value(batch))("batch_id", id)("runs_in_batch", Value::integer(1))(
      "origin", text_value(run.origin))("seed", Value{})("rolls", name_list(run.rolls, arena))(
      "rolls_requested", count_value(run.rolls.size()))("base_map", base)("base_fetched_at", fetched)("created_at", made)(
      "unlocked_chunks", count_value(held));
  for (const auto& [key, value] : run.extra) meta(key, value);
  cache::copy_player(options.base_map, batch, options.root);
  cache::write_sim_run(into, {.map_id = batch + "/" + name, .data = run.data, .simulation = *Value(meta).dict,
                              .ledger = run.ledger, .source = run.source, .kind = cache::kEdited});
  List* runs = arena.list();
  runs->push_back(meta);
  const Value summary = Obj(arena)("name", text_value(batch))("batch_id", id)("kind", text_value(cache::kEdited))(
      "origin", text_value(run.origin))("created_at", made)("base_map", base)("base_payload", Value::of(options.payload))(
      "base_fetched_at", fetched)("rolls_requested", count_value(run.rolls.size()))("seed", Value{})("runs", Value::of(runs));
  cache::write_sim_batch(directory, *summary.dict);
  return {batch, held};
}

std::vector<UnlockRecord> bare_records(const std::vector<Sym>& chunks, std::size_t after) {
  std::vector<UnlockRecord> out;
  for (const Sym chunk : chunks) {
    UnlockRecord record;
    record.order = static_cast<int>(++after);
    record.delta.chunk = chunk;
    out.push_back(std::move(record));
  }
  return out;
}

}  // namespace

World open_world(const std::optional<fs::path>& chunkinfo_path, const cache::Root& root) {
  // Three files' worth of reading that owe each other nothing.
  auto names = std::async(std::launch::async, [&]() -> OMap<Sym> {
    try {
      return firebase::reverse_tasks_map(mapping(*cache::read_blob(cache::kTasksMapBlob, root), "data"));
    } catch (const cache::Miss&) {  // names stay as they are interned
      return {};
    }
  });
  auto digests = std::async(std::launch::async, [&] {
    return derived_cache::Digests{cache::file_digest(cache::chunkinfo_source(chunkinfo_path, root)),
                                  cache::file_digest(cache::blob_path(cache::kTasksMapBlob, root))};
  });
  World out;
  const cache::Document data = cache::read_chunkinfo(chunkinfo_path, root);
  out.info = std::make_shared<const ChunkInfo>(data.arena, data.data);
  out.tasks_map = names.get();
  out.digests = digests.get();
  return out;
}

std::shared_ptr<const Pricer> open_pricer(const World& world, const cache::Root& root, std::optional<std::string_view> map_id) {
  auto blobs = costing::load_reference(root, map_id);
  if (!blobs->scraped_found) return nullptr;
  return std::make_shared<const Pricer>(costing::Reference(world.info, std::move(blobs)), derived_cache::pricing_digests(root, map_id));
}

Value timeline_stamp(const World& world, const Pricer& pricer, const char* basis, Arena& arena) {
  return Obj(arena)("model", Value::integer(kTimelineModel))("chunkinfo", text_value(world.digests.chunkinfo))(
      "tasks_map", text_value(world.digests.tasks_map))("rates", text_value(pricer.digests.rates))(
      "overrides", text_value(pricer.digests.overrides))("enriched", Value::boolean(costing::dps_bridge::kAvailable))(
      "basis", text_value(basis));
}

costing::EstimateResult added_estimate(const costing::EstimateResult* previous, const costing::EstimateResult& current) {
  costing::EstimateResult out = current;
  if (previous == nullptr) return out;
  std::unordered_set<std::string_view> items, tasks;
  for (const auto& item : previous->items) items.insert(item.item);
  for (const auto& task : previous->tasks) tasks.insert(task.task);
  std::erase_if(out.items, [&](const costing::ItemEstimate& item) { return items.contains(item.item); });
  std::erase_if(out.tasks, [&](const costing::TaskEstimate& task) { return tasks.contains(task.task); });
  OMap<double> before;
  for (const auto& skill : previous->skills) before[skill.skill] = skill.hours;
  for (auto& skill : out.skills) {
    const double* was = before.find(skill.skill);
    skill.hours = std::max(0.0, skill.hours - (was != nullptr ? *was : 0.0));
  }
  return out;
}

Value as_dict(const RunResult& run, Arena& arena) {
  Obj out(arena);
  out("run", text_value(run.name))("seed", Value::integer(run.seed))("rolls", name_list(run.rolls, arena))(
      "unlocked_chunks", count_value(run.unlocked_chunks))("cancelled", Value::boolean(run.cancelled));
  if (run.grind)
    out("grind", Batch::as_dict_of(*run.grind, arena))("added", list_of(run.series.added, arena))(
        "provisional", list_of(run.series.provisional, arena))("provisional_added", list_of(run.series.provisional_added, arena));
  return out;
}
Value as_dict(const BatchResult& batch, Arena& arena) {
  List* runs = arena.list();
  for (const RunResult& run : batch.runs) runs->push_back(as_dict(run, arena));
  return Obj(arena)("name", text_value(batch.name))("rolls_requested", Value::integer(batch.rolls_requested))(
      "seed", batch.seed ? Value::integer(*batch.seed) : Value{})("runs", Value::of(runs));
}

std::vector<std::int64_t> derive_seeds(std::optional<std::int64_t> seed, int runs) {
  std::random_device entropy;
  const std::uint64_t from = seed ? (*seed < 0 ? -static_cast<std::uint64_t>(*seed) : static_cast<std::uint64_t>(*seed))
                                  : std::uint64_t{entropy()} << 32 | entropy();
  py::Random master(from);
  std::vector<std::int64_t> out;
  for (int i = 0; i < runs; ++i) out.push_back(static_cast<std::int64_t>(master.randbelow(std::uint64_t{1} << 63)));
  return out;
}

BatchResult run_batch(const BatchOptions& options) {
  if (options.rolls < 1) throw std::invalid_argument("rolls must be at least 1");
  if (options.runs < 1) throw std::invalid_argument("runs must be at least 1");
  if (options.jobs < 0) throw std::invalid_argument("jobs must not be negative");
  const fs::path directory = cache::claim_batch(options.name, options.root);
  BatchResult out;
  out.name = cache::text_of(directory.filename());
  out.directory = directory, out.rolls_requested = options.rolls, out.seed = options.seed;
  cache::copy_player(options.base_map, out.name, options.root);
  const std::string batch_id = new_id();
  std::vector<RunSpec> specs;
  for (const std::int64_t seed : derive_seeds(options.seed, options.runs)) {
    fs::path run = cache::run_dir(directory, specs.size() + 1);
    std::string name = cache::text_of(run.filename());
    specs.push_back({std::move(run), std::move(name), seed});
  }
  {
    Pool pool(options.jobs > 0 ? static_cast<unsigned>(options.jobs) : available_cores());
    out.runs = Batch(options, pool, directory, batch_id).run(specs);
  }
  Arena arena;
  List* runs = arena.list();
  for (const RunResult& run : out.runs) runs->push_back(as_dict(run, arena));
  Obj meta(arena);
  meta("name", text_value(out.name))("batch_id", text_value(batch_id))("kind", text_value(cache::kSimulated))(
      "created_at", text_value(now_stamp()))("base_map", text_value(options.base_map))("base_payload", Value::of(options.payload))(
      "base_fetched_at", text_or_none(options.base_fetched_at))("rolls_requested", Value::integer(options.rolls))(
      "seed", options.seed ? Value::integer(*options.seed) : Value{})(
      "cancelled", Value::boolean(options.should_stop && options.should_stop()))("runs", Value::of(runs));
  for (const auto& [key, value] : *options.extra) meta(key, value);
  cache::write_sim_batch(directory, *Value(meta).dict);
  return out;
}

Series price_steps(const PriceOptions& options) {
  if (options.held.empty()) return {};
  const World world = open_world(options.chunkinfo_path, options.root);
  const auto pricer = open_pricer(world, options.root, options.map_id);
  if (pricer == nullptr) throw cache::Miss("no cached wiki rates; run: chunksim heuristics");
  const auto base = cache::read_base_payload(options.map_id, options.root);
  const cache::Document own = base ? cache::Document{} : cache::read_cache(options.map_id, options.root);
  const LoadedMap loaded = load_map_state(base ? **base : mapping(*own, "data"), world.info, &world.tasks_map);
  const derived_cache::Keys keys(loaded.state, world.digests);
  Pool pool(options.jobs > 0 ? static_cast<unsigned>(options.jobs) : available_cores());
  const std::size_t count = options.held.size();
  std::mutex telling;
  std::size_t done = 0;
  const auto landed = [&] {
    if (!options.on_progress) return;
    const std::scoped_lock lock(telling);
    options.on_progress(++done, 2 * count);
  };
  std::vector<std::shared_ptr<const Derived>> states(count);
  pool.each(count, [&](std::size_t i) {
    states[i] = derived_cache::derive(loaded.state, options.held[i], keys, {.root = options.root});
    landed();
  });
  const costing::Heuristics rates = final_rates(world, *pricer, loaded.state, options.held.back(), *states.back(), options.root);
  return priced_series(pool, *pricer, loaded.state, rates, count, [&](std::size_t i) { return states[i]; }, landed);
}

costing::EstimateResult price_detail(const World& world, const Pricer& pricer, const Dict& payload,
                                     const std::vector<Dict>& held, const Dict& final_held, const cache::Root& root) {
  const LoadedMap loaded = load_map_state(payload, world.info, &world.tasks_map);
  const derived_cache::Keys keys(loaded.state, world.digests);
  const auto at = [&](const Dict& unlocked) { return derived_cache::derive(loaded.state, unlocked, keys, {.root = root}); };
  const costing::Heuristics rates = final_rates(world, pricer, loaded.state, final_held, *at(final_held), root);
  std::optional<costing::EstimateResult> before;
  if (held.size() > 1) before = step_estimate(pricer, loaded.state, *at(held[held.size() - 2]), rates);
  return added_estimate(before ? &*before : nullptr, step_estimate(pricer, loaded.state, *at(held.back()), rates));
}

Saved save_unlock(const SaveOptions& options, const UnlockDelta& delta) {
  Arena arena;
  const std::vector<UnlockRecord> records{{1, delta}};
  List* ledger = arena.list();
  ledger->push_back(as_dict(records[0], arena));
  const auto [name, held] = write_one_run(
      options, {"unlock", simulated_payload(*options.payload, records, arena), *ledger, {delta.chunk},
                "unlock " + str(delta.chunk) + " from " + py::repr(std::string_view(options.base_map)),
                {{"chunk", Value::string(delta.chunk)}}, false, ""}, arena);
  return {name, 0, {delta.chunk}, held};
}

Saved save_edit(const SaveOptions& given, const Ticks& ticked, const std::vector<Sym>& unlocked, bool replace) {
  SaveOptions options = given;
  Arena arena;
  List* ledger = arena.list();
  std::vector<Sym> rolls;
  std::string keep_id;
  cache::Document summary, history;  // own what is carried over from the map being replaced
  if (replace) {
    summary = cache::read_batch(given.name, given.root, cache::kEdited);
    const auto text = [&](const char* key) -> std::optional<std::string> {
      const Value* held = get(*summary, key);
      return held != nullptr && held->is_str() && held->truthy() ? std::optional(str(held->s)) : std::nullopt;
    };
    if (const Value* stored = get(*summary, "base_payload"); stored != nullptr && stored->as_dict() != nullptr)
      options.payload = stored->dict;
    keep_id = text("batch_id").value_or("");
    options.base_map = text("base_map").value_or(given.base_map);
    if (auto fetched = text("base_fetched_at")) options.base_fetched_at = std::move(fetched);
    history = cache::read_rolls(given.name, given.root);
    *ledger = *get(*history, "rolls")->list;
    for (const Value& entry : *ledger) {
      const Value* chunk = get(*entry.dict, "chunk_id");
      rolls.push_back(chunk != nullptr && chunk->is_str() ? chunk->s : intern("None"));
    }
  }
  const std::vector<UnlockRecord> records = bare_records(unlocked, ledger->size());
  for (const UnlockRecord& record : records) ledger->push_back(as_dict(record, arena));
  rolls.insert(rolls.end(), unlocked.begin(), unlocked.end());
  std::size_t ticks = 0;
  for (const auto& [_, names] : ticked) ticks += names.size();
  const Dict& data = simulated_payload(apply_ticks(*given.payload, ticked, arena), records, arena);
  const std::string source = "edit of " + py::repr(std::string_view(options.base_map)) + ": " + std::to_string(ticks) +
                             " ticked, " + std::to_string(records.size()) + " unlocked";
  const auto [name, held] =
      write_one_run(options, {"edit", data, *ledger, rolls, source, {{"ticks", count_value(ticks)}}, replace, keep_id}, arena);
  return {name, ticks, unlocked, held};
}

Saved save_snapshot(const SaveOptions& options, const List& ledger, const std::vector<Sym>& chunks) {
  Arena arena;
  const Dict& data = simulated_payload(*options.payload, bare_records(chunks, 0), arena);
  const std::string source =
      "snapshot of " + py::repr(std::string_view(options.base_map)) + " at roll " + std::to_string(chunks.size());
  const auto [name, held] = write_one_run(
      options, {"snapshot", data, ledger, chunks, source,
                {{"ticks", Value::integer(0)}, {"snapshot_of", text_value(options.base_map)}}, false, ""}, arena);
  return {name, 0, chunks, held};
}

}  // namespace chunksim::runs
