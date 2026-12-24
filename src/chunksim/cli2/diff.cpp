#include <algorithm>
#include "cli2/families.hpp"
#include "cli2/render.hpp"

// `chunksim diff`: two cached maps against each other, both directions.
//
// The one subcommand taking two maps, so it is the one without a default for them.
namespace chunksim::cli {
namespace {

std::string branch_names() {
  std::string out;
  for (const std::string_view name : kDeltaBranches) (out += out.empty() ? "" : ", ") += name;
  return out;
}

using Lines = std::vector<std::string>;

Lines lines_of(const BranchDelta& branch, bool strip = false) {
  std::vector<Sym> names;
  for (const auto& [name, _] : branch.added) names.push_back(name);
  Lines out;
  const auto add = [&](const std::vector<Sym>& held, const char* sign) {
    Lines shown;
    for (const Sym name : held) shown.push_back(strip ? plain(name) : str(name));
    std::ranges::sort(shown);
    for (const std::string& name : shown) out.push_back(sign + name);
  };
  add(names, "+ ");
  add(branch.removed, "- ");
  return out;
}

void add_nested(Lines& out, const Deltas& branches, bool strip = false) {
  for (const auto& [key, branch] : branches) {
    out.push_back(str(key));
    for (const std::string& line : lines_of(branch, strip)) out.push_back("  " + line);
  }
}

void print_branch(const StateDelta& delta, std::string_view branch, Limit limit) {
  Lines lines;
  if (branch == "chunks") lines = lines_of(delta.chunks);
  else if (branch == "sections") add_nested(lines, delta.sections);
  else if (branch == "tasks") add_nested(lines, delta.tasks, true);
  else if (branch == "sources") add_nested(lines, delta.sources);
  else if (branch == "bis") {
    for (const auto& [key, change] : delta.bis_picks)
      lines.push_back(py::ljust(str(key), 24) + " " + name_or_none(change.first) + " -> " + name_or_none(change.second));
    add_nested(lines, delta.bis_tasks, true);
  } else if (branch == "skills") {
    for (const auto& [skill, change] : delta.skills) {
      lines.push_back(str(skill));
      if (change.active) lines.push_back("  goal " + name_or_none(change.active->first) + " -> " + name_or_none(change.active->second));
      for (const std::string& line : lines_of(change.obsolete, true)) lines.push_back("  obsolete " + line);
      for (const std::string& line : lines_of(change.completed, true)) lines.push_back("  completed " + line);
    }
  } else if (branch == "other") {
    for (const auto& [category, branches] : delta.other) {
      lines.emplace_back(display_name(str(category)));
      for (const auto& [name, changed] : branches)
        for (const std::string& line : lines_of(changed, true)) lines.push_back("  " + str(name) + " " + line);
    }
  }
  print_capped(lines, limit);
}

int diff(Namespace& args) {
  const auto branch = args.text("branch");
  if (branch && !std::ranges::contains(kDeltaBranches, *branch))
    return error("unknown branch " + py::repr(std::string_view(*branch)) + " (expected one of " + branch_names() + ")");
  const std::string first = args.required("map1"), second = args.required("map2");
  const Loaded before = load_state(args, first);
  const Loaded after = load_state(args, second, &before.world);
  const auto [was, now] = derived_of(before.state(), before.unlocked(), after.state(), after.unlocked());
  const StateDelta delta = compare(was, now, before.unlocked(), after.unlocked(),
                                   first, second, branch ? std::vector{*branch} : std::vector<std::string>());
  if (!json_only(args)) {
    say("map1         " + delta.before_map);
    say("map2         " + delta.after_map);
    for (const auto& [name, counts] : delta.counts())
      if (!branch || *branch == name)
        say(py::ljust(std::string(name), 12) + " +" + std::to_string(counts.first) + " -" + std::to_string(counts.second));
    if (!delta.bis_picks.empty()) say("bis picks    " + std::to_string(delta.bis_picks.size()) + " changed");
    const auto goals = std::ranges::count_if(delta.skills, [](const auto& entry) { return entry.second.active.has_value(); });
    if (goals > 0) say("skill goals  " + std::to_string(goals) + " changed");
    if (branch) print_branch(delta, *branch, args.integer("limit"));
  }
  if (const auto path = args.text("export_json")) {
    Arena arena;
    emit_json(as_dict(delta, arena), *path);
  }
  return 0;
}

}  // namespace

void add_diff(Parser& root) {
  Parser& parser = root.command("diff", "compare two cached maps: what the second has that the first doesn't, and back");
  parser.option("--map1", "the map to compare from").shown("MAPID").must();
  parser.option("--map2", "the map to compare to").shown("MAPID").must();
  parser.positional("branch", "list one branch's names in full, one of: " + branch_names()).shown("BRANCH");
  parser.option("--limit", "cap the lines printed for BRANCH").of(argparse::Type::Int);
  add_derivation(parser);
  parser.func = diff;
}

}  // namespace chunksim::cli
