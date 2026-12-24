#include "costing/levels.hpp"

#include <algorithm>

#include "model/experience.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

// The slayer task a location's `<X> task` requirement names, and the
// location that named it.
std::optional<TaskGate> gating_task(const Dict& locations, const std::unordered_map<std::string, Sym>& by_normalised) {
  constexpr std::string_view suffix = " task";
  for (const auto& [place, requirements] : locations) {
    if (requirements.as_list() == nullptr) continue;
    for (const Value& requirement : *requirements.list) {
      if (requirement.as_dict() == nullptr) continue;
      for (const auto& [name, category] : *requirement.dict) {
        const std::string& task = str(name);
        if (!category.is_str() || str(category.s) != "Nonskill" || !task.ends_with(suffix)) continue;
        const std::string subject = normalise(std::string_view(task).substr(0, task.size() - suffix.size()));
        for (const char* plural : {"", "s", "es"})
          if (const auto found = by_normalised.find(subject + plural); found != by_normalised.end())
            return TaskGate{found->second, place};
      }
    }
  }
  return std::nullopt;
}

// Is `monster` somewhere reachable that does *not* demand a task?
bool has_open_door(Sym monster, const Dict& gated, const WorldIndex& world, const std::unordered_set<Sym>& reachable) {
  std::unordered_set<std::string> closed;
  for (const auto& [place, _] : gated) closed.insert(normalise(str(place)));
  for (const Sym place : world.places("Monster", monster)) {
    std::string_view chunk = str(place);
    chunk = chunk.substr(0, chunk.find('#'));
    chunk = chunk.substr(0, chunk.find('-'));
    if (closed.contains(normalise(str(place))) || closed.contains(normalise(chunk))) continue;
    if (reachable.contains(place) || reachable.contains(intern(chunk))) return true;
  }
  return false;
}

void raise_to(SkillLevels& levels, Sym skill, const Value* level) {
  if (level == nullptr || !level->is_strict_num()) return;
  const int* held = levels.find(skill);
  levels[skill] = std::max(held == nullptr ? 1 : *held, static_cast<int>(level->num()));
}

}  // namespace

OMap<TaskGate> task_gated_monsters(const ChunkInfo& info, const WorldIndex& world,
                                   const std::unordered_set<Sym>& reachable_places) {
  std::unordered_map<std::string, Sym> by_normalised;
  for (const auto& [name, _] : mapping(info.code_items(), "slayerTasks")) by_normalised[normalise(str(name))] = name;
  OMap<TaskGate> gates;
  for (const auto& [monster, locations] : mapping(mapping(info.data(), "taskUnlocks"), "Monsters")) {
    if (locations.as_dict() == nullptr) continue;
    const auto gate = gating_task(*locations.dict, by_normalised);
    if (gate && !has_open_door(monster, *locations.dict, world, reachable_places)) gates[monster] = *gate;
  }
  return gates;
}

SkillLevels goal_levels(const MapState& state, const Derived& derived, const SkillLevels& floor) {
  SkillLevels levels = floor;
  for (const auto& [skill, tasks] : derived.tasks)
    if (tasks.active != kNoSym)
      if (const Challenge* challenge = state.info->challenge(skill, tasks.active))
        raise_to(levels, skill, &challenge->level);
  return levels;
}

SkillLevels infer_levels(const MapState& state) {
  SkillLevels levels;
  for (const auto& [skill, level] : *state.passive_skill) raise_to(levels, skill, &level);
  for (const auto& [skill, completed] : *state.completed_challenges) {
    if (completed.as_dict() == nullptr) continue;
    for (const auto& [name, _] : *completed.dict)
      if (const Challenge* challenge = state.info->challenge(skill, name)) raise_to(levels, skill, &challenge->level);
  }
  return levels;
}

OMap<SkillLevel> resolve_levels(const MapState& state, const SkillLevels& overrides, const SkillXp& linked,
                                const SkillXp& set) {
  SkillLevels floor = infer_levels(state);
  for (const auto& [skill, level] : overrides) {
    const int* held = floor.find(skill);
    floor[skill] = std::max(held == nullptr ? 1 : *held, level);
  }
  OMap<SkillLevel> found;
  for (const auto& [skill, level] : floor) found[skill] = {level, kFloor, level, 0};
  const auto apply = [&](const SkillXp& experience, const char* source) {
    for (const auto& [skill, total] : experience) {
      const int* held = floor.find(skill);
      const int under = held == nullptr ? 1 : *held;
      const int level = std::min(level_for_xp(total), kMaxSkillLevel);
      found[skill] = {std::max(level, under), level < under ? kBelowFloor : source, under, total};
    }
  };
  apply(linked, kLinked);
  apply(set, kSet);
  return found;
}

SkillLevels levels_from(const OMap<SkillLevel>& resolved) {
  SkillLevels out;
  for (const auto& [skill, found] : resolved) out[skill] = found.level;
  return out;
}

std::unordered_set<Sym> reachable_providers(const Derived& derived) {
  std::unordered_set<Sym> out;
  for (const SourceTable* table : {&derived.index.monsters, &derived.index.objects, &derived.index.npcs})
    for (const auto& [name, _] : *table) out.insert(name);
  return out;
}

}  // namespace chunksim::costing
