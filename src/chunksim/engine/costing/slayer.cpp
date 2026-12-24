#include "costing/slayer.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

#include "costing/activities.hpp"
#include "derive/sections.hpp"
#include "model/rates.hpp"

namespace chunksim::costing::slayer {
std::unordered_set<std::string> stems(const std::string& word) {
  std::unordered_set<std::string> out{word};
  const auto cut = [&](std::size_t n) { return word.substr(0, word.size() - n); };
  if (word.ends_with("s") && !word.ends_with("ss")) out.insert(cut(1));
  if (word.ends_with("es")) out.insert(cut(2));
  if (word.ends_with("ies") && word.size() > 4) out.insert(cut(3) + "y");
  if (word.ends_with("ves") && word.size() > 4) {
    out.insert(cut(3) + "f");
    out.insert(cut(3) + "fe");
  }
  return out;
}

namespace {

// The drop table every superior slayer monster shares.
constexpr std::string_view kSuperiorTable = "SuperiorDropTable+";
// The prefix upstream gives every "go and get a task" challenge.
constexpr std::string_view kMasterPrefix = "Receive a Slayer assignment from ";
// The skill they all pay.
constexpr const char* kSkill = "Slayer";

template <class F>
double total(const std::vector<TaskRate>& tasks, F&& of) {
  std::vector<double> parts;
  parts.reserve(tasks.size());
  for (const TaskRate& task : tasks) parts.push_back(std::invoke(of, task));
  return py::sum(parts);
}
double weight_of(const std::vector<TaskRate>& tasks) { return total(tasks, &TaskRate::weight); }

// A location name as both vocabularies agree on it.
//
// `taskUnlocks` writes `Slayer Tower#Basement` where a master's key writes
// `Slayer Tower`, so the sub-area is dropped; case and spacing are folded
// for the reason every other join in this project folds them.
std::string normalise_place(std::string_view place) { return normalise(py::strip(place.substr(0, place.find('#')))); }

using Stems = std::vector<std::unordered_set<std::string>>;
Stems stemmed(std::string_view name) {
  Stems out;
  const std::string flat = normalise(name);
  for (std::size_t at = 0; at < flat.size();) {
    const std::size_t end = std::min(flat.find(' ', at), flat.size());
    if (end > at) out.push_back(stems(flat.substr(at, end - at)));
    at = end + 1;
  }
  return out;
}

// Do two names mean the same monster, allowing for plurals?
//
// Word by word through `heuristics.stems`, which knows English has no one
// rule. `rstrip("s")` lived here too and read `Jellies` as `jellie`, so
// Krystilia's jelly task matched no monster, found no superior, and
// contributed nothing to her superior rate.
bool words_match(const Stems& first, const Stems& second) {
  if (first.empty() || second.empty()) return false;
  const auto within = [](const Stems& all, const Stems& some) {
    return std::ranges::all_of(all, [&](const auto& word) {
      return std::ranges::any_of(some, [&](const auto& other) {
        return std::ranges::any_of(word, [&](const std::string& stem) { return other.contains(stem); });
      });
    });
  };
  return within(first, second) || within(second, first);
}

// An entry's assignment weight. **Floats are real**: Konar splits a task
// across locations and gives each a third of the weight (`1.67`), so an
// `isinstance(x, int)` test drops all 93 of her tasks.
double weight(const Dict& entry) {
  const Value* value = get(entry, "Weight");
  return value == nullptr || !value->is_strict_num() ? 0.0 : value->num();
}

// Is the level held short of `needed`? Unknown counts as 1.
//
// That is only honest because the caller infers levels from the player's
// *completed challenges* (`estimate.infer_levels`) rather than reading
// `passiveSkill`, which names five skills on the real map. Vannaka's
// basilisks want `Defence: 20`; the ledger says a Defence cape was bought,
// so the floor is 99 and the task is offered - and then skipped, because
// the Fremennik Slayer Dungeon is not unlocked. Without the inference this
// read as "never offered", which is the opposite claim and costs nothing.
bool below(const Value* needed, const int* held) {
  return needed != nullptr && needed->is_strict_num() && needed->num() > (held == nullptr ? 1 : *held);
}

// Would the master assign this task at all?
//
// **The game's own requirements only** - slayer level, combat level, other
// skills, and the `Tasks` prerequisites in whatever category each names.
// A task failing these is never offered, so it costs nothing: it simply
// never comes up.
//
// Deliberately *not* including `Chunks`. That gate is this project's
// artificial one, and the master knows nothing about it - they will happily
// send you somewhere you cannot go, and you pay to skip it. See
// `_is_reachable`.
bool is_offered(const Dict& requirement, const RateInputs& in) {
  if (below(get(requirement, "Level"), in.levels.find(intern(kSkill)))) return false;
  if (const Value* combat = get(requirement, "CombatLevel");
      combat != nullptr && combat->is_num() && combat->num() > in.combat_level)
    return false;
  for (const auto& [skill, needed] : mapping(requirement, "Skills"))
    if (below(&needed, in.levels.find(skill))) return false;
  for (const auto& [name, category] : mapping(requirement, "Tasks"))
    if (!category.is_str() || !sub(in.valid, category.s).contains(name)) return false;
  return true;
}

bool chunks_met(const ChunkInfo& info, const Dict& requirement, const RateInputs& in) {
  return std::ranges::all_of(chunk_groups(requirement, info.code_items()), [&](const Group<ChunkRef>& group) {
    return group.known && std::ranges::count_if(group.members, [&](const ChunkRef& ref) {
                            if (ref.base == kNoSym) return in.unlocked.contains(ref.whole);
                            return in.unlocked.contains(ref.base) &&
                                   section_open(in.reachable_sections, ref.base, ref.section);
                          }) >= group.needed;
  });
}

// Can the task actually be done, once offered?
//
// The `Chunks` gate is the export's own location test - 128 entries carry
// one, with named areas and `[+]` families - and
// `challenges.chunks_requirement_met` already implements exactly those
// semantics. Only where an entry has none does a monster-name heuristic get
// a say.
//
// Failing *this* is what costs a skip, because the master offered it.
bool is_reachable(const ChunkInfo& info, const Dict& requirement, const std::vector<Sym>& monsters,
                  const RateInputs& in) {
  if (!chunks_met(info, requirement, in)) return false;
  if (get(requirement, "Chunks") != nullptr || monsters.empty()) return true;
  return std::ranges::any_of(monsters, [&](Sym monster) { return in.reachable_monsters.contains(monster); });
}

std::optional<std::pair<Sym, double>> best_of(const std::vector<Sym>& monsters, const Heuristics& heuristics,
                                              const SourceTable& reachable) {
  static const Sym modelled = intern("dps");
  std::optional<std::pair<Sym, double>> best;
  for (const Sym monster : monsters) {
    if (!reachable.contains(monster)) continue;
    const Rate rate = heuristics.kills_per_hour(monster);
    if (rate.source == modelled && rate.value > 0 && (!best || rate.value > best->second)) best = {monster, rate.value};
  }
  return best;
}

// How long this master's measured assignments take, on average.
// A simulated kill rate against this map's own gear, else the sheet's.
double task_kills_per_hour(const std::vector<Sym>& monsters, const Heuristics& heuristics, const SourceTable& reachable,
                           double scraped) {
  const auto modelled = best_of(monsters, heuristics, reachable);
  return modelled ? modelled->second : scraped;
}

double typical_hours(const std::vector<TaskRate>& priced) {
  const double held = weight_of(priced);
  if (held <= 0) return 1.0;
  const double average = total(priced, [](const TaskRate& t) { return t.weight * t.hours(); }) / held;
  return average > 0 ? average : 1.0;
}

struct Unknown {
  Sym task;
  double weight, count;
};
void fill_defaulted(const std::vector<Unknown>& unknown, std::vector<TaskRate>& priced) {
  if (unknown.empty()) return;
  const double typical = typical_hours(priced);
  for (const auto& [task, weight, count] : unknown) {
    const double size = count > 0 ? count : 100.0;
    priced.push_back({task, weight, size, kDefaultSlayerXpPerHour * typical / size, size / typical, true});
  }
}

struct Weights {
  double total = 0, unpriced = 0, offered = 0, skipped = 0;
};
// The time-weighted mean of `tasks` - see the module docstring.
MasterRate combine(Sym master, std::vector<TaskRate> tasks, const Weights& w, double points, double skip_cost,
                   bool reset_available) {
  MasterRate out;
  out.master = master;
  const double surviving = weight_of(tasks);
  out.unpriced = w.offered > 0 ? w.unpriced / w.offered : 0.0;
  out.skip_rate = w.offered > 0 ? w.skipped / w.offered : 0.0;
  out.offered = w.total > 0 ? w.offered / w.total : 0.0;
  out.points_per_task = points * streak_factor();
  out.skip_cost = skip_cost;
  out.points_delta = (1 - out.skip_rate) * out.points_per_task - out.skip_rate * skip_cost;
  out.reset_available = reset_available;
  if (out.points_per_task > 0 && skip_cost > 0 && out.skip_rate > 0)
    out.tasks_before_skip = kTasksBeforePoints + skip_cost / out.points_per_task;
  if (tasks.empty() || surviving <= 0) return out;
  const double xp = total(tasks, [](const TaskRate& t) { return t.weight * t.xp(); }) / surviving;
  const double hours = total(tasks, [](const TaskRate& t) { return t.weight * t.hours(); }) / surviving;
  out.xp_per_hour = hours > 0 ? xp / hours : 0.0;
  out.coverage = w.offered > 0 ? surviving / w.offered : 0.0;
  std::ranges::stable_sort(tasks, [](const TaskRate& a, const TaskRate& b) {
    return a.weight != b.weight ? a.weight > b.weight : str(a.task) < str(b.task);
  });
  out.tasks = std::move(tasks);
  return out;
}

// Each master's assignments that end in a superior, as chances an hour.
template <class Chance>
double per_hour(const MasterRate& master, Chance&& chance_of) {
  const double hours = master.average_hours();
  if (hours <= 0) return 0.0;
  const double held = weight_of(master.tasks);
  if (held <= 0) return 0.0;
  double per_assignment = 0.0;
  for (const TaskRate& task : master.tasks)
    if (const double chance = chance_of(task.task); chance > 0)
      per_assignment += task.weight / held * task.mean_count * chance;
  return per_assignment / hours;
}

// Chance one kill of `task`'s monsters spawns a superior at all.
double superior_spawn_chance(Sym task, const ChunkInfo& info, const Heuristics& heuristics) {
  const std::vector<Sym> monsters = task_monsters(info, task);
  double best = 0.0;
  for (const auto& [_, superior] : heuristics.superiors)
    if (std::ranges::contains(monsters, superior.base)) best = std::max(best, superior.spawn_rate);
  return best;
}

double table_rate(const Value& raw) {
  const std::string text = rates::py_str(raw);
  return rates::parse_ratio(std::string_view(text).substr(0, text.find('@')));
}

// Chance one kill of `task`'s monsters yields a superior-table roll.
//
// Zero for the many tasks with no superior at all, which is most of them.
double superior_table_chance(Sym task, const ChunkInfo& info, const Heuristics& heuristics) {
  const std::vector<Sym> monsters = task_monsters(info, task);
  if (monsters.empty()) return 0.0;
  const Dict& activities = mapping(info.skill_items(), kSkill);
  double best = 0.0;
  for (const auto& [_, superior] : heuristics.superiors) {
    if (superior.spawn_rate <= 0 || !std::ranges::contains(monsters, superior.base)) continue;
    for (const auto& [_, raw] : mapping(mapping(activities, superior.name), kSuperiorTable))
      if (const double rate = table_rate(raw); !std::isnan(rate) && rate > 0)
        best = std::max(best, superior.spawn_rate * rate);
  }
  return best;
}

// The challenge each master's assignments are received in, joined on upstream's own `NPCs`.
OMap<const Challenge*> master_tasks(const ChunkInfo& info) {
  OMap<const Challenge*> by_master;
  if (const Category* category = info.category(intern(kSkill)))
    for (const ChalId id : category->members) {
      const Challenge& challenge = info.at(id);
      if (!challenge.defined || !str(challenge.name).starts_with(kMasterPrefix)) continue;
      for (const Sym npc : names_in(challenge, "NPCs"))
        if (!by_master.contains(npc)) by_master[npc] = &challenge;
    }
  return by_master;
}

}  // namespace

double MasterRate::average_hours() const {
  const double held = weight_of(tasks);
  return held != 0 ? total(tasks, [](const TaskRate& t) { return t.weight * t.hours(); }) / held : 0.0;
}

Sym MasterRate::key_for(const TaskGate& gate) const {
  for (const TaskRate& entry : tasks)
    if (entry.task == gate.task) return entry.task;
  const std::string wanted = normalise_place(str(gate.place));
  for (const TaskRate& entry : tasks) {
    const std::string_view name = str(entry.task);
    const std::size_t dash = name.find(" - ");
    if (dash != std::string_view::npos && name.substr(0, dash) == str(gate.task) &&
        normalise_place(name.substr(dash + 3)) == wanted)
      return entry.task;
  }
  return kNoSym;
}

double MasterRate::probability(Sym task) const {
  const double held = weight_of(tasks);
  const auto entry = std::ranges::find(tasks, task, &TaskRate::task);
  return held != 0 && entry != tasks.end() ? entry->weight / held : 0.0;
}

std::optional<double> MasterRate::hours_to_be_assigned(Sym task) const {
  const double chance = probability(task);
  if (chance <= 0) return std::nullopt;
  std::vector<TaskRate> others;
  for (const TaskRate& entry : tasks)
    if (entry.task != task) others.push_back(entry);
  const double held = weight_of(others);
  if (held <= 0) return 0.0;
  const double hours = total(others, [](const TaskRate& t) { return t.weight * t.hours(); }) / held;
  return (1.0 - chance) / chance * hours;
}

// Which monsters count towards a slayer task.
//
// **`codeItems.slayerTasks` is the export's own answer**, and it is the one
// to use: `Dwarves` names eight monsters including Black Guards and a Chaos
// dwarf, which share no word with the category and which no amount of
// stemming would find. It covers 204 of the 205 task names the masters
// between them assign, `Warped creatures` being the single exception.
//
// This replaced a word match against `slayerMonsters`. That branch is a
// different thing - 95 entries mapping a monster to its Slayer level - and
// matching against it failed two ways at once: it held none of the ordinary
// world monsters a low master assigns, so `Cows` and `Goblins` found
// nothing, and widening the search to every monster with a drop table then
// over-matched, giving `Wolves` the Gauntlet's Crystalline Wolf. The
// authoritative list has neither problem: its `Wolves` is the seven real
// ones.
//
// **Konar names a place as well as a category** - `Aberrant spectres -
// Slayer Tower` - and the categories are not keyed that way, so the place is
// dropped and the category looked up. That is the right reduction for
// pricing, the monster being the same one wherever it stands; a caller that
// needs the location gate should read the entry's own `Chunks` requirement,
// which is what `_is_reachable` already does.
std::vector<Sym> task_monsters(const ChunkInfo& info, Sym task) {
  std::vector<Sym> out;
  const std::string& name = str(task);
  if (normalise(name).empty()) return out;
  const Dict& tasks = mapping(info.code_items(), "slayerTasks");
  const Value* entry = tasks.find(task);
  if (entry == nullptr) entry = tasks.find(intern(name.substr(0, name.find(" - "))));
  if (entry != nullptr && entry->as_dict() != nullptr) {
    for (const auto& [monster, _] : *entry->dict) out.push_back(monster);
    return out;
  }
  const Stems wanted = stemmed(name);
  for (const auto& [monster, _] : info.slayer_monsters())
    if (words_match(wanted, stemmed(str(monster)))) out.push_back(monster);
  return out;
}

std::optional<std::pair<Sym, double>> best_modelled_candidate(const ChunkInfo& info, const Heuristics& heuristics,
                                                              Sym task, const SourceTable& reachable_monsters) {
  return best_of(task_monsters(info, task), heuristics, reachable_monsters);
}

std::vector<MasterRate> master_rates(const ChunkInfo& info, const Heuristics& heuristics, const RateInputs& in) {
  std::vector<MasterRate> rates;
  const bool reset_available =
      in.reachable_masters.contains(intern("Turael")) || in.reachable_masters.contains(intern("Spria"));
  for (const auto& [master, tasks] : mapping(info.data(), "slayerMasterTasks")) {
    if (tasks.as_dict() == nullptr || !in.reachable_masters.contains(master)) continue;
    Weights w;
    std::vector<double> all;
    std::vector<TaskRate> priced;
    std::vector<Unknown> unknown;
    const OMap<SlayerTask>* scraped = heuristics.slayer.find(master);
    for (const auto& [task, entry] : *tasks.dict) {
      if (entry.as_dict() == nullptr) continue;
      const double share = weight(*entry.dict);
      all.push_back(share);
      if (share <= 0 || !is_offered(*entry.dict, in)) continue;
      w.offered += share;
      const std::vector<Sym> monsters = task_monsters(info, task);
      if (!is_reachable(info, *entry.dict, monsters, in)) {
        w.skipped += share;
        continue;
      }
      const SlayerTask* rate = scraped == nullptr ? nullptr : scraped->find(task);
      if (rate == nullptr || rate->kills_per_hour <= 0 || rate->count() <= 0) {
        w.unpriced += share;
        unknown.push_back({task, share, rate == nullptr ? 0.0 : rate->count()});
        continue;
      }
      priced.push_back({task, share, rate->count(), rate->xp_per_kill,
                        task_kills_per_hour(monsters, heuristics, in.reachable_monsters, rate->kills_per_hour)});
    }
    w.total = py::sum(all);
    fill_defaulted(unknown, priced);
    rates.push_back(combine(master, std::move(priced), w, heuristics.slayer_points(master),
                            heuristics.slayer_skip_cost(master), reset_available));
  }
  std::ranges::stable_sort(rates, [](const MasterRate& a, const MasterRate& b) {
    return a.xp_per_hour != b.xp_per_hour ? a.xp_per_hour > b.xp_per_hour : str(a.master) < str(b.master);
  });
  return rates;
}

const MasterRate* best_master(const std::vector<MasterRate>& rates) {
  const MasterRate* first = nullptr;
  for (const MasterRate& rate : rates) {
    if (rate.xp_per_hour <= 0) continue;
    if (!rate.blocked()) return &rate;
    if (first == nullptr) first = &rate;
  }
  return first;
}

double superior_rolls_per_hour(const MasterRate& master, const ChunkInfo& info, const Heuristics& heuristics) {
  return per_hour(master, [&](Sym task) { return superior_table_chance(task, info, heuristics); });
}

double superior_spawns_per_hour(const MasterRate& master, const ChunkInfo& info, const Heuristics& heuristics) {
  return per_hour(master, [&](Sym task) { return superior_spawn_chance(task, info, heuristics); });
}

OMap<double> superior_table_items(const ChunkInfo& info) {
  OMap<double> shares;
  for (const auto& [item, raw] : mapping(mapping(info.code_items(), "dropTables"), kSuperiorTable))
    if (const double rate = table_rate(raw); !std::isnan(rate) && rate > 0) shares[item] = rate;
  return shares;
}

Methods methods(const std::vector<MasterRate>& rates, const ChunkInfo& info, const Nested& valid) {
  const OMap<const Challenge*> by_master = master_tasks(info);
  Offers out;
  for (const MasterRate& rate : rates) {
    const Challenge* const* task = by_master.find(rate.master);
    if (rate.xp_per_hour <= 0 || task == nullptr || !sub(valid, intern(kSkill)).contains((*task)->name)) continue;
    const int level = (*task)->level.is_num() ? static_cast<int>((*task)->level.num()) : 0;
    out.add(kSkill, str(rate.master), rate.xp_per_hour, level == 0 ? 1 : level,
            rate.unpriced <= 0 ? confirmed() : inferred(), str((*task)->name));
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::slayer
