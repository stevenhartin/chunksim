// Polishing a tarnished item, which no `{{Recipe}}` describes.
//
// **A published method the recipe layer cannot see.** Nine tarnished items drop
// in Vampyrium - from venators and the Maggot King - and each is polished into a
// random weapon or piece of jewellery for Crafting experience. Upstream files all
// nine as `Primary` Crafting challenges and states their output as `Tarnished X
// loot`, a **loot-table name** the wiki has no page for, so `recipe_rates`'
// `Output` join can never land: the same shape `costing/fishcutting.py` describes
// for a knife on a marlin.
//
// The wiki does not use `{{Recipe}}` for them either - a polish is a roll on a
// drop table, not a production - so the two numbers a rate needs are in two other
// places, and both are stated outright:
//
// - **`{{Skill info}}` on each item**: `skill1name = Crafting`,
//   `skill1lvl = 64`, `skill1exp = 200-250`. All nine are identical, and the
//   disambiguation page says the same thing once for the family: items "which
//   can be polished to receive weapons/jewellery and 200-250 Crafting
//   experience".
// - **A change note, also on all nine**: "Tarnished items now take **1 tick** to
//   polish, down from 3 ticks" (15 July 2026).
//
// ### The two readings taken, and the third that is refused
//
// **The low end of the experience range.** Nothing states the distribution, so
// 200 is the conservative reading of a hedged figure - `costing/pyramid.py`'s
// rule. A uniform roll would average 225, which is 11% more; the difference is
// invisible next to what the material costs.
//
// **No bank trip.** Every other single-input action is charged a share of one
// (`recipe_rates.ACTION_OVERHEAD_SECONDS`), and this one is not, because a
// tarnished item is polished where it is picked up - the page's own message is
// "you rub the tarnished ring on your clothes". Its travel is inside the kill the
// item walk has already timed.
//
// **And the headline is not the answer.** One tick for 200 experience is
// 1,200,000 an hour, which would own the Crafting climb outright - so the drop is
// declared through `Heuristics.material_seconds_per_xp` rather than hidden, the
// arrangement `costing/salvage.py` uses for a family the recipe corpus cannot
// reach. Priced end to end on the every-rollable-chunk map the cheapest of the
// nine is the ring at **366/hr** and the dearest the 2h sword at **92**, because
// one tarnished item is half an hour of killing. That is the whole content of
// the method: the polish is free and the drop is not.
//
// Upstream marks each `Items` entry with a `*`, so the item really is consumed
// and charging it is right rather than the quest-reward exemption
// `costing/spells.py` describes.
//
// Pure: the valid set and an item-walk callable come in.
#include "costing/activities.hpp"

namespace chunksim::costing::tarnished {
namespace {

constexpr const char* kSkill = "Crafting";
constexpr double kTickSeconds = 0.6;
constexpr double kSecondsPerHour = 3600.0;
// Ticks one polish takes, from the 15 July 2026 change note on all nine pages.
constexpr double kPolishTicks = 1.0;
// The low end of `skill1exp = 200-250`. See the module docstring.
constexpr double kExperience = 200.0;
// The high end, recorded rather than spent.
constexpr double kExperienceHigh = 250.0;
// `{{Skill info}}`'s `skill1lvl`, which is upstream's `Level` exactly.
constexpr int kLevel = 64;
// Every challenge upstream files under this activity, and nothing else - the
// nine Vampyrium drops. `Tarnished locket` and `Tarnished key` share the word
// and are a Guardians of the Rift token and a quest item; neither is polished
// and neither is a challenge here.
const std::vector<const char*> kTasks = {
  "Polish a ~|tarnished 2h sword|~",
  "Polish a ~|tarnished amulet|~",
  "Polish a ~|tarnished battleaxe|~",
  "Polish a ~|tarnished bracelet|~",
  "Polish a ~|tarnished halberd|~",
  "Polish a ~|tarnished longsword|~",
  "Polish a ~|tarnished necklace|~",
  "Polish a ~|tarnished ring|~",
  "Polish a ~|tarnished spear|~",
};
// The rate before the drop is charged. Stated as a name because it is what
// `material_seconds_per_xp` exists to correct, and a reader comparing the two
// columns is seeing exactly this.
constexpr double kPolishXpPerHour = kExperience * kSecondsPerHour / (kPolishTicks * kTickSeconds);

// The tarnished item a polish eats, from upstream's own `Items`.
//
// Read rather than derived from the task name: upstream lowercases the
// marked span (`~|tarnished 2h sword|~`) where its `Items` entry carries the
// item's real capitalisation, and the item walk is keyed on the latter.
std::string consumed(const Challenge& challenge) {
  for (const Sym item : names_in(challenge, "Items")) {
    std::string_view name = str(item);
    while (name.ends_with('*')) name.remove_suffix(1);
    name = py::strip(name);
    if (py::lower(name).starts_with("tarnished ")) return std::string(name);
  }
  return "";
}

}  // namespace

// `{"Crafting": (...)}` for whichever polishes a map can reach.
Methods methods(const Nested& valid) {
  Offers out;
  for (const char* task : kTasks)
    if (offered(valid, kSkill, task)) out.add(kSkill, marked(task), kPolishXpPerHour, kLevel, confirmed(), task);
  return std::move(out.found);
}

// `{task: seconds of killing per experience}` for the nine polishes.
//
// **Without this the method reads 1,200,000/hr**, which is what a one-tick
// action paying 200 experience is on paper. There is no `{{Recipe}}` for a
// polish, so nothing else in `inputs.recipe_priced` fills these in - the
// same gap `costing/salvage.py` fills for Sailing.
OMap<double> material_seconds_per_xp(const ChunkInfo& info, const Nested& valid, const Collect& collect) {
  OMap<double> found;
  for (const char* task : kTasks) {
    if (!offered(valid, kSkill, task)) continue;
    const Challenge* challenge = info.challenge(intern(kSkill), intern(task));
    if (challenge == nullptr) continue;
    const std::string item = consumed(*challenge);
    if (item.empty()) continue;
    if (const auto seconds = collect(intern(item), 1.0); seconds && *seconds > 0)
      found[intern(task)] = *seconds / kExperience;
  }
  return found;
}

}  // namespace chunksim::costing::tarnished
