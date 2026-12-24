#include "runs/simulate.hpp"

#include <algorithm>

#include "derive/as_dict.hpp"
#include "model/pycompat.hpp"
#include "model/summary.hpp"

namespace chunksim::runs {
namespace {

constexpr const char* kRegions[] = {"misthalin", "karamja", "asgarnia", "fremennik_province", "kandarin", "kharidian_desert",
                                    "morytania", "tirannwn", "wilderness", "kourend", "varlamore", "ocean"};

// The chunks a list in the export names. Anything that is not a name is dropped.
OMap<bool> members(const Dict& from, std::string_view name) {
  OMap<bool> out;
  if (const Value* listed = get(from, name); listed != nullptr && listed->as_list() != nullptr)
    for (const Value& chunk : *listed->list)
      if (chunk.is_str()) out[chunk.s] = true;
  return out;
}

// Port of the "Random Start" pool (index.js:3345-3393, inside `pickCanvas`).
std::vector<Sym> bootstrap_pool(const MapState& state) {
  const Dict& options = mapping(*state.settings, "rollingChunksOptions");
  const Dict& rolling = mapping(state.info->data(), "rollingChunks");
  const auto chosen = [&](const char* name) {
    const Value* value = get(options, name);
    return value != nullptr && value->is_true();
  };
  const bool any = std::ranges::any_of(kRegions, chosen);
  OMap<bool> pool;
  for (const char* region : kRegions)
    if (!any || chosen(region))
      for (const auto& [chunk, _] : members(rolling, region)) pool[chunk] = true;
  const bool f2p = flag(*state.rules, "F2P");
  std::vector<OMap<bool>> limits{members(state.info->data(), f2p ? "walkableChunksF2P" : "walkableChunks")};
  for (const char* limit : {"bank", "noquest"})
    if (chosen(limit)) limits.push_back(members(rolling, limit));
  std::vector<Sym> out;
  for (const auto& [chunk, _] : pool)
    if (std::ranges::all_of(limits, [&](const OMap<bool>& limit) { return limit.contains(chunk); })) out.push_back(chunk);
  std::ranges::sort(out, {}, [](Sym chunk) -> const std::string& { return str(chunk); });
  return out;
}

}  // namespace

Value as_dict(const UnlockRecord& record, Arena& arena) {
  Obj out(arena);
  out("order", Value::integer(record.order));
  for (const auto& [key, value] : *chunksim::as_dict(record.delta, arena).dict) out(key, value);
  return out;
}

const Dict& simulated_payload(const Dict& base, const std::vector<UnlockRecord>& records, Arena& arena,
                              std::optional<std::int64_t> start_ms) {
  const auto copy = [&](const Dict& from) {
    Dict* made = arena.dict();
    *made = from;
    return made;
  };
  Dict *payload = copy(base), *chunks = copy(mapping(base, "chunks")), *unlocked = copy(mapping(*chunks, "unlocked"));
  for (const UnlockRecord& record : records) (*unlocked)[record.delta.chunk] = Value::string(record.delta.chunk);
  (*chunks)[intern("unlocked")] = Value::of(unlocked);
  chunks->erase(intern("selected"));
  (*payload)[intern("chunks")] = Value::of(chunks);

  Dict* order = copy(mapping(base, "chunkOrder"));
  std::int64_t stamp = start_ms ? *start_ms : static_cast<std::int64_t>(now_seconds() * 1000);
  for (const UnlockRecord& record : records) {
    const std::string& chunk = str(record.delta.chunk);
    const bool number = !chunk.empty() && std::ranges::all_of(chunk, [](char c) { return c >= '0' && c <= '9'; });
    const auto parsed = number ? py::parse_int(chunk) : std::nullopt;
    (*order)[intern(std::to_string(stamp++))] = parsed ? Value::integer(*parsed) : Value::string(record.delta.chunk);
  }
  (*payload)[intern("chunkOrder")] = Value::of(order);

  Dict* info = copy(mapping(base, "chunkinfo"));
  if (!records.empty()) {
    Dict* completed = copy(mapping(*info, "completedChallenges"));
    for (const auto& [category, entries] : mapping(*info, "checkedChallenges")) {
      if (entries.as_dict() == nullptr) continue;
      Dict* names = copy(mapping(*completed, category));
      for (const auto& [name, value] : *entries.dict) (*names)[name] = value;
      (*completed)[category] = Value::of(names);
    }
    (*info)[intern("completedChallenges")] = Value::of(completed);
    info->erase(intern("checkedChallenges"));
  }
  info->erase(intern("activeTasks"));
  (*payload)[intern("chunkinfo")] = Value::of(info);
  return *payload;
}

std::vector<Sym> roll_pool(const MapState& state, const Dict& unlocked, const Derived& current, const SectionGraph& graph) {
  return unlocked.empty() ? bootstrap_pool(state) : neighbour_pool(state, unlocked, current, graph);
}

Roller::Roller(const MapState& state, const SectionGraph& graph, const Dict& unlocked, py::Random random,
               derived_cache::RollCache* cache, bool carry_areas)
    : state_(state), graph_(graph), random_(std::move(random)), cache_(cache), carry_(carry_areas) {
  now_.unlocked = unlocked;
  now_.derived = cache != nullptr ? cache->start(state, unlocked) : std::make_shared<const Derived>(derive(state, unlocked));
}

std::optional<UnlockRecord> Roller::roll() {
  const std::vector<Sym> pool = roll_pool(state_, now_.unlocked, *now_.derived, graph_);
  if (pool.empty()) return std::nullopt;
  const Sym chunk = choice(pool, random_);
  const std::shared_ptr<const Derived> before = now_.derived;
  now_.unlocked[chunk] = Value::boolean(true);
  const Derived* carried = carry_ ? before.get() : nullptr;
  if (cache_ != nullptr) {
    now_.derived = cache_->rolled(state_, now_.unlocked, carried);
  } else {
    Carry carry;
    if (carried != nullptr) carry = {&carried->expanded, &carried->challenges.valid};
    now_.derived = std::make_shared<const Derived>(derive(state_, now_.unlocked, carry));
  }
  return UnlockRecord{++order_, delta_from(*before, *now_.derived, chunk, &state_)};
}

void Roller::finish(std::size_t kept, const RolledState& at) {
  if (kept == 0) return;
  if (carry_ && !same_answer(derive(state_, at.unlocked), *at.derived))
    throw CarryDiverged("carrying areas reached a different derivation from deriving cold after " + std::to_string(kept) +
                        " rolls; re-run without --carry-areas, and see pipeline.derive");
  if (cache_ == nullptr) return;
  cache_->keep_only(kept);
  cache_->keep_final(at.unlocked, *at.derived);
}

std::vector<UnlockRecord> simulate_rolls(const MapState& state, const SectionGraph& graph, const Dict& unlocked,
                                         const SimulateOptions& options) {
  Roller roller(state, graph, unlocked, py::Random(options.seed), options.cache, options.carry_areas);
  std::vector<UnlockRecord> ledger;
  if (options.on_state) options.on_state(0, roller.now());
  for (int order = 1; order <= options.rolls; ++order) {
    if (options.should_stop && options.should_stop()) break;
    auto record = roller.roll();
    if (!record) break;
    ledger.push_back(std::move(*record));
    if (options.on_state) options.on_state(order, roller.now());
    if (options.on_roll) options.on_roll(order, ledger.back().delta.chunk);
  }
  roller.finish(ledger.size(), roller.now());
  return ledger;
}

}  // namespace chunksim::runs
