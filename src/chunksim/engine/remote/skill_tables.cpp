// Agility and Thieving rates, from the wiki's own tables.
//
// **The two skills `{{Recipe}}` cannot describe.** A rooftop course is not a
// recipe and neither is a pickpocket, so `remote/recipes.py` returns nothing for
// either - Agility and Thieving have zero rows in the wiki's `recipe` bucket, and
// no money-making guide joins their method names. The result was `chunksim estimate`
// pricing every one of them at the 1,000/hr floor: 2,142 hours for one Agility
// climb, with `(none found)` where a method should be.
//
// The export is not the gap. It already holds 9 rooftop courses, 9 other courses,
// 5 Sepulchre floors, 185 shortcuts, 33 pickpocket targets and 21 stalls, each
// with its level and the object or NPC it needs. What it has never held is an
// experience figure. That is what this module reads, from four wiki pages:
//
// | page | rows | gives |
// |---|---|---|
// | `Shortcuts` | 168 | level, object, xp per use |
// | `Agility` (`Full list`) | 23 | level, course, xp per hour |
// | `Stall/Thievable` | 30 | level, stall, xp, respawn, max xp/hour |
// | `Thieving` (`Thievable NPCs`) | 33 | level, npc, xp per pickpocket |
//
// **Three of the four join on a structured name, not a fuzzy one.** A shortcut
// row links its object (`[[Rocks (Corsair Cove)|Rocks]]`) and the export names
// the same object in the challenge's `Objects`; stalls and pickpockets work the
// same way through `Objects`/`NPCs`. So there is nothing to be fuzzy about and no
// `contained` tier here - contrast `heuristics.py`, whose joins really do span two
// vocabularies.
//
// **The courses are the exception, and they are hand-mapped for a reason.** They
// join on the course *name*, and the export spells three of them differently:
// `Canafis Rooftop Course` for the wiki's Canifis, and `Colossal Wyrm Basic`/
// `Advanced Course` where the wiki has one page. A fuzzy tier would paper over
// exactly that and then quietly mis-join something else; a 23-entry table of
// aliases is checkable by reading it, which is the standard this project already
// holds `heuristics.py`'s joins to.
//
// Pure parsing only - `remote/api.py` does the fetching, as it does for every
// other host, and `costing/` decides what rate a row implies.
#include <algorithm>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::skill_tables {
namespace {
using text::Match, text::Regex;
using wikitable::Cells, wikitable::name_in, wikitable::number, wikitable::rows, wikitable::table_with, wikitable::tables;
using Row = SkillRow;
using RowList = std::vector<SkillRow>;

// `{{plinkt|Willow logs|txt=Willow}}` - the item link that opens every row of
// the Woodcutting rates table. The first parameter is the item's real name,
// which is what the export's `Output` holds; `txt=` is only how it is
// displayed, so a parser reading the label would join nothing.
const Regex& linked_item() {
  static const Regex pattern("\\{\\{plinkt\\|([^|}]+)");
  return pattern;
}
// A footnote marker, which lands inside the level and rate cells alike.
std::string without_refs(std::string_view text) {
  static const Regex ref("<ref.*?(?:/>|</ref>)", text::kDotAll);
  return ref.sub(text, "");
}
// Every run of `digits` or more digits and commas, as a number.
std::vector<double> figures(std::string_view text, int digits = 4) {
  static const Regex four("[\\d,]{4,}"), five("[\\d,]{5,}");
  std::vector<double> out;
  for (const Match& found : (digits == 4 ? four : five).all(text)) out.push_back(text::must(found[0]));
  return out;
}
std::string together(const Cells& cells, std::size_t from = 0, std::size_t to = std::string::npos) {
  std::string out;
  for (std::size_t at = from; at < std::min(to, cells.size()); ++at) (out += at > from ? " " : "") += cells[at];
  return out;
}
std::vector<double> numbers(const Cells& cells, std::size_t from) {
  std::vector<double> out;
  for (std::size_t at = from; at < cells.size(); ++at)
    if (const auto value = number(cells[at])) out.push_back(*value);
  return out;
}
std::optional<std::string> item_in(std::string_view text) {
  const auto found = linked_item().search(text);
  return found ? std::optional(std::string(py::strip((*found)[1]))) : std::nullopt;
}

// `Shortcuts`: the object, its Agility level, and the xp one use pays.
//
// Rows with no experience (`{{NA}}`) are dropped rather than zeroed - a
// grapple shortcut that pays nothing is not a training method, and a zero
// would divide into an infinite rate downstream.
RowList parse_shortcuts(std::string_view text) {
  static const Regex levelled("\\{\\{SCP\\|(?P<skill>[A-Za-z ]+)\\|(?P<level>\\d+)");
  RowList out;
  for (const Cells& cells : rows(table_with(text, {"!Level(s)", "!XP"}))) {
    if (cells.size() < 6) continue;
    std::optional<int> level;
    for (const Match& found : levelled.all(cells[0]))
      if (found[1] == "Agility") level = static_cast<int>(text::must(found[2]));
    const std::string name = name_in(cells[2]);
    const double experience = number(cells[5]).value_or(0);
    if (level && !name.empty() && experience != 0) out.push_back({name, *level, experience, {}});
  }
  return out;
}

// `Agility`'s full course list: level, course, experience per hour.
RowList parse_courses(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(text, {"Experience per hour"}))) {
    if (cells.size() < 4) continue;
    const auto level = number(cells[0]), rate = number(cells[3]);
    const std::string name = name_in(cells[1]);
    if (level && !name.empty() && rate.value_or(0) != 0) out.push_back({name, static_cast<int>(*level), 0, rate});
  }
  return out;
}

// `Stall/Thievable`: level, xp a steal, and the wiki's own max xp/hour.
//
// **`remote/gathering.py` reads the same page for the column beside this
// one.** This takes `Max XP/Hr`; that takes the `Respawn Time` the wiki
// computed it from, because a restock time is a *floor* the model can put a
// rolling time against and a maximum is not. They therefore agree exactly
// wherever a stall is restock-bound, which is every stall the wiki tabulates
// a rate for - an identity rather than a corroboration, and
// `costing/gathering.py` says so where it matters.
//
// The last column is already `3600 / respawn * xp`, so the arithmetic is
// upstream's rather than a second copy of it here.
RowList parse_stalls(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(text, {"Respawn Time"}))) {
    const std::string name = name_in(cells[0]);
    const auto real = numbers(cells, 1);
    if (name.empty() || real.size() < 2) continue;
    Row row{name, static_cast<int>(real[0]), real[1], {}};
    for (std::size_t at = 2; at < real.size(); ++at)
      if (real[at] > row.experience) row.xp_per_hour = real[at];
    out.push_back(std::move(row));
  }
  return out;
}

struct Pocket {
  std::vector<std::string> names;
  int level;
  double experience;
};
// `(names, level, experience)` per row of `Thieving`'s NPC table.
//
// **The row rather than the name**, which is what `parse_pickpockets`
// flattens away: one row is one NPC written several ways - a disambiguated
// page plus its display text, or `Man`/`Woman`/`Citizen` - and only one of
// those spellings has the page carrying the success chart. Grouping is what
// lets `Elf` inherit `Elf (Thieving)`'s curve, which is eight of the
// twenty-seven names that join.
std::vector<Pocket> pockets(std::string_view text) {
  std::vector<Pocket> out;
  for (const Cells& cells : rows(table_with(text, {"100% success lvl"}))) {
    auto names = wikitable::names_in(together(cells, 0, 2));
    const auto found = numbers(cells, 0);
    if (!names.empty() && found.size() >= 2) out.push_back({std::move(names), static_cast<int>(found[0]), found[1]});
  }
  return out;
}
// `Thieving`'s thievable NPCs: level and xp per successful pickpocket.
RowList parse_pickpockets(std::string_view text) {
  RowList out;
  for (const Pocket& pocket : pockets(text))
    for (const std::string& name : pocket.names) out.push_back({name, pocket.level, pocket.experience, {}});
  return out;
}

// Each log's Firemaking level and the experience burning one pays.
//
// **Burning a log is not a `{{Recipe}}`**, so the recipe bucket has only
// *pyre* logs and the skill was left with one rated method above level 75.
// The plain table on the skill's own page has all of them - normal logs 40
// xp at level 1, oak 60 at 15, willow 90 at 30 - and `costing/heuristics.py`
// turns that into a rate.
//
// Keyed by the **log**, which is what the export's `Burn ~|oak logs|~`
// challenge names in its `Items`.
RowList parse_burning(std::string_view text) {
  const std::string_view table = table_with(text, {"Experience"});
  const auto body = rows(table);
  const std::size_t width = wikitable::common_width(body);
  const auto at_level = wikitable::column_index(table, {"level"}, width), at_item = wikitable::column_index(table, {"item"}, width),
             at_xp = wikitable::column_index(table, {"experience"}, width);
  RowList out;
  if (body.empty() || !at_level || !at_item || !at_xp) return out;
  for (const Cells& cells : body) {
    if (cells.size() <= std::max({*at_level, *at_item, *at_xp})) continue;
    const auto level = number(cells[*at_level]);
    const std::string name = name_in(cells[*at_item]);
    const double experience = number(cells[*at_xp]).value_or(0);
    if (level && !name.empty() && experience != 0) out.push_back({name, static_cast<int>(*level), experience, {}});
  }
  return out;
}

// Each log's Woodcutting level and the experience an hour cutting it pays.
//
// **The one gathering skill the wiki tabulates per item.** Mining's ore table
// and Fishing's fish table publish experience per *action* and stop there,
// which is the number `Module:Skill calc` already carries and not the one a
// rate needs; only `Pay-to-play Woodcutting training` gives an hourly figure
// for every log. So this reads that table and the other two gathering skills
// stay on their guide joins - see this module's docstring.
//
// Joined on the item, `Output` to `{{plinkt}}`'s first parameter, which made
// all sixteen rows join and left none over. That is a whole-string comparison
// of two item names, so there is nothing fuzzy here either.
//
// **The bottom of a range, not the top.** Teak reads `90,000-255,000` because
// the upper figure is 2-tick manipulation, which the page describes as
// "difficult and click-intensive"; the same table's own note says "without
// tick-manipulation, the experience is 90,000 per hour". Quoting the top
// would price every climb on a technique almost nobody sustains - and it is
// the opposite of the convention `parse_mark_rate` follows, deliberately: a
// mark rate's range is which *course* you pick, where this one is how well
// you click.
RowList parse_woodcutting(std::string_view text) {
  RowList out;
  for (const std::string_view table : tables(text))
    for (const Cells& cells : rows(table)) {
      if (cells.size() < 4) continue;
      const auto item = item_in(cells[0]);
      if (!item) continue;
      const auto level = number(without_refs(cells[1]));
      const auto rates = figures(without_refs(cells[3]));
      if (level && !rates.empty()) out.push_back({*item, static_cast<int>(*level), 0, std::ranges::min(rates)});
    }
  return out;
}

// `Level 43/57-73: ` at the front of a guide's section title.
//
// A `(Level)` heading's own words, so the technique's name is what is left.
const Regex& level_prefix() {
  static const Regex pattern("^Levels?\\s+[\\d/\\x{2013}\\x{2014}-]+\\s*:\\s*", text::kIgnoreCase);
  return pattern;
}
// What a title calls its subject, and the same without a plural `s`.
std::vector<std::string> title_names(std::string_view title) {
  const std::string bare = level_prefix().sub(title, "");
  std::vector<std::string> out{std::string(py::strip(bare))};
  if (out[0].ends_with('s') && !out[0].ends_with("ss")) out.push_back(out[0].substr(0, out[0].size() - 1));
  return out;
}

struct Section {
  std::string_view title, body;  // the body from its heading on
};
// Each section of `text`, as (heading, body including the heading).
std::vector<Section> sections(std::string_view text) {
  static const Regex heading("^={2,4}\\s*(.+?)\\s*={2,4}\\s*$", text::kMultiline);
  const auto marks = heading.all(text);
  std::vector<Section> out;
  for (std::size_t at = 0; at < marks.size(); ++at) {
    const std::size_t end = at + 1 < marks.size() ? marks[at + 1].start() : text.size();
    out.push_back({marks[at][1], text.substr(marks[at].start(), end - marks[at].start())});
  }
  return out;
}
std::string_view section_about(std::string_view text, std::string_view subject) {
  for (const Section& section : sections(text))
    if (section.title.contains(subject)) return section.body;
  return {};
}

// Every `level -> XP/h` table in `text`, keyed by the heading above it.
//
// Shared by Hunter and Fishing, whose training pages are the same shape and
// unlike every other table here: the rate is a curve down the page and the
// *technique* is named by the section heading rather than by a column. What
// differs is how many of those headings name something the export also
// names - see each caller.
RowList heading_rates(std::string_view text) {
  RowList out;
  for (const auto& [title, body] : sections(text))
    for (const std::string_view table : tables(body)) {
      if (!table.contains("XP/h")) continue;
      std::size_t columns = 0;
      for (const std::string_view line : text::splitlines(table))
        columns += line.starts_with('!') && py::strip(text::lstrip(py::strip(line), '!')).starts_with("XP/h");
      for (const Cells& cells : rows(table)) {
        const auto level = number(without_refs(cells[0]));
        const auto rates = figures(together(cells, 1));
        if (!level || rates.empty() || *level > 99) continue;
        for (std::string& name : title_names(title)) out.push_back({std::move(name), static_cast<int>(*level), 0, columns > 1 ? rates.back() : rates.front()});
        break;
      }
    }
  return out;
}

// The rate a section states in words, for the sections holding no table.
//
// **Hunter publishes most of its rates in prose**, one section per creature:
// `Players can gain around 13,000 experience per hour.` The heading is still
// structure - it names the creature and the level the method opens at - and
// what changes is only where the number is read from, so this walks the same
// sections `_heading_rates` does and takes the ones it left behind.
//
// Two rules, both of them the conservative reading this project already
// takes elsewhere:
//
// - **The lowest figure the section quotes.** A section states several: a
//   range (`20,000-28,000`), a better rate with more traps, a better one
//   with an alternate account feeding supplies, a level-99 ceiling. Taking
//   the minimum is the same choice as `parse_woodcutting` taking the bottom
//   of a published range and `_heading_rates` taking a table's first row.
// - **The level the heading opens at**, since there is no table column to
//   read one from. `Levels 29-43: Swamp lizards` is a level 29 method.
//
// A section holding an `XP/h` table is skipped, so the two readers never
// describe the same technique and the table - which resolves a whole curve -
// always wins.
RowList prose_rates(std::string_view text) {
  static const Regex rate("([\\d,]{3,})(?:\\s*[\\x{2013}\\x{2014}-]\\s*[\\d,]{3,})?\\s*(?:experience|xp)\\s+per\\s+hour", text::kIgnoreCase), digits("\\d+");
  RowList out;
  for (const auto& [title, body] : sections(text)) {
    const auto levels = level_prefix().match(title);
    if (!levels || std::ranges::any_of(tables(body), [](std::string_view table) { return table.contains("XP/h"); })) continue;
    const auto opens = digits.search((*levels)[0]);
    std::vector<double> rates;
    for (const Match& found : rate.all(body)) rates.push_back(text::must(found[1]));
    if (!opens || rates.empty()) continue;
    for (std::string& name : title_names(title)) out.push_back({std::move(name), static_cast<int>(text::must((*opens)[0])), 0, std::ranges::min(rates)});
  }
  return out;
}

// Falconry, whose one section is three creatures in a bulleted list.
//
// `* [[Spotted kebbit]]s (43-57) give 60,000 up to 70,000.` - the heading
// names the *technique* and so joins nothing, exactly like Fishing's `Fly
// fishing`, but each bullet links the creature it describes and the export
// has a challenge per kebbit. So the bullet is the row here and the link is
// the name, which is wikitext structure rather than prose.
//
// The level comes from the bullet's own parenthetical range and the rate is
// the lowest figure in the bullet, both for the reasons `_prose_rates`
// states. Bullets naming no creature the export knows simply miss.
RowList quarry_rows(std::string_view text) {
  static const Regex bullet("^\\*\\s*\\[\\[([^\\]|]+?)(?:\\|[^\\]]*)?\\]\\]"), opens("\\((\\d{1,2})\\s*[+\\x{2013}\\x{2014}-]");
  RowList out;
  for (const Section& section : sections(text))
    for (const std::string_view line : text::splitlines(section.body)) {
      const auto found = bullet.match(line);
      if (!found) continue;
      const std::string_view rest = line.substr(found->end());
      const auto level = opens.search(rest);
      const auto rates = figures(rest, 5);
      if (level && !rates.empty()) out.push_back({std::string(py::strip((*found)[1])), static_cast<int>(text::must((*level)[1])), 0, std::ranges::min(rates)});
    }
  return out;
}

RowList renamed(const RowList& found, const std::map<std::string, std::string>& names) {
  RowList out;
  for (Row row : found)
    if (const auto name = names.find(row.name); name != names.end()) {
      row.name = name->second;
      out.push_back(std::move(row));
    }
  return out;
}

// Barbarian Fishing, as the three methods its own table already is.
//
// **The wiki's level breakpoints are the export's challenge levels.** The
// table steps at 48, 58 and 70, which is exactly where leaping trout, salmon
// and sturgeon unlock, so what looks like one technique with a curve is three
// challenges with a rate each - and the band walk then uses the right one at
// the right level with no curve support needed. That correspondence is why
// this is a structural join rather than a guess: the rows *are* the fish.
//
// **The AFK column, and this skill's own share of it.** The table gives
// `XP/h (AFK)` before `XP/h (3-tick)`, so unlike Hunter's `Alt`/`Solo` the
// conservative group is the *first* rather than the last - which is why this
// reads the column explicitly instead of reusing `_heading_rates`' position
// rule. Within it, the `Fishing` column rather than the `Total`: barbarian
// fishing really does pay Strength and Agility as well (48,000 Fishing
// against 56,800 total at level 70), but those belong to those skills and
// crediting them here would price one action into three climbs.
//
// The Fishing headings that name one fish rather than a technique, mapped to
// the export's name for it. The rest cover several fish each and are
// deliberately not joined. Written out rather than derived by stripping
// `Raw `: two of the four need it and two do not, so a rule would be a rule
// with as many exceptions as cases - and this is the same kind of small,
// auditable table `COURSE_ALIASES` already is.
// Barbarian Fishing's table rows, by the Fishing level each one states, to
// the export's name for the fish caught at that level. **The wiki's own
// breakpoints are the export's challenge levels** - 48, 58 and 70 are exactly
// where leaping trout, salmon and sturgeon unlock - so the technique's curve
// is already three methods and needs no curve support to model. Its rows at
// 80, 90 and 99 are the sturgeon method again at higher level and have no
// challenge of their own; dropping them leaves sturgeon at its level-70
// figure, which is the conservative end.
RowList barbarian_rows(std::string_view text) {
  static const std::map<int, std::string> fish = {{48, "Leaping trout"}, {58, "Leaping salmon"}, {70, "Leaping sturgeon"}};
  std::size_t start = text.find("== Barbarian Fishing");
  if (start == std::string_view::npos) start = text.find("Barbarian Fishing");
  RowList out;
  if (start == std::string_view::npos) return out;
  for (const std::string_view table : tables(text.substr(start))) {
    if (!table.contains("XP/h (AFK)")) continue;
    for (const Cells& cells : rows(table)) {
      const auto level = number(without_refs(cells[0]));
      const auto name = level ? fish.find(static_cast<int>(*level)) : fish.end();
      if (name == fish.end()) continue;
      if (const auto rates = figures(together(cells, 1)); !rates.empty()) out.push_back({name->second, name->first, 0, rates[0]});
    }
    break;
  }
  return out;
}

// Fishing rates, for the four techniques that are named after a fish.
//
// **Most of this page cannot be joined and that is the finding, not a
// shortfall.** Its headings name *techniques* - `Fly fishing`, `Barbarian
// Fishing`, `Drift net fishing`, `Tempoross`, `Minnows` - and a technique
// covers several fish where the export has one challenge per fish. Mapping
// `Fly fishing` onto both `Raw trout` and `Raw salmon` would be a hand-built
// table of exactly the kind `COURSE_ALIASES` is, and it would still have to
// choose one rate for a curve that doubles across the technique's range.
//
// Four headings do name one fish, and those join like Hunter's: `Monkfish`,
// `Karambwan`, `Infernal eel`, `Sacred eel`. Their curves are nearly flat
// (karambwan 29,000 at 65 to 31,000 at 99), which is what makes taking the
// lowest row honest here where it would not be for fly fishing.
//
// Everything else keeps its money-making-guide join. Checked rather than
// assumed: the guides' figures agree with this page where both cover a
// method - the salmon rate in use is 25,432 against the page's own 25,000
// AFK at that level - so the guides are not being overridden by a better
// source, only supplemented where they have nothing.
RowList parse_fishing(std::string_view text) {
  RowList out = renamed(heading_rates(text), {{"Monkfish", "Raw monkfish"}, {"Karambwan", "Raw karambwan"}, {"Infernal eel", "Infernal eel"}, {"Sacred eel", "Sacred eel"}});
  std::ranges::move(barbarian_rows(text), std::back_inserter(out));
  return out;
}
// Mining rates, for the three headings that name a rock.
//
// **An earlier pass refused this page and was wrong.** It reads the ore
// table (experience per *action*, which `Module:Skill calc` already carries)
// and the `! Method ! Levels ! XP/h !` summary (prose method names), and
// concluded from those two that nothing joined. It stopped before the
// section headings - the one shape already proven to work on Hunter - where
// `Granite`, `Gem rocks` and `Calcified rocks` each own a `level -> XP/h`
// table and each names a rock the export names.
//
// **The tick-manipulated column comes first here**, as it does on the Hunter
// page and unlike the Fishing one, so `_heading_rates`' last-column rule
// already picks the honest figure: granite 87,000 rather than the 134,498
// tick-perfect benchmark, gem rocks 46,000 rather than 93,000, calcified
// 23,500 rather than 40,000.
//
// Still unjoined and named as such: iron ore, sandstone and Motherlode Mine
// have their rates only in that summary table's prose, in ranges qualified by
// level and by gear (`45,000-55,000 below level 60`). Iron's is the one that
// matters most and is a hand entry in `heuristics/overrides.json` instead.
//
// The Mining headings that name a rock the export also names, mapped to the
// export's name for it. `_names` offers a heading under both spellings, so
// these keys are the singular ones; the values are what the challenge
// carries, which is plural for two of the three.
RowList parse_mining(std::string_view text) {
  return renamed(heading_rates(text), {{"Granite", "Granite"}, {"Gem rock", "Gem rocks"}, {"Calcified rock", "Calcified rocks"}});
}
// What each Hunter technique pays an hour, at the level it opens.
//
// **Hunter publishes a rate per technique, not per creature**, and its
// tables are `Hunter level -> XP/h` curves rather than one figure per row -
// a different shape from every other table here. The technique is named by
// the *section heading* that owns the table, which is wikitext structure
// rather than prose, so the join is a whole-string comparison after two
// stated normalisations: the heading's `Levels 73-99: ` prefix comes off,
// and a plural `s` does. Four of the six tabled sections join - `Black
// chinchompas`, `Maniacal monkeys`, `Carnivorous chinchompas`, `Herbiboar` -
// and the two that do not are activities with no one creature to name
// (`Drift net fishing`, `Hunters' Rumours`), which is a correct miss.
//
// **But only six of this page's twenty-two sections hold a table at all**,
// and reading those alone left 10 rated of Hunter's 88 methods. The rest
// state their rate in words - `Players can gain 31,000 experience per hour
// with two traps` - which is why this is the one parser here that reads
// prose, through `_prose_rates`. That is a real loss of robustness and it is
// bounded deliberately: the *heading* still supplies the name and the level,
// so a rephrasing costs a rate rather than mis-joining one, and the number
// must sit immediately before the words `experience per hour`.
//
// Falconry is the third shape, `_quarry_rows`: one section covering three
// kebbits, each with its own bullet, its own level range and its own rate.
//
// **The first row and the last column**, both deliberately conservative and
// both matching decisions already made here. The first row is the lowest
// level the table quotes, which is the rate at the level the method opens -
// the same choice `PICKPOCKET_CYCLE_SECONDS` is calibrated against, for a
// rate that climbs with level. The last `XP/h` column is the unassisted one
// where a table splits: black chinchompas quote `Alt` before `Solo` and
// carnivorous ones `Tick manip.` before `No tick manip.`, so the last column
// is the figure a player gets without a second account or 2-tick clicking -
// the same reasoning as `parse_woodcutting` taking the bottom of its range.
//
// The export disambiguates a creature from its item with a ` (Hunter)`
// suffix (`Black chinchompa (Hunter)`), which `heuristics._join_keys`
// strips; nothing about that is done here.
RowList parse_hunter(std::string_view text) {
  RowList out = prose_rates(text);
  std::ranges::move(quarry_rows(text), std::back_inserter(out));
  std::ranges::move(heading_rates(text), std::back_inserter(out));
  return out;
}

// What each potion pays an hour, from the per-item tables.
//
// **The one page where the rate is already tabulated per item and literal.**
// Unlike Crafting and Fletching, whose figures are MediaWiki `{{#var:}}` and
// `{{#expr:}}` expressions that wikitext cannot yield, Herblore's tables
// carry `| 3 | Attack potion | ... | 25 | 62,500 |` outright - so this reads
// them with no evaluation and no rendered-HTML fetch.
//
// **The first `{{plinkt}}` in a row is the potion**; the two after it are its
// base and secondary, which are ingredients rather than methods and must not
// be emitted. That is why this cannot use a naive "every plinkt is a row"
// walk the way `parse_woodcutting` does.
//
// **Both the name and its `pic=` are emitted**, because the export keys by
// dose - `attack potion(3)` - where the wiki names the potion and puts the
// dosed form in `pic=`. Measured over the page: the bare name joins 45 of
// the challenges and the `pic=` form another 35, and emitting both costs a
// duplicate lookup key rather than a decision about which is right.
RowList parse_herblore(std::string_view text) {
  static const Regex whole("\\{\\{plinkt\\|([^}]+)\\}\\}");
  RowList out;
  for (const std::string_view table : tables(text)) {
    const auto body = rows(table);
    if (!table.contains("plinkt") || body.empty()) continue;
    const std::size_t width = wikitable::common_width(body);
    const auto at_rate = wikitable::column_index(table, {"xp hour", "xp h"}, width), at_level = wikitable::column_index(table, {"level"}, width);
    if (!at_rate || !at_level) continue;
    for (const Cells& cells : body) {
      if (cells.size() <= std::max(*at_rate, *at_level)) continue;
      const auto level = number(without_refs(cells[*at_level])), rate = number(without_refs(cells[*at_rate]));
      if (!level || !rate || *rate <= 0) continue;
      const auto holder = std::ranges::find_if(cells, [](const std::string& cell) { return whole.search(cell).has_value(); });
      if (holder == cells.end()) continue;
      const auto linked = whole.search(*holder);
      const auto parts = text::split((*linked)[1], "|");
      std::vector<std::string> names{std::string(py::strip(parts[0]))};
      // A potion pictured under another name is filed under both: the export may use either.
      for (std::size_t at = 1; at < parts.size(); ++at)
        if (const std::string_view part = py::strip(parts[at]); part.starts_with("pic=")) {
          if (const std::string_view picture = py::strip(part.substr(4)); !picture.empty() && picture != names[0]) names.emplace_back(picture);
          break;
        }
      for (std::string& name : names) out.push_back({std::move(name), static_cast<int>(*level), 0, rate});
    }
  }
  return out;
}

// Each dart tier's Fletching level and the experience one dart pays.
//
// **Experience per *dart*, never per hour**, which is the whole reason this
// table can be read at all: dart fletching is one of the few actions in the
// game the tick system does not gate, so no page publishes an hourly figure
// for it and none could - the rate is however fast a person can click. The
// wiki says 2-4 sets a tick is reachable on mobile and declines to turn that
// into a number. `heuristics.DART_CYCLE_SECONDS` is where that decision is
// made and stated, the same separation this module already keeps for
// shortcuts and pickpockets.
//
// Eight tiers, and their levels are the export's challenge levels exactly -
// 10, 22, 37, 52, 67, 81, 90, 95 - so every row joins on the `{{plinkt}}`
// name, which is the export's `Output`.
RowList parse_darts(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(text, {"|XP/dart"}))) {
    const auto item = item_in(together(cells));
    const auto level = number(cells[0]);
    const auto paid = numbers(cells, 1);
    if (level && item && !paid.empty() && paid[0] != 0) out.push_back({*item, static_cast<int>(*level), paid[0], {}});
  }
  return out;
}

// Pyramid Plunder, as the three methods its own table already is.
//
// The table is `Thieving levels -> XP/hour` over bands rather than one row
// per thing, which is the shape that made Fishing's techniques unjoinable -
// except that here the bands' opening levels **are** three of the export's
// eight `Access the Nth room of Pyramid Plunder` challenges, so it resolves
// into one rate per challenge with nothing invented.
//
// `PLUNDER_BY_LEVEL` carries the export's phrasing because the join runs
// through the task's own words - the challenge names no object and no NPC,
// having none - and that is the same small auditable table `COURSE_ALIASES`
// already is. The low end of each band is the level, as everywhere else.
//
// The Thieving *training guide*, not the skill page `THIEVING_PAGE` reads -
// the pickpocket table is on the latter and Pyramid Plunder is only here.
//
// The Pyramid Plunder rows the wiki publishes, by the Thieving level each
// band opens at, mapped to the export's name for the room that opens there.
// **The wiki's breakpoints are the export's challenge levels** - 71, 81 and
// 91 are exactly where the sixth, seventh and eighth rooms unlock - so the
// minigame's curve is already three methods and needs no curve support, the
// same coincidence that made Barbarian Fishing tractable. The five rooms
// below have no published rate at all: the guide says the rates before 91
// are "much lower" and declines to quote one, so they are refused rather
// than given the level-71 figure.
const std::map<int, std::string> kPlunderByLevel = {{71, "Sixth room of Pyramid Plunder"}, {81, "Seventh room of Pyramid Plunder"}, {91, "Eighth room of Pyramid Plunder"}};
RowList parse_plunder(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(section_about(text, "Pyramid Plunder"), {"XP/hour"}))) {
    const auto level = number(cells[0]), rate = cells.size() > 1 ? number(cells[1]) : std::nullopt;
    const auto room = level ? kPlunderByLevel.find(static_cast<int>(*level)) : kPlunderByLevel.end();
    if (room != kPlunderByLevel.end() && rate.value_or(0) != 0) out.push_back({room->second, room->first, 0, rate});
  }
  return out;
}

// The Guardians of the Rift curve, as bands rather than as one figure.
//
// **A minigame's rate depends on the player's level and not on which rune
// comes out of it**, so this table is `Runecraft level -> XP/h` over five
// bands and there is nothing in it to join a challenge name to. The bands
// are the rows, named after the minigame itself; `heuristics._gotr_rates`
// is what applies them to the twelve `with guardian essence` challenges.
//
// Deliberately reading only the Runecraft column. The same table publishes
// the passive Crafting and Mining the minigame also pays, which are real but
// belong to those climbs and would be a second, separate join.
//
// The Runecraft training guide, read for the Guardians of the Rift table.
RowList parse_gotr(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(section_about(text, "Guardians of the Rift"), {"Runecraft"}))) {
    const auto level = number(cells[0]), rate = cells.size() > 1 ? number(cells[1]) : std::nullopt;
    if (level && rate.value_or(0) != 0 && *level <= 99) out.push_back({"Guardians of the Rift", static_cast<int>(*level), 0, rate});
  }
  return out;
}

// What one full sack pays at each seed's level.
constexpr double kTitheSackMultiplier = 1610.0;
std::vector<std::pair<int, double>> tithe_tiers(std::string_view minigame) {
  // Experience one full 100-fruit sack pays, as a multiple of the fruit's
  // *harvest* experience. **Derived from the Rewards section's own stated
  // mechanics, not from a table**, which is what lets it price the two tiers
  // the guide refuses to quote:
  //
  //   harvesting 100 fruits          100h
  //   depositing the first 74        74 x 10h   (a deposit pays ten times harvest)
  //   the 75th, doubled              2 x 10h
  //   the 75th's milestone bonus     250h       ("250 times the harvest rate")
  //   the 76th to 100th, doubled     25 x 20h
  //                                  --------
  //                                  1,610h
  //
  // At h = 6/14/23 that is 9,660, 22,540 and 37,030 - the wiki's own published
  // per-sack totals, to the experience point, for all three fruits. Pinned by
  // `tests/test_skill_tables.py`.
  //
  // The minigame's own page, read for the mechanics the training guide omits -
  // see `parse_tithe`.
  static const Regex seed("\\[\\[(?:Golovanova|Bologano|Logavano) seed\\]\\]s?\\s*\\(\\{\\{SCP\\|Farming\\|(\\d{1,2})\\}\\}\\)");
  static const Regex bonus("(\\d{1,3}) times the harvest experience rate[^.]{0,80}?([\\d,]{3,}),\\s*([\\d,]{3,}),\\s*(?:or|and)\\s*([\\d,]{3,})\\s*experience", text::kDotAll);
  std::vector<int> levels;
  for (const Match& found : seed.all(minigame)) levels.push_back(static_cast<int>(text::must(found[1])));
  const auto stated = bonus.search(minigame);
  if (levels.size() != 3 || !stated) return {};
  const double multiple = text::must((*stated)[1]);
  if (multiple <= 0) return {};
  std::ranges::sort(levels);
  std::vector<std::pair<int, double>> out;
  for (std::size_t at = 0; at < 3; ++at) out.emplace_back(levels[at], kTitheSackMultiplier * (text::must((*stated)[at + 2]) / multiple));
  return out;
}

// Tithe Farm's three tiers, from one published rate and the mechanics.
//
// **The guide states one figure for a minigame with three seeds**: "From
// level 74 onwards, players can get around 90,000-100,000 experience per
// hour." Golovanova (34) and Bologano (54) get no number anywhere, and this
// used to return the level-74 row alone and leave them unrated - which meant
// a map could not train Farming at the minigame until 74, when the game lets
// it from 34.
//
// **Lending them the 74 figure would still be wrong, so this computes the
// ratio instead.** The minigame's own page states its reward mechanics, and
// they close: a full sack is `TITHE_SACK_MULTIPLIER` times the fruit's
// harvest experience, which reproduces the wiki's three published per-sack
// totals exactly. So the *shape* of the curve is the wiki's arithmetic and
// only its *scale* is the published figure - one sack's duration, fixed so
// the level-74 tier reads the 90,000 already trusted here. The two lower
// tiers then fall out of their own experience per sack rather than being
// invented, and they land far below it: roughly 23,000 and 55,000.
//
// **Anchored on the bottom of the published range**, as everywhere else in
// this module. The page's own "100 fruits in roughly 19 minutes" would put
// the top tier at ~117,000/hr instead, which is above what the guide claims
// anyone gets, so it is not used as the scale.
//
// `minigame` is the `Tithe Farm` page. Without it this degrades to the single
// published row, which is what a cache fetched before that page was read
// holds.
RowList parse_tithe(std::string_view text, std::string_view minigame) {
  static const Regex stated("[Ff]rom level (\\d{1,2}) onwards.{0,120}?([\\d,]{3,})(?:\\s*[\\x{2013}\\x{2014}-]\\s*[\\d,]{3,})?\\s*(?:experience|xp)\\s+per\\s+hour", text::kDotAll);
  const std::string name(kTitheCategory);
  const auto found = stated.search(section_about(text, kTitheCategory));
  if (!found) return {};
  const int anchor_level = static_cast<int>(text::must((*found)[1]));
  const double anchor_rate = text::must((*found)[2]);
  const auto tiers = tithe_tiers(minigame);
  const auto anchor = std::ranges::find(tiers, anchor_level, &std::pair<int, double>::first);
  if (anchor == tiers.end() || anchor->second <= 0) return {{name, anchor_level, 0, anchor_rate}};
  const double hours = anchor->second / anchor_rate;
  RowList out;
  for (const auto& [level, sack] : tiers) out.push_back({name, level, 0, sack / hours});
  return out;
}

// The Barracuda trials, nine rows of trial against rank.
//
// **The fastest Sailing experience from level 30**, and the reason the skill
// stopped being refused outright: when `estimate.UNRATED_SKILLS` was written
// nothing published a rate for any of Sailing's 27 methods, and this table
// is one of four places that now do.
//
// **It is no longer what the estimator spends, and is kept for what it is
// instead.** `costing/barracuda.py` prices all nine from each trial's own
// reward table and supersedes every row here, landing on the same figures to
// the experience point - because what this parses is not an observation but a
// sum somebody wrote down. So the rows keep being scraped and
// `tests/test_costing_barracuda.py` asserts the model against them: a game
// update that moves a trial's experience arrives here first, and the next
// `chunksim heuristics` turns it into a failing test rather than a silent
// disagreement. Delete this and the model has nothing to check itself against.
//
// Regular in a way that needs no mapping table - `level | trial | (xp/trial,
// xp/hour) x 3` - so the export's phrasing is a format string rather than a
// hand-written list: the trial comes from the row's own wiki link and the
// rank from `BARRACUDA_RANKS`, giving `Complete <trial> at <rank> rank`,
// which is the challenge name exactly.
//
// Every figure is `{{formatnum:{{#expr:... round 0}}}}`, which is why this
// is the one parser here that reaches for `wiki.parse_amount` rather than
// `wikitable.number` - the cells hold no bare digits at all, and reading the
// first number out of one would take a component of the sum. **The Gwenith
// Glide's Marlin cell holds two** figures, the second with a crystal
// extractor; taking the first is the conservative end, as everywhere else.
RowList parse_sailing(std::string_view text) {
  // One `{{formatnum:{{#expr:...}}}}` block. **A cell may hold two** - the
  // Gwenith Glide's Marlin figure is quoted again with a crystal extractor on
  // a line of its own - and taking the first is the conservative end, the same
  // choice as the bottom of a published range everywhere else here. Without
  // this the cell reads as two templates, which `wiki.parse_amount` correctly
  // refuses, and the best trial in the game silently goes unrated.
  //
  // The three difficulty ranks every Barracuda trial is run at, in the order
  // the guide's header puts them and the order the export names them. A fixed
  // game concept rather than a parse, and short enough to read.
  static const Regex formatted("\\{\\{formatnum:\\{\\{#expr:[^{}]*\\}\\}\\}\\}");
  static constexpr const char* kRanks[] = {"Swordfish", "Shark", "Marlin"};
  RowList out;
  for (const Cells& cells : rows(table_with(text, {"XP / Hour"}))) {
    const auto level = number(cells[0]);
    const std::string trial = cells.size() > 1 ? name_in(cells[1]) : std::string();
    if (!level || trial.empty()) continue;
    for (std::size_t rank = 0; rank < std::size(kRanks); ++rank) {
      const std::string cell = 3 + rank * 2 < cells.size() ? cells[3 + rank * 2] : std::string();
      const auto stated = formatted.search(cell);
      const auto rate = wiki::parse_amount(stated ? (*stated)[0] : std::string_view(cell));
      if (rate.value_or(0) != 0) out.push_back({"Complete " + trial + " at " + kRanks[rank] + " rank", static_cast<int>(*level), 0, rate});
    }
  }
  return out;
}

// What one cooked item pays, from the skill page's `Types of food`.
//
// **Experience per action, like `parse_darts`, and for a related reason**:
// nothing publishes an hourly figure per food because the pace is the same
// for all of them. It is the range's, not the item's - four ticks a cook -
// so one table plus one constant describes the whole skill, and
// `heuristics.COOK_CYCLE_SECONDS` is where that constant is stated.
//
// **Only the `Meat / fish` section, and that restriction is the whole of the
// judgement here.** Those foods are one raw item on a range: the published
// experience *is* the action, and the raw fish is priced by the item walk.
// The page's other tables are pies, cakes and stews - several ingredients
// assembled over several steps, where the range action this constant
// describes is the last and cheapest of them. Read whole, the table put
// `curry` at **365,596/hr with its ingredients free** and it topped the
// climb, which is the documented material bias picking a method nobody would
// train on. So they are refused rather than flattered.
//
// The `{{plinkt}}` names the *cooked* item, which is what the export's
// `Output` holds.
RowList parse_cooking(std::string_view text) {
  RowList out;
  for (const std::string_view table : tables(section_about(text, "Meat / fish"))) {
    const auto headers = wikitable::header_columns(table);
    if (!std::ranges::contains(headers, std::string("level")) || !std::ranges::contains(headers, std::string("xp"))) continue;
    for (const Cells& cells : rows(table)) {
      const auto item = item_in(together(cells));
      const auto level = number(cells[0]);
      const auto paid = numbers(cells, 1);
      if (item && level && !paid.empty() && paid[0] != 0 && *level <= 99) out.push_back({*item, static_cast<int>(*level), paid[0], {}});
    }
  }
  return out;
}

// Glassblowing, which is the one Crafting table stated in plain figures.
//
// **Crafting's rates are famously `{{#var:}}` and `{{#expr:}}` expressions
// wikitext cannot yield** - which is why the skill has no table here - but
// the molten glass section is the exception: its `XP` and `XP/h` columns are
// literal (`|17.5||30,625`), the hourly one stated in a footnote as 1,750
// items blown an hour. The plinkt names the blown item, which is the
// export's `Output`, so every row joins.
//
// **The published figure assumes the glass to hand**, which is right and is
// also where the interesting cost is: a chunk player buys buckets of sand
// and soda ash from a charter-ship shop, melts them at a furnace, and the
// export models exactly that as `Craft ~|molten glass|~`. Nothing extra is
// needed for it - the challenge declares both inputs as consumed and
// `stores.py` prices the shop, so `effective_xp_per_hour` charges the
// preparation against the blowing on its own.
RowList parse_glassblowing(std::string_view text) {
  RowList out;
  for (const Cells& cells : rows(table_with(section_about(text, "Molten glass"), {"XP/h"}))) {
    const auto item = item_in(together(cells));
    const auto level = number(cells[0]);
    const auto paid = numbers(cells, 1);
    if (item && level && paid.size() >= 2) out.push_back({*item, static_cast<int>(*level), paid[0], paid[1]});
  }
  return out;
}

// Every shortcut `{{Agility info}}` describes on one page.
//
// **Versioned boxes are the normal case, not the exception.** One page often
// holds several shortcuts over the same object - `Pillar (Revenant Caves)`
// has easy, medium and hard - written as `level1`/`xp1`, `level2`/`xp2` and
// so on. An unversioned box is the single-shortcut form and is read as
// version zero.
//
// Each version is named `<page>#<version>` when the box labels it, which is
// also how the export writes the ones it disambiguates
// (`Jutting wall (Zanaris)#Medium`). The bare page name is emitted too, so a
// single-version page joins on the name the list uses.
//
// **An unversioned field covers every version.** `xp` and `failxp` are both
// read that way - a page stating one `xp = 10` beside `level1`/`level2` means
// both versions pay 10, and asking only for `xp1` dropped the page entirely.
//
// Series in the page's success chart are matched to versions **by position**,
// which is how the template writes them and the only correspondence it
// offers. A page with one chart and several versions lends that one curve to
// all of them - right for an object whose versions differ in level rather
// than in mechanism, which is what these are.
std::vector<ShortcutInfo> parse_agility_info(std::string_view text, const std::string& page) {
  // One `{{Agility info}}` invocation - the shortcut's own level, experience and
  // failure experience. Non-greedy to the first line-leading `}}`, because the
  // template's values are one per line and a nested `{{...}}` inside a value
  // would otherwise end the match early.
  //
  // `|key = value` inside a template body, value ending at the line or the next
  // pipe. Keys may carry a version index (`xp1`), which is what `_versioned`
  // reads.
  static const Regex info("\\{\\{Agility info(.*?)\\n\\}\\}", text::kDotAll | text::kIgnoreCase), pair("\\|\\s*([A-Za-z0-9_]+)\\s*=\\s*([^\\n|]*)");
  std::vector<ShortcutInfo> out;
  const auto block = info.search(text);
  if (!block) return out;
  text::Fields fields;
  for (const Match& found : pair.all((*block)[1])) fields[py::lower(found[1])] = py::strip(found[2]);
  const auto figure = [&fields](const std::string& key) { return py::parse_float(text::field(fields, key)); };
  const auto charts = gathering_pages::parse_labelled_success_charts(text);

  std::vector<std::string> versions;
  for (const auto& [key, _] : fields)
    if (key.starts_with("level") && text::is_digits(std::string_view(key).substr(5))) versions.push_back(key.substr(5));
  std::ranges::stable_sort(versions, {}, [](const std::string& digits) { return std::stol(digits); });
  if (versions.empty()) versions.emplace_back();
  for (std::size_t at = 0; at < versions.size(); ++at) {
    const std::string& version = versions[at];
    auto experience = figure("xp" + version);
    if (!experience) experience = figure("xp");
    const auto level = figure("level" + version);
    if (!experience || !level) continue;
    const std::string called = text::field(fields, "version" + version);
    double failed = figure("failxp" + version).value_or(0);
    if (failed == 0) failed = figure("failxp").value_or(0);
    ShortcutInfo row{!version.empty() && !called.empty() ? page + "#" + called : page, static_cast<int>(*level), *experience, failed, {}, {}};
    if (!charts.empty()) {
      const auto& series = charts[0].second;
      const auto& curve = series[at < series.size() ? at : 0];
      row.low = curve.low;
      row.high = curve.high;
    }
    out.push_back(std::move(row));
  }
  return out;
}

// Shortcut pages the wiki's own lists do not link, added by hand.
//
// **The list is not the world.** `shortcut_pages` reads what the `Shortcuts`
// page links, and eight obstacles upstream files as Agility shortcuts are not
// on it in any form - seven appear nowhere, and `Trellis` only in the
// *Agility* page's own `Other` table (a differently-headed list of things the
// world map does not mark with the shortcut icon). Every one has a real
// `{{Agility info}}` and every one is verified the same way: upstream's
// `Objects` names the page exactly, and the page's own `level` equals
// upstream's `Level`.
//
// **A hand list rather than driving the fetch off the export**, which is the
// obvious generalisation and a real architectural change: `chunksim recipes`
// is deliberately the only fetch subcommand that reads a chunkinfo, and
// taking the union of the wiki's list and upstream's `Objects` would make
// this a second. Worth doing the day this list stops being eight rows.
const std::vector<std::string> kExtraShortcutPages = {"A wooden log", "Boulder (Mountain Camp)", "Broken bridge (Lighthouse)", "House window", "Pipe (Underground Pass)", "Rocks (Troll arena)", "Trellis", "Winch"};

}  // namespace

const std::vector<std::string>& pages() {
  static const std::vector<std::string> names = {
      "Shortcuts", "Agility", "Stall/Thievable", "Thieving", "Rooftop Agility Courses", "Firemaking", "Pay-to-play Woodcutting training",
      "Hunter training", "Pay-to-play Fishing training", "Pay-to-play Mining training", "Herblore training", "Template:Table/Fletching/Darts",
      "Thieving training", "Pay-to-play Runecraft training", "Farming training", "Tithe Farm", "Sailing training", "Cooking",
      "Pay-to-play Crafting training"};
  return names;
}

// Export shortcut name -> the wiki's, for the ones no rewrite reaches.
//
// **The residue after `heuristics.shortcut_keys`**, which handles the three
// *structural* differences (`#Version` anchors, a version folded into the
// parenthetical, a bare object). What is left is genuine vocabulary drift and
// has to be written down: an apostrophe in a different place
// (`Rocks (Giant's Plateau)` against `Rocks (Giants' Plateau)`), a spelling
// (`Burg de Rot`/`Burgh de Rott`), a qualifier the wiki has and upstream does
// not (`north of Sophanem`), and the several upstream names only in prose so
// the key is the challenge's own words with the verb stripped.
//
// **Hand-checked one by one, and deliberately not extended by guessing.** A
// word-overlap scorer proposed 21 more and was wrong often enough to be
// useless - it offered `Stepping stone (Shilo Village)` for a house window in
// Aldarin, and put five different Brimhaven Dungeon shortcuts on one
// Lumbridge stepping stone. Those stay unpriced until someone identifies them,
// which is the honest state for a join this project cannot verify.
const std::map<std::string, std::string, std::less<>>& shortcut_aliases() {
  static const std::map<std::string, std::string, std::less<>> names = {
      {"Ditch (Pollnivneach)", "Slope_(Pollnivneach)"},
      {"Low fence", "Fence (Burgh de Rott)"},
      {"Rocks (Giant's Plateau)", "Rocks (Giants' Plateau)"},
      {"Slope (Pollnivneach)", "Slope_(Pollnivneach)"},
      {"Stepping stone (Sophanem)", "Stepping stone (north of Sophanem)"},
      {"ardougne log balance shortcut", "Log balance (East Ardougne)"},
      {"draynor manor fence shortcut", "Broken fence (Draynor Manor)"},
      {"draynor manor stones to champions' guild shortcut", "Stepping stone (Champions' Guild)"},
      {"eagles' peak agility shortcut", "Rocks (Eagles' Peak)"},
      {"falador wall shortcut", "Crumbling wall (Falador)"},
      {"forthos dungeon jump shortcut", "Strange floor (Forthos Dungeon)"},
      {"fremennik slayer dungeon chasm jump shortcut", "Crevice (Fremennik Slayer Dungeon)"},
      {"iorwerth dungeon southern shortcut", "Tight gap (South Iorwerth Dungeon)"},
      {"north-west corner of the catacombs of kourend shortcut", "Stones (Catacombs of Kourend)"},
      {"revenant caves jump (easy) shortcut", "Pillar (Revenant Caves, easy)#Easy"},
      {"revenant caves jump (medium) shortcut", "Pillar (Revenant Caves, medium)#Medium"},
      {"taverley dungeon pipe squeeze to blue dragon lair shortcut", "Obstacle pipe (Taverley Dungeon)"},
      {"taverley dungeon spiked blades jump shortcut", "Strange floor (Taverley Dungeon)"},
      {"trollheim hard cliffside scramble shortcut", "Rocks (Trollheim hard)"},
      {"waterbirth island dungeon crevice shortcut", "Crevice (Waterbirth Island Dungeon)"},
      {"wilderness slayer cave crevice shortcut", "Crevice (Wilderness Slayer Cave)"},
      {"yanille climbing rocks shortcut", "Climbing rocks (Yanille)"},
      {"yanille agility dungeon balance ledge shortcut", "Balancing ledge (Yanille Agility Dungeon)"},
      {"monkey bars under yanille shortcut", "Monkeybars (Yanille Agility Dungeon)"},
      {"advanced pipe contortion in brimhaven dungeon shortcut", "Pipe (Brimhaven Dungeon)"},
      {"reverse advanced pipe contortion in brimhaven dungeon shortcut", "Pipe (Brimhaven Dungeon)"},
      {"red dragon log balance in brimhaven dungeon shortcut", "Log balance (Brimhaven Dungeon)"},
      {"reverse red dragon log balance in brimhaven dungeon shortcut", "Log balance (Brimhaven Dungeon)"},
      {"brimhaven dungeon pipe to moss giants shortcut", "Pipe (Brimhaven Dungeon Entrance)"},
      {"reverse brimhaven dungeon pipe to moss giants shortcut", "Pipe (Brimhaven Dungeon Entrance)"},
      {"beginner stepping stones in brimhaven dungeon shortcut", "Stepping stones (Western Brimhaven Dungeon)"},
      {"reverse beginner stepping stones in brimhaven dungeon shortcut", "Stepping stones (Western Brimhaven Dungeon)"},
      {"monkey bars under edgeville shortcut", "Monkey bars (Edgeville Dungeon)"},
      {"watchtower trellis shortcut", "Trellis"},
      {"pillars in the wintertodt's prison shortcut", "Gap (Wintertodt)"},
  };
  return names;
}
// Export course name -> the wiki's spelling. **Only for the ones that differ.**
// Upstream's `Canafis` is a typo for Canifis, and its Colossal Wyrm courses are
// split where the wiki keeps one page; the export has no Prifddinas course at
// all. Everything else joins on its own name.
const std::map<std::string, std::string, std::less<>>& course_aliases() {
  static const std::map<std::string, std::string, std::less<>> names = {
      {"Canafis Rooftop Course", "Canifis Rooftop Course"},
      {"Colossal Wyrm Basic Course", "Colossal Wyrm Agility Course"},
      {"Colossal Wyrm Advanced Course", "Colossal Wyrm Agility Course"},
      {"Shayzien Agility Course", "Shayzien Basic Course"},
  };
  return names;
}
// Every table this module reads, keyed by what it describes.
Kinds parse_pages(const Pages& found) {
  const auto page = [&found](std::string_view title) -> std::string_view { return api::page(found, title); };
  return {{"shortcuts", parse_shortcuts(page("Shortcuts"))},
          {"courses", parse_courses(page("Agility"))},
          {"stalls", parse_stalls(page("Stall/Thievable"))},
          {"pickpockets", parse_pickpockets(page("Thieving"))},
          {"burning", parse_burning(page("Firemaking"))},
          {"woodcutting", parse_woodcutting(page("Pay-to-play Woodcutting training"))},
          {"hunter", parse_hunter(page("Hunter training"))},
          {"fishing", parse_fishing(page("Pay-to-play Fishing training"))},
          {"mining", parse_mining(page("Pay-to-play Mining training"))},
          {"herblore", parse_herblore(page("Herblore training"))},
          {"darts", parse_darts(page("Template:Table/Fletching/Darts"))},
          {"plunder", parse_plunder(page("Thieving training"))},
          {"gotr", parse_gotr(page("Pay-to-play Runecraft training"))},
          {"tithe", parse_tithe(page("Farming training"), page("Tithe Farm"))},
          {"sailing", parse_sailing(page("Sailing training"))},
          {"cooking", parse_cooking(page("Cooking"))},
          {"glass", parse_glassblowing(page("Pay-to-play Crafting training"))}};
}

// Every page the `Shortcuts` list links its object column to.
//
// The second half of a two-stage fetch: the list names the shortcuts and
// each shortcut's own page states what one use pays. Deduplicated, because a
// page carrying several versions (`Pillar (Revenant Caves, easy)` holds all
// three) is linked once per version.
//
// **Both tables, and reading only the first was a real gap.** The page ends
// with a second list under the same `Level(s)`/`XP` headers, headed
// `Obstacle` rather than `Shortcut` - twenty rows of things the world map
// does not mark with the shortcut icon, which are shortcuts in every way
// that matters here: an Agility level, an obstacle, and an experience. Taking
// `table_with`'s first match left all twenty unfetched, so a dozen Agility
// challenges had no page in the index to join at all: the monkey bars under
// Edgeville and Yanille, the Yanille balancing ledge, both directions of
// Brimhaven's two pipes and its log balance, the beginner stepping stones
// and their reverse, the Brimhaven ropeswing, the Lighthouse basalt rock and
// the Nature Grotto bridge. `wikitable.tables_with` is the plural, added for
// this.
//
// **Fetching a page is necessary and not sufficient**, which is worth saying
// because it was got wrong here once: none of those challenges states
// `Objects`, so a fetched page still has to be reached by name and five of
// them needed a `SHORTCUT_ALIASES` entry as well. A page absent from this
// list and a page present but unnamed by any challenge look identical
// downstream - both are simply missing from `training`.
//
// **And eight more the list does not carry at all** - see
// `EXTRA_SHORTCUT_PAGES`, each named by upstream's own `Objects` and checked
// against its page's `level`.
std::vector<std::string> shortcut_pages(std::string_view text) {
  static const Regex link("\\[\\[([^\\]|#]+)");
  std::vector<std::string> out;
  const auto add = [&out](std::string_view page) {
    if (!std::ranges::contains(out, page)) out.emplace_back(page);
  };
  for (const std::string_view table : wikitable::tables_with(text, {"!Level(s)", "!XP"}))
    for (const Cells& cells : rows(table))
      if (cells.size() >= 3)
        if (const auto found = link.match(cells[2])) add(py::strip((*found)[1]));
  for (const std::string& page : kExtraShortcutPages) add(page);
  return out;
}

// `parse_agility_info` over every fetched shortcut page.
std::vector<ShortcutInfo> parse_shortcut_details(const Pages& found) {
  std::map<std::string, std::string_view> ordered;
  for (const auto& [title, page] : found) ordered.emplace(str(title), page);
  std::vector<ShortcutInfo> out;
  for (const auto& [title, page] : ordered) std::ranges::move(parse_agility_info(page, title), std::back_inserter(out));
  return out;
}

// Every NPC page worth asking for a pickpocket chart, deduplicated.
std::vector<std::string> pickpocket_pages(std::string_view text) {
  std::set<std::string> names;
  for (const Pocket& pocket : pockets(text)) names.insert(pocket.names.begin(), pocket.names.end());
  return {names.begin(), names.end()};
}

// `{npc: (level, experience, low, high)}` for every NPC a chart covers.
//
// **The plain series, which is `low1`/`high1`.** The others are the gloves of
// silence, the Ardougne Diary and the Thieving cape - gear and a diary a
// chunk map may not have, and the conservative reading is the player who has
// none of them. `costing/pickpocket.py` says what that costs against the
// published figures, which assume both.
//
// **Where a page carries two pickpocket charts the slower is taken** - the
// Gnome and the Paladin each have a second, better one for another variant -
// which is the conservative end this project takes for every published range.
//
// A row no page charts is simply absent, and stays that way: the seven the
// wiki has never crowdsourced are refused rather than given a borrowed curve,
// since the eighteen it has run from 0.34 to 0.71 at their own opening level
// and a median of that spread is not evidence about any one of them.
std::map<std::string, PickpocketCurve> parse_pickpocket_curves(std::string_view text, const Pages& found) {
  using Ends = std::optional<std::pair<double, double>>;
  // The slowest plain pickpocket curve on one NPC's page, or `None`.
  //
  // The chart a pickpocketable NPC's page carries about *pickpocketing* it.
  // **Matched on the chart's own label rather than on its position**, because
  // three pages carry another chart first and mean something else by it: the
  // H.A.M. Member's is "Avoiding concussions using Agility" and the Menaphite
  // Thug's a blackjack "knockout chance", either of which read as a pickpocket
  // curve would be a plausible number for the wrong action.
  // The plainest of a page's charts: the others are the same pocket with better gloves.
  const auto charted = [&found](const std::string& name) {
    Ends best;
    for (const auto& [label, series] : gathering_pages::parse_labelled_success_charts(api::page(found, name)))
      if (py::lower(label).contains("pickpocket chance"))
        if (const std::pair plain{series[0].low, series[0].high}; !best || plain < *best) best = plain;
    return best;
  };
  std::map<std::string, PickpocketCurve> out;
  for (const Pocket& pocket : pockets(text)) {
    Ends curve;
    for (const std::string& name : pocket.names)
      if ((curve = charted(name))) break;
    if (curve)
      for (const std::string& name : pocket.names) out[name] = {pocket.level, pocket.experience, curve->first, curve->second};
  }
  return out;
}

// Marks of grace an hour, from the rooftop table's own column.
//
// **The best published figure, and the spread is why one number will do.**
// Every course pays between 8 and 18 an hour - Canifis is the best at 16-18
// and Al Kharid the worst at 8-11.5 - so which course a map can reach barely
// moves the answer, which is what makes a single currency rate honest here
// where a per-map one would be false precision.
//
// The top of the range, because a rate is what the best available method
// pays; that is the convention every other rate in this project follows.
//
// **Base rows only, because a diary is not something a map holds.** Six of
// the table's rows are an achievement diary's improved rate - Rellekka at
// 16-19.5 with the hard Fremennik diary against 13-15.5 without, Ardougne's
// elite row a flat 22 - and spending one would price an estimate on a
// reward this world may not have earned, which is `costing/pickpocket.py`'s
// split between what a published figure is calibrated on and what may be
// assumed here. Excluding them takes the answer from 19.5 to **18.1**, the
// base Ardougne course, with Canifis' diary-free 18 just behind it.
std::optional<double> parse_mark_rate(std::string_view text) {
  // `10-13.8`, `16\u201318` - a bare range with no thousands separator. The `t`
  // guard is load-bearing: the lap-time column two along reads `108\u2013110t`,
  // and the header spans two rows so the column cannot be found by index.
  static const Regex range("^(\\d+(?:\\.\\d+)?)\\s*[-\\x{2013}]\\s*(\\d+(?:\\.\\d+)?)(?![\\d.,]|\\s*t\\b)");
  std::optional<double> best;
  for (const Cells& cells : rows(table_with(text, {"Marks of grace"})))
    for (const std::string& cell : cells) {
      if (py::lower(cell).contains("diary")) continue;
      const auto found = range.match(cell);
      if (!found) continue;
      const double value = text::must((*found)[2]);
      if (value > 0 && value <= 40 && (!best || value > *best)) best = value;
    }
  return best;
}

}  // namespace chunksim::skill_tables
