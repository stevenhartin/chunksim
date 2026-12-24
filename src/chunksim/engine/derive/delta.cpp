#include "derive/delta.hpp"

#include <algorithm>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

bool by_text(Sym a, Sym b) { return str(a) < str(b); }

template <class A, class B>
std::vector<Sym> all_keys(const A& a, const B& b) {
  std::vector<Sym> out;
  for (const auto& [key, _] : a) out.push_back(key);
  for (const auto& [key, _] : b) if (!a.contains(key)) out.push_back(key);
  std::ranges::sort(out, by_text);
  return out;
}

Dict name_set(const std::vector<Sym>& names) {
  Dict out;
  for (const Sym name : names) out[name] = Value::boolean(true);
  return out;
}
template <class Table>
Dict keys_of(const Table& table) {
  Dict out;
  out.reserve(table.size());
  for (const auto& [name, _] : table) out[name] = Value::boolean(true);
  return out;
}
Dict labels(const OMap<Sym>& table) {
  Dict out;
  for (const auto& [name, label] : table) out[name] = Value::string(label);
  return out;
}

Nested source_names(const SourceIndex& index) {
  Nested out;
  out[intern("items")] = keys_of(index.items);
  out[intern("objects")] = keys_of(index.objects);
  out[intern("monsters")] = keys_of(index.monsters);
  out[intern("npcs")] = keys_of(index.npcs);
  out[intern("shops")] = keys_of(index.shops);
  out[intern("drop_rates")] = keys_of(index.drop_rates);
  return out;
}
Nested bis_tables(const BisResult& bis) {
  Nested out;
  out[intern("active")] = labels(bis.active);
  out[intern("completed")] = labels(bis.completed);
  out[intern("outdated")] = labels(bis.outdated);
  return out;
}

std::pair<std::size_t, std::size_t> count(const BranchDelta& d) { return {d.added.size(), d.removed.size()}; }
std::pair<std::size_t, std::size_t> total(const Deltas& deltas) {
  std::pair<std::size_t, std::size_t> out;
  for (const auto& [_, d] : deltas) {
    out.first += d.added.size();
    out.second += d.removed.size();
  }
  return out;
}

}  // namespace

BranchDelta diff_names(const Dict& before, const Dict& after, bool truthy_only, bool keep_values) {
  BranchDelta out;
  const auto held = [truthy_only](const Dict& table, Sym name) {
    const Value* found = table.find(name);
    return found != nullptr && (!truthy_only || found->truthy());
  };
  for (const auto& [name, value] : after)
    if ((!truthy_only || value.truthy()) && !held(before, name))
      out.added[name] = keep_values ? value : Value::boolean(true);
  for (const auto& [name, value] : before)
    if ((!truthy_only || value.truthy()) && !held(after, name)) out.removed.push_back(name);
  std::ranges::sort(out.removed, by_text);
  return out;
}

Deltas diff_nested(const Nested& before, const Nested& after, bool truthy_only, bool keep_values) {
  Deltas out;
  for (const Sym key : all_keys(before, after)) {
    BranchDelta branch = diff_names(sub(before, key), sub(after, key), truthy_only, keep_values);
    if (!branch.empty()) out.emplace_back(key, std::move(branch));
  }
  return out;
}

PickChanges diff_picks(const OMap<Sym>& before, const OMap<Sym>& after) {
  PickChanges out;
  for (const Sym key : all_keys(before, after)) {
    const Sym *was = before.find(key), *now = after.find(key);
    const std::pair change{was == nullptr ? kNoSym : *was, now == nullptr ? kNoSym : *now};
    if (change.first != change.second) out.emplace_back(key, change);
  }
  return out;
}

StateDelta compare(const Derived& before, const Derived& after, const Dict& before_unlocked,
                   const Dict& after_unlocked, std::string before_map, std::string after_map,
                   const std::vector<std::string>& branches) {
  std::vector<std::string> unknown;
  for (const std::string& branch : branches)
    if (std::ranges::find(kDeltaBranches, branch) == kDeltaBranches.end()) unknown.push_back(branch);
  if (!unknown.empty()) {
    std::ranges::sort(unknown);
    std::string expected;
    for (const std::string_view name : kDeltaBranches)
      expected += (expected.empty() ? "'" : ", '") + std::string(name) + "'";
    throw std::invalid_argument("unknown delta branch: '" + unknown[0] + "' (expected one of (" + expected + "))");
  }
  const auto want = [&branches](std::string_view name) {
    return branches.empty() || std::ranges::find(branches, name) != branches.end();
  };
  StateDelta out;
  out.before_map = std::move(before_map);
  out.after_map = std::move(after_map);
  if (want("chunks")) out.chunks = diff_names(before_unlocked, after_unlocked);
  if (want("sections")) out.sections = diff_nested(before.reachable, after.reachable, true);
  if (want("tasks")) out.tasks = diff_nested(before.challenges.valid, after.challenges.valid, false, true);
  if (want("sources")) out.sources = diff_nested(source_names(before.index), source_names(after.index));
  if (want("bis")) {
    out.bis_picks = diff_picks(before.bis.picks, after.bis.picks);
    out.bis_tasks = diff_nested(bis_tables(before.bis), bis_tables(after.bis), false, true);
  }
  if (want("skills")) {
    static const SkillTasks none;
    for (const Sym skill : all_keys(before.tasks, after.tasks)) {
      const SkillTasks *was = before.tasks.find(skill), *now = after.tasks.find(skill);
      if (was == nullptr) was = &none;
      if (now == nullptr) now = &none;
      SkillDelta change;
      if (was->active != now->active) change.active = {was->active, now->active};
      change.obsolete = diff_names(name_set(was->obsolete), name_set(now->obsolete));
      change.completed = diff_names(name_set(was->completed), name_set(now->completed));
      if (!change.empty()) out.skills.emplace_back(skill, std::move(change));
    }
  }
  if (want("other")) {
    const auto names = [](const Derived& d, Sym category, bool completed) {
      Dict held;
      for (const CategoryTasks& tasks : d.other)
        if (tasks.category == category)
          for (const TaskGroup& group : tasks.groups)
            for (const Sym name : completed ? group.completed : group.active) held[name] = Value::boolean(true);
      return held;
    };
    std::vector<Sym> categories;
    for (const CategoryTasks& tasks : after.other) categories.push_back(tasks.category);
    std::ranges::sort(categories, by_text);
    for (const Sym category : categories) {
      Deltas moved;
      for (const bool completed : {false, true}) {
        BranchDelta branch = diff_names(names(before, category, completed), names(after, category, completed));
        if (!branch.empty()) moved.emplace_back(intern(completed ? "completed" : "active"), std::move(branch));
      }
      if (!moved.empty()) out.other.emplace_back(category, std::move(moved));
    }
  }
  return out;
}

std::vector<std::pair<std::string_view, std::pair<std::size_t, std::size_t>>> StateDelta::counts() const {
  std::pair<std::size_t, std::size_t> skill_total, other_total;
  for (const auto& [_, change] : skills)
    for (const BranchDelta* branch : {&change.obsolete, &change.completed}) {
      skill_total.first += branch->added.size();
      skill_total.second += branch->removed.size();
    }
  for (const auto& [_, branches] : other) {
    const auto part = total(branches);
    other_total.first += part.first;
    other_total.second += part.second;
  }
  return {{"chunks", count(chunks)},     {"sections", total(sections)}, {"tasks", total(tasks)},
          {"unsupported", {0, 0}},       {"sources", total(sources)},   {"bis", total(bis_tasks)},
          {"skills", skill_total},       {"other", other_total}};
}

bool StateDelta::empty() const {
  for (const auto& [_, moved] : counts())
    if (moved.first != 0 || moved.second != 0) return false;
  return bis_picks.empty() && skills.empty();
}

}  // namespace chunksim
