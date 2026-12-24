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
using text::arguments, text::Fields, text::Regex, text::whole;

namespace courier_page {
namespace {

// The page carrying the task table.
constexpr std::string_view kTasksPage = "Courier tasks";
// The page carrying both coordinate tables.
constexpr std::string_view kLocationsPage = "Module:CourierTaskLine";

// The chunk id containing a game coordinate.
//
// Upstream's chunk ids are region ids, so this is the game's own arithmetic
// rather than a mapping this project chose: `(x / 64) << 8 | (y / 64)`,
// verified against the twenty-two ports upstream states a chunk for.
std::string region_of(int x, int y) { return std::to_string(((x / 64) << 8) | (y / 64)); }

}  // namespace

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
CourierTables build_tables(const FetchPages& fetch_pages) {
  const Pages pages = fetch_pages({std::string(kTasksPage), std::string(kLocationsPage)});
  const std::string& module = api::page(pages, kLocationsPage);
  return {parse_tasks(api::page(pages, kTasksPage)), parse_locations(module, "ledgerTableLocations"), parse_locations(module, "noticeBoardLocations")};
}
CourierTables build_tables(double timeout) {
  return build_tables([timeout](const std::vector<std::string>& titles) { return api::fetch_wiki_pages(titles, timeout); });
}

Value CourierTables::as_dict(Arena& arena) const {
  List* rows = arena.list();
  for (const Task& task : tasks)
    rows->push_back(Obj(arena)("level", Value::integer(task.level))("experience", Value::integer(task.experience))("notice_board", text_value(task.notice_board))(
        "cargo", text_value(task.cargo))("destination", text_value(task.destination))("crates", Value::integer(task.crates)));
  Obj ports(arena);
  for (const auto& [name, at] : ledgers)
    ports(name, Obj(arena)("chunk", text_value(region_of(at.first, at.second)))("x", Value::integer(at.first))(
                    "y", Value::integer(at.second))("board", Value::boolean(boards.contains(name))));
  return Obj(arena)("tasks", Value::of(rows))("ports", ports);
}

}  // namespace courier_page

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
