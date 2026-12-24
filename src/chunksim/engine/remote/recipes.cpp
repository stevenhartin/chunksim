// What one action of a training method costs and pays, from the wiki.
//
// **The number the export does not have.** The chunk export says a method exists,
// what it consumes and what it produces, and what level it needs - but nothing
// anywhere in it is an experience figure or a duration. So a rate had to be joined
// from a money-making guide, which covers 225 of 2,657 methods and is a *guess by
// association* even when it joins.
//
// `{{Recipe}}` on the wiki carries the two missing halves directly - experience per
// action and the action's tick cost - and every invocation is written into the
// `recipe` Bucket table, so a single request returns them for a whole skill:
//
//     bucket('recipe')
//       .select('page_name','production_json')
//       .where('uses_skill','Herblore')
//       .limit(5000).run()
//
// Pure parsing only; `remote/api.py` does the fetching, as it does for every other
// host. What is *done* with a recipe - how a tick cost and an ingredient walk
// become an XP rate - belongs to `costing/`, the same way `wiki.py` parses a
// money-making guide and `heuristics.py` decides what rate it implies.
//
// Three shapes to know about, all measured against the live table:
//
// - **`production_json` is JSON inside JSON.** The Bucket row's field is a string
//   that has to be decoded a second time.
// - **Every number is a string**, including the fractional ones (`"6.2"`), and
//   `"ticks"` says three different things: a positive count, `""` for *nobody has
//   timed this*, and `"0"` for *the action is instant* - which `Module:Recipe`
//   renders as "0 (0s) per action". `None` is the honest answer for the blank;
//   a zero is a claim and is kept as one. Measured over the whole table that is
//   3,466 positive, 168 blank and **448 zero**, so collapsing the last two - as
//   this did until the count was taken - discards a published fact about an
//   eighth of the corpus. `Recipe.timed` is the predicate a caller wants.
// - **One page can produce several recipes.** `Bronze bar` has three - a normal
//   furnace, the Blast Furnace, and a third - distinguished only by the output's
//   `subtxt`. Keying on the page alone would silently keep whichever came last.
#include <unordered_map>
#include <unordered_set>

#include "model/json.hpp"
#include "model/pycompat.hpp"
#include "model/rates.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::recipes_page {
namespace {

Sym written(const Dict& row, std::string_view key) {
  const Value* value = get(row, key);
  if (value == nullptr || !value->truthy()) return intern("");
  return value->is_str() ? value->s : intern(rates::py_str(*value));
}
// `_number(value) or 1.0`
double count(const Dict& row) {
  const double found = text::loose_number(get(row, "quantity")).value_or(0);
  return found == 0 ? 1.0 : found;
}
const List& listed(const Dict& row, std::string_view key) {
  static const List none;
  const Value* value = get(row, key);
  return value != nullptr && value->as_list() != nullptr ? *value->list : none;
}

// Every row whose `production_json` names what it makes, with that much of the recipe filled in.
//
// One action: what it needs, what it makes, what it pays, how long it takes.
//
// `ticks` is `None` when the wiki does not say. A caller must treat that as
// "cannot compute a rate from this" rather than as zero, or an unknown becomes
// the fastest method on the map. A *published* figure is always a whole tick;
// the field is a float because a caller may stand a **stated** duration in
// for a missing one, and those need not be - `herblore.CLEAN_TICKS` is 18/28
// of a tick and `chisel.CHISEL_TICKS` is zero.
//
// The output's own name, which carries the dose for potions
// (`Attack potion(3)`) where `page` does not.
//
// The output's `subtxt` - "Normal furnace" against "Blast Furnace" - which
// is the only thing separating two recipes on one page.
//
// Whether the wiki gave this action a duration a rate can be built on.
//
// **A stated `0` is a claim and not a blank**, which is the distinction
// this property exists to keep: `ticks = 0` says the action is instant -
// `Module:Recipe` renders it "0 (0s) per action" - where `ticks = ""`
// says nobody has timed it. Both need a caller to supply something, and
// they are not the same something, so the field keeps them apart and
// this is what "has a usable published duration" means.
template <class Visit>
void productions(const BucketRows& rows, Visit&& visit) {
  for (const Dict* row : rows) {
    const Value* raw = get(*row, "production_json");
    if (raw == nullptr || !raw->is_str()) continue;
    Arena arena;
    Value production;
    try {
      production = json::parse(str(raw->s), arena);
    } catch (const json::Error&) {
      continue;
    }
    if (production.as_dict() == nullptr) continue;
    const Dict& output = mapping(*production.dict, "output");
    const Value* name = get(output, "name");
    if (name == nullptr || !name->is_str()) continue;
    RecipeRow recipe{};
    recipe.page = written(*row, "page_name");
    recipe.output = name->s;
    recipe.output_quantity = count(output);
    recipe.variant = written(output, "subtxt");
    if (const auto ticks = text::loose_number(get(*production.dict, "ticks")); ticks && *ticks >= 0) recipe.ticks = ticks;
    for (const Value& material : listed(*production.dict, "materials"))
      if (material.as_dict() != nullptr)
        if (const Value* used = get(*material.dict, "name"); used != nullptr && used->is_str()) recipe.materials.push_back({used->s, count(*material.dict)});
    visit(*production.dict, std::move(recipe));
  }
}

}  // namespace

// The Bucket query for one skill's recipes.
std::string recipe_query(std::string_view skill) {
  return "bucket('recipe').select('page_name','production_json').where('uses_skill','" + std::string(skill) + "').limit(" + std::to_string(kBucketPage) + ").run()";
}
// The Bucket query for one page of *every* recipe, skilled or not.
//
// **There is no `where` that selects the skill-less ones**, so the whole
// table is swept and `parse_unskilled` keeps what has no `skills` block.
std::string unskilled_query(std::size_t offset) {
  return "bucket('recipe').select('page_name','production_json').limit(" + std::to_string(kBucketPage) + ")" +
         (offset != 0 ? ".offset(" + std::to_string(offset) + ")" : "") + ".run()";
}

// Every recipe in `rows` that trains `skill`, in the order returned.
//
// A row naming several skills yields one `Recipe` per *asked-for* skill only:
// a recipe that pays Crafting and Smithing is two different training methods
// and the caller asked about one of them.
//
// Rows that cannot be read - no output, no experience, no level - are dropped
// rather than defaulted. This is reference data being imported wholesale, and
// a silently zeroed row would be indistinguishable from a real one.
std::vector<RecipeRow> parse_recipes(const BucketRows& rows, std::string_view skill) {
  std::vector<RecipeRow> out;
  const Sym wanted = intern(skill);
  productions(rows, [&](const Dict& production, RecipeRow recipe) {
    for (const Value& entry : listed(production, "skills")) {
      if (entry.as_dict() == nullptr) continue;
      const Value* name = get(*entry.dict, "name");
      if (name == nullptr || !name->is_str() || name->s != wanted) continue;
      const auto experience = text::loose_number(get(*entry.dict, "experience")), level = text::loose_number(get(*entry.dict, "level"));
      if (!experience || !level) return;
      recipe.skill = wanted;
      recipe.level = static_cast<int>(*level);
      recipe.experience = *experience;
      out.push_back(std::move(recipe));
      return;
    }
  });
  return out;
}

// Every recipe in `rows` that pays **no skill**, as a zero-XP `Recipe`.
//
// **A step that pays nothing is still a step**, and the item walk needs it.
// `{{Recipe}}` files a recipe under a skill only where it awards experience,
// so `bucket('recipe').where('uses_skill', ...)` cannot see the assembly
// moves in the middle of a chain - pressing `Gianne dough` into a `Batta
// tin`, threading a `Spider carcass` onto a `Skewer stick`, grinding a
// `Raw cod`. Those outputs then have no route anywhere and everything behind
// them is dropped for want of an input.
//
// Measured over the whole table: 1,163 of 7,646 recipes pay no skill, and
// **53 of them make a material some skilled recipe wants and nothing else
// can reach**.
//
// `experience` is `0.0` and `level` is `1` because that is what the wiki
// says: the row carries neither, and inventing either would put a training
// method where there is none. `skill` is `UNSKILLED`, which no challenge
// category answers to, so the rate layers never see these at all.
std::vector<RecipeRow> parse_unskilled(const BucketRows& rows) {
  std::vector<RecipeRow> out;
  productions(rows, [&](const Dict& production, RecipeRow recipe) {
    const Value* skills = get(production, "skills");
    if ((skills != nullptr && skills->truthy()) || recipe.materials.empty()) return;
    recipe.skill = intern(kUnskilled);
    out.push_back(std::move(recipe));
  });
  return out;
}

// The skill-less recipes some chain can actually walk to.
//
// **1,950 of them exist and a corpus wants about a tenth.** The item walk
// only ever reaches an unskilled recipe as the *material* of something, so
// the set that matters is the closure of "named by a skilled recipe, or by
// an unskilled one already in the set". Everything outside it is a route to
// a thing no chain asks for.
//
// **Kept because the walk is not free.** Carrying all 1,950 doubled a cold
// every-rollable-chunk estimate (14s to 26s) and added 900KB to a blob that
// ships in the wheel, for five methods and two corrected Construction costs.
// The closure keeps both and costs neither.
//
// **Seeded from recipe materials rather than from the export**, so this needs
// no `ChunkInfo` and behaves identically wherever `scrape_recipes` is called
// from. A challenge's `Items` are plain items the export itself routes; what
// the export never names is the *middle* of a wiki chain, which is exactly
// what a skilled recipe's materials point at.
std::vector<RecipeRow> reachable_unskilled(const std::vector<RecipeRow>& skilled, const std::vector<RecipeRow>& unskilled) {
  std::unordered_map<std::string, std::vector<std::size_t>> by_output;
  for (std::size_t at = 0; at < unskilled.size(); ++at) by_output[py::lower(str(unskilled[at].output))].push_back(at);
  std::unordered_set<std::string> seen;
  std::vector<std::string> frontier;
  const auto want = [&](const RecipeRow& recipe) {
    for (const costing::RecipeMaterial& material : recipe.materials)
      if (std::string name = py::lower(str(material.name)); by_output.contains(name) && seen.insert(name).second) frontier.push_back(std::move(name));
  };
  for (const RecipeRow& recipe : skilled) want(recipe);
  std::vector<bool> keep(unskilled.size());
  while (!frontier.empty()) {
    const std::string name = std::move(frontier.back());
    frontier.pop_back();
    for (const std::size_t at : by_output.at(name)) {
      keep[at] = true;
      want(unskilled[at]);
    }
  }
  std::vector<RecipeRow> out;
  for (std::size_t at = 0; at < unskilled.size(); ++at)
    if (keep[at]) out.push_back(unskilled[at]);
  return out;
}

Value as_dict(const RecipeRow& recipe, Arena& arena) {
  List* materials = arena.list();
  for (const costing::RecipeMaterial& material : recipe.materials)
    materials->push_back(Obj(arena)("name", Value::string(material.name))("quantity", Value::real(material.quantity)));
  return Obj(arena)("page", Value::string(recipe.page))("output", Value::string(recipe.output))("output_quantity", Value::real(recipe.output_quantity))(
      "skill", Value::string(recipe.skill))("level", Value::integer(recipe.level))("experience", Value::real(recipe.experience))(
      "ticks", recipe.ticks ? Value::real(*recipe.ticks) : Value{})("materials", Value::of(materials))("variant", Value::string(recipe.variant));
}

}  // namespace chunksim::recipes_page
