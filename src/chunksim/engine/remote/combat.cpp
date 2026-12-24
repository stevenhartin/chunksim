// What combat experience is made of: monster hitpoints, and spell base xp.
//
// **Combat is the one thing this project could already compute and never spent.**
// XP comes from damage - 4 per point in melee and Ranged, 2 in Magic, 1.33 to
// Hitpoints - and damage per hour is `kills_per_hour * hitpoints`, both of which
// `costing/` already has for every reachable monster. The only missing number was
// the monster's hitpoints, which the chunk export does not carry for any of its
// 872 monsters.
//
// Two wiki sources, both cheap:
//
// - **`infobox_monster`**, one Bucket query. 3,234 rows, 1,382 distinct named
//   monsters with hitpoints. It also carries `experience_bonus`, which is the
//   "certain high defence monsters have higher experience per hitpoint damage
//   ratio" the Combat article describes - a **percentage**, and 361 monsters have
//   a non-zero one (Mithril dragon +5%, King Black Dragon +7.5%, Khazard warlord
//   **-75%**). Only those are kept: a stored zero for the other thousand would be
//   a thousand rows saying nothing.
// - **The same query's `combat_level`**, added for `costing/larran.py`'s own
//   need rather than this module's: Larran's key drop chance is a function of
//   the killed monster's combat level, and this is the one table both this
//   project and `costing/larran.py` already read for the same monster names.
//   Checked live: Abyssal demon reads `124`, matching the wiki's own infobox.
// - **The three spellbook pages**, for Magic. A cast pays base xp *whether or not
//   it hits*, and on the numbers that dominates: Fire Surge is 50.5 xp a cast
//   against roughly 24 xp of damage, so getting the spell wrong is worse than
//   getting the damage wrong.
//
// **Telling an attack spell from a utility spell is the hard part here, and
// `infobox_spell` cannot do it.** Fire Surge, Charge and Vengeance have identical
// infoboxes - same `type: Combat`, same shape - and the MediaWiki categories
// disagree with themselves (Ice Barrage is in `Combat spells`, Fire Surge is not,
// Vengeance is). Taking the highest-xp "combat" spell picks **Charge at 180 xp**,
// a utility cast with a seven-minute cooldown, and overstates Magic by 2.4x.
//
// The filter that does work is the wiki's own table layout: each spellbook page
// puts its attack spells in the one table carrying a **base max hit** column, and
// everything else in tables without one. A spell you can autocast is a spell with
// a max hit, which is as close to a definition as the wiki offers.
//
// **And `infobox_spell` carries the other half a cast costs: its runes.** The
// `cost` field is rendered HTML - `<sup>2</sup>[[File:Law rune.png|...|link=Law
// rune]]` - so the quantity and the item are both there and both machine-readable,
// which is the pair the chunk export states nowhere. That makes casting the one
// family where a per-action material cost can be computed rather than hand-entered
// (see `costing/inputs.py`'s `hand_material_costs`, which is the hand version and
// which this does not replace).
//
// **Only the first `white-space:nowrap` span is read, and that restriction is the
// filter.** The wiki puts a spell's consumed runes in that span and its *required
// equipment* in a `plinkp-template` span after it, so reading the whole field
// charges Iban Blast for a staff and the Dark Lure for a book - the same "an axe is
// not a material" error `costing/estimate.py` refuses through the `*` marker.
// Measured over all 201 spells the restriction leaves 17 items, every one of them
// genuinely consumed: fifteen runes, `Unpowered orb` and the Ape Atoll `Banana`.
//
// Pure parsing; `remote/api.py` fetches.
#include <algorithm>

#include "model/json.hpp"
#include "model/pycompat.hpp"
#include "model/rates.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::combat_pages {
namespace {
using text::Regex;

// `str(value)` of a field, or nothing where it is absent.
std::string written(const Dict& row, std::string_view key) {
  const Value* value = get(row, key);
  return value == nullptr || !value->truthy() ? std::string() : value->is_str() ? str(value->s) : rates::py_str(*value);
}

// `str.title()` over ASCII, which is what a spell's type is written in.
std::string titled(std::string_view text) {
  std::string out(text);
  bool inside = false;
  for (char& c : out) {
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (letter) c = static_cast<char>(inside ? c | 0x20 : c & ~0x20);
    inside = letter;
  }
  return out;
}

// Ticks one cast takes, from a spell page's `|speed =`, or `None`.
//
// **The leading number and nothing else.** The field is prose as often as
// not - `3 ticks (7 on autocast)`, `1 ticks (3 on autocast)`, `5 ticks in
// the Alchemist's Playground`, `3 [[RuneScape clock|ticks]] (6 on autocast)`
// - and in every one of those the first figure is the manual cast, which is
// the one a player training the spell is making. An autocast is a *combat*
// cadence and belongs to `combat_xp.py`, not here.
//
// A page stating no speed, or one whose value does not begin with a number,
// returns `None` rather than a default: an unknown duration priced at zero
// is the fastest method in the game.
//
// `|speed = 5 ticks`, as the infobox writes it in wikitext.
//
// **The speed is not in the Bucket and the wikitext is where it lives.**
// `infobox_spell` exposes six fields - cost, exp, level, slayerlevel,
// spellbook, type - and a cast duration is not among them, which is why this
// needs a second, batched fetch over the same page names. Measured, 200 of the
// export's 201 spell pages state one.
//
// `|cooldown = 50 ticks`, the other way a spell states its cadence.
//
// **A cooldown is a cast speed for this purpose.** The two differ in *when*
// the wait falls - a speed blocks before the spell lands, a cooldown is an
// instant cast followed by a wait before the next one - and for experience an
// hour that is the same cycle either way. Measured over the seventeen spells
// whose `speed` is blank, eleven state a `cooldown` instead: the Arceuus
// offerings, corruptions, wards and charges.
std::optional<double> ticks_after(std::string_view label, std::string_view text) {
  static const std::string tail = "\\s*=\\s*(\\d+(?:\\.\\d+)?)\\s*(?:\\[\\[[^\\]]*\\]\\]|ticks?)";
  static const Regex speed("^\\s*\\|\\s*speed" + tail, text::kMultiline | text::kIgnoreCase);
  static const Regex cooldown("^\\s*\\|\\s*cooldown" + tail, text::kMultiline | text::kIgnoreCase);
  const auto found = (label == "speed" ? speed : cooldown).search(text);
  return found ? std::optional(text::must((*found)[1])) : std::nullopt;
}

std::optional<double> parse_speed(std::string_view text) { return ticks_after("speed", text); }
std::optional<double> parse_cooldown(std::string_view text) { return ticks_after("cooldown", text); }

}  // namespace

// The spellbook pages holding an attack table. Lunar has none - it is a
// utility book - so asking for it would cost a request to find nothing.
const std::vector<std::string>& spellbook_pages() {
  static const std::vector<std::string> pages = {"Standard spellbook", "Ancient Magicks", "Arceuus spellbook"};
  return pages;
}
// The Bucket query for every monster's hitpoints, xp bonus and combat level.
std::string monster_query() { return "bucket('infobox_monster').select('name','hitpoints','experience_bonus','combat_level').limit(5000).run()"; }
// The Bucket query for every spell's experience and rune cost.
std::string spell_query() { return "bucket('infobox_spell').select('page_name','json').limit(5000).run()"; }

// `{name: MonsterStats}`, keeping the **first** row for each name.
//
// A monster with several versions (`TzHaar-Xil` appears three times) gets one
// entry rather than whichever the iteration happened to end on. Rows with no
// usable hitpoints are dropped: a zero would make the monster free to kill
// and infinitely fast to train on.
//
// One monster's hitpoints, its experience multiplier if it has one, and
// its combat level if the wiki states one.
//
// `experience_bonus` is a percentage as the wiki writes it: `5` means 5%
// more experience per point of damage, `-75` means a quarter of the usual.
// Zero is the overwhelming common case and is not stored.
//
// `combat_level` is `0.0` for a monster the wiki does not state one for -
// a fair few `infobox_monster` rows carry hitpoints but not a level - and a
// reader (`costing/larran.py`) must treat that as *unknown*, not "level
// zero", the same rule `remote/stores.py`'s `ShopPrice.stock` follows.
OMap<costing::MonsterStats> parse_monster_stats(const BucketRows& rows) {
  OMap<costing::MonsterStats> out;
  const auto number = [](const Dict& row, std::string_view key) {
    const Value* value = get(row, key);
    return value != nullptr && value->is_strict_num() ? value->num() : 0.0;
  };
  for (const Dict* row : rows) {
    const Value* name = get(*row, "name");
    if (name == nullptr || !name->is_str() || py::strip(str(name->s)).empty()) continue;
    const double hitpoints = number(*row, "hitpoints");
    if (hitpoints <= 0 || out.contains(name->s)) continue;
    out[name->s] = {name->s, hitpoints, number(*row, "experience_bonus"), std::max(0.0, number(*row, "combat_level"))};
  }
  return out;
}

// Every autocastable spell in `pages`, cheapest level first.
//
// One table per page - the one with a max-hit column - and its **columns
// located by header name**, because the three books do not agree on their
// order: the standard book leads with the spell, Ancient Magicks leads with
// two icon columns and puts a coin price before the XP. Reading "the second
// number on the row" gets a level from one page and a coin price from the
// other, and both look plausible.
//
// See the module docstring for why a max-hit column is the filter and
// `type: Combat` is not.
std::vector<costing::AttackSpell> parse_attack_spells(const Pages& pages) {
  std::vector<std::pair<std::string, std::string_view>> ordered;
  for (const auto& [title, page] : pages) ordered.emplace_back(str(title), page);
  std::ranges::sort(ordered);
  std::vector<costing::AttackSpell> out;
  for (const auto& [title, page] : ordered) {
    // What marks the attack table on a spellbook page. The wiki spells it two
    // ways, so both are accepted; a page whose tables carry neither contributes
    // nothing rather than contributing its utility spells.
    std::string_view table = wikitable::table_with(page, {"max hit"});
    if (table.empty()) table = wikitable::table_with(page, {"maximum magic hit"});
    const auto body = wikitable::rows(table);
    if (body.empty()) continue;
    const std::size_t width = wikitable::common_width(body);
    const auto at_name = wikitable::column_index(table, {"spell"}, width), at_level = wikitable::column_index(table, {"level"}, width),
               at_experience = wikitable::column_index(table, {"xp", "experience"}, width);
    if (!at_name || !at_level || !at_experience) continue;
    for (const auto& cells : body) {
      if (cells.size() <= std::max({*at_name, *at_level, *at_experience})) continue;
      const std::string name = wikitable::name_in(cells[*at_name]);
      const auto level = wikitable::number(cells[*at_level]), experience = wikitable::number(cells[*at_experience]);
      if (name.empty() || !level || !experience || *level <= 0 || *experience <= 0) continue;
      out.push_back({intern(name), static_cast<int>(*level), *experience, intern(title)});
    }
  }
  std::ranges::stable_sort(out, [](const costing::AttackSpell& a, const costing::AttackSpell& b) {
    return a.level != b.level ? a.level < b.level : str(a.name) < str(b.name);
  });
  return out;
}

// The items one cast consumes, from `infobox_spell`'s rendered `cost`.
//
// Reads only the first `white-space:nowrap` span, which is what separates a
// consumed rune from required equipment - see the module docstring. A repeated
// item is summed rather than overwritten, since nothing promises the wiki
// lists each only once.
OMap<int> parse_cost(std::string_view cost) {
  // The consumed half of a spell's `cost`. The wiki wraps the runes in this span
  // and the required equipment in a sibling one, so this is what tells a material
  // from a tool - see the module docstring.
  //
  // One entry inside it: an optional `<sup>` quantity, then a file link whose
  // `link=` target is the item. A missing `<sup>` means one, which 8 of the 201
  // spells rely on.
  static const Regex consumed("<span style=\"white-space:nowrap\">(.*?)</span>", text::kDotAll);
  static const Regex entry("(?:<sup>(\\d+)</sup>\\s*)?\\[\\[File:[^\\]]*?link=([^\\]|]+)\\]\\]");
  OMap<int> out;
  const auto span = consumed.search(cost);
  if (!span) return out;
  for (const text::Match& found : entry.all((*span)[1]))
    if (const std::string_view name = py::strip(found[2]); !name.empty()) out[intern(name)] += found[1].empty() ? 1 : static_cast<int>(text::must(found[1]));
  return out;
}

// How long one cast costs, whichever field the page states it in.
//
// **The speed first, and the cooldown only where there is none.** A spell
// stating both is one whose cast blocks *and* which then bars a recast -
// `Mark of Darkness` is `speed = 0 ticks` with `cooldown = 10 ticks`, and
// `Shadow Veil` `speed = 1` with `cooldown = 50` - so taking the speed alone
// there would price an instant cast as free and a one-tick one at 100 an
// hour it cannot reach. The larger is the cycle, which is what a player
// actually waits.
std::optional<double> parse_cadence(std::string_view text) {
  const auto speed = parse_speed(text), cooldown = parse_cooldown(text);
  return speed && cooldown ? std::optional(std::max(*speed, *cooldown)) : speed ? speed : cooldown;
}

// `{spell page: SpellCost}` from `infobox_spell`, timed from `pages`.
//
// Covers **every** spell, attack or utility, which is the opposite of what
// `parse_attack_spells` wants and exactly what pricing wants: a teleport pays
// no damage and still costs three runes a cast. A spell with no experience or
// no cost is dropped rather than stored as a zero - both halves are needed to
// turn it into seconds per XP.
//
// `pages` is the same pages' wikitext, for the cast speed the Bucket does not
// carry. Omitted, every `SpellCost` comes back untimed, which is a supported
// way to run: the rune costs are what this fed before a rate needed the
// duration, and `costing/spells.py` refuses an untimed spell rather than
// guessing at one.
OMap<SpellCost> parse_spell_costs(const BucketRows& rows, const Pages& pages) {
  OMap<SpellCost> out;
  for (const Dict* row : rows) {
    const Value *name = get(*row, "page_name"), *blob = get(*row, "json");
    if (name == nullptr || !name->is_str() || blob == nullptr || !blob->is_str()) continue;
    Arena arena;
    Value parsed;
    try {
      parsed = json::parse(str(blob->s), arena);
    } catch (const json::Error&) {
      continue;
    }
    if (parsed.as_dict() == nullptr) continue;
    const Value* paid = get(*parsed.dict, "exp");
    const auto experience = paid == nullptr ? std::nullopt : paid->is_str() ? py::parse_float(str(paid->s)) : paid->is_strict_num() ? std::optional(paid->num()) : std::nullopt;
    if (!experience || *experience <= 0) continue;
    OMap<int> items = parse_cost(written(*parsed.dict, "cost"));
    if (items.empty()) continue;
    out[name->s] = {*experience, std::move(items), titled(py::strip(written(*parsed.dict, "type"))), parse_cadence(api::page(pages, str(name->s)))};
  }
  return out;
}

}  // namespace chunksim::combat_pages
