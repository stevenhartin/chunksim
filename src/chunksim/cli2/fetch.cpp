#include <filesystem>
#include <unordered_set>

#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "costing/inputs.hpp"
#include "remote/pages.hpp"

// The commands that go to the network: `fetch`, `chunkinfo`, and the three that rebuild the
// checked-in reference data.
namespace chunksim::cli {
namespace {

using argparse::Type;

std::string bytes(const std::filesystem::path& path) { return comma(std::filesystem::file_size(path)) + " bytes"; }
std::string wrote(const std::filesystem::path& path) { return "wrote " + path.string() + " (" + bytes(path) + ")"; }
std::string left(std::string text, std::size_t width) { return py::ljust(std::move(text), width); }
std::string right(std::size_t count, std::size_t width) { return py::rjust(std::to_string(count), width); }
std::string percent(std::size_t part, std::size_t whole) {
  return py::fixed(static_cast<double>(part) / static_cast<double>(whole) * 100.0, 0) + "%";
}
void progress(const std::string& step) {
  say("  " + step);
  std::fflush(stdout);
}

int fetch(Namespace& args) {
  const std::string map_id = args.required("map_id");
  const cache::Document data = api::fetch_map(map_id, args.number("timeout"));
  const auto path = cache::write_cache(map_id, *data);
  say("fetched map " + py::repr(std::string_view(map_id)) + " -> " + path.string() + " (" + bytes(path) + ")");
  return 0;
}

int chunkinfo(Namespace& args) {
  const auto store = [](const char* what, const char* blob, const cache::Document& data, const char* url) {
    const auto path = cache::write_blob(blob, *data, url);
    say(std::string("fetched ") + what + " -> " + path.string() + " (" + bytes(path) + ")");
  };
  store("chunkinfo", cache::kChunkinfoBlob, api::fetch_chunkinfo(args.number("timeout")), api::kChunkinfoUrl);
  store("tasks map", cache::kTasksMapBlob, api::fetch_tasks_map(args.number("timeout")), api::kTasksMapUrl);
  return 0;
}

std::shared_ptr<const ChunkInfo> read_export(const Namespace& args) {
  const cache::Document data = cache::read_chunkinfo(chunkinfo_option(args));
  return std::make_shared<ChunkInfo>(data.arena, data.data);
}

int heuristics(Namespace& args) {
  const double timeout = args.number("timeout");
  const auto info = read_export(args);
  Arena arena;
  const scrape::Result found = scrape::scrape(*info, arena, timeout, progress);
  if (!found.sheet_error.empty()) std::fprintf(stderr, "slayer sheet     unavailable (%s)\n", found.sheet_error.c_str());
  const auto path = cache::write_blob(cache::kWikiRatesBlob, *found.config, api::kWikiApiUrl);
  const auto courier = courier_page::build_tables(timeout);
  const auto courier_path = cache::write_blob(cache::kCourierBlob, *courier.as_dict(arena).dict, api::kWikiApiUrl);
  const auto bounty = bounty_page::build_tables(timeout);
  const auto bounty_path = cache::write_blob(cache::kBountyBlob, *bounty.as_dict(arena).dict, api::kWikiApiUrl);

  for (const auto& [source, pages] : found.sources) say(left(source, 16) + " " + std::to_string(pages.first) + "/" + std::to_string(pages.second));
  say(left("slayer sheet", 16) + " " + std::to_string(found.count("slayer tasks")) + " tasks, " + std::to_string(found.count("task lengths")) + " with lengths");
  say(left("superiors", 16) + " " + std::to_string(found.count("superiors")));
  say();
  for (const auto& [section, priced] : found.coverage)
    say(left(section, 9) + " " + right(priced.first, 5) + "/" + left(std::to_string(priced.second), 5) + " (" +
        (priced.second != 0 ? percent(priced.first, priced.second) + " from the wiki" : "nothing to price") + ")");
  // A correction the scrape now disagrees with is worth reading again: one of the two moved.
  for (const std::string& line : scrape::disagreements(*found.config, *cache::read_overrides())) say("  overridden: " + line);
  say(left("courier", 16) + " " + std::to_string(courier.tasks.size()) + " tasks, " + std::to_string(courier.ledgers.size()) + " ports (" +
      std::to_string(courier.boards.size()) + " with a board)");
  say(left("bounty", 16) + " " + std::to_string(bounty.tasks.size()) + " tasks, " + std::to_string(bounty.hitpoints.size()) + " monsters with health");
  say("\n" + wrote(path));
  say(wrote(courier_path));
  say(wrote(bounty_path));
  return 0;
}

int recipes(Namespace& args) {
  const double timeout = args.number("timeout");
  Arena arena;
  const Dict& found = *scrape::scrape_recipes(arena, timeout);
  const auto path = cache::write_blob(cache::kRecipesBlob, found, api::kWikiApiUrl);

  // The wiki's renames, which only an export can say are wanted.
  std::string renames;
  std::shared_ptr<const ChunkInfo> info;
  try {
    info = read_export(args);
  } catch (const cache::Miss&) {
    renames = "no export: skipped the rename check (run: chunksim chunkinfo)";
  }
  if (info != nullptr) {
    const costing::Recipes by_skill = costing::recipes_from(found);
    std::unordered_set<std::string> known;
    for (const auto& [_, rows] : by_skill)
      for (const costing::RecipeRow& row : rows) known.insert(py::lower(str(row.output)));
    Dict* aliases = arena.dict();
    for (const auto& [source, target] : api::fetch_wiki_redirects(scrape::unjoined_outputs(*info, by_skill), timeout))
      if (known.contains(py::lower(str(target)))) (*aliases)[source] = chunksim::Value::string(target);
    const auto alias_path = cache::write_blob(cache::kAliasesBlob, *aliases, api::kWikiApiUrl);
    renames = "wrote " + alias_path.string() + " (" + std::to_string(aliases->size()) + " renamed item(s))";
  }

  Tally coverage = scrape::recipe_coverage(found);
  std::ranges::sort(coverage);
  std::size_t rows = 0, ticked = 0;
  for (const auto& [skill, counts] : coverage) {
    say(left(skill, 14) + " " + right(counts.second, 5) + " recipes  (" + (counts.second != 0 ? percent(counts.first, counts.second) + " timed" : "none") + ")");
    ticked += counts.first;
    rows += counts.second;
  }
  say("\n" + left("total", 14) + " " + right(rows, 5) + " recipes, " + std::to_string(ticked) + " with a tick cost");
  say(wrote(path));
  say(renames);
  return 0;
}

int gather_tables(Namespace& args) {
  Arena arena;
  const auto tables = gathering_pages::build_tables(arena, args.number("timeout"), progress);
  const auto root = args.text("root");
  const auto path = cache::write_gathering(*tables.data, api::kWikiApiUrl, root ? cache::Root(*root) : cache::Root{});
  say();
  for (const auto& [source, pages] : tables.sources)
    say(left(source, 20) + " " + right(pages.first, 5) + "/" + std::to_string(pages.second) + (pages.second != 0 ? " (" + percent(pages.first, pages.second) + ")" : ""));
  for (const auto& [name, count] : tables.counts) say(left(name, 20) + " " + right(count, 5));
  say("\n" + left("curve series", 20) + " " + right(tables.curves, 5) + " across " + std::to_string(tables.curve_pages) + " pages");
  say(left("calculator rows", 20) + " " + right(tables.actions, 5) + " across " + std::to_string(tables.action_skills) + " skills");
  say("\n" + wrote(path));
  say("this file is checked in - commit it with the change that needed it");
  return 0;
}

void add_timeout(Parser& parser) {
  parser.option("--timeout", "request timeout in seconds (default: 30.0)").of(Type::Float).or_else(api::kDefaultTimeout);
}

}  // namespace

void add_fetch(Parser& root) {
  Parser& command = root.command("fetch", "download map state and cache it locally");
  command.option("--map", "map id to download (the `?<id>` part of your chunk-picker URL)").to("map_id").must();
  add_timeout(command);
  command.func = fetch;
}

void add_reference(Parser& root) {
  Parser& reference = root.command("chunkinfo", "download upstream's chunk/challenge reference data and cache it");
  add_timeout(reference);
  reference.func = chunkinfo;
  Parser& rates = root.command("heuristics", "download the wiki/spreadsheet rates the estimator spends");
  add_timeout(rates);
  add_chunkinfo(rates);
  rates.func = heuristics;
  Parser& costs = root.command("recipes", "download per-action experience and tick costs from the wiki");
  add_timeout(costs);
  add_chunkinfo(costs);
  costs.func = recipes;
  Parser& gather = root.command("gather-tables", "developer: rebuild src/chunksim/heuristics/gathering.json from the wiki");
  gather.option("--timeout", "seconds to wait on each request (default 30)").of(Type::Float).or_else(api::kDefaultTimeout);
  gather.option("--root", "write into this tree instead of the checkout (tests and dry runs)");
  gather.func = gather_tables;
}

}  // namespace chunksim::cli
