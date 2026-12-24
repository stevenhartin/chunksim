#include <algorithm>
#include <array>
#include <cmath>

#include "cli2/families.hpp"
#include "cli2/pricing.hpp"
#include "cli2/render.hpp"
#include "costing/coverage.hpp"

// `chunksim training`: what can train each skill, and what priced it.
//
// **The one subcommand where omitting `--map` asks a different question** rather
// than defaulting one: about the export, against a world holding every chunk a
// roll can land on, instead of about a player's map.
namespace chunksim::cli {
namespace {

namespace coverage = costing::coverage;
using coverage::MethodStatus;
using coverage::Status;
using costing::TrainingOption;

// What each status is called on screen, in `kStatuses`' order.
constexpr std::array<const char*, 9> kLabels{"uncompletable", "unreachable", "one-off",     "refused", "unpriced",
                                             "guessed",       "published",   "hand-pinned", "modelled"};
const char* label(Status status) { return kLabels[static_cast<std::size_t>(status)]; }

// Statuses whose rate would be noise: the row says why instead.
bool quiet(Status status) { return status <= Status::Unpriced; }

const char* blocker_label(std::string_view kind) {
  static const OMap<const char*> labels = [] {
    OMap<const char*> out;
    out[intern("rule")] = "a rule the base map has switched off — a player's choice";
    out[intern("superseded")] = "upstream's own fallback form of a challenge that is valid";
    out[intern("npc")] = "an NPC or monster nothing in the world provides";
    out[intern("unstated")] = "no stated requirement — worth chasing";
    out[intern("task")] = "a quest or task the ceiling cannot finish";
    out[intern("item")] = "an item nothing in the world provides";
    out[intern("object")] = "an object nothing in the world provides";
    out[intern("location")] = "a chunk or section outside the rollable set";
    return out;
  }();
  return *labels.find(intern(kind));
}

using Names = std::vector<std::pair<std::string, std::string>>;  // as typed -> what it stands for
Names skill_names() {
  Names out;
  for (const Sym name : coverage::skills()) out.emplace_back(str(name), str(name));
  return out;
}
// A status by its own name, or by the label the table prints for it.
Names category_names() {
  Names out;
  for (const char* name : coverage::kStatuses) out.emplace_back(name, name);
  for (std::size_t i = 0; i < kLabels.size(); ++i) out.emplace_back(kLabels[i], coverage::kStatuses[i]);
  return out;
}

struct Unknown {
  std::string message;
};
// A name in any case, as the one it stands for.
std::string resolve(const std::string& given, const Names& allowed, const char* what) {
  const std::string wanted = py::lower(py::strip(given));
  std::vector<std::string> names;
  for (const auto& [name, held] : allowed) {
    if (py::lower(name) == wanted) return held;
    names.push_back(held);
  }
  std::ranges::sort(names);
  const auto repeated = std::ranges::unique(names);
  names.erase(repeated.begin(), repeated.end());
  std::string listed;
  for (const std::string& name : names) (listed += listed.empty() ? "" : ", ") += name;
  throw Unknown{"unknown " + std::string(what) + " " + py::repr(std::string_view(given)) + "; choose one of: " + listed};
}

using Statuses = std::vector<std::pair<Sym, std::vector<MethodStatus>>>;  // by skill, sorted

std::vector<Sym> sorted_skills() {
  std::vector<Sym> out = coverage::skills();
  std::ranges::sort(out, {}, [](Sym skill) { return std::string_view(str(skill)); });
  return out;
}

// The hand-made `False`s of a borrowed map dropped: its player sealing a section
// says nothing about the export.
Value unsealed(const Dict& chunkinfo, Arena& arena) {
  Dict* branch = arena.dict();
  *branch = chunkinfo;
  const auto kept = [&](const Dict& flags) {
    Dict* out = arena.dict();
    for (const auto& [name, flag] : flags)
      if (!(flag.is_bool() && !flag.b)) (*out)[name] = flag;
    return Value::of(out);
  };
  if (const Value* areas = get(chunkinfo, "manualAreas"); areas != nullptr && areas->as_dict() != nullptr)
    (*branch)[intern("manualAreas")] = kept(*areas->dict);
  if (const Value* sections = get(chunkinfo, "manualSections"); sections != nullptr && sections->as_dict() != nullptr) {
    Dict* out = arena.dict();
    for (const auto& [chunk, entry] : *sections->dict)
      if (entry.as_dict() != nullptr) (*out)[chunk] = kept(*entry.dict);
    (*branch)[intern("manualSections")] = Value::of(out);
  }
  return Value::of(branch);
}

struct Ceiling {
  std::string base;         // whose rules these are; empty for none
  bool ambiguous = false;   // none, because several could have been meant
  const Dict* payload = nullptr;
};
Ceiling ceiling(const ChunkInfo& info, const std::optional<std::string>& rules_from, Arena& arena) {
  Dict* unlocked = arena.dict();
  for (const auto& [chunk, _] : mapping(info.data(), "sections")) (*unlocked)[chunk] = Value::boolean(true);
  const auto bare = [&](bool ambiguous) {
    const Value payload = Obj(arena)("chunks", Obj(arena)("unlocked", Value::of(unlocked)));
    return Ceiling{"", ambiguous, payload.dict};
  };
  std::string base;
  if (rules_from) base = *rules_from;
  else {
    try {
      base = resolve_map();
    } catch (const MapAmbiguity&) {
      return bare(std::ranges::any_of(cache::list_maps(), [](const auto& entry) { return entry.kind == cache::kFetched; }));
    }
  }
  try {
    const cache::Document envelope = cache::read_cache(base);
    const Dict& held = *deep_copy(Value::of(&mapping(*envelope, "data")), arena).dict;
    Dict* data = arena.dict();
    *data = held;
    Dict* chunks = arena.dict();
    *chunks = mapping(held, "chunks");
    (*chunks)[intern("unlocked")] = Value::of(unlocked);
    (*data)[intern("chunks")] = Value::of(chunks);
    (*data)[intern("chunkinfo")] = unsealed(mapping(held, "chunkinfo"), arena);
    return {base, false, data};
  } catch (const cache::Miss&) {
    return bare(false);
  }
}

void print_table(const Statuses& statuses) {
  std::vector<std::pair<Sym, std::array<std::size_t, 9>>> counted;
  std::array<std::size_t, 9> totals{};
  for (const auto& [skill, rows] : statuses) {
    if (rows.empty()) continue;
    auto& counts = counted.emplace_back(skill, std::array<std::size_t, 9>{}).second;
    for (const MethodStatus& row : rows) ++counts[static_cast<std::size_t>(row.status)], ++totals[static_cast<std::size_t>(row.status)];
  }
  std::vector<std::size_t> order;
  std::size_t width = 14, all = 0;
  for (std::size_t at = totals.size(); at-- > 0;)
    if (totals[at] > 0) order.push_back(at), width = std::max(width, py::length(kLabels[at]) + 2), all += totals[at];
  std::string line = py::ljust("skill", 14);
  for (const std::size_t at : order) line += py::rjust(kLabels[at], width);
  say(line + py::rjust("total", 9));
  for (const auto& [skill, counts] : counted) {
    line = py::ljust(str(skill), 14);
    std::size_t total = 0;
    for (const std::size_t at : order) line += py::rjust(counts[at] > 0 ? std::to_string(counts[at]) : "", width), total += counts[at];
    say(line + py::rjust(comma(total), 9));
  }
  line = py::ljust("all", 14);
  for (const std::size_t at : order) line += py::rjust(comma(totals[at]), width);
  say(line + py::rjust(comma(all), 9));
}

void print_blockers(const Statuses& statuses) {
  std::vector<const MethodStatus*> blocked;
  for (const auto& [_, rows] : statuses)
    for (const MethodStatus& row : rows)
      if (row.status == Status::Uncompletable) blocked.push_back(&row);
  if (blocked.empty()) return;
  say("\nuncompletable — " + comma(blocked.size()) + ", by what upstream asks for and the world lacks");
  for (const char* kind : coverage::kBlockers) {
    const auto of_kind = [&](const MethodStatus* row) { return row->blocker == kind; };
    const auto count = std::ranges::count_if(blocked, of_kind);
    if (count == 0) continue;
    const MethodStatus& example = **std::ranges::find_if(blocked, of_kind);
    say("  " + py::rjust(std::to_string(count), 5) + "  " + blocker_label(kind));
    say("         e.g. " + plain(example.task) + (example.blocked_by.empty() ? "" : " (" + strip_task_markup(example.blocked_by) + ")"));
  }
}

void print_row(const MethodStatus& row, const std::string& indent = "  ") {
  std::string source = row.source;
  if (row.status == Status::OneOff) {
    source = costing::oneoff::reason(row.task);
  } else if (quiet(row.status) && row.status != Status::Refused) {
    source = row.blocked_by.empty() ? "" : "needs " + row.blocked_by;
  }
  say(indent + py::ljust(label(row.status), 11) + " " +
      (quiet(row.status) ? std::string(14, ' ') : py::rjust(py::fixed(row.xp_per_hour, 0, true), 10) + "/hr") + "  " +
      py::ljust(row.level && *row.level != 0 ? "lvl " + std::to_string(*row.level) : "", 8) + " " + plain(row.task) +
      (source.empty() ? "" : "  " + source));
}

using Rows = std::vector<const MethodStatus*>;
Rows with_status(const std::vector<MethodStatus>& rows, std::optional<Status> status) {
  Rows out;
  for (const MethodStatus& row : rows)
    if (!status || row.status == *status) out.push_back(&row);
  return out;
}

void print_rows(const Rows& rows, Limit limit, const std::string& indent) {
  for (std::size_t i = 0; i < capped_or_all(limit, rows.size()); ++i) print_row(*rows[i], indent);
  if (limit && static_cast<std::int64_t>(rows.size()) > *limit)
    say(indent + "… " + py::int_grouped(static_cast<double>(static_cast<std::int64_t>(rows.size()) - *limit)) + " more");
}

void print_category(const Statuses& statuses, Status status, Limit limit) {
  std::vector<std::pair<Sym, Rows>> found;
  std::size_t total = 0;
  for (const auto& [skill, rows] : statuses)
    if (Rows held = with_status(rows, status); !held.empty()) total += held.size(), found.emplace_back(skill, std::move(held));
  say("\n" + std::string(label(status)) + " — " + comma(total) + " across " + std::to_string(found.size()) + " skill(s)");
  for (const auto& [skill, rows] : found) {
    say("\n  " + str(skill) + " (" + comma(rows.size()) + ")");
    print_rows(rows, limit, "    ");
  }
}

void print_skill(const std::vector<MethodStatus>& held, const std::string& skill, Limit limit, std::optional<Status> status) {
  const Rows rows = with_status(held, status);
  say("\n" + skill + " — " + comma(rows.size()) + (status ? " " + std::string(label(*status)) + " primary methods" : " primary methods, worst first"));
  print_rows(rows, limit, "  ");
}

int report_export(const Namespace& args, const std::optional<std::string>& skill, std::optional<Status> category) {
  Loaded loaded;
  RatesAhead rates({});
  loaded.world = open_world(args);
  rates.meet(loaded.world);
  Arena arena;
  const Ceiling top = ceiling(*loaded.world.info, args.text("rules_from"), arena);
  // No ids to resolve: only the rules are borrowed, never what the player has done.
  const OMap<Sym> no_ids;
  loaded.map = load_map_state(*top.payload, loaded.world.info, &no_ids);
  const auto derived = derive_cached(args, loaded);
  const PricedMap priced = price_map(loaded, loaded.unlocked(), *derived, rates);
  const coverage::Reachability reach(*derived, loaded.state());
  Statuses statuses;
  std::size_t methods = 0;
  for (const Sym name : sorted_skills()) {
    statuses.emplace_back(name, coverage::statuses_for(*loaded.world.info, priced.pricing.heuristics, name,
                                                       sub(derived->challenges.valid, name), false, Status::Uncompletable, reach));
    methods += statuses.back().second.size();
  }
  if (const auto path = args.text("export_json")) {
    Obj skills(arena);
    for (const auto& [name, rows] : statuses) {
      List* held = arena.list();
      for (const MethodStatus& row : rows) held->push_back(costing::as_dict(row, arena));
      skills(name, Value::of(held));
    }
    emit_json(Obj(arena)("scope", text_value("export"))("rules_from", text_value(top.base))("skills", skills), *path);
    if (*path == "-") return 0;
  }
  say("scope        the whole export, against every rollable chunk");
  say("note         `uncompletable` means the ceiling itself cannot do it, so no layer was ever asked - see the breakdown below");
  if (!top.base.empty()) {
    say("rules        " + top.base + "'s, since a rule is a player's choice (its hand-sealed sections are dropped - see _unsealed)");
  } else {
    say(std::string("rules        ") + (top.ambiguous ? "several maps are cached and none was chosen - pass --rules-from MAP"
                                                     : "no map cached to borrow any from - run: chunksim fetch --map ID"));
    say("warning      with no rules every rule-gated method reads as uncompletable, so `unpriced` here is far below the real count");
  }
  say("methods      " + comma(methods) + " primary training methods\n");
  print_table(statuses);
  print_blockers(statuses);
  const Limit limit = args.integer("limit");
  if (skill) {
    const auto at = std::ranges::find(statuses, intern(*skill), &std::pair<Sym, std::vector<MethodStatus>>::first);
    print_skill(at->second, *skill, limit, category);
  } else if (category) {
    print_category(statuses, *category, limit);
  }
  return 0;
}

std::string provenance(const TrainingOption& option) {
  const std::string status = coverage::kStatuses[static_cast<std::size_t>(coverage::status_of(str(option.match)))];
  return str(option.source).empty() ? status : (status + ":" + str(option.source)).substr(0, 22);
}

bool charged(const TrainingOption& option) { return std::fabs(option.xp_per_hour - option.effective_xp_per_hour()) > 1; }

void print_methods(const std::vector<TrainingOption>& options, const std::string& skill, int at, Limit limit) {
  if (options.empty()) return say("\n" + skill + ": no reachable method with a real rate");
  say(py::ljust("skill", 14) + skill + " (level " + std::to_string(at) + ")");
  say("\n" + comma(options.size()) + " reachable method" + (options.size() == 1 ? "" : "s") + ", best first");
  say("  " + py::rjust("rate", 12) + "  " + py::rjust("headline", 12) + "  " + py::rjust("lvl", 4) + "  " + py::ljust("source", 22) + " method");
  const auto rate = [](double value) { return py::rjust(py::fixed(value, 0, true), 10) + "/hr"; };
  for (std::size_t i = 0; i < capped_or_all(limit, options.size()); ++i) {
    const TrainingOption& option = options[i];
    say(std::string(" ") + (!option.level || *option.level <= at ? " " : "*") + rate(option.effective_xp_per_hour()) + "  " +
        (charged(option) ? rate(option.xp_per_hour) : std::string(14, ' ')) + "  " +
        py::rjust(option.level && *option.level != 0 ? std::to_string(*option.level) : "", 4) + "  " + py::ljust(provenance(option), 22) + " " +
        option.method);
  }
  if (std::ranges::any_of(options, [&](const TrainingOption& o) { return o.level && *o.level > at; }))
    say("\n  * above this map's level for the skill");
  if (std::ranges::any_of(options, charged))
    say("  the headline column is the rate before what the method consumes is charged; the first column is what it is worth here");
}

int report_map(const Namespace& args, const std::optional<std::string>& skill) {
  const std::string map_id = args.required("map_id");
  RatesAhead rates(map_id);
  const Loaded loaded = load_state(args);
  rates.meet(loaded.world);
  const auto derived = derive_cached(args, loaded);
  const PricedMap priced = price_map(loaded, loaded.unlocked(), *derived, rates, args.flag("recompute"));
  const costing::SkillLevels at = costing::effective_levels(loaded.state(), *priced.reference->blobs);
  const auto level = [&](Sym name) {
    const auto* held = at.find(name);
    return held != nullptr ? static_cast<int>(*held) : 1;
  };
  std::vector<std::pair<Sym, std::optional<TrainingOption>>> best;
  for (const Sym name : sorted_skills())
    best.emplace_back(name, coverage::best_method(*derived, *loaded.world.info, priced.pricing.heuristics, at, name));
  std::vector<TrainingOption> methods;
  if (skill) methods = costing::training_options(*derived, *loaded.world.info, priced.pricing.heuristics, intern(*skill));
  if (const auto path = args.text("export_json")) {
    Arena arena;
    Obj levels(arena), found(arena), listed(arena);
    for (const auto& [name, option] : best) {
      levels(name, Value::integer(level(name)));
      found(name, option ? costing::as_dict(*option, arena) : Value{});
    }
    if (skill) {
      List* rows = arena.list();
      for (const TrainingOption& option : methods) rows->push_back(costing::as_dict(option, arena));
      listed(*skill, Value::of(rows));
    }
    emit_json(Obj(arena)("map_id", text_value(map_id))("levels", levels)("best", found)("methods", listed), *path);
    if (*path == "-") return 0;
  }
  say("map          " + map_id);
  if (skill) return print_methods(methods, *skill, level(intern(*skill)), args.integer("limit")), 0;
  say(py::ljust("skill", 14) + py::rjust("lvl", 4) + "  " + py::rjust("rate", 12) + "  " + py::ljust("source", 22) + " method");
  std::string missing;
  for (const auto& [name, option] : best) {
    if (!option) {
      (missing += missing.empty() ? "" : ", ") += str(name);
      continue;
    }
    say(py::ljust(str(name), 14) + py::rjust(std::to_string(level(name)), 4) + "  " +
        py::rjust(py::fixed(option->effective_xp_per_hour(), 0, true), 10) + "/hr  " + py::ljust(provenance(*option), 22) + " " + option->method);
  }
  if (!missing.empty()) say("\nno reachable method: " + missing);
  return 0;
}

int training(Namespace& args) {
  std::optional<std::string> skill;
  std::optional<Status> category;
  try {
    if (const auto given = args.text("skill")) skill = resolve(*given, skill_names(), "skill");
    if (const auto given = args.text("show_category")) {
      const std::string name = resolve(*given, category_names(), "category");
      category = static_cast<Status>(std::ranges::find(coverage::kStatuses, name) - std::begin(coverage::kStatuses));
    }
  } catch (const Unknown& unknown) {
    return say(unknown.message), 2;
  }
  if (!args.text("map_id")) return report_export(args, skill, category);
  if (category) {
    say("--show-category describes the export-wide report, so it cannot be combined with --map; drop --map (optionally with --rules-from MAP)");
    return 2;
  }
  return report_map(args, skill);
}

}  // namespace

void add_training(Parser& root) {
  Parser& parser = root.command(
      "training", "what can train each skill, and what priced it",
      "With no --map: every primary training method in the export, counted by what priced it, against a state holding every rollable chunk. "
      "With --map: the best method for each skill on that map, or every method for one SKILL.");
  std::string statuses;
  for (const char* name : coverage::kStatuses) (statuses += statuses.empty() ? "" : ", ") += name;
  parser.positional("skill", "drill into one skill").shown("SKILL");
  parser.option("--limit", "cap the methods listed for SKILL").of(argparse::Type::Int);
  parser.option("--show-category", "list the methods of one status - " + statuses +
                                       ". With SKILL, that skill's; without, every skill's, grouped. Export-wide report only, so not with --map")
      .shown("STATUS");
  parser.option("--map", "map id; omitted, the report is about the export rather than a map").to("map_id");
  parser.option("--rules-from", "with no --map: borrow this cached map's rules for the export-wide report. A rule is a player's choice and the "
                                "export has no permissive defaults")
      .shown("MAP");
  add_derivation(parser);
  parser.func = training;
  parser.infer_map = false;
}

}  // namespace chunksim::cli
