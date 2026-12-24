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
#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim {
using text::arguments, text::Fields, text::Regex, text::whole;

namespace bounty_page {
namespace {

// The page carrying the bounty table.
constexpr std::string_view kTasksPage = "Bounty tasks";
// The page carrying the sea monsters' health.
constexpr std::string_view kCombatPage = "Boat combat";

}  // namespace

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

BountyTables build_tables(const FetchPages& fetch_pages) {
  const Pages pages = fetch_pages({std::string(kTasksPage), std::string(kCombatPage)});
  return {parse_tasks(api::page(pages, kTasksPage)), parse_hitpoints(api::page(pages, kCombatPage))};
}
BountyTables build_tables(double timeout) {
  return build_tables([timeout](const std::vector<std::string>& titles) { return api::fetch_wiki_pages(titles, timeout); });
}

Value BountyTables::as_dict(Arena& arena) const {
  List* rows = arena.list();
  for (const Task& task : tasks)
    rows->push_back(Obj(arena)("level", Value::integer(task.level))("experience", Value::integer(task.experience))("notice_board", text_value(task.notice_board))(
        "monster", text_value(task.monster))("item", text_value(task.item))("quantity", Value::integer(task.quantity))("rarity", text_value(task.rarity)));
  Obj health(arena);
  for (const auto& [name, points] : hitpoints) health(name, Value::integer(points));
  return Obj(arena)("tasks", Value::of(rows))("hitpoints", health);
}

}  // namespace bounty_page

}  // namespace chunksim
