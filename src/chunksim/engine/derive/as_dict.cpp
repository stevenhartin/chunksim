#include "derive/as_dict.hpp"

#include <algorithm>

namespace chunksim {
namespace {

Value count(std::size_t n) { return Value::integer(static_cast<std::int64_t>(n)); }

Value deltas(const Deltas& branches, Arena& arena) {
  Obj out(arena);
  for (const auto& [name, branch] : branches) out(name, as_dict(branch, arena));
  return out;
}
Value picks(const PickChanges& changes, std::string_view before, std::string_view after, Arena& arena) {
  Obj out(arena);
  for (const auto& [slot, change] : changes)
    out(slot, Obj(arena)(before, name_value(change.first))(after, name_value(change.second)));
  return out;
}
Value levels(const Levels& table, Arena& arena) {
  Obj out(arena);
  for (const auto& [skill, tasks] : table) {
    Obj names(arena);
    for (const auto& [task, level] : tasks) names(task, Value::real(level));
    out(skill, names);
  }
  return out;
}
Value places(const std::vector<LocationHit>& hits, Arena& arena) {
  List* out = arena.list();
  for (const LocationHit& hit : hits)
    out->push_back(Obj(arena)("chunk_id", Value::string(hit.place))("available", Value::boolean(hit.available)));
  return Value::of(out);
}

}  // namespace

Value name_list(const std::vector<Sym>& names, Arena& arena) {
  List* out = arena.list();
  for (const Sym name : names) out->push_back(Value::string(name));
  return Value::of(out);
}
Value sorted_names(std::vector<Sym> names, Arena& arena) {
  std::ranges::sort(names, {}, [](Sym s) { return str(s); });
  return name_list(names, arena);
}

Value as_dict(const Nested& table, Arena& arena) {
  Obj out(arena);
  for (const auto& [key, entries] : table) {
    Dict* held = arena.dict();
    *held = entries;
    out(key, Value::of(held));
  }
  return out;
}
Value as_dict(const OMap<Sym>& table, Arena& arena) {
  Obj out(arena);
  for (const auto& [key, label] : table) out(key, label == kNoSym ? Value::boolean(true) : Value::string(label));
  return out;
}
Value as_dict(const SourceTable& table, Arena& arena) {
  Obj out(arena);
  for (const auto& [name, sources] : table) out(name, as_dict(sources, arena));
  return out;
}
Value as_dict(const SourceIndex& index, Arena& arena) {
  Obj quantities(arena);
  for (const auto& [monster, items] : index.drop_quantities) quantities(monster, as_dict(items, arena));
  return Obj(arena)("items", as_dict(index.items, arena))("objects", as_dict(index.objects, arena))(
      "monsters", as_dict(index.monsters, arena))("npcs", as_dict(index.npcs, arena))(
      "shops", as_dict(index.shops, arena))("drop_rates", as_dict(index.drop_rates, arena))("drop_quantities",
                                                                                            quantities);
}
Value as_dict(const SectionReport& report, Arena& arena) {
  return Obj(arena)("chunk_id", Value::string(report.chunk))("name", name_value(report.name))(
      "reachable", name_list(report.reachable, arena))("locked", name_list(report.locked, arena));
}
Value as_dict(const BisResult& bis, Arena& arena) {
  return Obj(arena)("picks", as_dict(bis.picks, arena))("tasks", as_dict(bis.tasks, arena))(
      "completed", as_dict(bis.completed, arena))("active", as_dict(bis.active, arena))(
      "outdated", as_dict(bis.outdated, arena))("slots", as_dict(bis.slots, arena))(
      "current_chunk", sorted_names(bis.current_chunk, arena));
}
Value as_dict(const TaskClassification& tasks, Arena& arena) {
  Obj out(arena);
  for (const auto& [skill, held] : tasks)
    out(skill, Obj(arena)("active", name_value(held.active))("obsolete", sorted_names(held.obsolete, arena))(
                   "completed", sorted_names(held.completed, arena)));
  return out;
}
Value as_dict(const OtherTasks& other, Arena& arena) {
  Obj out(arena);
  for (const CategoryTasks& tasks : other) {
    List* groups = arena.list();
    for (const TaskGroup& group : tasks.groups)
      groups->push_back(Obj(arena)("name", text_value(group.name))("active", name_list(group.active, arena))(
          "completed", name_list(group.completed, arena)));
    out(tasks.category,
        Obj(arena)("category", Value::string(tasks.category))(
            "label", text_value(display_name(str(tasks.category))))("active_total", count(tasks.active_total))(
            "completed_total", count(tasks.completed_total))("current_chunk", sorted_names(tasks.current_chunk, arena))(
            "groups", Value::of(groups)));
  }
  return out;
}
Value as_dict(const Neighbour& n, Arena& arena) {
  return Obj(arena)("number", Value::integer(n.number))("chunk_id", Value::string(n.chunk))(
      "nickname", name_value(n.nickname))("via_section", Value::string(n.via_section))("via_ref",
                                                                                       Value::string(n.via_ref));
}
Value as_dict(const BranchDelta& delta, Arena& arena) {
  Dict* added = arena.dict();
  *added = delta.added;
  return Obj(arena)("added", Value::of(added))("removed", name_list(delta.removed, arena));
}
Value as_dict(const StateDelta& delta, Arena& arena) {
  Obj skills(arena), other(arena);
  for (const auto& [skill, change] : delta.skills) {
    Value active;
    if (change.active) {
      List* moved = arena.list();
      moved->push_back(name_value(change.active->first));
      moved->push_back(name_value(change.active->second));
      active = Value::of(moved);
    }
    skills(skill, Obj(arena)("active", active)("obsolete", as_dict(change.obsolete, arena))(
                      "completed", as_dict(change.completed, arena)));
  }
  for (const auto& [category, branches] : delta.other) other(category, deltas(branches, arena));
  return Obj(arena)("before_map", text_value(delta.before_map))("after_map", text_value(delta.after_map))(
      "chunks", as_dict(delta.chunks, arena))("sections", deltas(delta.sections, arena))(
      "tasks", deltas(delta.tasks, arena))("unsupported", as_dict(BranchDelta{}, arena))(
      "sources", deltas(delta.sources, arena))("bis_picks", picks(delta.bis_picks, "before", "after", arena))(
      "bis_tasks", deltas(delta.bis_tasks, arena))("skills", skills)("other", other);
}
Value as_dict(const UnlockDelta& delta, Arena& arena) {
  return Obj(arena)("chunk_id", Value::string(delta.chunk))("new_sections", as_dict(delta.new_sections, arena))(
      "new_tasks", as_dict(delta.new_tasks, arena))("newly_trainable", as_dict(delta.newly_trainable, arena))(
      "boosted_levels", levels(delta.boosted_levels, arena))("proven_levels", levels(delta.proven_levels, arena))(
      "new_unsupported", Value::of(arena.list()))("bis_upgrades",
                                                  picks(delta.bis_upgrades, "previous", "new", arena));
}
Value as_dict(const SearchHit& hit, Arena& arena) {
  Obj out(arena);
  out("type", text_value(hit.type))("name", Value::string(hit.name))("available", Value::boolean(hit.available));
  if (hit.type == "item") {
    List* sources = arena.list();
    for (const SourceHit& source : hit.sources)
      sources->push_back(Obj(arena)("route", Value::string(source.source.route))(
          "name", Value::string(source.source.name))("available", Value::boolean(source.available))(
          "locations", places(source.locations, arena)));
    out("sources", Value::of(sources));
  } else if (hit.type == "task") {
    out("category", Value::string(hit.category));
  } else {
    out("locations", places(hit.locations, arena))("provides", name_list(hit.provides, arena));
    if (hit.type == "monster") out("boss", Value::boolean(hit.boss));
  }
  return out;
}

}  // namespace chunksim
