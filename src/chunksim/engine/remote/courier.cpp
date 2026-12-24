// The wiki's courier task table, and the coordinates that place its ports.
//
// **Two pages, and the second is the one that makes the first usable.** `Courier
// tasks` lists every delivery as a `{{CourierTaskLine}}` - a level, an
// experience, a notice board, a cargo location, a destination and a crate count -
// and names its ports in prose. `Module:CourierTaskLine` carries the tables that
// turn those names into places: `ledgerTableLocations` for all thirty ports and
// `noticeBoardLocations` for the twenty-three that have a board.
//
// Reading the module rather than hand-writing a port table is what keeps this a
// scrape. Upstream states a chunk for twenty-two ports and nothing for the other
// eight, and the wiki's coordinate reduces to upstream's chunk on **17 of the 22**
// - the five that differ are ports straddling a chunk boundary, where upstream
// picked the board's chunk and the module's ledger sits one chunk over. So the two
// sources agree wherever they can, and the module fills in what upstream lacks.
//
// **The notice board is always the cargo location or the destination**, on all 439
// rows, which is what makes a task's usability a property of one sailing leg
// rather than of a route. `costing/courier.py` is the consumer and its docstring
// carries the model; this module only reads.
//
// Seven rows state no experience - deliveries whose figure the wiki has not filled
// in - and are dropped here rather than downstream, since a task with no payout
// cannot enter a rate either way.
#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim {
namespace {
using text::Fields, text::Regex;

// A line template's named arguments, the last of a repeated name winning.
Fields arguments(std::string_view body) {
  Fields out;
  for (const std::string_view part : text::split(body, "|"))
    if (const auto pair = text::partition(part, '=')) out[std::string(py::strip(pair->first))] = py::strip(pair->second);
  return out;
}
int whole(const std::string& digits) { return static_cast<int>(text::must(digits)); }

}  // namespace

namespace courier_page {

// Every `{{CourierTaskLine}}` on the page, minus the rows with no payout.
std::vector<Task> parse_tasks(std::string_view text) {
  static const Regex line("\\{\\{CourierTaskLine\\|([^}]*)\\}\\}");
  std::vector<Task> out;
  for (const text::Match& found : line.all(text)) {
    const Fields args = arguments(found[1]);
    const std::string paid = args.contains("experience") ? text::field(args, "experience") : text::field(args, "xp");
    if (!text::is_digits(paid) || !text::is_digits(text::field(args, "level"))) continue;
    const std::string crates = text::field(args, "qty");
    out.push_back({whole(text::needed(args, "level")), whole(text::needed(args, "xp")), text::needed(args, "noticeBoard"),
                   text::needed(args, "cargoLocation"), text::needed(args, "destination"), text::is_digits(crates) ? whole(crates) : 1});
  }
  return out;
}

// One `p.<table> = { ['Name'] = {x, y}, ... }` block, as `{name: (x, y)}`.
//
// Bounded to the named table rather than swept over the whole module,
// because the two tables differ - a ledger port need not have a board - and
// reading both as one would give seven ports a board they do not have.
Places parse_locations(std::string_view text, std::string_view table) {
  // **The quote character has to be back-referenced.** Two port names carry an
  // apostrophe, so the module writes `["Land's End"]` and `["Void Knights'
  // Outpost"]` in double quotes; a character class matching either quote ends
  // the name at the apostrophe and silently loses both ports.
  static const Regex coordinate("\\[(['\"])(.+?)\\1\\]\\s*=\\s*\\{\\s*(\\d+)\\s*,\\s*(\\d+)\\s*\\}");
  Places out;
  const std::size_t start = text.find("p." + std::string(table));
  if (start == std::string_view::npos) return out;
  const std::size_t end = text.find("\n}", start);
  for (const text::Match& found : coordinate.all(text.substr(start, end == std::string_view::npos ? end : end - start)))
    out[std::string(found[2])] = {whole(std::string(found[3])), whole(std::string(found[4]))};
  return out;
}

// Read both pages and pair them up.
//
// Two requests, which is why this rides along on `chunksim heuristics`
// rather than earning a subcommand: it is the same kind of question at the
// same cadence, and the table only moves when Jagex adds a port.
Tables build_tables(double timeout) {
  // The page carrying both coordinate tables.
  constexpr std::string_view kTasks = "Courier tasks", kLocations = "Module:CourierTaskLine";
  const Pages pages = api::fetch_wiki_pages({std::string(kTasks), std::string(kLocations)}, timeout);
  const std::string& module = api::page(pages, kLocations);
  return {parse_tasks(api::page(pages, kTasks)), parse_locations(module, "ledgerTableLocations"), parse_locations(module, "noticeBoardLocations")};
}

Value Tables::as_dict(Arena& arena) const {
  List* rows = arena.list();
  for (const Task& task : tasks)
    rows->push_back(Obj(arena)("level", Value::integer(task.level))("experience", Value::integer(task.experience))("notice_board", text_value(task.notice_board))(
        "cargo", text_value(task.cargo))("destination", text_value(task.destination))("crates", Value::integer(task.crates)));
  // The chunk id containing a game coordinate.
  //
  // Upstream's chunk ids are region ids, so this is the game's own arithmetic
  // rather than a mapping this project chose: `(x / 64) << 8 | (y / 64)`,
  // verified against the twenty-two ports upstream states a chunk for.
  Obj ports(arena);
  for (const auto& [name, at] : ledgers)
    ports(name, Obj(arena)("chunk", text_value(std::to_string(((at.first / 64) << 8) | (at.second / 64))))("x", Value::integer(at.first))(
                    "y", Value::integer(at.second))("board", Value::boolean(boards.contains(name))));
  return Obj(arena)("tasks", Value::of(rows))("ports", ports);
}

}  // namespace courier_page

// The wiki's bounty task table, and the sea monsters' health beside it.
//
// **Two pages again, and again the second is what makes the first spendable.**
// `Bounty tasks` lists every bounty as a `{{BountyTaskLine}}` - a level, an
// experience, a notice board, a monster, an item, how many are wanted and how
// often it drops - and `Boat combat` carries the health of every sea monster in
// the game. Health is the other half of a rate here, because boat combat pays
// **one Sailing experience for every point of damage dealt**, so a monster's
// hitpoints are what a kill is worth before the bounty pays anything at all.
//
// Read together they say what a bounty costs and what it pays:
//
//     kills  = quantity / rarity
//     damage = kills x hitpoints        (which is also the experience the damage pays)
//
// `costing/bounty.py` is the consumer and carries the model; this module only
// reads.
//
// **Experience is a property of the monster, not the task.** All nine Albatross
// bounties pay 14,575 whatever the item or the quantity, and the twenty monsters
// run 3,465 to 47,080 - so the table's `xp` column is really a monster
// attribute that the wiki happens to print per row, which is worth knowing
// before treating two rows as independent evidence.
namespace bounty_page {

std::vector<Task> parse_tasks(std::string_view text) {
  static const Regex line("\\{\\{BountyTaskLine\\|([^}]*)\\}\\}");
  std::vector<Task> out;
  for (const text::Match& found : line.all(text)) {
    const Fields args = arguments(found[1]);
    const std::string level = text::field(args, "level"), paid = text::field(args, "xp"), quantity = text::field(args, "qty");
    if (!text::is_digits(level) || !text::is_digits(paid) || !text::is_digits(quantity)) continue;
    out.push_back({whole(level), whole(paid), text::needed(args, "noticeBoard"), text::needed(args, "monster"), text::field(args, "item"),
                   whole(quantity), args.contains("rarity") ? text::field(args, "rarity") : "1/1"});
  }
  return out;
}

// `{monster: hitpoints}` from `Boat combat`'s monster table.
//
// Bounded to that table rather than swept over the page, since the drop
// sections below it link monsters too and would be read as rows.
//
// **Both names are kept** where the wiki pipes one - `Mogre (sea)|Mogre`
// writes the article title and the display name, and upstream's export uses
// a third spelling again (`Mogre (Sailing)`), so the consumer needs every
// handle it can get.
std::map<std::string, int> parse_hitpoints(std::string_view text) {
  // One row of `Boat combat`'s monster table: a linked name, then hitpoints on
  // the next line. The optional group is the piped display name, which is what
  // `Mogre (sea)|Mogre` and `Manta ray (monster)|Manta ray` need.
  static const Regex monster("\\n\\|\\[\\[([^\\]|]+?)(?:\\|([^\\]]*))?\\]\\]\\n\\|(\\d+)\\n");
  const std::size_t start = text.find("==Monsters=="), from = start == std::string_view::npos ? 0 : start;
  const std::size_t end = text.find("===Notable drops===", from);
  std::map<std::string, int> out;
  for (const text::Match& found : monster.all(text.substr(from, end == std::string_view::npos || end == 0 ? std::string_view::npos : end - from))) {
    const int health = whole(std::string(found[3]));
    out[std::string(found[1])] = health;
    if (!found[2].empty()) out[std::string(found[2])] = health;
  }
  return out;
}

Tables build_tables(double timeout) {
  constexpr std::string_view kTasks = "Bounty tasks", kCombat = "Boat combat";
  const Pages pages = api::fetch_wiki_pages({std::string(kTasks), std::string(kCombat)}, timeout);
  return {parse_tasks(api::page(pages, kTasks)), parse_hitpoints(api::page(pages, kCombat))};
}

Value Tables::as_dict(Arena& arena) const {
  List* rows = arena.list();
  for (const Task& task : tasks)
    rows->push_back(Obj(arena)("level", Value::integer(task.level))("experience", Value::integer(task.experience))("notice_board", text_value(task.notice_board))(
        "monster", text_value(task.monster))("item", text_value(task.item))("quantity", Value::integer(task.quantity))("rarity", text_value(task.rarity)));
  Obj health(arena);
  for (const auto& [name, points] : hitpoints) health(name, Value::integer(points));
  return Obj(arena)("tasks", Value::of(rows))("hitpoints", health);
}

}  // namespace bounty_page

// One account's experience, read off the official hiscores.
//
// **A map records no skill levels**, so `costing/levels.infer_levels` reads a
// *floor* out of what has been ticked off - a completed `Buy the ~|Defence
// cape|~` proves 99 Defence and nothing proves anything about Attack. That floor
// is honest and it is often far below the truth: the account behind the reference
// map holds 99 Attack while its ledger only proves 75.
//
// This is the other end of that. `index_lite.json` answers for any account by
// name, and its `xp` is the live figure - so a player who tells this project who
// they are gets their real levels instead of a lower bound.
//
// ### What it reads and what it does not
//
// **The experience, not the level.** Both are in the payload and the level is
// derived from the experience by a curve this project already holds
// (`model/experience.py`), so storing the level would be storing an answer where
// the question is cheaper to keep - and an experience total survives a curve
// change that a level does not.
//
// **`Overall` is dropped.** It is a sum rather than a skill, and leaving it in
// would put a 2,004-level pseudo-skill into a mapping every consumer iterates.
//
// **An unranked skill reads zero and that is correct.** The payload gives
// `rank: -1, level: 1, xp: 0` for a skill the account has never trained -
// Sailing, on the account checked here - and zero experience is level one, which
// is exactly what the floor would have said anyway.
//
// ### The join needs no aliases, which is worth recording
//
// The hiscores name 24 skills and **every one of them is a skill the export also
// names**; the export's only extra is `Combat`, which is a derived pseudo-skill
// rather than a trainable one. So there is no alias table here and there should
// not be - `tests/test_hiscores.py` asserts the two vocabularies still agree, so
// a rename upstream fails a test rather than silently dropping a skill.
//
// Pure: the payload comes in as an argument. `remote/api.fetch_hiscores` is the
// only thing that opens the socket.
namespace hiscores {

// The sum row, which is not a skill.
inline constexpr const char* kOverall = "Overall";

// `{skill: experience}` from `index_lite.json`, minus `Overall`.
//
// Tolerant in the way `model/` is tolerant: a row missing a name or an
// experience is skipped rather than raising, because the shape of a live
// endpoint is not this project's to guarantee.
//
OMap<std::int64_t> parse(const Dict& payload) {
  OMap<std::int64_t> out;
  const Value* rows = get(payload, "skills");
  if (rows == nullptr || rows->as_list() == nullptr) return out;
  for (const Value& row : *rows->list) {
    if (row.as_dict() == nullptr) continue;
    const Value *name = get(*row.dict, "name"), *experience = get(*row.dict, "xp");
    if (name == nullptr || !name->is_str() || str(name->s) == kOverall || experience == nullptr || !experience->is_strict_num()) continue;
    // An unranked skill is `-1`, which is no experience rather than less than none.
    out[name->s] = std::max<std::int64_t>(0, static_cast<std::int64_t>(experience->num()));
  }
  return out;
}
// The name the hiscores answered with, which may re-case what was asked.
std::string account_name(const Dict& payload) {
  const Value* name = get(payload, "name");
  return name != nullptr && name->is_str() ? str(name->s) : std::string();
}

}  // namespace hiscores
}  // namespace chunksim
