#include "derive/unlock.hpp"

#include "derive/boosts.hpp"

namespace chunksim {
namespace {

Nested added_only(Deltas deltas) {
  Nested out;
  for (auto& [key, branch] : deltas)
    if (!branch.added.empty()) out[key] = std::move(branch.added);
  return out;
}

using Clamp = Value (*)(const boosts::Context&, Sym, const Challenge&, double);

Levels clamped(const MapState& state, const Derived& after, const std::vector<const Nested*>& branches,
               Clamp clamp) {
  Levels out;
  const boosts::Context in{*state.info, *state.rules, after.challenges.available_items, after.index};
  for (const Nested* branch : branches)
    for (const auto& [skill, tasks] : *branch)
      for (const auto& [name, _] : tasks) {
        const Challenge* c = state.info->challenge(skill, name);
        if (c == nullptr || !c->level.is_strict_num()) continue;
        const Value level = clamp(in, skill, *c, c->level.num());
        if (level.num() != c->level.num()) out[skill][name] = level;
      }
  return out;
}

}  // namespace

std::size_t UnlockDelta::task_count() const {
  std::size_t out = 0;
  for (const auto& [_, names] : new_tasks) out += names.size();
  return out;
}

Nested newly_trainable_backlog(const Derived& before, const Derived& after) {
  Nested out;
  for (const auto& [skill, now] : after.tasks) {
    if (!now.primary) continue;
    const SkillTasks* was = before.tasks.find(skill);
    if (was != nullptr && was->primary) continue;
    if (const Dict& standing = sub(before.challenges.valid, skill); !standing.empty()) out[skill] = standing;
  }
  return out;
}

UnlockDelta delta_from(const Derived& before, const Derived& after, Sym chunk, const MapState* state) {
  UnlockDelta out;
  out.chunk = chunk;
  out.new_sections = added_only(diff_nested(before.reachable, after.reachable, true));
  out.new_tasks = added_only(diff_nested(before.challenges.valid, after.challenges.valid, false, true));
  out.newly_trainable = newly_trainable_backlog(before, after);
  for (const auto& change : diff_picks(before.bis.picks, after.bis.picks))
    if (change.second.second != kNoSym) out.bis_upgrades.push_back(change);
  if (state != nullptr) {
    const std::vector<const Nested*> branches{&out.new_tasks, &out.newly_trainable};
    out.boosted_levels = clamped(*state, after, branches, &boosts::recorded_level);
    out.proven_levels = clamped(*state, after, branches, [](const boosts::Context& in, Sym skill, const Challenge& challenge, double level) {
      return Value::real(boosts::completed_ceiling(in, skill, challenge, level));
    });
  }
  return out;
}

}  // namespace chunksim
