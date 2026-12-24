#include "costing/coverage.hpp"

#include <algorithm>

#include "model/pycompat.hpp"

namespace chunksim::costing::coverage {
namespace {

// `Rate.match` values this project produced itself.
//
// **`inferred` belongs here and used to fall through to `published`**, which
// was the wrong word by the definition three lines up: `published` means a
// guide decided the number, and an inferred rate is this project's own
// arithmetic with one term borrowed or recovered rather than read. The
// distinction it *does* carry is provenance, which `costing/gathering.py`
// keeps in its own field and `gathering_overhead` prints - not the report's
// status column. Inert until `costing/brimhaven.py`, the first module to put
// it on a `ComputedMethod`.
const gathering::Names kModelledMatches{"modelled", "computed", "confirmed", "inferred"};
// The one that is an admission rather than a measurement.
const gathering::Names kGuessMatches{"guess"};

struct Computed {
  double xp_per_hour;
  Sym match;
  std::string source;
};

// The best computed rate per task, for the skill.
//
// A model contributes a *band per level*, so a task can appear many times;
// the highest is what the method reaches, which is what a coverage report is
// reporting the existence of rather than the value of.
std::unordered_map<std::string_view, Computed> computed_by_knob(const Heuristics& heuristics, Sym skill) {
  std::unordered_map<std::string_view, Computed> best;
  if (const auto* methods = heuristics.computed.find(skill))
    for (const ComputedMethod& option : *methods) {
      if (option.xp_per_hour <= 0 || option.knob.empty()) continue;
      const auto seen = best.find(option.knob);
      if (seen == best.end() || option.xp_per_hour > seen->second.xp_per_hour)
        best[option.knob] = {option.xp_per_hour, option.match, "computed:" + str(option.method)};
    }
  return best;
}

// The names a branch asks for, whether the export wrote a list or a table.
std::vector<Sym> names_in(const Dict& challenge, const char* branch) {
  std::vector<Sym> found;
  const Value* held = get(challenge, branch);
  if (held == nullptr) return found;
  if (const List* list = held->as_list()) {
    for (const Value& name : *list)
      if (name.is_str()) found.push_back(name.s);
  } else if (const Dict* dict = held->as_dict()) {
    for (const auto& [name, _] : *dict) found.push_back(name);
  }
  return found;
}

std::string bare(std::string_view name) { return std::string(py::strip(py::replace_all(name, "[+]", ""))); }

}  // namespace

const std::vector<Sym>& skills() {
  static const std::vector<Sym> held = [] {
    std::vector<Sym> found;
    for (const char* name : {"Agility", "Attack", "Construction", "Cooking", "Crafting", "Defence", "Farming", "Firemaking",
                             "Fishing", "Fletching", "Herblore", "Hitpoints", "Hunter", "Magic", "Mining", "Prayer", "Ranged",
                             "Runecraft", "Sailing", "Slayer", "Smithing", "Strength", "Thieving", "Woodcutting"})
      found.push_back(intern(name));
    return found;
  }();
  return held;
}

Status status_of(std::string_view match, const StatusOf& in) {
  if (!in.reachable) return in.absent;
  if (in.one_off) return Status::OneOff;
  if (in.pinned) return Status::Pinned;
  if (match.empty() || match == "default") return in.refused ? Status::Refused : Status::Unpriced;
  const Sym name = intern(match);
  if (kModelledMatches.contains(name)) return Status::Modelled;
  if (kGuessMatches.contains(name)) return Status::Guess;
  return Status::Published;
}

Reachability::Reachability(const Derived& derived, const MapState& state)
    : derived(derived), families(gathering::expand_families(*state.info)) {
  for (const auto& [_, per] : derived.challenges.valid)
    for (const auto& [task, unused] : per) tasks.insert(task);
  for (const auto& [name, value] : *state.rules)
    if (value.type == Value::Type::Bool && !value.b) rules_off.insert(name);
}

bool Reachability::has_item(std::string_view name) const {
  const auto held = [&](Sym item) { return item != kNoSym && derived.challenges.available_items.contains(item); };
  if (const Sym family = find_sym(name); family != kNoSym)
    if (const auto* members = families.find(family)) return std::ranges::any_of(*members, held);
  return held(find_sym(bare(name)));
}

std::pair<const char*, std::string> blocker_for(const Dict& challenge, const Reachability& reach) {
  const Derived& world = reach.derived;
  const auto known = [](const auto& table, std::string_view name) {
    const Sym sym = find_sym(name);
    return sym != kNoSym && table.contains(sym);
  };
  for (const Sym name : names_in(challenge, "Category"))
    if (reach.rules_off.contains(name)) return {"rule", str(name)};
  if (const Value* parent = get(challenge, "BackupParent"); parent != nullptr && parent->is_str() && reach.tasks.contains(parent->s))
    return {"superseded", str(parent->s)};
  for (const Sym task : names_in(challenge, "Tasks"))
    if (!reach.tasks.contains(task)) return {"task", str(task)};
  for (const Sym item : names_in(challenge, "Items")) {
    const std::string asked(py::strip(py::replace_all(str(item), "*", "")));
    if (!asked.empty() && !reach.has_item(asked)) return {"item", bare(asked)};
  }
  for (const Sym object : names_in(challenge, "Objects"))
    if (std::string name = bare(str(object)); !name.empty() && !known(world.challenges.available_objects, name))
      return {"object", std::move(name)};
  for (const Sym npc : names_in(challenge, "NPCs"))
    if (!world.index.npcs.contains(npc) && !world.index.monsters.contains(npc)) return {"npc", str(npc)};
  for (const Sym chunk : names_in(challenge, "Chunks"))
    if (!world.expanded.contains(chunk) && !world.reachable.contains(chunk)) return {"location", str(chunk)};
  return {"unstated", ""};
}

std::vector<MethodStatus> statuses_for(const ChunkInfo& info, const Heuristics& heuristics, Sym skill, const Dict& reachable,
                                       bool only_reachable, Status absent, const Reachability& reach) {
  const auto computed = computed_by_knob(heuristics, skill);
  const auto said = [](const OMap<Sym>& table, Sym task) {
    const Sym* found = table.find(task);
    return found != nullptr ? str(*found) : std::string();
  };
  std::vector<MethodStatus> found;
  const Dict* tasks = mapping(info.data(), "challenges").find(skill) != nullptr
                          ? mapping(info.data(), "challenges").find(skill)->as_dict()
                          : nullptr;
  if (tasks == nullptr) return found;
  for (const auto& [task, entry] : *tasks) {
    const Dict* challenge = entry.as_dict();
    if (challenge == nullptr) continue;
    const Value* primary = get(*challenge, "Primary");
    if (primary == nullptr || primary->type != Value::Type::Bool || !primary->b) continue;
    const bool here = reachable.contains(task);
    if (only_reachable && !here) continue;
    MethodStatus row;
    row.task = task, row.skill = skill;
    row.knob = "training/" + str(task) + "/" + str(skill);
    if (const Value* level = get(*challenge, "Level"); level != nullptr && level->is_num())
      row.level = static_cast<std::int64_t>(level->num());
    if (!here) std::tie(row.blocker, row.blocked_by) = blocker_for(*challenge, reach);
    if (const auto model = computed.find(row.knob); model != computed.end()) {
      row.xp_per_hour = model->second.xp_per_hour;
      row.match = str(model->second.match), row.source = model->second.source;
    } else {
      const Rate rate = heuristics.xp_per_hour(task, skill);
      row.xp_per_hour = rate.value, row.match = str(rate.match), row.source = str(rate.source);
    }
    // Performable here, and nothing can price one of its inputs.
    if (here)
      if (std::string wanted = said(heuristics.unroutable, task); !wanted.empty())
        row.blocker = "input", row.blocked_by = std::move(wanted);
    std::string why = here ? said(heuristics.refused, task) : "";
    row.status = status_of(row.match, {.pinned = heuristics.pinned.contains(task), .reachable = here, .absent = absent,
                                       .one_off = oneoff::reasons().contains(task), .refused = !why.empty()});
    if (row.status == Status::Refused) row.source = std::move(why);
    found.push_back(std::move(row));
  }
  std::ranges::stable_sort(found, [](const MethodStatus& a, const MethodStatus& b) {
    return a.status != b.status ? a.status < b.status : a.xp_per_hour > b.xp_per_hour;
  });
  return found;
}

std::optional<TrainingOption> best_method(const Derived& derived, const ChunkInfo& info, const Heuristics& heuristics,
                                          const SkillLevels& levels, Sym skill) {
  const int* held = levels.find(skill);
  const int at = held != nullptr ? *held : 1;
  std::optional<TrainingOption> best;
  for (TrainingOption& option : training_options(derived, info, heuristics, skill))
    if ((!option.level || *option.level <= at) &&
        (!best || option.effective_xp_per_hour() > best->effective_xp_per_hour()))
      best = std::move(option);
  return best;
}

}  // namespace chunksim::costing::coverage
