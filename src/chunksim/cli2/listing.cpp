#include <algorithm>
#include "cli2/families.hpp"
#include "cli2/render.hpp"

// `chunksim sections`, `sources` and `tasks`: the derivation, listed.
namespace chunksim::cli {
namespace {

constexpr const char* kSourceCategories[] = {"items", "objects", "monsters", "npcs", "shops"};
constexpr const char* kOtherCategories[] = {"Diary", "Quest", "Extra"};

Value count_of(std::size_t held) { return Value::integer(static_cast<std::int64_t>(held)); }

// `{"map_id": ..., **rest}`
Value with_map(const std::string& map_id, const Value& rest, Arena& arena) {
  Dict* out = arena.dict();
  (*out)[intern("map_id")] = text_value(map_id);
  for (const auto& [key, value] : *rest.dict) (*out)[key] = value;
  return Value::of(out);
}

int sections(Namespace& args) {
  const Loaded loaded = load_state(args);
  const auto derived = derive_cached(args, loaded);
  const std::string map_id = args.required("map_id");
  const auto target = args.text("target"), path = args.text("export_json");
  Arena arena;
  if (!target) {
    std::size_t total = 0;
    for (const auto& [_, open] : derived->reachable) total += open.size();
    if (!json_only(args)) {
      say("map                " + map_id);
      say("unlocked chunks    " + std::to_string(loaded.unlocked().size()));
      say("sectioned chunks   " + std::to_string(derived->reachable.size()));
      say("reachable sections " + std::to_string(total));
    }
    if (path)
      emit_json(Obj(arena)("map_id", text_value(map_id))("unlocked_chunks", count_of(loaded.unlocked().size()))(
                    "sections", as_dict(derived->reachable, arena)), *path);
    return 0;
  }
  const auto entries = describe_sections(expand_chunk_areas(loaded.unlocked(), kEmptyDict), derived->reachable, *loaded.world.info);
  if (*target == "list") {
    if (!json_only(args)) {
      const Limit limit = args.integer("limit");
      say("map             " + map_id);
      say("unlocked chunks " + std::to_string(entries.size()));
      for (std::size_t i = 0; i < capped(limit, entries.size()); ++i)
        say("  " + py::ljust(str(entries[i].chunk), 8) + " " + py::ljust(entries[i].name == kNoSym ? "" : str(entries[i].name), 20) + " " +
            joined(entries[i].reachable));
      if (limit && static_cast<std::int64_t>(entries.size()) > *limit)
        say("  ... and " + std::to_string(static_cast<std::int64_t>(entries.size()) - *limit) + " more (--limit " +
            std::to_string(entries.size()) + ")");
    }
    if (path) {
      List* rows = arena.list();
      for (const SectionReport& entry : entries) rows->push_back(as_dict(entry, arena));
      emit_json(Obj(arena)("map_id", text_value(map_id))("chunks", Value::of(rows)), *path);
    }
    return 0;
  }
  const auto match = std::ranges::find(entries, *target, [](const SectionReport& entry) { return std::string_view(str(entry.chunk)); });
  if (match == entries.end())
    return error("chunk " + py::repr(std::string_view(*target)) + " is not unlocked on map " + py::repr(std::string_view(map_id)));
  if (!json_only(args)) {
    say("map       " + map_id);
    say("chunk     " + str(match->chunk));
    say("name      " + (match->name == kNoSym || str(match->name).empty() ? "unknown" : str(match->name)));
    say("reachable " + joined(match->reachable));
    say("locked    " + (match->locked.empty() ? "none" : joined(match->locked)));
  }
  if (path) emit_json(with_map(map_id, as_dict(*match, arena), arena), *path);
  return 0;
}

int sources(Namespace& args) {
  const Loaded loaded = load_state(args);
  const auto derived = derive_cached(args, loaded);
  const SourceIndex& index = derived->index;
  const std::string map_id = args.required("map_id");
  const auto category = args.text("category"), path = args.text("export_json");
  Arena arena;
  if (!category) {
    if (!json_only(args)) {
      say("map        " + map_id);
      say("items      " + std::to_string(index.items.size()));
      say("objects    " + std::to_string(index.objects.size()));
      say("monsters   " + std::to_string(index.monsters.size()));
      say("npcs       " + std::to_string(index.npcs.size()));
      say("shops      " + std::to_string(index.shops.size()));
    }
    if (path) emit_json(with_map(map_id, as_dict(index, arena), arena), *path);
    return 0;
  }
  const SourceTable& contents = *category == "items"      ? index.items
                                : *category == "objects"  ? index.objects
                                : *category == "monsters" ? index.monsters
                                : *category == "npcs"     ? index.npcs
                                                          : index.shops;
  if (!json_only(args)) {
    std::vector<std::string> names;
    for (const auto& [name, _] : contents) names.push_back(str(name));
    std::ranges::sort(names);
    say("map      " + map_id);
    say("category " + *category);
    say("count    " + std::to_string(names.size()));
    print_capped(names, args.integer("limit"));
  }
  if (path)
    emit_json(Obj(arena)("map_id", text_value(map_id))("category", text_value(*category))(*category, as_dict(contents, arena)), *path);
  return 0;
}

// Best-in-slot tasks by display name, the ones a current chunk asks for first.
std::vector<Sym> bis_order(const BisResult& bis, const OMap<Sym>& names) {
  std::vector<Sym> out;
  for (const auto& [name, _] : names) out.push_back(name);
  std::ranges::sort(out, {}, [&](Sym name) {
    return std::pair(!std::ranges::contains(bis.current_chunk, name), std::string_view(str(name)));
  });
  return out;
}
std::string bis_name(const BisResult& bis, Sym name) {
  const Sym* slot = bis.slots.find(name);
  return bis_display_name(str(name), slot != nullptr && *slot != kNoSym ? std::string_view(str(*slot)) : std::string_view(),
                          std::ranges::contains(bis.current_chunk, name));
}
std::vector<std::string> bis_lines(const BisResult& bis, const OMap<Sym>& names) {
  std::vector<std::string> out;
  for (const Sym name : bis_order(bis, names)) out.push_back(bis_name(bis, name));
  return out;
}

std::string folded(std::string_view text) { return py::lower(text); }

// A category by its own name or the one it is shown under, in any case.
const CategoryTasks* other_category(const Derived& derived, const std::string& given) {
  for (const char* name : kOtherCategories)
    if (folded(given) == folded(name) || folded(given) == folded(display_name(name)))
      for (const CategoryTasks& tasks : derived.other)
        if (str(tasks.category) == name) return &tasks;
  return nullptr;
}

int tasks_summary(const Namespace& args, const Loaded& loaded, const Derived& derived, const std::string& map_id) {
  if (!json_only(args)) {
    const Limit limit = args.integer("limit");
    std::size_t valid = 0, active = 0, obsolete = 0, completed = 0;
    for (const auto& [_, names] : derived.challenges.valid) valid += names.size();
    std::vector<std::string> goals;
    std::vector<Sym> skills;
    for (const auto& [skill, held] : derived.tasks) {
      active += held.active != kNoSym, obsolete += held.obsolete.size(), completed += held.completed.size();
      skills.push_back(skill);
    }
    std::ranges::sort(skills, {}, [](Sym skill) { return std::string_view(str(skill)); });
    for (const Sym skill : skills)
      if (const Sym goal = derived.tasks.find(skill)->active; goal != kNoSym) goals.push_back(py::ljust(str(skill), 13) + " " + plain(goal));
    say("map          " + map_id);
    say("valid tasks  " + std::to_string(valid));
    say("unsupported  0 individual tasks (see challenges.py)");
    say("skill tasks  active " + std::to_string(active) + ", completed " + std::to_string(completed) + ", obsolete " +
        std::to_string(obsolete) + " (across " + std::to_string(derived.tasks.size()) + " skill categories)");
    print_capped(goals, limit);
    say("BiS          active " + std::to_string(derived.bis.active.size()) + ", completed " + std::to_string(derived.bis.completed.size()) +
        (derived.bis.outdated.empty() ? "" : ", outdated " + std::to_string(derived.bis.outdated.size())));
    print_capped(bis_lines(derived.bis, derived.bis.active), limit);
    for (const char* name : kOtherCategories) {
      const CategoryTasks* tasks = other_category(derived, name);
      if (tasks == nullptr) continue;
      say(py::ljust(std::string(display_name(name)), 12) + " active " + std::to_string(tasks->active_total) + ", completed " +
          std::to_string(tasks->completed_total));
      std::vector<std::string> lines;
      for (const TaskGroup& group : tasks->groups)
        for (const Sym task : group.active)
          lines.push_back("[" + group.name + "] " + task_text(task, loaded.world.info->challenge(tasks->category, task)));
      print_capped(lines, limit);
    }
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    Dict* out = arena.dict();
    (*out)[intern("map_id")] = text_value(map_id);
    (*out)[intern("valid")] = as_dict(derived.challenges.valid, arena);
    (*out)[intern("unsupported")] = Value::of(arena.list());
    (*out)[intern("bis")] = as_dict(derived.bis, arena);
    (*out)[intern("task_classification")] = as_dict(derived.tasks, arena);
    (*out)[intern("other_tasks")] = as_dict(derived.other, arena);
    emit_json(Value::of(out), *path);
  }
  return 0;
}

int bis_tasks(const Namespace& args, const BisResult& bis, const std::string& map_id) {
  const Limit limit = args.integer("limit");
  if (!json_only(args)) {
    say("map       " + map_id);
    say("category  BiS");
    say("active    " + std::to_string(bis.active.size()));
    print_capped(bis_lines(bis, bis.active), limit);
    say("completed " + std::to_string(bis.completed.size()));
    print_capped(bis_lines(bis, bis.completed), limit);
    if (!bis.outdated.empty()) {
      say("outdated  " + std::to_string(bis.outdated.size()));
      for (const Sym name : bis_order(bis, bis.outdated)) say("  " + bis_name(bis, name) + "  (" + str(*bis.outdated.find(name)) + ")");
    }
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    Dict* out = arena.dict();
    *out = *with_map(map_id, as_dict(bis, arena), arena).dict;
    (*out)[intern("category")] = text_value("BiS");
    emit_json(Value::of(out), *path);
  }
  return 0;
}

int other_tasks(const Namespace& args, const Loaded& loaded, const CategoryTasks& tasks, const std::string& map_id) {
  const Limit limit = args.integer("limit");
  const std::string category = str(tasks.category), label(display_name(category));
  if (!json_only(args)) {
    say("map      " + map_id);
    say("category " + (label == category ? label : label + " (" + category + ")"));
    say("active   " + std::to_string(tasks.active_total));
    print_grouped(tasks, *loaded.world.info, false, limit);
    say("completed " + std::to_string(tasks.completed_total));
    print_grouped(tasks, *loaded.world.info, true, limit);
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    const Value held = as_dict(OtherTasks{tasks}, arena);
    emit_json(with_map(map_id, *held.dict->find(tasks.category), arena), *path);
  }
  return 0;
}

int skill_tasks(const Namespace& args, const Loaded& loaded, const std::string& skill, const SkillTasks& held, const std::string& map_id) {
  const Limit limit = args.integer("limit");
  const Dict& cached = mapping(*loaded.state().active_tasks, skill);
  const Sym oracle = cached.empty() ? kNoSym : cached.begin()->first;
  const std::string shown = oracle == kNoSym ? "" : py::repr(std::string_view(plain(oracle)));
  const std::string note = oracle == kNoSym        ? "not cached"
                           : oracle == held.active ? "matches cached active task (" + shown + ")"
                                                   : "cached active task is " + shown + " (mismatch)";
  if (!json_only(args)) {
    say("map      " + map_id);
    say("category " + skill);
    say("active   " + name_or_none(held.active) + "  [" + note + "]");
    say("completed " + std::to_string(held.completed.size()));
    print_capped(display_tasks(held.completed), limit);
    say("obsolete " + std::to_string(held.obsolete.size()));
    print_capped(display_tasks(held.obsolete), limit);
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    emit_json(Obj(arena)("map_id", text_value(map_id))("category", text_value(skill))("active", name_value(held.active))(
                  "obsolete", sorted_names(held.obsolete, arena))("completed", sorted_names(held.completed, arena))(
                  "cached_active_task", name_value(oracle)), *path);
  }
  return 0;
}

int tasks(Namespace& args) {
  const Loaded loaded = load_state(args);
  const auto derived = derive_cached(args, loaded);
  const std::string map_id = args.required("map_id");
  const auto category = args.text("category");
  if (!category) return tasks_summary(args, loaded, *derived, map_id);
  if (*category == "BiS") return bis_tasks(args, derived->bis, map_id);
  if (const CategoryTasks* other = other_category(*derived, *category)) return other_tasks(args, loaded, *other, map_id);
  const Sym skill = intern(*category);
  if (const SkillTasks* held = derived->tasks.find(skill)) return skill_tasks(args, loaded, *category, *held, map_id);
  if (mapping(loaded.world.info->data(), "challenges").find(skill) == nullptr)
    return error("unknown task category: " + py::repr(std::string_view(*category)));
  std::vector<Sym> names;
  for (const auto& [name, _] : sub(derived->challenges.valid, skill)) names.push_back(name);
  if (!json_only(args)) {
    say("map      " + map_id);
    say("category " + *category);
    say("valid    " + std::to_string(names.size()));
    print_capped(display_tasks(names), args.integer("limit"));
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    emit_json(Obj(arena)("map_id", text_value(map_id))("category", text_value(*category))("valid", sorted_names(names, arena)), *path);
  }
  return 0;
}

}  // namespace

void add_listing(Parser& root) {
  using argparse::Type;
  Parser& s = root.command("sections", "reachable sections for the cached map's unlocked chunks");
  s.positional("target", "'list' for every unlocked chunk, or a chunk id to inspect; omit for counts only").shown("[list|CHUNK_ID]");
  s.option("--limit", "cap the number of chunks printed by 'list'").of(Type::Int);
  add_map(s);
  add_derivation(s);
  s.func = sections;

  std::string expected;
  for (const char* name : kSourceCategories) (expected += expected.empty() ? "'" : ", '") += std::string(name) + "'";
  Parser& f = root.command("sources", "items/objects/monsters/npcs/shops the cached map's unlocked chunks give");
  f.positional("category", "one of (" + expected + ") to list its contents; omit for counts only")
      .among({std::begin(kSourceCategories), std::end(kSourceCategories)});
  f.option("--limit", "cap the number of names printed").of(Type::Int);
  add_map(f);
  add_derivation(f);
  f.func = sources;

  Parser& t = root.command("tasks", "which challenges are currently valid for the cached map");
  t.positional("category", "a challenge category (e.g. Cooking, Nonskill) to list its valid tasks");
  t.option("--limit", "cap the number of tasks printed").of(Type::Int);
  add_map(t);
  add_derivation(t);
  t.func = tasks;
}

}  // namespace chunksim::cli
