// The numbers a gathering action is made of, from the wiki's own tables.
//
// **Gathering was the hole every other rate source left.** `{{Recipe}}` describes
// nothing here - a fishing spot is not a recipe, so `remote/recipes.py` returns
// zero rows for Fishing, Woodcutting and Mining - and the money-making guides
// reach four of Woodcutting's fifty-three methods. What stood in was
// `remote/skill_tables.py`, which reads *published hourly figures* off training
// guides: a real number, but somebody else's, quoted for their account at their
// level with their axe, and unjoinable for any method nobody wrote a guide about.
//
// This module reads the inputs a rate is *computed* from instead, and the wiki
// publishes all three in machine-readable form:
//
// | what | where | shape |
// |---|---|---|
// | success chance | `{{Skilling success chart}}` | `low`/`high`/`req` per series |
// | roll interval | the tool page's `Ticks between rolls` column | ticks per pickaxe |
// | node cycle | the skill page's despawn/respawn table | seconds per node |
// | stall restock | `Stall/Thievable`'s `Respawn Time` column | seconds per stall |
// | chest restock | the Thieving page's `Thievable chests` table | seconds per chest |
// | traps at once | `Multiple traps`, on the Hunter and crab pages | units per level |
// | rock respawn | each rock's own `{{Mining info}}` `time` field | seconds per rock |
//
// **These are what finished Thieving and Hunter**, the two skills the model refused
// longest, and none of them needed a fit. A stall or a chest hands over one item
// and is empty until it restocks, so the restock time *is* its rate - one parser
// reads both tables, because it is one mechanic written twice. A trap line runs
// several traps at once and the count is a step function of level that no success
// curve can express. All of it was sitting on pages already being fetched for
// something else.
//
// **Two trap tables, not one, and they disagree.** The Hunter page's opens at
// level 1 with five steps; `Crab trapping`'s opens at 21 with four, because crab
// traps are a different activity that happens to share the mechanic. They also
// spell their heading differently - `Traps` against `Number of traps` - which is
// why `parse_trap_counts` tries both and why `Tables.parallel` is keyed by loop.
//
// **The last row is the one this project got wrong for a long time.** It looked
// for a rock respawn the way it had found a tree's - a table on the skill page
// covering every node - and there is none, which was written down as the figure
// being unpublished and a single fitted constant standing in for all 96 rocks. It
// is published one rock at a time, in the `time` field of the `{{Mining info}}`
// infobox on the rock's own page, and it spans copper's 2.4 seconds to runite's
// 720. **A table is a convenience, not the data**: where a skill's numbers vary
// per node, look at the node's page before concluding nobody wrote them down.
// `{{Mining info}}` is the only one of the five skill infoboxes that carries a
// `time`, which is why `RESPAWN_INFO_TEMPLATES` is a set beside
// `SKILL_INFO_TEMPLATES` rather than a field every template is asked for.
//
// **The chart template is the find, and it is everywhere.** Over 500 article-space
// pages transclude it - every tree, rock, fishing spot, kebbit, stall and
// pickpocket target - and the pages are named exactly what the chunk export names
// in `Objects`/`NPCs`: `Iron rocks`, `Willow tree`, `Fishing spot (cage,
// harpoon)`, `Warrior (Thieving)`, `Black chinchompa (Hunter)`. So the join is
// structural and there is no fuzzy tier here, the same standard
// `remote/skill_tables.py` holds its four tables to.
//
// **The two tool axes are different and the data says which is which.** A
// `Willow tree` chart carries nine series, one per axe tier, because an axe
// changes the *chance*; an `Iron rocks` chart carries one, because a pickaxe
// changes the *interval* instead and the wiki says so in as many words ("Your
// level affects the chance of getting ore each time the game rolls; your pickaxe
// affects how often that happens" - Mod Ash, 28 October 2019). Reading the shape
// off the chart rather than branching per skill is what lets one model serve both.
//
// **A transcluded table is not in the page that shows it.** The thievable-stall
// table renders inside `Stall` and lives at `Stall/Thievable`; fetching the
// article returns `{{/Thievable}}` and nothing else. Read the subpage.
//
// Pure parsing. `remote/api.py` fetches, `costing/gathering.py` decides what a row
// implies, and the success *formula* lives there too - it is the game's own
// arithmetic rather than anything read off a page.
#include <algorithm>
#include <numeric>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::gathering_pages {
namespace {
constexpr std::string_view kPickaxePage = "Pickaxe", kWoodcuttingPage = "Woodcutting";

using text::Fields, text::Match, text::Regex;
using wikitable::Cells, wikitable::is_header, wikitable::rows, wikitable::table_with;

// The infoboxes a skilled *thing* carries, by the skill they are about.
// **The only place some of them state their experience** - the calculator has
// no row for a letvek at all, nor for any Chambers of Xeric fish, and it omits
// half the rocks in the game.
//
// Not only creatures, which is why the name is `skill_info` and not
// `creature_info`: `{{Mining info}}` sits on a rock.
const std::map<std::string, std::string> kInfoTemplates = {{"Hunter", "Hunter info"}, {"Fishing", "Fishing info"}, {"Mining", "Mining info"}, {"Woodcutting", "Woodcutting info"}, {"Thieving", "Thieving info"}};
// The templates whose `type` field names the **loop** a node belongs to.
//
// **The numerator was never Thieving's missing input.** Reading its 240
// infoboxes gained nothing at all, because `SkillProfile.strict_kinds` is on
// for that skill and a node priced from an infobox alone carried no loop -
// and a loop is what says whether you are rolling every 2 ticks at a stall or
// every 15.5 at a chest. The template states it outright, in a field no other
// skill's carries.
constexpr std::string_view kThievingInfo = "Thieving info";
const std::set<std::string, std::less<>> kLoopInfoTemplates = {std::string(kThievingInfo)};
// The templates whose `time` field is a **node respawn**.
//
// **This is where every rock's downtime was hiding.** The Woodcutting page
// tabulates despawn and respawn for thirteen trees and nothing does the same
// for rocks, from which this project concluded the figure was unpublished and
// fitted a single constant to stand in for all of them. It is published, one
// rock at a time: iron respawns in 5.4 seconds and gem rocks in 59.4, an
// eleven-fold spread no one constant could have covered.
//
// **`{{Woodcutting info}}` carries it too and the tabulated thirteen are why
// it looked as though it did not.** Those thirteen state a despawn *and* a
// respawn, which is a duty cycle and outranks a restock floor - so every tree
// this project already priced ignores what is read here, and adding the
// template moved not one of the sixteen fitted rows. What it reaches is the
// trees the table omits: the jungle at Tai Bwo Wannai, whose 90 seconds is
// the whole of its rate. Two spellings of "no wait" fall out on their own -
// `N/A` parses to nothing and blisterwood's `0 seconds` is filtered by the
// `> 0`, which is the right answer for both.
// **And `Thieving info` states one too, for two of its six kinds.** Its own
// `type` field says what the `time` means, which is the whole reason it can
// be read at all: a `Stall`'s is the restock and a `Chest`'s the loot
// respawn - the same mechanic, take the one thing and wait - while a
// `Pickpocket`'s is the **stun timer**, sixty pages of it, and reading that
// as a restock would price every NPC as a stall. `parse_info_respawn` gates
// on the kind for exactly that reason.
//
// The curated tables still win, because `respawns` is filled with
// `setdefault` and they are read first. What this adds is the two Mor Ul Rek
// counters, which `Stall/Thievable` files under names their own pages do not
// carry (`Gem stall (Mor Ul Rek)` against `Shop Counter (gems)`) - and
// reading their own page is better than aliasing the names, because an alias
// redirects *every* lookup and the calculator's row for the gem counter
// states 160 experience where both its page and the stall table say 408.
const std::set<std::string, std::less<>> kRespawnInfoTemplates = {"Mining info", "Woodcutting info", std::string(kThievingInfo)};

// The first number in a cell, ignoring a footnote glued to it.
//
// The leading number of a cell, ignoring any footnote glued to it. The dragon
// pickaxe's interval is written `2.83{{efn|3 ticks by default, 1/6 chance to
// be 2 ticks.}}`, and the figure before the note is the one to spend.
std::optional<double> leading(std::string_view cell) {
  static const Regex pattern("-?[\\d,]*\\.?\\d+");
  const std::string clean = py::replace_all(cell, "&nbsp;", " ");
  const auto found = pattern.search(clean);
  return found ? text::grouped((*found)[0]) : std::nullopt;
}
// Seconds, from `1 minute, 30 seconds` or either half of it.
//
// `1 minute, 54 seconds` -> `114.0`, or `None` if it says no time at all.
//
// `1 minute, 54 seconds` / `8.4 seconds` / `2 minutes`. The wiki writes these
// as prose in the despawn table rather than as a number with a unit column.
std::optional<double> duration(std::string_view cell) {
  static const Regex pattern("(?:([\\d.]+)\\s*minutes?)?[,\\s]*(?:([\\d.]+)\\s*seconds?)?");
  const std::string clean = py::replace_all(cell, "&nbsp;", " ");
  const auto found = pattern.search(clean);
  if (!found || (!found->has(1) && !found->has(2))) return std::nullopt;
  return (found->has(1) ? text::must((*found)[1]) : 0.0) * 60.0 + (found->has(2) ? text::must((*found)[2]) : 0.0);
}
// The page title out of `[[Oak tree]]` or `[[Rocks (x)|Rocks]]`.
std::string link_name(std::string_view cell) {
  static const Regex pattern("\\[\\[([^\\]|]+)");
  const auto found = pattern.search(cell);
  return std::string(py::strip(found ? (*found)[1] : cell));
}
// `{{plinkt|Bronze pickaxe}}` - the item cell of a tool table.
const Regex& pictured() {
  static const Regex pattern("\\{\\{plink[a-z]*\\|([^|}]+)");
  return pattern;
}
// The page title out of `{{plinkt|Fur stall|pic=...}}`.
//
// `plinkt`'s first argument is the page; a `txt=` override is what the row
// *displays* and is deliberately not read, since the join downstream is on
// the page name.
std::string plink_name(std::string_view cell) {
  const auto found = pictured().search(cell);
  return found ? std::string(py::strip((*found)[1])) : link_name(cell);
}
std::vector<Cells> body_of(std::string_view table) {
  auto out = rows(table);
  std::erase_if(out, is_header);
  return out;
}

// What a page's `{{... info}}` box states, one entry a field.
std::optional<Fields> info_box(std::string_view text, std::string_view name) {
  static const Regex pair("\\|\\s*(\\w+)\\s*=\\s*([^\\n|]*)");
  const auto block = Regex("\\{\\{" + text::escape(name) + "(.*?)\\n\\}\\}", text::kDotAll).search(text);
  if (!block) return std::nullopt;
  Fields out;
  for (const Match& found : pair.all((*block)[1])) out[std::string(found[1])] = py::strip(found[2]);
  return out;
}
std::string kind_of(const Fields& box) { return py::lower(text::field(box, "type")); }

// The loop an infobox's `type` names, in the calculator's vocabulary.
//
// `None` where the field is absent, blank, or a value `LOOP_KINDS` does not
// list. Two pages state a `type` this cannot read at all (`Chest
// (Dorgesh-Kaan Rich)` and `Crossbow stall`, whose values run into the next
// template), and both keep no loop and so no rate, rather than a guess at
// which one was meant.
//
// **A door is named rather than dropped.** It is still not a training
// method - see `LOOP_KINDS` - but "the wiki calls this a door" and "nobody
// scraped this page" have to be different answers, or a refusal reads as a
// gap.
//
// Infobox `type` -> the calculator's own name for the same loop.
//
// **Three are loops and three are not, and both halves are carried.** `Door`,
// `Trap` and `Trapdoor` are twenty-two pages between them and none is a
// training method: you unlock a door once and it stays unlocked. Leaving them
// *unmapped* used to be how they stayed refused, and that was a mistake of
// exactly the kind `coverage.REFUSED` exists for - an unmapped kind is
// indistinguishable from a page nobody scraped, so eleven deliberate
// refusals printed as `unpriced`, the word that means "somebody should go and
// close this". Carrying the name is what lets
// `gathering.SkillProfile.refused_kinds` say the decision out loud, and
// `strict_kinds` still refuses the rate because no profile gives these a roll
// interval.
const Fields kLoopKinds = {{"pickpocket", "Pickpocket"}, {"stall", "Stalls"}, {"chest", "Chests"}, {"door", "Door"}, {"trapdoor", "Trapdoor"}, {"trap", "Trap"}};
std::optional<std::string> info_loop(std::string_view text, std::string_view name) {
  const auto box = info_box(text, name);
  const auto found = box ? kLoopKinds.find(kind_of(*box)) : kLoopKinds.end();
  return found == kLoopKinds.end() ? std::nullopt : std::optional(found->second);
}

// The `time` an infobox states, in seconds, or `None`.
//
// **The leading figure where several are given.** Limestone reads `5.4
// seconds if fully depleted / 11.4 if two remain / 23.4 if one`, and the
// first is the case a player rotating rocks is actually in - the others
// describe a partly-mined vein nobody waits at.
//
// **`Thieving info` is asked what its own `time` means before it is
// believed.** A `Stall` states a restock and a `Chest` its loot respawn; a
// `Pickpocket` states the **stun timer**, which is not a wait between
// actions at all but the price of failing one - `costing/pickpocket.py`
// already spends it, from `Stun (status)`. Sixty of the box's ninety-four
// `time` fields are stuns, so reading the field without the gate would price
// every pickpocketable NPC as a stall restocking every five seconds.
//
// The `Thieving info` kinds whose `time` is a restock rather than a stun.
std::optional<double> info_respawn(std::string_view text, std::string_view name) {
  const auto box = info_box(text, name);
  if (!box) return std::nullopt;
  if (const std::string kind = kind_of(*box); name == kThievingInfo && kind != "stall" && kind != "chest") return std::nullopt;
  return duration(text::field(*box, "time"));
}

// `(level, experience)` from a creature's own infobox, or `None`.
//
// **A second source of experience, for the things no calculator lists.**
// `Module:Skill calc/<Skill>` covers the methods a training calculator cares
// about; these templates are on the creature itself, so a letvek - which the
// calculator omits entirely - states its 208.5 here and nowhere else, and the
// seven Chambers of Xeric fish state theirs the same way.
//
// Read as a fallback and never as an override: where both exist they agree,
// and the calculator is the one with the loop attached.
std::optional<std::pair<int, double>> skill_info(std::string_view text, std::string_view name) {
  // What a rod catch pays against a trawling net's, measured on the five shoals
  // that publish both.
  constexpr double kRodShare = 5.0;
  const auto box = info_box(text, name);
  if (!box) return std::nullopt;
  const auto level = leading(text::field(*box, "level"));
  std::optional<double> paid;
  for (const char* key : {"xp", "skill1exp1", "skill1exp", "xp1"})
    if ((paid = leading(text::field(*box, key)))) break;
  if (!paid)
    if (const auto rod = leading(text::field(*box, "skill1exp2"))) paid = *rod * kRodShare;
  if (!level || !paid || *level < 1 || *paid <= 0) return std::nullopt;
  return std::pair{static_cast<int>(*level), *paid};
}

// The chart that is about the page it is on, where a page carries several.
//
// The chart on `title` that is about `title`'s own action.
//
// The first, except on the pages `CHART_LABELS` names - see it for the
// measurement and for the two that need it.
//
// Page -> the label of the chart to keep, where the **first** chart on the
// page is about something else entirely.
//
// **Measured before it was written**: 31 of the 643 pages carrying
// `{{Skilling success chart}}` carry more than one, and on 29 of them the
// first is the one about the page's own action - a chest's teleport-on-failure
// chart, a fishing spot's second rod, the Motherlode ore split. Two are not,
// and both are NPCs you can also *fight*: the H.A.M. Member's first chart is
// "Avoiding concussions using Agility" and the Menaphite Thug's a blackjack
// "knockout chance".
//
// **Both were wrong in the tables and priced**, which is what makes this a
// defect rather than a gap: the H.A.M. Member read 65,571/hr at 99 off the
// concussion curve against a true 49,950, and the Menaphite Thug **330,274**
// off the knockout curve against 104,422 - a fake method that would have beaten
// the Rogues' Castle chest on any map holding it. `costing/pickpocket.py`
// already knew: "a chart is matched by its own label, and three pages prove
// why". Its own scrape does that and this one did not.
//
// A hand table rather than a rule, for `recipe_rates.HAND_ALIASES`' reason: two
// cases out of 31 is a vocabulary gap, and a rule general enough to catch them
// would have to guess which of a page's charts is about the skill being asked -
// which the label says only sometimes, and which "first" says correctly 29
// times out of 31.
const std::map<std::string, std::string> kChartLabels = {
    {"H.A.M. Member", "H.A.M Member pickpocket chance"}, {"Menaphite Thug", "Menaphite Thug pickpocket chance"}};
Chart chart_for(const std::string& title, std::string_view text) {
  auto charts = parse_labelled_success_charts(text);
  if (charts.empty()) return {};
  if (const auto wanted = kChartLabels.find(title); wanted != kChartLabels.end())
    for (auto& [label, curves] : charts)
      if (label == wanted->second) return curves;
  return charts[0].second;
}

// Every tool on a page that publishes a `Ticks between rolls` column.
//
// **Both tables on the page, not just the first.** The `Pickaxe` page splits
// "Standard pickaxes" from "Other pickaxes", and the second holds the gilded,
// 3rd age and infernal variants the export's `toolLevels` also names - so
// reading one table loses four of the twelve tools the export can offer.
//
// The name comes from the cell's `{{plinkt|...}}`, which is the item's own
// page title and therefore the string the export uses; a row whose name or
// interval will not parse is skipped rather than defaulted.
//
// One tool, and how often it rolls.
//
// `ticks` is fractional where the wiki says so: a dragon pickaxe is "3 ticks
// by default, 1/6 chance to be 2 ticks" and the page tabulates the 2.83 that
// follows from it. Taking the published average rather than recomputing it
// keeps the arithmetic the wiki's rather than this project's.
//
// Every wikitable on the page carrying a roll-interval column.
struct ToolSpeed {
  std::string name;
  int level = 1;
  double ticks = 0;
};
std::vector<ToolSpeed> tool_speeds(std::string_view text) {
  std::vector<ToolSpeed> out;
  for (const std::string_view table : wikitable::tables(text)) {
    if (!table.contains("Ticks between rolls")) continue;
    const auto body = body_of(table);
    const auto width = body.empty() ? std::nullopt : std::optional(body[0].size());
    const auto at_level = wikitable::column_index(table, {"mining"}, width), at_ticks = wikitable::column_index(table, {"ticks between rolls"}, width);
    if (!at_ticks) continue;
    for (const Cells& cells : body) {
      if (cells.size() <= *at_ticks) continue;
      const auto name = pictured().search(cells[0]);
      const auto ticks = leading(cells[*at_ticks]);
      const auto level = at_level && *at_level < cells.size() ? leading(cells[*at_level]) : std::nullopt;
      if (!name || !ticks || *ticks <= 0) continue;
      const std::string title(py::strip((*name)[1]));
      if (std::ranges::contains(out, title, &ToolSpeed::name)) continue;
      out.push_back({title, level && *level != 0 ? static_cast<int>(*level) : 1, *ticks});
    }
  }
  return out;
}

// The despawn/respawn table, as seconds.
//
// Both columns are prose (`1 minute, 54 seconds`), so both go through
// `_duration`. A row missing either is dropped - half a cycle cannot be spent
// and defaulting the other half would invent the very number this exists to
// supply.
//
// How long a node lasts and how long it takes to come back.
//
// **This is the inactivity term**, and without it a gathering model prices a
// world of infinite resources: a normal tree yields one log and vanishes, so
// a rate computed from the roll interval alone reads 37,500 xp/hr against a
// published 12,500. `despawn` is the wiki's own "despawn time" - how long the
// node keeps yielding once you start - and `respawn` how long until it is
// workable again.
struct Cycle {
  double despawn = 0, respawn = 0;
};
std::map<std::string, Cycle> node_cycles(std::string_view text) {
  std::map<std::string, Cycle> out;
  const std::string_view table = table_with(text, {"Despawn time", "Respawn time"});
  const auto at_despawn = wikitable::column_index(table, {"despawn time"}), at_respawn = wikitable::column_index(table, {"respawn time"});
  if (!at_despawn || !at_respawn) return out;
  for (const Cells& cells : body_of(table)) {
    if (cells.size() <= std::max(*at_despawn, *at_respawn)) continue;
    const std::string name = link_name(cells[0]);
    const auto despawn = duration(cells[*at_despawn]), respawn = duration(cells[*at_respawn]);
    if (!name.empty() && despawn && respawn) out[name] = {*despawn, *respawn};
  }
  return out;
}

// `Stall/Thievable`'s respawn column, as seconds.
//
// **The one table that makes Thieving's stalls modellable.** A stall yields
// one item and then has to restock, so its respawn *is* its rate - and the
// wiki tabulates it for every thievable stall, which no other page does.
//
// Two shapes have to survive here. The name is a `{{plinkt|...}}` rather than
// a `[[link]]`, so `_link_name` does not reach it; and a handful of rows
// qualify the number by location - `2.4 seconds (9.6 seconds in Keldagrim)` -
// where the leading figure is the ordinary one and the parenthesis is a
// variant this project has no way to choose between. Taking the leading
// figure is therefore the same conservative reading `tool_curve` takes of a
// tool tier: the common case, stated first.
//
// **A zero is a restock and not a missing one**, which this refused for a
// long time. Four chests on the Thieving page's own table state `0 seconds`
// - the rusty, tarnished, stone and reinforced ones - and their pages say
// what that means in words: "the chest's loot respawns instantly". Dropped
// as falsy they had no restock at all, so `restock_kinds` refused them and
// four real methods read `unpriced`. Only `None` and a negative are
// unreadable; a nought is the answer.
//
// How long a thievable stall takes to restock, in seconds.
void stall_respawns(std::string_view text, std::map<std::string, double>& out) {
  const std::string_view table = table_with(text, {"Respawn Time", "Thieving"});
  const auto body = body_of(table);
  std::size_t width = 0;
  for (const Cells& cells : body) width = std::max(width, cells.size());
  const auto at = wikitable::column_index(table, {"respawn time"}, width);
  if (!at) return;
  for (const Cells& cells : body) {
    if (cells.size() <= *at) continue;
    const std::string name = plink_name(cells[0]);
    if (const auto respawn = duration(cells[*at]); !name.empty() && respawn && *respawn >= 0) out[name] = *respawn;
  }
}

using Steps = std::vector<std::pair<int, double>>;
// The `Multiple traps` table: `(level, traps)`, ascending.
//
// **A published mechanic the model was silently pricing at one trap.** Box
// trapping, net trapping and bird snaring all run several traps at once and
// the count is a step function of Hunter level - 1, 2, 3, 4, 5 at 1, 20, 40,
// 60 and 80 - which is most of why hunting gets faster as you level, and none
// of which a success curve says.
//
// Two plain columns, and the only table on either page whose header mentions
// traps - but the two pages **spell that header differently**, `Traps` on the
// Hunter page and `Number of traps` on the crab one. `table_with` compares
// header text exactly, so one needle cannot find the other.
Steps trap_counts(std::string_view text) {
  std::string_view table = table_with(text, {"Traps"});
  if (table.empty()) table = table_with(text, {"Number of traps"});
  Steps out;
  for (const Cells& cells : body_of(table)) {
    if (cells.size() < 2) continue;
    const auto level = leading(cells[0]), traps = leading(cells[1]);
    if (level && traps && *traps > 0) out.emplace_back(static_cast<int>(*level), *traps);
  }
  std::ranges::sort(out);
  return out;
}

using Shares = std::vector<std::pair<std::string, double>>;
// Each `Types of spawn` table, keyed by its heading's own words.
//
// **Heading-scoped rather than column-scoped**, because the four tables are
// identical in shape - `Impling` against `Chance` - and differ only in which
// section they sit under. Asking for "the table with a Chance column" would
// return the low tier four times.
//
// The chance is written as a fraction of a varying denominator (`20/100`,
// `10/101`, `150/301`), so it is read as one and returned as a share; a tier
// whose shares do not sum to about one is a parse that has gone wrong rather
// than a tier worth spending.
std::map<std::string, Shares> spawn_tiers(std::string_view text) {
  // A wikitext heading at any depth, with its own words captured.
  static const Regex heading("^=+\\s*(.+?)\\s*=+\\s*$", text::kMultiline), ratio("(\\d+)\\s*/\\s*(\\d+)");
  std::map<std::string, Shares> out;
  const auto marks = heading.all(text);
  for (std::size_t at = 0; at < marks.size(); ++at) {
    const std::size_t end = at + 1 < marks.size() ? marks[at + 1].start() : text.size();
    Shares entries;
    std::vector<double> shares;
    for (const Cells& cells : body_of(table_with(text.substr(marks[at].end(), end - marks[at].end()), {"Chance"}))) {
      if (cells.size() < 2) continue;
      const std::string name = plink_name(cells[0]);
      const auto found = ratio.search(cells.back());
      const double below = found ? text::must((*found)[2]) : 0;
      const double share = below != 0 ? text::must((*found)[1]) / below : 0;
      if (name.empty() || share <= 0) continue;
      entries.emplace_back(name, share);
      shares.push_back(share);
    }
    // A tier's chances add up to one; a table that does not is about something else.
    if (const double total = py::sum(shares); !entries.empty() && total >= 0.95 && total <= 1.05) out[std::string(marks[at][1])] = std::move(entries);
  }
  return out;
}

// `value` written for the guide's own level, worked again at `level`.
//
// One `{{#expr:}}` body at `level`, or `None` if it is not arithmetic.
//
// Two rewrites before evaluating. The table's assumed level becomes the one
// asked for; and a power is **expanded into repeated multiplication** rather
// than translated, because `remote/wiki.py`'s evaluator deliberately allows
// only the four operations and widening it for one table would widen it for
// the whole scrape. The beehive's per-hive term is
// `5.45*50 - 0.02*(50^2)` - the one power in the table, and read as Python's
// XOR it is not merely wrong but a different shape of curve.
//
// The level the table is written at. Every `50` in an experience cell is this
// - checked against all nine rows - so substituting it is how the table is
// read at any other level.
//
// `(50^2)` and the like - MediaWiki's power, which is expanded rather than
// translated. Bounded to a single digit, since the only one in the table is a
// square and an unbounded exponent is a way to hang a scrape.
constexpr int kForestryLevel = 50;
std::optional<double> event_value(std::string_view expression, int level) {
  static const Regex stated("\\b" + std::to_string(kForestryLevel) + "\\b"), power("\\(?([\\d.]+)\\s*\\^\\s*(\\d)\\)?");
  const std::string body = power.sub_with(stated.sub(expression, std::to_string(level)), [](const Match& found) {
    std::string out = "(";
    for (int left = found[2][0] - '0'; left > 0; --left) ((out += '(') += found[1]) += left > 1 ? ")*" : ")";
    return out + ")";
  });
  return wiki::parse_amount(body);
}
struct Fragment {
  double value;
  std::string skill, unit;
};
// `(experience, skill, unit)` for every xp figure in one cell.
//
// An `{{#expr:}}` giving experience in a named skill, optionally per a named
// unit. **`[^}]` rather than `.` in the body**: two of these sit in one cell
// with bark between them, and a lazy `.` still runs from the first `#expr` to
// the second one's skill tag.
//
// The same, written as a plain number rather than a formula.
std::vector<Fragment> event_fragments(std::string_view cell, int level) {
  static const Regex worked("\\{\\{#expr:\\s*([^}]*?)\\s*(?:round\\s+\\d+\\s*)?\\}\\}\\s*\\{\\{SCP\\|(\\w+)\\}\\}\\s*xp(?:\\s*per\\s+(\\w+))?", text::kIgnoreCase);
  static const Regex flat("([\\d.]+)\\s*\\{\\{SCP\\|(\\w+)\\}\\}\\s*xp(?:\\s*per\\s+(\\w+))?", text::kIgnoreCase);
  const auto unit = [](std::string_view word) { return py::lower(text::rstrip(word, 's')); };
  std::vector<Fragment> out;
  const auto spans = worked.all(cell);
  for (const Match& found : spans)
    if (const auto value = event_value(found[1], level)) out.push_back({*value, std::string(found[2]), unit(found[3])});
  for (const Match& found : flat.all(cell)) {
    if (std::ranges::any_of(spans, [&](const Match& span) { return span.start() <= found.start() && found.start() < span.end(); })) continue;
    if (const auto value = py::parse_float(found[1])) out.push_back({*value, std::string(found[2]), unit(found[3])});
  }
  return out;
}

using Paid = std::vector<std::pair<std::string, double>>;
// Each Forestry event's experience by skill, for somebody at `level`: `(event,
// what one occurrence pays)`.
//
// `30<br/>(5 chops * 6 roots)` - the total, and the two units it breaks into.
std::vector<std::pair<std::string, Paid>> forestry_at(std::string_view table, int level) {
  static const Regex actions("^(\\d+)"), units("\\((\\d+)\\s*(\\w+)\\s*\\*\\s*(\\d+)\\s*(\\w+)\\)");
  std::vector<std::pair<std::string, Paid>> out;
  for (const Cells& cells : body_of(table)) {
    if (cells.size() < 4) continue;
    std::string name = link_name(text::lstrip(py::strip(cells[0]), '|'));
    name = py::strip(std::string_view(name).substr(name.rfind('|') + 1));
    const auto total = actions.search(cells[1]);
    if (name.empty() || !total) continue;
    std::map<std::string, double> counts{{"", text::must((*total)[1])}};
    if (const auto found = units.search(cells[1])) {
      const double outer = text::must((*found)[3]);
      counts[py::lower(text::rstrip((*found)[2], 's'))] = text::must((*found)[1]) * outer;
      counts[py::lower(text::rstrip((*found)[4], 's'))] = outer;
    }
    Paid paid;
    for (const bool multiply : {true, false})
      for (const Fragment& fragment : event_fragments(cells[multiply ? 2 : 3], level)) {
        const auto count = counts.find(fragment.unit);
        const double times = !multiply ? 1.0 : count == counts.end() ? counts[""] : count->second;
        auto held = std::ranges::find(paid, fragment.skill, &Paid::value_type::first);
        if (held == paid.end()) held = paid.insert(paid.end(), {fragment.skill, 0.0});
        held->second += fragment.value * times;
      }
    if (paid.empty()) continue;
    if (const auto held = std::ranges::find(out, name, &std::pair<std::string, Paid>::first); held != out.end()) held->second = std::move(paid);
    else out.emplace_back(name, std::move(paid));
  }
  return out;
}
std::string_view forestry_table(std::string_view text) { return table_with(text, {"Typical actions per event"}); }
// The figures at the level the table is written for; `forestry_by_level` is the curve.
std::vector<std::pair<std::string, Paid>> forestry_events(std::string_view text) { return forestry_at(forestry_table(text), kForestryLevel); }
// `{skill: {level: experience from one of each event}}`.
//
// Summed over the events rather than kept per event, because a player does
// not choose which one spawns: an hour of forestry is a share of all nine,
// and what a *skill* is paid is the only question downstream asks. The event
// count travels with it as `forestry_events`.
std::map<std::string, std::map<int, double>> forestry_by_level(std::string_view text, const std::vector<int>& levels) {
  const std::string_view table = forestry_table(text);
  std::map<std::string, std::map<int, double>> out;
  for (const int level : levels)
    for (const auto& [_, paid] : forestry_at(table, level))
      for (const auto& [skill, value] : paid) out[skill][level] += value;
  return out;
}

// `{level: (Hunter xp/hr, Fishing xp/hr)}` from the rate table.
//
// **Read as hourly rates rather than as per-shoal experience**, because the
// table already multiplies by its own assumption of 1,150 shoals an hour and
// re-deriving that would only give this project a chance to disagree with the
// page it is reading.
//
// The two level columns are paired and equal except on the opening row, where
// the requirements differ - 44 Hunter against 47 Fishing - so the Hunter one
// is the key and the pairing is what the row means. Experience stops scaling
// at 70 in both skills, which is why the table ends there rather than at 99.
//
// `Drift net fishing`, whose rate table is the only place the activity's two
// skills are costed together - and the only place its experience is stated at
// all, since neither calculator carries a row for a fish shoal.
std::map<int, std::pair<double, double>> drift_net(std::string_view text) {
  std::map<int, std::pair<double, double>> out;
  for (const Cells& cells : body_of(table_with(text, {"XP/shoal"}))) {
    if (cells.size() < 6) continue;
    const auto level = leading(cells[0]), hunter = leading(py::replace_all(cells[4], ",", "")), fishing = leading(py::replace_all(cells[5], ",", ""));
    if (level && hunter && fishing && *level >= 1 && *hunter > 0 && *fishing > 0) out[static_cast<int>(*level)] = {*hunter, *fishing};
  }
  return out;
}

struct Catch {
  std::string name;
  int fishing_level;
  double fishing_xp;
  int hunter_level;
  double hunter_xp;
};
// `(name, fishing level, fishing xp, hunter level, hunter xp)` per catch.
//
// **The one table that states a catch's experience in two skills at once**,
// which is what aerial fishing pays and what no skill calculator records: the
// Fishing calculator has no row for these at all and the Hunter one has none
// either.
//
// The header is two rows deep - a `colspan=2` per skill over a `Level`/`Exp`
// pair - so the second one arrives through `rows` as data and is skipped like
// any other `!` line. Cooking's pair is read and dropped; it is real, but
// nothing here prices a catch for a third skill.
//
// The aerial fishing article, whose creature table is the only place the four
// catches' experience is stated for **both** skills they pay.
std::vector<Catch> aerial_fish(std::string_view text) {
  std::vector<Catch> out;
  for (const Cells& cells : body_of(table_with(text, {"Creature"}))) {
    if (cells.size() < 5) continue;
    const std::string name = plink_name(cells[0]);
    const auto fishing = leading(cells[1]), fished = leading(cells[2]), hunter = leading(cells[3]), hunted = leading(cells[4]);
    if (!name.empty() && fishing && fished && hunter && hunted) out.push_back({name, static_cast<int>(*fishing), *fished, static_cast<int>(*hunter), *hunted});
  }
  return out;
}

// A `Hunter Level | XP` table, as `{level: experience}`.
//
// **Two pairs of columns per row**, which is how the wiki fits levels 74 to 99
// into thirteen lines - so a row is read as `(level, xp)` twice rather than
// once, and a parser that took the first two cells would lose half the table.
std::map<int, double> level_experience(std::string_view text) {
  std::map<int, double> out;
  // Two columns repeated across the page, so each row holds several levels.
  for (const Cells& cells : body_of(table_with(text, {"Hunter Level", "XP"})))
    for (std::size_t at = 0; at + 1 < cells.size(); at += 2) {
      const auto level = leading(cells[at]), paid = leading(cells[at + 1]);
      if (level && paid && *level >= 1 && *paid > 0) out[static_cast<int>(*level)] = *paid;
    }
  return out;
}

Value row(Arena& arena, std::initializer_list<Value> values) {
  List* out = arena.list();
  out->assign(values);
  return Value::of(out);
}
Value steps_of(const Steps& steps, Arena& arena) {
  List* out = arena.list();
  for (const auto& [level, count] : steps) out->push_back(row(arena, {Value::integer(level), Value::real(count)}));
  return Value::of(out);
}

}  // namespace

// Every success chart on a page, as `(its own label, its series)`.
//
// A tuple per chart rather than one flat list, because a page can carry more
// than one and they are about different things - `Motherlode Mine` charts the
// pay-dirt and the sack separately. Series are ordered as the template writes
// them, which for a tool chart is worst tool first.
//
// A series missing `low` or `high` is dropped: those two *are* the curve, and
// a series without them is a legend entry rather than a rate.
//
// Every success chart on a page, each as its series in written order.
//
// The labels dropped; see `parse_labelled_success_charts`, which this is a
// thin wrapper on and which a caller wanting a *particular* chart needs.
//
// One `{{Skilling success chart|...}}` invocation. Matched non-greedily and
// without nesting support on purpose: the template takes flat scalar
// parameters, so a `}}` inside one would mean the page has stopped being the
// shape this reads and returning nothing is the honest answer.
std::vector<std::pair<std::string, Chart>> parse_labelled_success_charts(std::string_view text) {
  // A numbered parameter of that template: `low3`, `high3`, `label3`, `req3`.
  //
  // The chart's own `label=`, which is the one thing saying what it charts.
  // **A page can carry two and mean different things by them** - the H.A.M.
  // Member's first chart is "Avoiding concussions using Agility" and the
  // Menaphite Thug's is a blackjack "knockout chance" - so a caller that wants a
  // particular chart has to read this rather than take the first.
  static const Regex chart("\\{\\{Skilling success chart(.*?)\\}\\}", text::kDotAll), series("\\|\\s*(label|low|high|req)(\\d+)\\s*=\\s*([^|\\n}]*)"),
      labelled("\\|\\s*label\\s*=\\s*([^|\\n}]*)");
  std::vector<std::pair<std::string, Chart>> out;
  for (const Match& found : chart.all(text)) {
    std::map<int, Fields> entries;
    for (const Match& part : series.all(found[1])) entries[static_cast<int>(text::must(part[2]))][std::string(part[1])] = py::strip(part[3]);
    Chart curves;
    for (const auto& [_, entry] : entries) {
      const auto low = py::parse_float(text::field(entry, "low")), high = py::parse_float(text::field(entry, "high"));
      if (!low || !high) continue;
      const double requirement = py::parse_float(text::field(entry, "req")).value_or(0);
      curves.push_back({text::field(entry, "label"), *low, *high, requirement == 0 ? 1 : static_cast<int>(requirement)});
    }
    if (curves.empty()) continue;
    const auto label = labelled.search(found[1]);
    out.emplace_back(label ? std::string(py::strip((*label)[1])) : std::string(), std::move(curves));
  }
  return out;
}

// Read every page the gathering model is computed from.
//
// **Fetching is injected rather than imported**, the same shape
// `costing/recipe_rates.py` takes its pricing callable: it keeps this module
// pure, keeps every socket `remote/api.py`'s, and makes the whole sequence
// testable against a dict of fixtures rather than the live wiki.
//
// Four stages and about fifteen requests, since titles are batched. **Every
// chart-bearing page is read, not just the ones this map needs** - the file
// is checked in and shipped, so it has to answer for a map nobody has fetched
// yet. Which of them a given export actually names is `costing/gathering.py`'s
// question and is asked long after this has run.
GatheringTables build_tables(Arena& arena, const ListTransclusions& list_transclusions, const FetchPages& fetch_pages, const Progress& progress) {
  const auto say = [&](const std::string& step) {
    if (progress) progress(step);
  };
  const auto distinct = [&](std::string_view name) {
    const auto titles = list_transclusions("Template:" + std::string(name));
    const std::set<std::string> sorted(titles.begin(), titles.end());
    return std::vector<std::string>(sorted.begin(), sorted.end());
  };
  GatheringTables out;
  say("listing pages using Skilling success chart");
  const auto titles = distinct("Skilling success chart");
  say("reading " + std::to_string(titles.size()) + " success charts");
  const Pages charted = fetch_pages(titles);
  Obj curves(arena);
  for (const std::string& title : titles) {
    const Chart chart = chart_for(title, api::page(charted, title));
    if (chart.empty()) continue;
    List* series = arena.list();
    for (const SuccessCurve& curve : chart)
      series->push_back(Obj(arena)("label", text_value(curve.label))("low", Value::real(curve.low))("high", Value::real(curve.high))(
          "requirement", Value::integer(curve.requirement))("provenance", text_value("confirmed")));
    curves(title, Value::of(series));
    ++out.curve_pages;
    out.curves += chart.size();
  }

  say("reading tool speeds, node cycles, restock times and trap counts");
  const Pages mechanics = fetch_pages({std::string(kPickaxePage), std::string(kWoodcuttingPage), std::string(skill_tables::kStallsPage), "Thieving", "Hunter", "Crab trapping", "Impling",
                                                 "Herbiboar", "Aerial fishing", "Forestry/Strategies", "Drift net fishing"});
  const auto page = [&mechanics](std::string_view title) -> std::string_view { return api::page(mechanics, title); };
  std::map<std::string, double> tools;
  for (const ToolSpeed& tool : tool_speeds(page(kPickaxePage))) tools[tool.name] = tool.ticks;
  const auto cycles = node_cycles(page(kWoodcuttingPage));
  std::map<std::string, double> respawns;
  stall_respawns(page(skill_tables::kStallsPage), respawns);
  stall_respawns(page("Thieving"), respawns);
  std::map<std::string, Steps> parallel;
  if (Steps traps = trap_counts(page("Hunter")); !traps.empty()) parallel[""] = std::move(traps);
  const auto tiers = spawn_tiers(page("Impling"));
  const auto herbiboar = level_experience(page("Herbiboar"));
  const auto aerial = aerial_fish(page("Aerial fishing"));
  const auto drift = drift_net(page("Drift net fishing"));

  std::vector<int> levels(99);
  std::iota(levels.begin(), levels.end(), 1);
  const auto forestry = forestry_by_level(page("Forestry/Strategies"), levels);
  const std::size_t events = forestry_events(page("Forestry/Strategies")).size();

  say("reading skill infoboxes for " + std::to_string(kInfoTemplates.size()) + " skills");
  std::map<std::string, std::map<std::string, std::pair<int, double>>> infos;
  std::map<std::string, std::map<std::string, std::string>> loops;
  std::size_t creatures = 0;
  for (const auto& [skill, name] : kInfoTemplates) {
    const auto named = distinct(name);
    creatures += named.size();
    for (const auto& [title, body] : fetch_pages(named)) {
      if (const auto found = skill_info(body, name)) infos[skill][str(title)] = *found;
      if (kRespawnInfoTemplates.contains(name))
        if (const auto waited = info_respawn(body, name); waited && *waited > 0) respawns.try_emplace(str(title), *waited);
      if (kLoopInfoTemplates.contains(name))
        if (const auto loop = info_loop(body, name)) loops[skill][str(title)] = *loop;
    }
  }
  // Skill -> loop -> `(level, units)` steps for a loop worked several at a
  // time, `""` being the skill's default. A table rather than a constant
  // because the count is what changes as the skill levels, and keyed by loop
  // because Hunter publishes two that disagree: the general one opens at
  // level 1 with five steps and crab trapping's opens at 21 with four.
  //
  // `Crab trapping`, which publishes a trap-count table of its **own**. It is not
  // the Hunter page's - it opens at 21 rather than 1 and has four steps rather
  // than five - which is why `Tables.parallel` is keyed by loop and not just by
  // skill.
  if (Steps crabs = trap_counts(page("Crab trapping")); !crabs.empty()) parallel["Crab trapping"] = std::move(crabs);

  say("reading " + std::to_string(skillcalc::skills().size()) + " skill calculators");
  std::vector<std::string> calculators;
  for (const std::string& skill : skillcalc::skills()) calculators.push_back(skillcalc::page_of(skill));
  std::ranges::sort(calculators);
  const Pages calculated = fetch_pages(calculators);
  Obj actions(arena);
  for (const std::string& skill : skillcalc::skills()) {
    const auto parsed = skillcalc::parse_rows(api::page(calculated, skillcalc::page_of(skill)));
    if (parsed.empty()) continue;
    List* listed = arena.list();
    for (const skillcalc::CalcRow& action : parsed) listed->push_back(action.as_dict(arena));
    actions(skill, Value::of(listed));
    out.actions += parsed.size();
    ++out.action_skills;
  }

  std::size_t info_rows = 0, loop_rows = 0, step_rows = 0;
  for (const auto& [_, found] : infos) info_rows += found.size();
  for (const auto& [_, found] : loops) loop_rows += found.size();
  for (const auto& [_, found] : parallel) step_rows += found.size();
  out.sources = {{"success charts", {out.curve_pages, titles.size()}}, {"skill calculators", {out.action_skills, skillcalc::skills().size()}}, {"skill infoboxes", {info_rows, creatures}}};
  out.counts = {{"tool speeds", tools.size()}, {"node cycles", cycles.size()}, {"node respawns", respawns.size()}, {"infobox loops", loop_rows},
                {"spawn tiers", tiers.size()}, {"herbiboar levels", herbiboar.size()}, {"aerial catches", aerial.size()}, {"forestry events", events},
                {"drift net levels", drift.size()}, {"parallel steps", step_rows}};

  // Tool item -> ticks between rolls, for the one family that publishes it.
  //
  // Node -> how long it yields and how long it takes to come back.
  //
  // Stall -> seconds to restock. A separate table from `cycles` because it
  // is a different mechanic: a tree yields for a window, a stall yields
  // exactly one item and then is empty.
  //
  // Hunter level -> experience for one herbiboar.
  //
  // The aerial catches: `(name, fishing level, fishing xp, hunter level,
  // hunter xp)`.
  //
  // Hunter level -> `(Hunter xp/hr, Fishing xp/hr)` for drift net fishing.
  //
  // Skill -> level -> experience from one of each Forestry event, and how
  // many events that sum is over.
  //
  // Skill -> creature page -> `(level, experience)` off its own infobox.
  //
  // Skill -> node -> the loop its infobox names. See `LOOP_INFO_TEMPLATES`.
  //
  // Spawn-tier heading -> `(impling, share)`, the chance table each kind of
  // Puro-Puro spawn point rolls.
  //
  // Skill -> its calculator rows: level and experience per action.
  Obj tool_ticks(arena), cycle_table(arena), respawn_table(arena), drift_table(arena), event_table(arena), info_table(arena), loop_table(arena), herbiboar_table(arena), tier_table(arena), sources(arena), counts(arena);
  for (const auto& [name, ticks] : tools) tool_ticks(name, Value::real(ticks));
  for (const auto& [name, cycle] : cycles) cycle_table(name, Obj(arena)("despawn", Value::real(cycle.despawn))("respawn", Value::real(cycle.respawn)));
  for (const auto& [name, waited] : respawns) respawn_table(name, Value::real(waited));
  List* aerial_rows = arena.list();
  for (const Catch& fish : aerial)
    aerial_rows->push_back(row(arena, {text_value(fish.name), Value::integer(fish.fishing_level), Value::real(fish.fishing_xp), Value::integer(fish.hunter_level), Value::real(fish.hunter_xp)}));
  for (const auto& [level, paid] : drift) drift_table(std::to_string(level), row(arena, {Value::real(paid.first), Value::real(paid.second)}));
  for (const auto& [skill, by_level] : forestry) {
    Obj paid_at(arena);
    for (const auto& [level, paid] : by_level) paid_at(std::to_string(level), Value::real(paid));
    event_table(skill, paid_at);
  }
  for (const auto& [skill, entries] : infos) {
    Obj named(arena);
    for (const auto& [name, found] : entries) named(name, row(arena, {Value::integer(found.first), Value::real(found.second)}));
    info_table(skill, named);
  }
  for (const auto& [skill, entries] : loops) {
    Obj named(arena);
    for (const auto& [name, loop] : entries) named(name, text_value(loop));
    loop_table(skill, named);
  }
  for (const auto& [level, paid] : herbiboar) herbiboar_table(std::to_string(level), Value::real(paid));
  for (const auto& [tier, entries] : tiers) {
    List* shares = arena.list();
    for (const auto& [name, share] : entries) shares->push_back(row(arena, {text_value(name), Value::real(share)}));
    tier_table(tier, Value::of(shares));
  }
  Obj parallel_table(arena);
  if (!parallel.empty()) {
    Obj hunter(arena);
    for (const auto& [loop, steps] : parallel) hunter(loop, steps_of(steps, arena));
    parallel_table("Hunter", hunter);
  }
  // The report is printed in the order things were read; the file is sorted, as everything in it is.
  for (const auto& [name, found] : std::map(out.sources.begin(), out.sources.end())) sources(name, row(arena, {Value::integer(static_cast<std::int64_t>(found.first)), Value::integer(static_cast<std::int64_t>(found.second))}));
  for (const auto& [name, count] : std::map(out.counts.begin(), out.counts.end())) counts(name, Value::integer(static_cast<std::int64_t>(count)));
  const Value whole = Obj(arena)("curves", curves)("tool_ticks", tool_ticks)("cycles", cycle_table)("respawns", respawn_table)("aerial_fish", Value::of(aerial_rows))(
      "drift_net", drift_table)("forestry", event_table)("forestry_events", Value::integer(static_cast<std::int64_t>(events)))("skill_info", info_table)(
      "skill_loops", loop_table)("herbiboar_xp", herbiboar_table)("spawn_tiers", tier_table)("parallel", parallel_table)("actions", actions)("sources", sources)("counts", counts);
  out.data = whole.dict;
  return out;
}
GatheringTables build_tables(Arena& arena, double timeout, const Progress& progress) {
  return build_tables(
      arena, [timeout](const std::string& name) { return api::fetch_wiki_transclusions(name, timeout); },
      [timeout](const std::vector<std::string>& titles) { return api::fetch_wiki_pages(titles, timeout); }, progress);
}

}  // namespace chunksim::gathering_pages
