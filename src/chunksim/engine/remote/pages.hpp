#pragma once
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "costing/heuristics.hpp"
#include "costing/item_walk.hpp"
#include "model/build.hpp"
#include "remote/api.hpp"

// What reads each page, one namespace per kind of page. Every one is pure: text
// or rows in, records out, and what each makes of its page is said in its source.
namespace chunksim {

using api::Pages;
using BucketRows = std::vector<const Dict*>;
// How a builder asks for wikitext: `api::fetch_wiki_pages` outside a test. A
// parser that is handed its fetching cannot open a socket.
using FetchPages = std::function<Pages(const std::vector<std::string>& titles)>;
using ListTransclusions = std::function<std::vector<std::string>(const std::string& name)>;

namespace wikitable {
using Cells = std::vector<std::string>;
std::vector<std::string> split_cells(std::string_view row);
std::vector<std::string_view> tables(std::string_view text);
// The tables whose header row carries every needle, whatever its case.
using Needles = std::vector<std::string_view>;
std::vector<std::string_view> tables_with(std::string_view text, const Needles& needles);
std::string_view table_with(std::string_view text, const Needles& needles);
std::vector<Cells> rows(std::string_view table);
bool is_header(const Cells& cells);  // a `!` row, which `rows` returns with the rest
std::size_t common_width(const std::vector<Cells>& body);  // the commonest number of cells
// A Bucket numeric, which arrives as a string and may be empty.
std::optional<double> number(std::string_view cell);
std::vector<std::string> names_in(std::string_view cell);
std::string name_in(std::string_view cell);
std::vector<std::string> header_columns(std::string_view table, std::optional<std::size_t> width = {});
std::optional<std::size_t> column_index(std::string_view table, const Needles& needles,
                                        std::optional<std::size_t> width = {});
}  // namespace wikitable

namespace wiki {
// Every money-making guide is a subpage of this, which is how they are
// enumerated - there is no category or Cargo table to query.
inline constexpr std::string_view kMmgPrefix = "Money making guide/";
// A slayer master's assignment table is on this subpage, not on the master's
// own page, which only links to it.
inline constexpr std::string_view kAssignmentsPage = "Slayer assignments";
// The one page listing every superior slayer monster against the ordinary
// one it replaces. The export knows nothing about them.
inline constexpr std::string_view kSuperiorsPage = "Superior slayer monster";

// One money-making guide's rates.
//
// `experience` is XP *per unit* keyed by skill, not per hour - it is the
// `Experience{N}num` value as written, and only becomes a rate once
// multiplied by `kph`. Keeping them separate here means a guide with a
// `kph` and no experience (a pure boss drop) and one with both (a skilling
// activity) parse through the same path.
//
// **`kph` is not always kills.** The template counts whatever the guide is
// about, and `kph name` relabels the column when it is not kills - see
// `counts_kills`.
struct MmgRates {
  std::string activity;
  std::optional<double> kph;
  OMap<double> experience;  // by skill
  // The `kph name` override as written, or `""` when the guide leaves the
  // column with its default name of `Kills per hour`.
  std::string kph_name;
  // Skills whose `Experience{N}num` is **already per hour**, flagged by the
  // template's `Experience{N}isph`. Ten guide-skill pairs across the 1,111
  // guides, and one of them mattered a great deal: Subduing Tempoross
  // states 62,000 Fishing xp per hour, which multiplied by its 60 permits
  // an hour came out as 3,720,000.
  std::set<Sym> per_hour;
  // `{skill: level}` from the guide's own `|Skill = * {{SCP|Ranged|75+}}
  // recommended` bullets - both `required` and `recommended` rows, since a
  // guide's `kph` describes the gear the whole list implies, not only the
  // hard floor. Read by `costing/oracle.py`'s gear harness, which prices
  // this guide's own `kph` claim at the levels it states rather than at a
  // map's.
  OMap<int> skill_levels;
  // Every `[[wiki link]]` inside the guide's `|Item =` bullets, in the
  // order the page lists them. **Not filtered to real equipment here** -
  // the field mixes gear (`[[Twisted bow]]`), vague prose
  // (`[[Ranged armour]]`) and things that are not equipment at all
  // (`[[Rada's blessing|Rada's blessing 3 or 4]]`, a teleport), and sorting
  // that out needs the equipment table this module does not have. A reader
  // keeps whichever names resolve against `ChunkInfo.equipment` and drops
  // the rest - see `costing/oracle.gear_from_guide`.
  //
  // `Input{N}` names, unindexed - the consumables one kill spends, exactly
  // as the guide spells them (`Divine ranging potion(4)`, dose and all).
  // **The spelling matters and is preserved rather than normalised**:
  // `codeItems.boostItems` keys its potions the same dosed way, so a guide
  // naming `Divine ranging potion(4)` is already the string `combat_boost`
  // needs, with nothing to translate.
  std::vector<std::string> gear_links, inputs;
  // Whether `kph` is a rate of *killing something*.
  //
  // **The template serves every kind of money maker, and `kph` counts
  // whatever the guide is about** - berries picked, pockets picked, horns
  // ground. A guide relabels the column with `kph name` when it is not
  // kills, so the absence of that parameter is the wiki's own statement
  // that the number is a kill rate.
  //
  // Measured over the 97 guides that were reaching monster names: all 82
  // without a `kph name` are titled `Killing ...` or `Looting ...`, and no
  // guide with a different verb omits it. The parameter is also *better*
  // than the title, which is why it is what this reads - `Killing cows and
  // tanning cowhide` counts `Leather made per hour` and `Looting ogre
  // coffins` counts `Coffins per hour`, and both would pass a title test.
  bool counts_kills() const;
};
// One row of a slayer master's assignment table.
struct Assignment {
  std::string task;
  int weight = 0, low = 0, high = 0;
  double mean_count() const { return (low + high) / 2.0; }
};
std::string strip_comments(std::string_view text);
std::string strip_links(std::string_view text);
std::optional<double> parse_number(std::string_view raw);
std::optional<double> evaluate(std::string_view expression);
std::optional<double> parse_amount(std::string_view raw);
std::map<std::string, std::string, std::less<>> template_params(std::string_view text, std::string_view name);
std::string quest_length(std::string_view text);  // empty where the page does not say
std::string quest_difficulty(std::string_view text);
std::optional<double> monster_slayer_xp(std::string_view text);
std::optional<MmgRates> mmg_rates(std::string_view text);
std::vector<std::pair<std::string, std::string>> superior_pairs(std::string_view text);
std::vector<Assignment> slayer_assignments(std::string_view text);
std::optional<std::string> map_tile_version(std::string_view raw);
}  // namespace wiki

namespace skillcalc {
// One row of one skill calculator: an action, its level, and what it pays.
//
// `kind` is the module's own `type` field. It is not normalised here -
// whatever the wiki groups by is what a caller joins on, and inventing a
// tidier vocabulary would put a modelling decision in a parser.
struct CalcRow {
  std::string name;
  int level = 1;
  double experience = 0;
  std::string kind;
  bool members = true;
  std::vector<std::pair<std::string, double>> materials;
  Value as_dict(Arena& arena) const;
};
const std::vector<std::string>& skills();
std::string page_of(std::string_view skill);
std::vector<std::string_view> entries(std::string_view text);
// The `|key = value` pairs of one template invocation.
std::map<std::string, std::string, std::less<>> fields(std::string_view entry);
std::vector<CalcRow> parse_rows(std::string_view text);
}  // namespace skillcalc

namespace farming_page {
inline constexpr std::string_view kCropsPage = "Module:Skill calc/Farming";
std::vector<costing::Crop> parse_crops(std::string_view text);
}  // namespace farming_page

namespace prayer_pages {
// The template every remains page invokes, and the list this module is built
// from. 193 pages transclude it; 41 of the 195 invocations are bones.
inline constexpr std::string_view kBoneTemplate = "Template:Prayer info";
const std::vector<std::string>& altar_pages();
std::vector<costing::Bone> parse_bones(const Pages& pages);
std::vector<costing::Altar> parse_altars(const Pages& pages);
}  // namespace prayer_pages

namespace combat_pages {
// What one cast consumes, what it pays, and how long it takes.
//
// `ticks` is `None` when the page states no speed, which a caller must treat
// as "cannot compute a rate from this" rather than as zero - the same rule
// `remote/recipes.Recipe` states for the same reason.
struct SpellCost {
  double experience = 0;
  OMap<int> items;
  // What kind of spell the infobox calls it: `Combat`, `Utility` or
  // `Teleport`. **Upstream's own classification of what a cast is aimed
  // at**, and the thing that decides whether the speed below is the whole
  // cost of a cast or only the visible part of it - see `costing/spells.py`.
  std::string kind;
  std::optional<double> ticks;
};
const std::vector<std::string>& spellbook_pages();
std::string monster_query();
std::string spell_query();
OMap<costing::MonsterStats> parse_monster_stats(const BucketRows& rows);
std::vector<costing::AttackSpell> parse_attack_spells(const Pages& pages);
OMap<int> parse_cost(std::string_view cost);
std::optional<double> parse_cadence(std::string_view text);
OMap<SpellCost> parse_spell_costs(const BucketRows& rows, const Pages& pages);
}  // namespace combat_pages

namespace stores {
// How many rows one Bucket query will return, whatever `limit` asks for.
inline constexpr std::size_t kPageSize = 5000;
// The page listing what a sawmill charges to turn a log into a plank.
// **Upstream models the conversion and not its fee** - all seven
// `Process <X> logs` challenges list only the logs - so a mahogany plank came
// out costing exactly one mahogany log and nothing else. The wiki keeps the
// prices in a plain table on the operator's page rather than as store stock,
// which is why this is a page parse and not another `storeline` query.
inline constexpr std::string_view kSawmillPage = "Sawmill operator";
std::string store_query(std::size_t offset);
OMap<costing::ShopPrice> parse_conversion_fees(std::string_view text);
OMap<OMap<costing::ShopPrice>> parse_storelines(const BucketRows& rows);
}  // namespace stores

namespace recipes_page {
// The corpus key for a recipe that pays **no skill at all**.
//
// Not a skill and deliberately not spellable as one, because everything that
// reads the corpus by skill has to be inert for these: `computed_rates` looks
// challenges up under the key and finds none, `challenge_experience` walks the
// valid set per skill and never asks, and `estimate._setup` flattens every
// skill's rows into one `by_output` and so picks them up without being told.
inline constexpr std::string_view kUnskilled = "Unskilled";
// What one Bucket page returns at most, measured: `limit(6000)` yields 5,000
// exactly where `limit(4000)` yields 4,000, so this is a server cap rather
// than the table's size. The table is 7,646 rows, so the unskilled sweep
// pages with `offset`.
inline constexpr std::size_t kBucketPage = 5000;
using costing::RecipeRow;
std::string recipe_query(std::string_view skill);
std::string unskilled_query(std::size_t offset);
std::vector<RecipeRow> parse_recipes(const BucketRows& rows, std::string_view skill);
std::vector<RecipeRow> parse_unskilled(const BucketRows& rows);
std::vector<RecipeRow> reachable_unskilled(const std::vector<RecipeRow>& skilled, const std::vector<RecipeRow>& unskilled);
Value as_dict(const RecipeRow& recipe, Arena& arena);
}  // namespace recipes_page

namespace courier_page {
struct Task {
  int level = 0, experience = 0;
  // One row of the wiki's table.
  //
  // The "ABA" shape: the board is the destination, not the cargo.
  //
  // The wiki's own rule is that experience follows the distance the *task*
  // spans, so a delivery whose cargo is somewhere else pays for the round
  // trip while costing one leg of sailing - "tasks where the noticeboard
  // and the cargo are in different locations will offer more experience per
  // hour". Measured over the table it is exactly a factor of two.
  std::string notice_board, cargo, destination;
  int crates = 1;
};
using Places = std::map<std::string, std::pair<int, int>>;
struct CourierTables {
  std::vector<Task> tasks;
  // Every port, including the eight with no notice board.
  //
  // The twenty-three ports that have one.
  Places ledgers, boards;
  Value as_dict(Arena& arena) const;
};
std::vector<Task> parse_tasks(std::string_view text);
Places parse_locations(std::string_view text, std::string_view table);
CourierTables build_tables(const FetchPages& fetch_pages);
CourierTables build_tables(double timeout);
}  // namespace courier_page

namespace bounty_page {
struct Task {
  int level = 0, experience = 0;
  // The drop chance as written, `1/2`, `1/3` or `1/10`.
  std::string notice_board, monster, item;
  int quantity = 0;
  std::string rarity;
};
struct BountyTables {
  std::vector<Task> tasks;
  std::map<std::string, int> hitpoints;
  Value as_dict(Arena& arena) const;
};
std::vector<Task> parse_tasks(std::string_view text);
std::map<std::string, int> parse_hitpoints(std::string_view text);
BountyTables build_tables(const FetchPages& fetch_pages);
BountyTables build_tables(double timeout);
}  // namespace bounty_page

namespace hiscores {
OMap<std::int64_t> parse(const Dict& payload);
std::string account_name(const Dict& payload);
}  // namespace hiscores

namespace skill_tables {
// The four pages this reads. `Shortcuts` and `Stall/Thievable` are dedicated
// transcluded tables; the other two are sections of the skill's own page.
inline constexpr std::string_view kShortcutsPage = "Shortcuts";
// The Thieving skill page, for its `Thievable chests` table - the same shape as
// the stall one and read by the same parser, since a chest is the same
// mechanic: one loot, then a restock.
inline constexpr std::string_view kThievingPage = "Thieving";
// The page whose table carries marks of grace per hour, per course.
inline constexpr std::string_view kRooftopPage = "Rooftop Agility Courses";
inline constexpr std::string_view kStallsPage = "Stall/Thievable";
// Upstream's own category for the three fruits grown inside the Tithe Farm
// minigame, which is what `heuristics._add_tithe` joins on.
inline constexpr std::string_view kTitheCategory = "Tithe Farm";

// One row of one of the four tables, already reduced to what is spent.
//
// `xp_per_hour` is set only where the table publishes one - courses and
// stalls do, shortcuts and pickpockets do not, and inventing a cycle time
// here would put a modelling decision in a parser. `costing/heuristics.py`
// turns `experience` into a rate for those two.
struct SkillRow {
  // The name to join on: an object for a shortcut or stall, an NPC for a
  // pickpocket, a course name for a course.
  std::string name;
  int level = 1;
  double experience = 0;
  std::optional<double> xp_per_hour;
};
// One Agility shortcut, as its own page states it.
//
// **The table on `Shortcuts` is not enough to price one.** It gives a level
// and an experience, but a shortcut can *fail*, and a failure pays a
// different (usually smaller) experience - so the rate depends on a success
// chance the list does not carry. Each shortcut's own page does: an
// `{{Agility info}}` box with `xp` and `failxp`, and, where failure is
// possible at all, a `{{Skilling success chart}}` - the same template
// `remote/gathering.py` reads for fishing and woodcutting.
//
// `low`/`high` are that chart's curve, or `None` where the page publishes
// none. **`None` means the shortcut cannot fail**, which is the reading the
// wiki intends: it charts a shortcut precisely when there is a chance to
// miss. Measured on the live page set, 14 of the 64 experience-paying
// shortcuts have a curve.
struct ShortcutInfo {
  // The page (or page + version) name to join on.
  std::string name;
  int level = 1;
  double experience = 0, fail_experience = 0;
  std::optional<double> low, high;
};
struct PickpocketCurve {
  int level = 1;
  double experience = 0, low = 0, high = 0;
};
using Kinds = std::map<std::string, std::vector<SkillRow>, std::less<>>;

const std::vector<std::string>& pages();
const std::map<std::string, std::string, std::less<>>& shortcut_aliases();
const std::map<std::string, std::string, std::less<>>& course_aliases();
Kinds parse_pages(const Pages& pages);
std::vector<std::string> shortcut_pages(std::string_view text);
std::vector<ShortcutInfo> parse_shortcut_details(const Pages& pages);
std::vector<std::string> pickpocket_pages(std::string_view text);
std::map<std::string, PickpocketCurve> parse_pickpocket_curves(std::string_view text, const Pages& pages);
std::optional<double> parse_mark_rate(std::string_view text);
}  // namespace skill_tables

// Told what step is starting, so a command can print it and the GUI can put
// it in a progress bar. Never told a *rate* - that is `heuristics.py`'s.
using Progress = std::function<void(const std::string&)>;
using Tally = std::vector<std::pair<std::string, std::pair<std::size_t, std::size_t>>>;  // found, asked
using Counts = std::vector<std::pair<std::string, std::size_t>>;

namespace gathering_pages {
// One `low`/`high` pair: the chance of an action succeeding, by level.
//
// `label` is the series' own name. On a single-series chart it is the
// resource (`Iron rocks`); on a multi-series one it is the **tool tier**
// (`Bronze`, `Rune`, `Crystal`), which is what makes an axe's effect on
// woodcutting readable rather than assumed.
//
// `requirement` is the level the series is drawn from and is *not* the
// action's level requirement - the two agree on most rows and the chart is
// not the authority on either, so `costing/gathering.py` takes the level from
// `Module:Skill calc` and uses this only to order the tiers.
struct SuccessCurve {
  std::string label;
  double low = 0, high = 0;
  int requirement = 1;
};
using Chart = std::vector<SuccessCurve>;
std::vector<std::pair<std::string, Chart>> parse_labelled_success_charts(std::string_view text);

// Everything one `chunksim gather-tables` run read, ready to write out.
//
// **The whole point is that this is written once and then shipped**, so it
// carries counts as well as rows: a distributed build reads the JSON and can
// never re-fetch, which makes "how much did the scrape actually reach" a
// question only the file can answer.
struct GatheringTables {
  const Dict* data = &kEmptyDict;  // what is written, owned by the arena it was built in
  // `source -> (came back, asked for)`, so a 404 is visible rather than a
  // quietly shorter table. The same accounting `remote/scrape.py` keeps, and
  // **only for the two stages that have a denominator**: a page either
  // answers or it does not, where "how many pickaxes were on the pickaxe
  // page" is a row count with nothing to be out of.
  Tally sources;
  // Row counts that have no denominator - `remote/scrape.py`'s `counts`.
  Counts counts;
  // Page title -> its success curves. A page with several charts keeps only
  // the first, which is the one about the page's own subject; the others
  // describe a variant or a sub-activity and have no name to join on.
  std::size_t curves = 0, curve_pages = 0, actions = 0, action_skills = 0;
};
GatheringTables build_tables(Arena& arena, const ListTransclusions& list_transclusions, const FetchPages& fetch_pages, const Progress& progress);
GatheringTables build_tables(Arena& arena, double timeout, const Progress& progress);
}  // namespace gathering_pages

namespace scrape {
// The config, and how much of what the export needs it actually found.
//
// Coverage is reported per section because it is the honest measure of how
// much of an estimate is real data and how much is a default waiting to be
// corrected - a total quoted without it is a number with no error bars.
struct Result {
  const Dict* config = &kEmptyDict;  // owned by the arena it was built in
  // `section -> (found, total)`, over what the export has to price. The
  // honest measure of how much of an estimate is real data.
  //
  // `source -> (came back, asked for)`. A page can 404 or be renamed, so
  // "18 requests" and "18 answers" are different numbers and the gap is
  // worth seeing.
  Tally coverage, sources;
  Counts counts;
  std::string sheet_error;
  std::size_t count(std::string_view name) const;
  std::string summary() const;
};
Result scrape(const ChunkInfo& info, Arena& arena, double timeout, const Progress& say);
const Dict* scrape_recipes(Arena& arena, double timeout);
std::vector<std::pair<std::string, std::pair<std::size_t, std::size_t>>> recipe_coverage(const Dict& recipes);  // timed, all
// Outputs a primary method makes that no recipe is filed under: the names worth asking the wiki about.
std::vector<std::string> unjoined_outputs(const ChunkInfo& info, const costing::Recipes& recipes);

struct SheetFormatError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
struct TaskLength {
  double low = 0, high = 0, extended_low = 0, extended_high = 0;
  double mean_count() const { return (low + high) / 2; }
  double extended_count() const { return extended_low <= 0 || extended_high <= 0 ? 0.0 : (extended_low + extended_high) / 2; }
};
struct MobRate {
  double xp_per_kill = 0, kills_per_hour = 0;
};
using MobData = std::vector<std::pair<std::string, MobRate>>;
using TaskLengths = std::vector<std::pair<std::string, std::vector<std::pair<std::string, TaskLength>>>>;  // by master
MobData parse_mob_data(std::string_view csv);
TaskLengths parse_task_lengths(std::string_view csv);

struct Findings {
  Pages quest_pages;
  std::vector<std::pair<std::string, wiki::MmgRates>> guides;
  std::map<std::string, std::vector<wiki::Assignment>> assignments;
  MobData mob_data;
  TaskLengths task_lengths;
  std::vector<std::pair<std::string, std::string>> superiors;
  skill_tables::Kinds tables;
  std::vector<skill_tables::ShortcutInfo> shortcuts;
  std::map<std::string, skill_tables::PickpocketCurve> pickpockets;
  OMap<costing::MonsterStats> monster_stats;
  std::vector<costing::AttackSpell> spells;
  OMap<combat_pages::SpellCost> spell_costs;
  OMap<OMap<costing::ShopPrice>> shop_prices;
  OMap<costing::ShopPrice> conversion_fees;
  std::optional<double> mark_rate;
  std::vector<costing::Crop> crops;
  std::vector<costing::Bone> bones;
  std::vector<costing::Altar> altars;
};
const Dict* build_config(const ChunkInfo& info, const Findings& found, Arena& arena);
std::vector<std::string> quest_names(const ChunkInfo& info);  // sorted
std::map<std::string, Sym> primary_training_tasks(const ChunkInfo& info);
// Where a hand correction and the scrape both speak and differ.
std::vector<std::string> disagreements(const Dict& scraped, const Dict& overrides);
}  // namespace scrape

}  // namespace chunksim
