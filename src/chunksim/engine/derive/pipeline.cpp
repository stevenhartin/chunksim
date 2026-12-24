#include "derive/pipeline.hpp"

#include <algorithm>

#include "derive/injected.hpp"
#include "derive/quest_jumps.hpp"
#include "derive/sections.hpp"
#include "model/firebase.hpp"
#include "model/pycompat.hpp"

namespace chunksim {
namespace {

Dict carried_areas(const Dict& carried, const ChunkInfo& info) {
  Dict out;
  const Sym nonskill = intern("Nonskill");
  for (const auto& [area, held] : carried) {
    if (!held.truthy()) continue;
    const Challenge* c = info.challenge(nonskill, area);
    if (c != nullptr && flag(*c->raw, "UnlocksArea")) out[area] = Value::boolean(true);
  }
  return out;
}

bool same_definitions(const Nested& a, const Nested& b) {
  if (a.size() != b.size()) return false;
  for (const auto& [category, entries] : a) {
    const Dict* other = b.find(category);
    if (other == nullptr || !deep_equal(entries, *other)) return false;
  }
  return true;
}

std::shared_ptr<const ChunkInfo> overlay(const ChunkInfo& info, const std::shared_ptr<Arena>& arena,
                                         const Nested& definitions) {
  Dict extra;
  for (const auto& [category, entries] : definitions) {
    Dict* held = arena->dict();
    *held = entries;
    extra[category] = Value::of(held);
  }
  return info.with_challenges(arena, extra);
}

std::optional<double> strict(const Dict& table, Sym key) {
  const Value* found = table.find(key);
  return found != nullptr && found->is_strict_num() ? std::optional(found->num()) : std::nullopt;
}

// `max_skill` with a blocked Slayer folded in as a second cap: two caps ANDed
// are one at their minimum, so everything that already reads one inherits it.
Dict slayer_capped_max_skill(const MapState& state, const Dict& unlocked) {
  Dict max_skill = *state.max_skill;
  if (!state.slayer_locked || slayer_unblocked(state, unlocked)) return max_skill;
  const Sym slayer = intern("Slayer");
  const Value* held = max_skill.find(slayer);
  if (held == nullptr || !held->is_num() || held->num() > static_cast<double>(state.slayer_locked->level))
    max_skill[slayer] = Value::integer(state.slayer_locked->level);
  return max_skill;
}

// The gear a blocked Slayer cannot wear.
std::vector<Sym> slayer_locked_equipment(const MapState& state, const Dict& unlocked) {
  std::vector<Sym> out;
  if (!state.slayer_locked || slayer_unblocked(state, unlocked)) return out;
  for (const auto& [item, required] : mapping(state.info->data(), "slayerEquipment"))
    if (required.is_num() && required.num() > static_cast<double>(state.slayer_locked->level)) out.push_back(item);
  return out;
}

}  // namespace

bool slayer_unblocked(const MapState& state, const Dict& unlocked) {
  if (!state.slayer_locked) return false;
  const Dict& satisfying = mapping(mapping(state.info->code_items(), "slayerTasks"), state.slayer_locked->monster);
  if (satisfying.empty()) return false;
  for (const auto& [chunk, _] : unlocked)
    for (const auto& [monster, _m] : mapping(state.info->chunk(chunk), "Monster")) {
      if (!satisfying.contains(monster)) continue;
      const Value* required = state.info->slayer_monsters().find(monster);
      if (required != nullptr && required->is_num() &&
          required->num() > static_cast<double>(state.slayer_locked->level))
        continue;
      return true;
    }
  return false;
}

Derived derive(const MapState& state, const Dict& unlocked, const Carry& carry, int max_passes) {
  auto arena = std::make_shared<Arena>();
  const ChunkInfo& base = *state.info;
  const Dict& rules = *state.rules;
  const Sym slayer = intern("Slayer"), extra = intern("Extra"), bis = intern("BiS");

  const Nested injected = injected_challenges(base, unlocked, rules, *arena);
  Nested synthesised;
  std::shared_ptr<const ChunkInfo> info = injected.empty() ? state.info : overlay(base, arena, injected);

  const Dict max_skill = slayer_capped_max_skill(state, unlocked);
  const std::vector<Sym> locked_equipment = slayer_locked_equipment(state, unlocked);
  const std::optional<double> cap =
      state.slayer_locked ? std::optional(static_cast<double>(state.slayer_locked->level)) : std::nullopt;

  Dict held = unlocked;
  if (carry.areas != nullptr)
    for (const auto& [area, value] : carried_areas(*carry.areas, base)) held[area] = value;
  Dict expanded = expand_chunk_areas(held, *state.manual_areas);
  const Nested manual_sections = to_nested(*state.manual_sections);
  const SectionOptions options{flag(*state.settings, "optOutSections"),
                               flag(*state.settings, "optOutSectionsWater"), state.unresolved_sections_open};
  Nested connected;
  Nested valid;
  if (carry.valid != nullptr) valid = *carry.valid;
  bool slayer_trainable = true;

  std::vector<std::pair<Sym, Sym>> gates = task_unlock_pairs(*info);
  for (const auto& [_, task] : slayer_output_tasks(*info)) gates.emplace_back(slayer, task);
  const bool gate_bites = slayer_gate_can_bite(*info);
  const auto held_in = [](const Nested& tasks, const std::pair<Sym, Sym>& gate) {
    const Dict* names = tasks.find(gate.first);
    return names != nullptr && names->contains(gate.second);
  };

  Synthesiser synthesiser(info, rules, *arena);
  std::optional<Derived> out;
  std::size_t tasks_held = 0;
  for (int pass = 0; pass < max_passes; ++pass) {
    Derived now;
    now.reachable = unlocked_sections(expanded, *info, merge_nested(manual_sections, connected), options);
    now.index = gather_chunks_info(
        *info, {expanded, now.reachable, rules, *state.backlogged_sources, *state.manual_monsters,
                *state.manual_equipment, max_skill, *state.passive_skill, valid, slayer_trainable});
    const Dict forced = forced_valid_from(synthesised, *arena);
    now.challenges = calc_challenges(
        *info, {expanded, now.reachable, now.index, rules, max_skill, *state.backlogged_sources,
                *state.passive_skill, *state.backlog, *state.manual_tasks, *state.completed_challenges, forced,
                locked_equipment, state.construction_locked, cap});
    const Nested& proved = now.challenges.valid;

    const Dict areas = unlockable_areas(proved, expanded, now.reachable, *info, *state.manual_areas, max_skill,
                                        *state.passive_skill);
    const Nested opened =
        merge_nested(connected_sections(proved, expanded, now.reachable, *info, *state.manual_sections),
                     quest_jump_sections(proved, expanded, now.reachable));
    const bool trainable = now.challenges.slayer_trainable;
    Nested rebuilt;
    if (synthesiser.active()) {
      const boosts::Context boosting{*info, rules, now.challenges.available_items, now.index};
      rebuilt = synthesiser.build({now.challenges.available_items, now.index,
                                   mapping(*state.completed_challenges, extra), *state.backlogged_sources,
                                   mapping(*state.backlog, extra), trainable, !sub(proved, slayer).empty(), cap,
                                   strict(*state.passive_skill, slayer),
                                   boosts::best_boost(boosting, slayer, nullptr, 1.0).best});
    }
    const bool settled = same_definitions(rebuilt, synthesised);
    const bool agree = std::ranges::all_of(
        gates, [&](const auto& gate) { return held_in(proved, gate) == held_in(valid, gate); });
    if (areas.empty() && opened.empty() && settled && (!gate_bites || trainable == slayer_trainable) && agree) {
      out = std::move(now);
      break;
    }
    if (!settled) {
      synthesised = std::move(rebuilt);
      info = overlay(base, arena, merge_nested(injected, synthesised));
    }
    valid = std::move(now.challenges.valid);
    tasks_held = 0;
    for (const auto& [_, names] : valid) tasks_held += names.size();
    slayer_trainable = trainable;
    connected = merge_nested(connected, opened);
    for (const auto& [area, value] : areas) expanded[area] = value;
  }
  if (!out)
    throw ConvergenceError("the area-unlock loop did not settle in " + std::to_string(max_passes) + " passes (" +
                           std::to_string(expanded.size()) + " areas, " + std::to_string(tasks_held) +
                           " valid tasks at the cut-off); the result would be truncated, so it is not returned");

  const ChallengeResult& challenges = out->challenges;
  out->bis = compute_bis(*info, challenges.available_items, challenges.valid,
                         {rules, max_skill, *state.passive_skill, mapping(*state.completed_challenges, bis),
                          mapping(*state.checked_challenges, bis)});
  out->tasks = classify_tasks(*info, challenges, {*state.completed_challenges, *state.manual_tasks, *state.backlog,
                                                  *state.passive_skill, rules, out->index});
  out->other = classify_other_tasks(*info, challenges.valid, *state.completed_challenges,
                                    *state.checked_challenges, *state.backlog);
  out->expanded = std::move(expanded);
  out->injected = merge_nested(injected, synthesised);
  out->arena = std::move(arena);
  return std::move(*out);
}

LoadedMap load_map_state(const Dict& payload, std::shared_ptr<const ChunkInfo> info, const OMap<Sym>* tasks_map) {
  static const OMap<Sym> none;
  if (tasks_map == nullptr) tasks_map = &none;
  auto arena = std::make_shared<Arena>();
  const Dict& branch = mapping(payload, "chunkinfo");
  const auto decoded = [&](const Dict& from, std::string_view key) {
    return &firebase::decode_payload(mapping(from, key), *arena);
  };
  const auto keyed = [&](std::string_view key, bool skip_ids = false) {
    return &firebase::decode_challenge_keyed(mapping(branch, key), skip_ids ? nullptr : tasks_map, *arena);
  };
  LoadedMap out;
  MapState& state = out.state;
  state.info = std::move(info);
  out.unlocked = decoded(mapping(payload, "chunks"), "unlocked");
  state.rules = decoded(payload, "rules");
  state.settings = deep_copy(Value::of(&mapping(payload, "settings")), *arena).dict;
  state.manual_sections = decoded(branch, "manualSections");
  state.manual_areas = decoded(branch, "manualAreas");
  state.manual_monsters = decoded(branch, "manualMonsters");
  state.manual_equipment = decoded(branch, "manualEquipment");
  state.backlogged_sources = decoded(branch, "backloggedSources");
  state.max_skill = decoded(branch, "maxSkill");
  state.passive_skill = decoded(branch, "passiveSkill");
  state.checked_challenges = keyed("checkedChallenges");
  const Nested merged =
      merge_nested(to_nested(*keyed("completedChallenges")), to_nested(*state.checked_challenges));
  Dict* completed = arena->dict();
  for (const auto& [category, entries] : merged) {
    Dict* names = arena->dict();
    *names = entries;
    (*completed)[category] = Value::of(names);
  }
  state.completed_challenges = completed;
  state.manual_tasks = keyed("manualTasks", true);
  state.backlog = keyed("backlog");
  state.active_tasks = keyed("activeTasks");
  if (const Value* locked = get(branch, "constructionLocked")) state.construction_locked = locked->truthy();
  const Dict& slayer = mapping(branch, "slayerLocked");
  const Value* monster = get(*decoded(branch, "slayerLocked"), "monster");
  const Value* level = get(slayer, "level");
  if (monster != nullptr && monster->is_str() && !str(monster->s).empty() && level != nullptr) {
    std::optional<long long> stop;
    if (level->is_str()) stop = py::parse_int(str(level->s));
    else if (level->is_num()) stop = static_cast<long long>(level->num());
    if (stop) state.slayer_locked = SlayerLock{*stop, monster->s};
  }
  state.arena = std::move(arena);
  return out;
}

namespace {

bool same_set(std::vector<Sym> a, std::vector<Sym> b) {
  std::ranges::sort(a);
  std::ranges::sort(b);
  return a == b;
}
bool same(const SkillTasks& a, const SkillTasks& b) {
  return a.active == b.active && a.primary == b.primary && same_set(a.obsolete, b.obsolete) &&
         same_set(a.completed, b.completed);
}
bool same(const TaskGroup& a, const TaskGroup& b) {
  return a.name == b.name && a.active == b.active && a.completed == b.completed;
}

template <class V>
bool same(const OMap<V>& a, const OMap<V>& b);
bool same(const Value& a, const Value& b) { return deep_equal(a, b); }
template <class T>
bool same(const T& a, const T& b) { return a == b; }
template <class V>
bool same(const OMap<V>& a, const OMap<V>& b) {
  return a.size() == b.size() && std::ranges::all_of(a, [&](const auto& entry) {
    const V* other = b.find(entry.first);
    return other != nullptr && same(entry.second, *other);
  });
}
}  // namespace

bool same_answer(const Derived& a, const Derived& b) {
  const SourceIndex &x = a.index, &y = b.index;
  const ChallengeResult &c = a.challenges, &d = b.challenges;
  return same(a.reachable, b.reachable) && same(a.expanded, b.expanded) && same(x.items, y.items) &&
         same(x.objects, y.objects) && same(x.monsters, y.monsters) && same(x.npcs, y.npcs) && same(x.shops, y.shops) &&
         same(x.drop_rates, y.drop_rates) && same(x.drop_quantities, y.drop_quantities) && same(c.valid, d.valid) &&
         same(c.available_items, d.available_items) && same(c.available_objects, d.available_objects) &&
         same(c.primary, d.primary) && c.slayer_trainable == d.slayer_trainable && same(a.bis.picks, b.bis.picks) &&
         same(a.bis.tasks, b.bis.tasks) && same(a.bis.completed, b.bis.completed) && same(a.bis.active, b.bis.active) &&
         same(a.bis.outdated, b.bis.outdated) && same(a.bis.slots, b.bis.slots) &&
         same_set(a.bis.current_chunk, b.bis.current_chunk) && same(a.tasks, b.tasks) && same(a.injected, b.injected) &&
         std::ranges::equal(a.other, b.other, [](const CategoryTasks& p, const CategoryTasks& q) {
           return p.category == q.category && p.active_total == q.active_total && p.completed_total == q.completed_total &&
                  same_set(p.current_chunk, q.current_chunk) &&
                  std::ranges::equal(p.groups, q.groups, [](const TaskGroup& g, const TaskGroup& h) { return same(g, h); });
         });
}

}  // namespace chunksim
