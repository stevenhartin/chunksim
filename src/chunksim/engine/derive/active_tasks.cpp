#include "derive/active_tasks.hpp"

#include <limits>
#include <unordered_set>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

Sym slashed(Sym name) {
  const std::string& text = str(name);
  return text.find('#') == std::string::npos ? name : intern(py::replace_all(text, "#", "/"));
}

bool lower_priority(const Value& a, const Value& b) { return a.is_num() && b.is_num() && a.num() < b.num(); }

bool rule_on(const Dict& rules, std::string_view name) {
  const Value* value = get(rules, name);
  return value != nullptr && value->truthy();
}

bool never_show(Sym skill, const Challenge& c, const Dict& rules) {
  if (!c.level.is_num() || c.level.num() <= 1) return false;
  const auto in = [&c](std::string_view name) {
    return std::ranges::any_of(c.categories, [&](Sym s) { return str(s) == name; });
  };
  if (!rule_on(rules, "Shortcut Task") && in("Shortcut")) return true;
  if (!rule_on(rules, "Combat and Teleport Spells") && in("Combat and Teleport Spells Task")) return true;
  if (rule_on(rules, "Cleaning Herbs") || str(skill) != "Herblore") return false;
  const std::string& name = str(c.name);
  return name.find("Clean a") != std::string::npos || name.find("(unf)") != std::string::npos;
}

}  // namespace

bool recorded(Sym name, const Dict& ledger) {
  return !ledger.empty() && (ledger.contains(name) || ledger.contains(slashed(name)));
}

bool wins_tie(const Challenge& challenger, const Challenge& incumbent, const Dict& rules) {
  if (!incumbent.priority.truthy()) return true;
  if (challenger.priority.truthy() && lower_priority(challenger.priority, incumbent.priority)) return true;
  if (!effective_primary(challenger, rules)) return false;
  if (get(*challenger.raw, "Priority") == nullptr) return true;
  return lower_priority(challenger.priority, incumbent.priority);
}

std::optional<double> level_proven_elsewhere(const ChunkInfo& info, Sym skill, Sym name) {
  for (const Category& category : info.categories()) {
    const Challenge* c = info.challenge(category.name, name);
    if (c == nullptr) continue;
    for (const SkillNeed& need : c->skills)
      if (need.skill == skill && need.level.is_strict_num()) return need.level.num();
  }
  return std::nullopt;
}

TaskClassification classify_tasks(const ChunkInfo& info, const ChallengeResult& challenges,
                                  const ClassifyInputs& in) {
  TaskClassification out;
  const boosts::Context boosting{info, in.rules, challenges.available_items, in.index};
  for (const auto& [skill, valid] : challenges.valid) {
    if (!is_skill(skill) || str(skill) == "Combat" || valid.empty()) continue;
    const Dict& completed = mapping(in.completed_challenges, skill);
    const Dict& backlog = mapping(in.backlog, skill);
    const Dict& manual = mapping(in.manual_tasks, skill);
    SkillTasks& tasks = out[skill];
    tasks.primary = *challenges.primary.find(skill);

    std::vector<Sym> remaining;
    std::unordered_set<Sym> aliases;
    for (const auto& [name, _] : valid) {
      if (!recorded(name, completed)) {
        remaining.push_back(name);
        continue;
      }
      tasks.completed.push_back(name);
      aliases.insert(name);
      aliases.insert(slashed(name));
    }
    for (const auto& [name, _] : completed)
      if (!aliases.contains(name)) tasks.completed.push_back(name);

    std::optional<double> ceiling;
    for (const auto& [name, _] : completed) {
      const Challenge* c = info.challenge(skill, name);
      const std::optional<double> level = c != nullptr && c->level.is_num()
                                              ? boosts::completed_ceiling(boosting, skill, *c, c->level.num())
                                              : level_proven_elsewhere(info, skill, name);
      if (level && (!ceiling || *level > *ceiling)) ceiling = level;
    }

    const Value* passive = in.passive_skill.find(skill);
    const Challenge* winner = nullptr;
    double winner_level = -std::numeric_limits<double>::infinity();
    for (const Sym name : remaining) {
      const Challenge* c = info.challenge(skill, name);
      if (c == nullptr || recorded(name, backlog) || never_show(skill, *c, in.rules)) continue;
      const double level = boosts::real_level(boosting, skill, *c, c->level.is_num() ? c->level.num() : 1.0);
      if (ceiling && level <= *ceiling) continue;
      const bool eligible = tasks.primary || level == 1 ||
                            (passive != nullptr && passive->is_num() && passive->num() >= level) ||
                            manual.contains(name);
      if (!eligible) continue;
      if (winner == nullptr || level > winner_level ||
          (level == winner_level && wins_tie(*c, *winner, in.rules))) {
        winner = c;
        winner_level = level;
      }
    }
    if (winner != nullptr && winner_level <= 1 && !effective_primary(*winner, in.rules)) winner = nullptr;
    if (winner != nullptr) tasks.active = winner->name;
    for (const Sym name : remaining)
      if (name != tasks.active) tasks.obsolete.push_back(name);
  }
  return out;
}

}  // namespace chunksim
