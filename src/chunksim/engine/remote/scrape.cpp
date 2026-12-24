// The sixteen stages that build the estimator's scraped layer.
//
// **The export carries no durations, rates or XP figures at all**, so every hour
// `chunksim estimate` spends comes from `heuristics/overrides.json`, a default in
// `heuristics.py`, or this. It reads the OSRS wiki (quest pages, the money-making
// guides, each slayer master's assignment table, the superiors page) and one
// published Google Sheet, and hands the lot to `heuristics.build_config`.
//
// **It lives here rather than in `cli.py` because both apps run it**, which is
// `batch.save_unlock`'s reasoning applied again: `chunksim heuristics` and the GUI's
// *Refresh Rates* must produce the same file, and two copies of a sixteen-step
// sequence would not stay the same for long.
//
// `api.py` still owns every socket and `heuristics.py` every judgement about what
// a number means; this is only the order they go in, and the reporting of what
// came back. Nothing here decides a rate.
//
// **A missing piece is reported, not fatal.** The slayer sheet is a third-party
// document and the wiki can rate-limit; losing either costs part of the estimate
// rather than the scrape, and `SectionCoverage` is how a caller says so instead
// of writing a config that silently prices something at zero.
#include "remote/pages.hpp"

#include <algorithm>
#include <unordered_set>

#include "costing/recipe_rates.hpp"
#include "model/pycompat.hpp"

namespace chunksim::scrape {
std::size_t Result::count(std::string_view name) const {
  const auto found = std::ranges::find(counts, name, &Counts::value_type::first);
  return found == counts.end() ? 0 : found->second;
}
std::string Result::summary() const {
  std::size_t found = 0, asked = 0;
  for (const auto& [_, pages] : sources) {
    found += pages.first;
    asked += pages.second;
  }
  std::string out = std::to_string(found) + "/" + std::to_string(asked) + " pages";
  for (const auto& [section, priced] : coverage) {
    if (section == "quests") out += ", " + std::to_string(priced.first) + " quests";
    if (section == "monsters") out += ", " + std::to_string(priced.first) + " monster rates";
  }
  return out + (sheet_error.empty() ? "" : " (no slayer sheet)");
}

// Read every source the estimator's scraped layer comes from.
//
// Sixteen stages and a few seconds. **Stages are not requests**: titles are
// asked for `api.WIKI_TITLES_PER_REQUEST` at a time, so the quest stage alone
// is 5 and the money-making guides at least 11 - counted from the real
// export and the stored scrape, the floor is 31, and the two paginated
// listings and the shop table push the real figure past it. `progress` is
// called with a human sentence before each stage, so a caller has something
// to print or draw; it is optional and nothing here depends on it.
Result scrape(const ChunkInfo& info, Arena& arena, double timeout, const Progress& say) {
  const auto fetch = [timeout](const std::vector<std::string>& titles) { return api::fetch_wiki_pages(titles, timeout); };
  const auto fetch_one = [&fetch](std::string_view title) { return api::page(fetch({std::string(title)}), title); };
  Findings found;
  const std::vector<std::string> quests = quest_names(info);
  say("quest pages (0/" + std::to_string(quests.size()) + ")");
  found.quest_pages = fetch(quests);

  say("money-making guides");
  std::vector<std::string> titles = api::fetch_wiki_page_titles(wiki::kMmgPrefix, timeout);
  std::erase(titles, wiki::kMmgPrefix);
  for (const auto& [title, page] : fetch(titles))
    if (auto rates = wiki::mmg_rates(page)) found.guides.emplace_back(str(title), std::move(*rates));

  std::vector<std::string> masters;
  for (const auto& [master, _] : mapping(info.data(), "slayerMasterTasks")) masters.push_back(str(master));
  std::ranges::sort(masters);
  say("slayer assignments (" + std::to_string(masters.size()) + " masters)");
  const auto subpage = [](const std::string& master) { return master + "/" + std::string(wiki::kAssignmentsPage); };
  std::vector<std::string> asked;
  for (const std::string& master : masters) asked.push_back(subpage(master));
  asked.insert(asked.end(), masters.begin(), masters.end());
  const Pages pages = fetch(asked);
  std::size_t assignment_rows = 0;
  for (const std::string& master : masters)
    for (const std::string& title : {subpage(master), master})
      if (auto rows = wiki::slayer_assignments(api::page(pages, title)); !rows.empty()) {
        assignment_rows += rows.size();
        found.assignments[master] = std::move(rows);
        break;
      }

  say("superior monsters");
  found.superiors = wiki::superior_pairs(fetch_one(wiki::kSuperiorsPage));

  say("slayer sheet");
  Result out;
  // The one source that is a stranger's spreadsheet. Without it the estimate is poorer, not impossible.
  try {
    found.mob_data = parse_mob_data(api::fetch_text(api::slayer_sheet_url(), api::kDefaultTimeout, "slayer sheet"));
    found.task_lengths = parse_task_lengths(api::fetch_text(api::slayer_sheet_url(api::kTaskLengthsTab), api::kDefaultTimeout, "task lengths"));
  } catch (const api::FetchError& bad) {
    out.sheet_error = bad.what();
  } catch (const SheetFormatError& bad) {
    out.sheet_error = bad.what();
  }
  if (!out.sheet_error.empty()) found.mob_data.clear();

  say("agility and thieving tables");
  const Pages tables = fetch(skill_tables::pages());
  found.tables = skill_tables::parse_pages(tables);
  found.shortcuts = skill_tables::parse_shortcut_details(fetch(skill_tables::shortcut_pages(api::page(tables, skill_tables::kShortcutsPage))));
  found.mark_rate = skill_tables::parse_mark_rate(api::page(tables, skill_tables::kRooftopPage));
  const std::string& thieving = api::page(tables, skill_tables::kThievingPage);
  const auto pockets = skill_tables::pickpocket_pages(thieving);
  found.pickpockets = skill_tables::parse_pickpocket_curves(thieving, fetch(pockets));

  say("farming crops");
  found.crops = farming_page::parse_crops(fetch_one(farming_page::kCropsPage));

  say("bones and altars");
  found.bones = prayer_pages::parse_bones(fetch(api::fetch_wiki_transclusions(prayer_pages::kBoneTemplate, timeout)));
  found.altars = prayer_pages::parse_altars(fetch(prayer_pages::altar_pages()));

  say("monster hitpoints and spell xp");
  found.monster_stats = combat_pages::parse_monster_stats(api::fetch_bucket(combat_pages::monster_query(), timeout).rows);
  found.spells = combat_pages::parse_attack_spells(fetch(combat_pages::spellbook_pages()));
  const api::Rows spell_rows = api::fetch_bucket(combat_pages::spell_query(), timeout);
  std::vector<std::string> spell_pages;
  for (const Dict* row : spell_rows.rows)
    if (const Value* name = get(*row, "page_name"); name != nullptr && name->is_str()) spell_pages.push_back(str(name->s));
  found.spell_costs = combat_pages::parse_spell_costs(spell_rows.rows, fetch(spell_pages));

  say("shop prices");
  std::vector<api::Rows> held;
  BucketRows lines;
  for (std::size_t last = stores::kPageSize; last >= stores::kPageSize;) {
    api::Rows page = api::fetch_bucket(stores::store_query(lines.size()), timeout);
    last = page.rows.size();
    lines.insert(lines.end(), page.rows.begin(), page.rows.end());
    held.push_back(std::move(page));
  }
  found.shop_prices = stores::parse_storelines(lines);
  found.conversion_fees = stores::parse_conversion_fees(fetch_one(stores::kSawmillPage));

  out.config = build_config(info, found, arena);
  const auto priced = [&out](std::string_view section) { return mapping(*out.config, section).size(); };
  out.coverage = {{"quests", {priced("quests"), quests.size()}},
                  {"monsters", {priced("monsters"), mapping(info.data(), "drops").size()}},
                  {"training", {priced("training"), primary_training_tasks(info).size()}}};
  out.sources = {{"quest pages", {found.quest_pages.size(), quests.size()}},
                 {"money guides", {found.guides.size(), titles.size()}},
                 {"assignment pages", {found.assignments.size(), masters.size()}},
                 {"skill tables", {tables.size(), skill_tables::pages().size()}},
                 {"pickpocket charts", {found.pickpockets.size(), pockets.size()}}};
  out.counts = {{"assignment rows", assignment_rows}, {"superiors", found.superiors.size()}, {"slayer tasks", found.mob_data.size()}, {"task lengths", found.task_lengths.size()}};
  for (const auto& [kind, rows] : found.tables) out.counts.emplace_back(kind + " rows", rows.size());
  std::size_t prices = 0;
  for (const auto& [_, items] : found.shop_prices) prices += items.size();
  out.counts.insert(out.counts.end(), {{"monster hitpoints", found.monster_stats.size()}, {"shop prices", prices}, {"conversion fees", found.conversion_fees.size()},
                                       {"farming crops", found.crops.size()}, {"bones", found.bones.size()}, {"altars", found.altars.size()},
                                       {"attack spells", found.spells.size()}, {"spell costs", found.spell_costs.size()}});
  return out;
}

// One Bucket query per skill: experience and tick cost per action.
//
// A dozen requests, and unlike the money-making guides these are *facts about
// the game* rather than somebody's estimate of a rate - which is why they get
// their own blob and their own refresh, and why a method priced from them
// needs no join at all.
//
// **And two more requests for the recipes that pay nothing.** `{{Recipe}}`
// files a recipe under a skill only where it awards experience, so a
// per-skill sweep cannot see the assembly moves in the middle of a chain -
// and the item walk needs them, or the chain behind them has no route. See
// `recipes.parse_unskilled`; the paging is the Bucket's 5,000-row cap.
//
// The skills the wiki's `recipe` table actually describes, measured live:
// Construction 929 rows, Crafting 696, Cooking 536, Smithing 415, Herblore 399,
// Fletching 255, Magic 223, Runecraft 189, Farming 138, Prayer 32, Firemaking
// 32, Fishing 18. **Agility and Thieving have none at all** and Mining has two
// - a rooftop course is not a recipe, which is why gathering and movement
// skills need a different model rather than a wider query here.
const Dict* scrape_recipes(Arena& arena, double timeout) {
  using recipes_page::RecipeRow;
  Dict* out = arena.dict();
  const auto listed = [&arena](const std::vector<RecipeRow>& recipes) {
    List* rows = arena.list();
    for (const RecipeRow& recipe : recipes) rows->push_back(recipes_page::as_dict(recipe, arena));
    return Value::of(rows);
  };
  std::vector<RecipeRow> skilled;
  for (const char* skill : {"Cooking", "Construction", "Crafting", "Farming", "Firemaking", "Fishing", "Fletching", "Herblore", "Magic", "Prayer", "Runecraft", "Smithing", "Woodcutting"}) {
    auto parsed = recipes_page::parse_recipes(api::fetch_bucket(recipes_page::recipe_query(skill), timeout).rows, skill);
    (*out)[intern(skill)] = listed(parsed);
    std::ranges::move(parsed, std::back_inserter(skilled));
  }
  // Every recipe in the table that pays no skill, paged past the row cap.
  //
  // **The whole table has to be swept**, because nothing selects the
  // skill-less rows: `where('uses_skill', ...)` needs a skill to name. Pages
  // stop when one comes back short, which is what says the table has ended
  // rather than the cap having been hit.
  std::vector<RecipeRow> unskilled;
  for (std::size_t offset = 0;; offset += recipes_page::kBucketPage) {
    const api::Rows page = api::fetch_bucket(recipes_page::unskilled_query(offset), timeout);
    std::ranges::move(recipes_page::parse_unskilled(page.rows), std::back_inserter(unskilled));
    if (page.rows.size() < recipes_page::kBucketPage) break;
  }
  (*out)[intern(recipes_page::kUnskilled)] = listed(recipes_page::reachable_unskilled(skilled, unskilled));
  return out;
}

// Per skill, `(recipes with a tick cost, recipes)`.
//
// The tick cost is the half that turns experience into a *rate*, so a skill
// with recipes and no ticks is covered on paper and not in practice.
Tally recipe_coverage(const Dict& recipes) {
  Tally out;
  for (const auto& [skill, rows] : recipes)
    if (rows.as_list() != nullptr)
      out.push_back({str(skill), {static_cast<std::size_t>(std::ranges::count_if(*rows.list, [](const Value& row) {
                                    const Value* ticks = row.as_dict() == nullptr ? nullptr : get(*row.dict, "ticks");
                                    return ticks != nullptr && ticks->truthy();
                                  })), rows.list->size()}});
  return out;
}

std::vector<std::string> unjoined_outputs(const ChunkInfo& info, const costing::Recipes& recipes) {
  std::set<std::string> wanted;
  for (const auto& [skill, rows] : recipes) {
    std::unordered_set<std::string> by_output;
    for (const costing::RecipeRow& row : rows) by_output.insert(py::lower(str(row.output)));
    for (const auto& [task, raw] : mapping(mapping(info.data(), "challenges"), skill)) {
      if (raw.as_dict() == nullptr) continue;
      const Challenge* challenge = info.challenge(skill, task);
      const Value* primary = get(*raw.dict, "Primary");
      if (challenge == nullptr || primary == nullptr || !primary->is_true()) continue;
      if (std::ranges::any_of(costing::join_keys(*challenge, str(skill)), [&](const std::string& key) { return by_output.contains(py::lower(key)); })) continue;
      for (const char* field : {"Output", "Output Object"})
        if (const Value* made = get(*raw.dict, field); made != nullptr && made->is_str())
          if (const std::string_view name = py::strip(str(made->s)); !name.empty()) wanted.emplace(name);
      const std::string_view name = str(task);
      const std::size_t open = name.find("~|"), close = name.rfind("|~");
      if (open == std::string_view::npos || close == std::string_view::npos || close < open + 2) continue;
      std::string_view span = name.substr(open + 2, close - open - 2);
      span = py::strip(span.substr(0, span.find('#')));
      if (span.empty()) continue;
      std::string titled(span);
      if (titled[0] >= 'a' && titled[0] <= 'z') titled[0] = static_cast<char>(titled[0] - 32);
      wanted.insert(std::move(titled));
    }
  }
  return {wanted.begin(), wanted.end()};
}

}  // namespace chunksim::scrape
