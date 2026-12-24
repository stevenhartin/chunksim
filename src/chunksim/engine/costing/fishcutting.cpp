// Cutting a fish up with a knife, which upstream and the wiki name differently.
//
// **A money-making guide about *cooking* a marlin was pricing the knife.** The
// export carries both actions - `Cook a ~|marlin|~` at Cooking 91 for 225
// experience, and `Cut up a ~|raw marlin|~` at Cooking **1** for **2** - and
// `mmg:Money making guide/Cooking raw marlin` joined both, because the guide's
// own activity normalises to the same words the cut-up's task does. So a
// level-1, two-experience knife action carried **292,500/hr** and owned the
// entire Cooking climb from 1 to 99 on the everything-unlocked map. Yellowfin
// did the same at 260,000. That is the failure `heuristics._best_match`'s
// docstring warns about in its sharpest form: a join that misses reads as a gap,
// and a join that hits the *wrong* action reads as a fast method.
//
// **The fix is the layering rather than a patch to the matcher**: a recipe
// outranks a scrape, so the cut-up only needs its own recipe to join. It could
// not, and the reason is a vocabulary difference neither side is wrong about.
// Cutting a fish yields a bundle - offcuts, and a chance at scales or a beak -
// so upstream names the `Output` **`Marlin loot`**, a name the wiki has no page
// for. The wiki files the action under what the knife actually produces, `Fine
// fish offcuts`, one `{{Recipe}}` per fish it accepts.
//
// **So the join is on the *input*, and only inside this family.** A challenge
// whose `Output` ends in `loot` and whose `Items` name a `Knife` is the knife
// action on the fish beside it; the recipe is the one whose *material* is that
// fish and whose output is an offcuts item. Joining on the fish alone would be
// ambiguous and badly so - `Raw marlin` is also the material of `Marlin` (225
// xp) and `Burnt marlin` - which is why `CUT_OUTPUTS` is the other half of the
// key. Where a fish appears in two of them (a squid yields `Fine fish offcuts`
// *and* a `Squid beak`) both recipes are 2 experience at 3 ticks, so which one
// wins cannot move a number.
//
// Measured on the uber map, this displaces the two guide rates and prices five
// species; `Cut up a ~|leechfin|~` has no `{{Recipe}}` at all and stays
// unpriced, which is the honest state for a join nothing here can verify.
//
// Pure: the challenges and the recipes both come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::fishcutting {
namespace {

// The suffix upstream gives a bundle rather than an item.
constexpr const char* kLootSuffix = " loot";
// The tool that makes this a cut-up rather than a cook.
constexpr const char* kKnife = "knife";
// Ticks a knife costs on one catch. **Not a guess - the wiki's own figure for
// the same action**: every `{{Recipe}}` turning a `Raw ...` fish into offcuts
// states three, and the untimed ones are the same knife on a crab.
constexpr double kCutTicks = 3.0;

// What a cutting challenge holds, bare; empty unless one of them is the knife.
std::vector<std::string> cut_items(const Challenge& challenge) {
  std::vector<std::string> items;
  for (const Sym item : names_in(challenge, "Items"))
    items.push_back(py::lower(py::strip(py::replace_all(str(item), "*", ""))));
  if (!std::ranges::contains(items, kKnife)) items.clear();
  return items;
}

}  // namespace

bool is_cut_output(Sym output) {
  static const Names held{"Fish offcuts", "Fine fish offcuts", "Squid beak"};
  return held.contains(output);
}

// `{task: recipes}` for every cut-up challenge a `{{Recipe}}` describes.
//
// Absent from the result means no recipe names that fish, which the caller
// must treat as "no rate" rather than filling with a sibling's: the species
// differ in what the bundle contains, and the experience is the one thing
// this join is for.
OMap<RecipeRefs> cut_recipes(const std::vector<const Challenge*>& challenges, const std::vector<RecipeRow>& recipes) {
  std::unordered_map<std::string, RecipeRefs> by_material;
  for (const RecipeRow& recipe : recipes)
    if (is_cut_output(recipe.output))
      for (const RecipeMaterial& material : recipe.materials) by_material[py::lower(str(material.name))].push_back(&recipe);
  OMap<RecipeRefs> found;
  for (const Challenge* challenge : challenges) {
    if (challenge->output == kNoSym || !py::lower(str(challenge->output)).ends_with(kLootSuffix)) continue;
    for (const std::string& item : cut_items(*challenge))
      if (const auto rows = by_material.find(item); rows != by_material.end()) {
        found[challenge->name] = rows->second;
        break;
      }
  }
  return found;
}

// `{output: ticks}` for a knife action the wiki describes but never times.
//
// **Three crabs, over the whole export.** `Cut a red crab into ~|raw red
// crab meat|~` and its blue and rainbow siblings each join a `{{Recipe}}`
// carrying `ticks = 0`, so `rate_for` refused all three - rightly, since an
// action priced at no time at all is the fastest method in the game. What
// makes a figure available here rather than a guess is that the *same knife*
// is timed elsewhere: the offcuts recipes state three ticks for every raw
// fish they accept.
//
// Keyed by output to match `herblore.stated_ticks`, so the two merge, and
// filled only where **every** recipe for that output is untimed - a
// published figure is never overwritten by a stated one.
void stated_ticks(const std::vector<const Challenge*>& challenges, const std::vector<RecipeRow>& recipes,
                  OMap<double>& found) {
  OMap<bool> timed;  // by output: whether any recipe for it is
  for (const RecipeRow& recipe : recipes) timed[recipe.output] |= recipe.timed();
  for (const Challenge* challenge : challenges)
    if (challenge->output != kNoSym && !cut_items(*challenge).empty())
      if (const bool* any = timed.find(challenge->output); any != nullptr && !*any) found[challenge->output] = kCutTicks;
}

// `candidates` without the recipes a species-specific cut task named.
//
// **`variant_candidates`' rule on the other axis.** Upstream lists the knife
// twice over: once per fish (`Cut up a ~|raw marlin|~`) and once for the
// whole family (`Cut raw fish into ~|fine fish offcuts|~`, whose `Items`
// name an item *family* rather than a fish). Both join `Fine fish offcuts`,
// and `rate_for` maximises - so the generic task took whichever species was
// cheapest that day, and the recipe then read as describing two tasks.
// `apply`'s ambiguity guard saw that collision and held the marlin's own
// money-making guide over its own recipe.
//
// A recipe a specific task named is that task's; what is left over is what
// the family task describes. Returns `candidates` unchanged when subtracting
// would leave nothing, because a task with no candidates is worse informed
// than one sharing them.
RecipeRefs unclaimed(const RecipeRefs& candidates, const OMap<RecipeRefs>& cuts) {
  RecipeRefs rest;
  for (const RecipeRow* recipe : candidates)
    if (std::ranges::none_of(cuts, [&](const auto& cut) { return std::ranges::contains(cut.second, recipe); }))
      rest.push_back(recipe);
  return rest.empty() ? candidates : rest;
}

}  // namespace chunksim::costing::fishcutting
