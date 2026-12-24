#include "runs/completion.hpp"

#include <algorithm>

#include "derive/as_dict.hpp"
#include "derive/sections.hpp"

namespace chunksim::runs::completion {
namespace {

constexpr int kMaxSkill = 99;
constexpr const char* kSkills[] = {"Attack",   "Strength",    "Defence",   "Ranged",   "Prayer",  "Magic",      "Runecraft",   "Construction",
                                   "Hitpoints", "Agility",    "Herblore",  "Thieving", "Crafting", "Fletching", "Slayer",      "Hunter",
                                   "Mining",   "Smithing",    "Fishing",   "Cooking",  "Firemaking", "Woodcutting", "Farming"};
// Completed the moment they are valid, as a maxed player would.
std::vector<std::string> completed_categories() {
  std::vector<std::string> out(std::begin(kSkills), std::end(kSkills));
  for (const char* more : {"Sailing", "Combat", "Quest", "Diary", "Extra"}) out.emplace_back(more);
  std::ranges::sort(out);
  return out;
}

std::vector<Sym> by_name(std::vector<Sym> names) {
  std::ranges::sort(names, {}, [](Sym name) -> const std::string& { return str(name); });
  return names;
}

struct Granted {
  std::vector<std::pair<std::string, std::vector<Sym>>> completed;
  bool any = false;
};
// Tick what is newly valid, and meet the bosses whose place is open.
Granted grant(MapState& state, const Derived& now, const std::vector<std::string>& categories,
              const std::vector<SummonedBoss>& bosses, Arena& arena) {
  Granted out;
  Dict* ledger = arena.dict();
  *ledger = *state.completed_challenges;
  for (const std::string& category : categories) {
    const Dict& done = mapping(*state.completed_challenges, category);
    std::vector<Sym> fresh;
    Dict* names = arena.dict();
    *names = done;
    for (const auto& [name, value] : sub(now.challenges.valid, intern(category)))
      if (!done.contains(name)) {
        fresh.push_back(name);
        (*names)[name] = value;
      }
    if (fresh.empty()) continue;
    (*ledger)[intern(category)] = Value::of(names);
    out.completed.emplace_back(category, by_name(std::move(fresh)));
  }
  const Dict& met = mapping(*state.manual_monsters, "Monsters");
  Dict* monsters = arena.dict();
  *monsters = met;
  for (const SummonedBoss& boss : bosses)
    if (!met.contains(intern(boss.monster)) && section_open(now.reachable, intern(boss.chunk), intern(boss.section)))
      (*monsters)[intern(boss.monster)] = Value::boolean(true);
  const bool summoned = monsters->size() > met.size();
  out.any = summoned || !out.completed.empty();
  if (!out.completed.empty()) state.completed_challenges = ledger;
  if (summoned) {
    Dict* manual = arena.dict();
    *manual = *state.manual_monsters;
    (*manual)[intern("Monsters")] = Value::of(monsters);
    state.manual_monsters = manual;
  }
  return out;
}

// Why each chunk beside a stuck run's could not be rolled.
std::vector<std::pair<Sym, std::string>> rejected(const MapState& state, const Dict& unlocked) {
  const ChunkInfo& info = *state.info;
  const Dict& sections = mapping(info.data(), "sections");
  OMap<bool> walkable;
  if (const Value* listed = get(info.data(), "walkableChunksF2P"); listed != nullptr && listed->as_list() != nullptr)
    for (const Value& chunk : *listed->list)
      if (chunk.is_str()) walkable[chunk.s] = true;
  const bool f2p = flag(*state.rules, "F2P");
  OMap<std::string> reasons;
  for (const auto& [held, _] : unlocked) {
    const auto id = py::parse_int(str(held));
    if (!id) continue;
    for (const std::int64_t next : {*id - 1, *id + 1, *id - 256, *id + 256}) {
      const Sym chunk = intern(std::to_string(next));
      if (unlocked.contains(chunk) || reasons.contains(chunk)) continue;
      // Nothing was left to roll, so whatever passes the first two has no edge in.
      reasons[chunk] = !sections.contains(chunk)               ? "not rollable (no sections entry)"
                       : f2p && !walkable.contains(chunk) ? "not walkable (F2P rule)"
                                                               : "no qualifying section connection yet";
    }
  }
  return {reasons.begin(), reasons.end()};
}

template <class Keep>
std::vector<Sym> missing(const ChunkInfo& info, const char* category, const Dict& valid, Keep&& keep) {
  std::vector<Sym> out;
  for (const auto& [name, challenge] : mapping(mapping(info.data(), "challenges"), category))
    if (challenge.as_dict() != nullptr && !valid.contains(name))
      if (const Sym as = keep(name, *challenge.dict); as != kNoSym && !std::ranges::contains(out, as)) out.push_back(as);
  return by_name(std::move(out));
}
Sym base_quest(const Dict& challenge) {
  const Value* base = get(challenge, "BaseQuest");
  return base != nullptr && base->is_str() ? base->s : kNoSym;
}

Value names_by_category(const Step& step, Arena& arena) {
  Obj out(arena);
  for (const auto& [category, names] : step.completed) out(category, name_list(names, arena));
  return out;
}

}  // namespace

const std::vector<SummonedBoss>& summoned_bosses() {
  static const std::vector<SummonedBoss> bosses{{"The Mimic", "6455", "1"}};
  return bosses;
}

Outcome run(std::shared_ptr<const ChunkInfo> info, const Dict& rules, const Options& options) {
  const auto arena = std::make_shared<Arena>();
  const std::vector<std::string> categories = completed_categories();
  MapState state;
  state.info = info;
  state.arena = arena;
  state.rules = &rules;
  Dict* maxed = arena->dict();
  for (const char* skill : kSkills) (*maxed)[intern(skill)] = Value::integer(kMaxSkill);
  state.max_skill = state.passive_skill = maxed;
  if (options.start_section)
    state.manual_sections = Value(Obj(*arena)(options.start_chunk, Obj(*arena)(*options.start_section, Value::boolean(true)))).dict;

  const std::size_t rollable = mapping(info->data(), "sections").size();
  const SectionGraph graph(*info);
  py::Random random(options.seed);
  Outcome out;
  out.unlocked[intern(options.start_chunk)] = Value::boolean(true);
  auto now = std::make_shared<const Derived>(derive(state, out.unlocked));
  const auto again = [&] {
    Carry carry;
    if (options.carry_areas) carry.areas = &now->expanded;
    return std::make_shared<const Derived>(derive(state, out.unlocked, carry));
  };
  while (true) {
    Step& step = out.steps.emplace_back();
    step.order = static_cast<int>(out.steps.size());
    Granted granted = grant(state, *now, categories, options.bosses, *arena);
    step.completed = std::move(granted.completed);
    if (granted.any) now = again();
    const std::vector<Sym> pool = roll_pool(state, out.unlocked, *now, graph);
    step.pool_size = pool.size();
    if (pool.empty()) {
      out.stuck = true;
      break;
    }
    const Sym chunk = choice(pool, random);
    out.unlocked[chunk] = Value::boolean(true);
    const auto before = now;
    now = again();
    step.delta = delta_from(*before, *now, chunk, &state);
    if (out.unlocked.size() == rollable) break;
  }
  if (options.carry_areas && !same_answer(derive(state, out.unlocked), *now))
    throw CarryDiverged("carrying areas reached a different derivation from deriving cold after " +
                        std::to_string(out.steps.size()) + " chunkman step(s); re-run without carrying them");

  if (out.stuck) out.rejected = rejected(state, out.unlocked);
  out.every_chunk = out.unlocked.size() == rollable;
  const Nested& valid = now->challenges.valid;
  const Dict &quests = sub(valid, intern("Quest")), &diaries = sub(valid, intern("Diary"));
  out.quests = missing(*info, "Quest", quests, [](Sym, const Dict& c) { return base_quest(c); });
  out.diaries = missing(*info, "Diary", diaries, [](Sym name, const Dict& c) { return get(c, "Reward") != nullptr ? name : kNoSym; });
  out.combat_achievements = missing(*info, "Diary", diaries, [](Sym name, const Dict& c) {
    const Sym base = base_quest(c);
    return base != kNoSym && str(base) == "Combat Achievements" ? name : kNoSym;
  });
  for (const auto& [boss, _] : mapping(info->code_items(), "bossMonsters"))
    if (!now->index.monsters.contains(boss)) out.bosses.push_back(boss);
  out.bosses = by_name(std::move(out.bosses));
  for (const std::string& category : categories)
    out.tallies.push_back({category, sub(valid, intern(category)).size(), mapping(*state.completed_challenges, category).size()});
  out.summoned = mapping(*state.manual_monsters, "Monsters");
  return out;
}

Value as_dict(const Outcome& outcome, Arena& arena) {
  const auto count = [](std::size_t n) { return Value::integer(static_cast<std::int64_t>(n)); };
  List *steps = arena.list(), *tallies = arena.list();
  for (const Step& step : outcome.steps)
    steps->push_back(Obj(arena)("order", Value::integer(step.order))("pool_size_before_roll", count(step.pool_size))(
        "newly_completed", names_by_category(step, arena))("chunk_id", step.delta ? Value::string(step.delta->chunk) : Value{})(
        "delta", step.delta ? chunksim::as_dict(*step.delta, arena) : Value{}));
  for (const Tally& tally : outcome.tallies)
    tallies->push_back(Obj(arena)("category", text_value(tally.category))("valid_total", count(tally.valid))(
        "completed_total", count(tally.completed))(
        "gap", Value::integer(static_cast<std::int64_t>(tally.valid) - static_cast<std::int64_t>(tally.completed))));
  Obj rejected(arena);
  for (const auto& [chunk, why] : outcome.rejected) rejected(chunk, text_value(why));
  std::vector<Sym> unlocked;
  for (const auto& [chunk, _] : outcome.unlocked) unlocked.push_back(chunk);
  return Obj(arena)("stuck", Value::boolean(outcome.stuck))("steps", Value::of(steps))("final_unlocked", sorted_names(unlocked, arena))(
      "rejected_neighbours", rejected)("every_chunk_unlocked", Value::boolean(outcome.every_chunk))(
      "quests_incomplete", name_list(outcome.quests, arena))("diaries_incomplete", name_list(outcome.diaries, arena))(
      "combat_achievements_incomplete", name_list(outcome.combat_achievements, arena))(
      "bosses_missing", name_list(outcome.bosses, arena))("category_tallies", Value::of(tallies))(
      "all_headline_criteria_met", Value::boolean(outcome.met()));
}

}  // namespace chunksim::runs::completion
