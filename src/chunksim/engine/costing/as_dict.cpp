#include "costing/as_dict.hpp"

#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

Value names(const std::vector<std::string>& given, Arena& arena) {
  List* out = arena.list();
  for (const std::string& name : given) out->push_back(text_value(name));
  return Value::of(out);
}
template <class T>
Value rows(const std::vector<T>& given, Arena& arena);
Value count(std::int64_t n) { return Value::integer(n); }
Value real(double x) { return Value::real(x); }
Value rounded(double x, int digits) { return Value::real(py::round(x, digits)); }

Value as_dict(const TaskEstimate& t, Arena& arena) {
  return Obj(arena)("task", text_value(t.task))("bucket", text_value(t.bucket))("hours", real(t.hours))(
      "detail", text_value(t.detail))("knobs", names(t.knobs, arena));
}
Value as_dict(const ItemEstimate& i, Arena& arena) {
  return Obj(arena)("item", text_value(i.item))("bucket", text_value(i.bucket))("hours", real(i.hours))(
      "detail", text_value(i.detail))("source", text_value(i.source))("tasks", names(i.tasks, arena))(
      "group", text_value(i.group))("knobs", names(i.knobs, arena));
}
Value as_dict(const SkillEstimate& s, Arena& arena) {
  return Obj(arena)("skill", name_value(s.skill))("goal", name_value(s.goal))("current_level", count(s.current_level))(
      "target_level", count(s.target_level))("xp", count(s.xp))("xp_per_hour", real(s.xp_per_hour))(
      "method", text_value(s.method))("hours", real(s.hours))("defaulted", Value::boolean(s.defaulted))(
      "floor_xp", count(s.floor_xp))("xp_from_quests", count(s.xp_from_quests))("xp_from_combat", real(s.xp_from_combat))(
      "days", rounded(s.days, 1))("effective_level", count(s.effective_level))("knobs", names(s.knobs, arena))(
      "bands", rows(s.bands, arena));
}
Value as_dict(const UnpricedSkill& s, Arena& arena) {
  return Obj(arena)("skill", name_value(s.skill))("goal", name_value(s.goal))("current_level", count(s.current_level))(
      "target_level", count(s.target_level))("xp", count(s.xp))("reason", text_value(s.reason));
}
Value as_dict(const LampGrant& l, Arena& arena) {
  return Obj(arena)("quest", text_value(l.quest))("skills", names(l.skills, arena))("xp", count(l.xp))("count",
                                                                                                       count(l.count));
}
Value as_dict(const slayer::TaskRate& t, Arena& arena) {
  return Obj(arena)("task", name_value(t.task))("weight", real(t.weight))("mean_count", real(t.mean_count))(
      "xp_per_kill", real(t.xp_per_kill))("kills_per_hour", real(t.kills_per_hour))(
      "defaulted", Value::boolean(t.defaulted))("xp", real(t.xp()))("hours", real(t.hours()));
}

// Last, so that it sees every overload above.
template <class T>
Value rows(const std::vector<T>& given, Arena& arena) {
  List* out = arena.list();
  for (const T& row : given) out->push_back(as_dict(row, arena));
  return Value::of(out);
}

}  // namespace

Value as_dict(const dps_bridge::Coverage& c, Arena& arena) {
  return Obj(arena)("monsters", count(c.monsters))("offered", count(c.offered))("slayer_tasks", count(c.slayer_tasks))(
      "styles", names(c.styles, arena))("pinned", count(c.pinned));
}
Value as_dict(const slayer::MasterRate& m, Arena& arena) {
  return Obj(arena)("master", name_value(m.master))("xp_per_hour", real(m.xp_per_hour))("coverage", real(m.coverage))(
      "unpriced", real(m.unpriced))("offered", real(m.offered))("skip_rate", real(m.skip_rate))(
      "points_per_task", real(m.points_per_task))("skip_cost", real(m.skip_cost))("points_delta", real(m.points_delta))(
      "reset_available", Value::boolean(m.reset_available))("tasks_before_skip", m.tasks_before_skip ? real(*m.tasks_before_skip) : Value{})(
      "blocked", Value::boolean(m.blocked()))("tasks", rows(m.tasks, arena));
}
Value as_dict(const TrainingOption& o, Arena& arena) {
  return Obj(arena)("method", text_value(o.method))("level", o.level ? count(*o.level) : Value{})(
      "xp_per_hour", rounded(o.xp_per_hour, 1))("effective_xp_per_hour", rounded(o.effective_xp_per_hour(), 1))(
      "material_seconds_per_xp", rounded(o.material_seconds_per_xp, 4))("material_xp_per_xp", rounded(o.material_xp_per_xp, 4))(
      "match", name_value(o.match))("source", name_value(o.source))("knob", text_value(o.knob))("task", name_value(o.task));
}
Value as_dict(const TrainingBand& b, Arena& arena) {
  return Obj(arena)("level_from", count(b.level_from))("level_to", count(b.level_to))("xp", count(b.xp))(
      "published_xp_per_hour", rounded(b.published_xp_per_hour, 1))("material_hours", rounded(b.material_hours(), 2))(
      "xp_per_hour", rounded(b.xp_per_hour, 1))("method", text_value(b.method))("match", name_value(b.match))(
      "hours", rounded(b.hours(), 2));
}
Value as_dict(const EstimateResult& r, Arena& arena) {
  Obj buckets(arena), by_source(arena);
  for (const auto& [bucket, hours] : r.buckets()) buckets(bucket, real(hours));
  for (const auto& [key, hours] : r.by_source()) by_source(key.first + "/" + key.second, real(hours));
  const auto at = [](const OMap<double>& table, Sym master) {
    const double* held = table.find(master);
    return real(held != nullptr ? *held : 0.0);
  };
  List* masters = arena.list();
  for (const slayer::MasterRate& rate : r.slayer_masters) {
    Dict* row = arena.dict();
    *row = *as_dict(rate, arena).as_dict();
    (*row)[intern("superior_spawns_per_hour")] = at(r.superior_spawns, rate.master);
    (*row)[intern("superior_rolls_per_hour")] = at(r.superior_rolls, rate.master);
    masters->push_back(Value::of(row));
  }
  return Obj(arena)("buckets", buckets)("total_hours", real(r.total_hours()))("tasks", rows(r.tasks, arena))(
      "items", rows(r.items, arena))("by_source", by_source)("skills", rows(r.skills, arena))(
      "slayer", r.slayer ? as_dict(*r.slayer, arena) : Value{})("slayer_masters", Value::of(masters))(
      "unpriced", names(r.unpriced, arena))("unpriced_skills", rows(r.unpriced_skills, arena))(
      "unallocated_quest_xp", rows(r.unallocated_quest_xp, arena));
}
Value as_dict(const coverage::MethodStatus& s, Arena& arena) {
  return Obj(arena)("task", name_value(s.task))("method", text_value(activity_name(str(s.task))))("skill", name_value(s.skill))(
      "level", s.level ? count(*s.level) : Value{})("xp_per_hour", rounded(s.xp_per_hour, 1))(
      "effective_xp_per_hour", rounded(s.xp_per_hour, 1))("match", text_value(s.match))("source", text_value(s.source))(
      "status", text_value(coverage::kStatuses[static_cast<std::size_t>(s.status)]))("knob", text_value(s.knob))(
      "blocker", text_value(s.blocker))("blocked_by", text_value(s.blocked_by));
}

}  // namespace chunksim::costing
