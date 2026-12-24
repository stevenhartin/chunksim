// The whole derivation, from a Python `MapState` or a raw payload.
#pragma once
#include <nanobind/stl/optional.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>

#include <chrono>

#include "binding/convert.hpp"
#include "derive/as_dict.hpp"
#include "model/firebase.hpp"

namespace chunksim::binding {

inline nb::object name_or_none(Sym sym) { return sym == kNoSym ? nb::none() : text_of(sym); }
inline nb::list from_names(const std::vector<Sym>& names) {
  nb::list out;
  for (const Sym name : names) out.append(text_of(name));
  return out;
}
inline nb::dict from_nested(const Nested& table) {
  nb::dict out;
  for (const auto& [key, entries] : table) out[text_of(key)] = from_value(Value::of(&entries));
  return out;
}
inline nb::dict from_labels(const OMap<Sym>& table) {
  nb::dict out;
  for (const auto& [key, label] : table) out[text_of(key)] = text_of(label);
  return out;
}

// A Python `MapState`, field by field.
inline std::shared_ptr<MapState> to_state(std::shared_ptr<ChunkInfo> info, nb::handle state) {
  auto arena = std::make_shared<Arena>();
  auto out = std::make_shared<MapState>();
  const auto dict = [&](const char* field) { return &dict_arg(state.attr(field), *arena); };
  out->info = std::move(info);
  out->rules = dict("rules");
  out->settings = dict("settings");
  out->manual_sections = dict("manual_sections");
  out->manual_areas = dict("manual_areas");
  out->manual_monsters = dict("manual_monsters");
  out->manual_equipment = dict("manual_equipment");
  out->backlogged_sources = dict("backlogged_sources");
  out->max_skill = dict("max_skill");
  out->passive_skill = dict("passive_skill");
  out->completed_challenges = dict("completed_challenges");
  out->checked_challenges = dict("checked_challenges");
  out->manual_tasks = dict("manual_tasks");
  out->backlog = dict("backlog");
  out->active_tasks = dict("active_tasks");
  out->construction_locked = nb::cast<bool>(state.attr("construction_locked"));
  out->unresolved_sections_open = nb::cast<bool>(state.attr("unresolved_sections_open"));
  if (const nb::object lock = state.attr("slayer_locked"); !lock.is_none())
    out->slayer_locked = SlayerLock{nb::cast<long long>(lock.attr("level")), sym_of(lock.attr("monster"))};
  out->arena = std::move(arena);
  return out;
}

inline nb::dict from_derived(const Derived& d) {
  nb::dict out;
  out["reachable_sections"] = from_nested(d.reachable);
  out["expanded_chunks"] = from_value(Value::of(&d.expanded));
  nb::dict index;
  index["items"] = from_table(d.index.items);
  index["objects"] = from_table(d.index.objects);
  index["monsters"] = from_table(d.index.monsters);
  index["npcs"] = from_table(d.index.npcs);
  index["shops"] = from_table(d.index.shops);
  index["drop_rates"] = from_table(d.index.drop_rates);
  nb::dict quantities;
  for (const auto& [monster, items] : d.index.drop_quantities) quantities[text_of(monster)] = from_table(items);
  index["drop_quantities"] = quantities;
  out["source_index"] = index;
  nb::dict challenges;
  challenges["valid"] = from_nested(d.challenges.valid);
  challenges["available_items"] = from_table(d.challenges.available_items);
  challenges["available_objects"] = from_table(d.challenges.available_objects);
  out["challenges"] = challenges;
  nb::dict bis;
  bis["picks"] = from_labels(d.bis.picks);
  bis["tasks"] = from_labels(d.bis.tasks);
  bis["completed"] = from_labels(d.bis.completed);
  bis["active"] = from_labels(d.bis.active);
  bis["outdated"] = from_labels(d.bis.outdated);
  bis["slots"] = from_labels(d.bis.slots);
  bis["current_chunk"] = nb::frozenset(from_names(d.bis.current_chunk));
  out["bis"] = bis;
  nb::dict skills;
  for (const auto& [skill, tasks] : d.tasks)
    skills[text_of(skill)] = nb::make_tuple(name_or_none(tasks.active), nb::frozenset(from_names(tasks.obsolete)),
                                            nb::frozenset(from_names(tasks.completed)), tasks.primary);
  out["skills"] = skills;
  nb::dict other;
  for (const CategoryTasks& tasks : d.other) {
    nb::list groups;
    for (const TaskGroup& group : tasks.groups)
      groups.append(nb::make_tuple(nb::str(group.name.c_str(), group.name.size()),
                                   nb::tuple(from_names(group.active)), nb::tuple(from_names(group.completed))));
    other[text_of(tasks.category)] = nb::make_tuple(groups, tasks.active_total, tasks.completed_total,
                                                    nb::frozenset(from_names(tasks.current_chunk)));
  }
  out["other"] = other;
  out["injected"] = from_nested(d.injected);
  return out;
}

inline void bind_derive(nb::module_& m) {
  using namespace nb::literals;
  nb::exception<ConvergenceError>(m, "ConvergenceError", PyExc_RuntimeError);
  nb::class_<MapState>(m, "MapState");
  nb::class_<SectionGraph>(m, "SectionGraph").def(nb::init<const ChunkInfo&>());
  nb::class_<Derived>(m, "Derived").def("as_python", &from_derived);
  m.def("map_state", &to_state, "info"_a, "state"_a);
  m.def("load_map_state", [](std::shared_ptr<ChunkInfo> info, nb::handle payload, nb::handle tasks_map) {
    Arena arena;
    OMap<Sym> tasks;
    for (const auto& [id, name] : dict_arg(tasks_map, arena))
      if (name.is_str()) tasks[id] = name.s;
    LoadedMap loaded = load_map_state(dict_arg(payload, arena), std::move(info), &tasks);
    const nb::object unlocked = from_value(Value::of(loaded.unlocked));
    return nb::make_tuple(std::make_shared<MapState>(std::move(loaded.state)), unlocked);
  });
  m.def(
      "derive",
      [](const MapState& state, nb::handle unlocked, nb::handle carry_areas, nb::handle carry_valid, int passes) {
        Arena arena;
        const Dict& chunks = dict_arg(unlocked, arena);
        const Dict& areas = dict_arg(carry_areas, arena);
        const Nested valid = to_nested(dict_arg(carry_valid, arena));
        nb::gil_scoped_release release;
        const auto start = std::chrono::steady_clock::now();
        auto out = std::make_shared<Derived>(derive(state, chunks, {&areas, &valid}, passes));
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        nb::gil_scoped_acquire acquire;
        return nb::make_tuple(out, seconds);
      },
      "state"_a, "unlocked"_a, "carry_areas"_a.none() = nb::none(), "carry_valid"_a.none() = nb::none(),
      "max_passes"_a = kMaxAreaPasses);
  m.def("neighbours", [](const MapState& state, nb::handle unlocked, const Derived& current,
                         const SectionGraph& graph) {
    Arena arena;
    nb::list out;
    for (const Neighbour& n : eligible_neighbours(state, dict_arg(unlocked, arena), current, graph))
      out.append(nb::make_tuple(n.number, text_of(n.chunk), name_or_none(n.nickname), text_of(n.via_section),
                                text_of(n.via_ref)));
    return out;
  });
  const auto plain = [](const auto& result) {
    Arena arena;
    return from_value(as_dict(result, arena));
  };
  m.def("compare", [plain](const Derived& before, const Derived& after, nb::handle was, nb::handle now) {
    Arena arena;
    return plain(compare(before, after, dict_arg(was, arena), dict_arg(now, arena)));
  });
  m.def("unlock_delta", [plain](const Derived& before, const Derived& after, nb::handle chunk,
                                const MapState& state) {
    return plain(delta_from(before, after, sym_of(chunk), &state));
  });
  m.def("describe_sections", [plain](nb::handle unlocked, const Derived& derived, const ChunkInfo& info) {
    Arena arena;
    nb::list out;
    for (const SectionReport& report : describe_sections(dict_arg(unlocked, arena), derived.reachable, info))
      out.append(plain(report));
    return out;
  });
  nb::class_<WorldIndex>(m, "WorldIndex").def("__init__", [](WorldIndex* self, std::shared_ptr<ChunkInfo> info) {
    new (self) WorldIndex(build_world_index(std::move(info)));
  });
  m.def("search", [plain](const WorldIndex& world, const std::string& query, nb::handle unlocked,
                          const Derived& derived, long long limit) {
    Arena arena;
    nb::list out;
    for (const SearchHit& hit : search(world, query, {&dict_arg(unlocked, arena), &derived, {}, limit}))
      out.append(plain(hit));
    return out;
  });
  m.def("sequence_ratio", &sequence_ratio);
  m.def("decode_string", &firebase::decode_string);
  m.def("encode_key", &firebase::encode_key);
}

}  // namespace chunksim::binding
