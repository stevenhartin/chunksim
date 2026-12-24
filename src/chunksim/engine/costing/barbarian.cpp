// Barbarian fishing's Strength and Agility, off the Fishing model's own rolls.
//
// **One action paying three skills, and two of them were unpriced.** The
// gathering walk already prices `Catch a ~|leaping trout|~` and its two siblings
// for Fishing, cascade and all - the best fish is rolled first and each failure
// falls through to the next (`gathering.SkillProfile.cascades`). The same catch
// also pays Strength and Agility, and the export carries all three challenges a
// second and third time under those skills, at their own lower requirements
// (15/30/45 against Fishing's 48/58/70). Nothing priced them, so a map could
// train Strength at the Barbarian Outpost and this would not know.
//
// **Nothing new is modelled here; the existing rolls are read a second time.**
// `_expected` walks the same cascade `gathering._cascade` does, with the same
// curves and the same five-tick roll, and swaps only which experience column it
// sums. So the Fishing rate this reproduces is *identical* to the node walk's -
// 38,224/hr at level 70, 48,768 at 99 - and the ancillary rate cannot drift from
// it, because a divergence would have to come from the one arithmetic they share.
//
// **The check is the wiki's own table, and it is a ratio rather than a level.**
// `Barbarian Fishing` publishes an AFK column of Fishing experience beside a
// Strength/Agility column, and their ratio runs 0.090 to 0.092 from level 48 to
// 99. This computes **0.089 at every level**, which is the agreement worth
// having: the absolute figures differ because this project's Fishing model is
// more conservative than the guide's (38,224 against 48,000 at level 70), and
// that disagreement is inherited deliberately rather than patched here. What
// this module claims is only that the ancillary skills are a fixed fraction of
// whatever Fishing earns, and both sources say the same fraction.
//
// **The level axis is Fishing's, not the skill being trained.** A catch pays
// Strength 5-7 depending on which fish it was, and which fish it was depends on
// the *Fishing* level - so the rate rises with Fishing and is flat in Strength.
// Reading it at the Strength level would price a level-15 player at the
// composition a level-99 Fisher gets. The Strength and Agility requirements are
// so far below Fishing's that they never bind: 45 Strength for a sturgeon
// against 70 Fishing.
//
// **All three challenges share one rate**, for the reason `aerial.py` gives for
// its four: they are the same action, and which fish a task names does not change
// what an hour of it pays.
//
// Pure: the tables and the level come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::barbarian {
namespace {

// The cascade, best fish first. Same order and same names as
// `gathering.SkillProfile.cascades` uses, because it is the same roll.
const std::vector<const char*> kCascade = {"Leaping sturgeon", "Leaping salmon", "Leaping trout"};
// Experience one catch pays in the two ancillary skills, per fish. **A fixed
// game figure, read off `Barbarian Fishing`'s experience table** - trout 5,
// salmon 6, sturgeon 7, the same in both skills - and short enough to read,
// like `skill_tables.BARRACUDA_RANKS`. Neither skill's calculator carries a
// row for these, which is why there is nothing to scrape.
const Lut<double> kAncillaryExperience = {
  {"leaping trout", 5.0},
  {"leaping salmon", 6.0},
  {"leaping sturgeon", 7.0},
};
// The skills a catch pays besides Fishing. Fishing is deliberately absent:
// the node walk already prices it, and pricing it twice would put two rates
// on one task.
const std::vector<const char*> kAncillarySkills = {"Strength", "Agility"};
// Ticks between rolls at a fishing spot. The `Fishing` profile's own figure -
// net, bait, harpoon and cage all share it - repeated rather than imported so
// this module needs no `SkillProfile`.
constexpr double kRollTicks = 5.0;
// One game tick, in seconds.
constexpr double kTickSeconds = 0.6;
// The spot every barbarian challenge names.
constexpr const char* kBarbarianNode = "Fishing spot (barbarian)";
// Fishing level the cheapest fish opens at, so the activity does.
constexpr int kOpensAt = 48;

// Ancillary experience one roll pays on average, at Fishing `level`.
//
// The cascade `gathering._cascade` walks, summing the Strength/Agility column
// instead of the Fishing one. `0.0` when any member is missing a curve - half
// a cascade is a different cascade, which is the rule the gathering model
// already applies.
double expected(const Tables& tables, int level) {
  double survive = 1.0, expected = 0.0;
  for (const char* name : kCascade) {
    const auto* curves = tables.curve(name);
    const double* paid = kAncillaryExperience.find(intern(py::lower(name)));
    if (curves == nullptr || paid == nullptr) return 0.0;
    const double chance = success_chance(level, curves->front().low, curves->front().high);
    expected += survive * chance * *paid;
    survive *= 1.0 - chance;
  }
  return expected;
}

}  // namespace

// `{task: rates}` for barbarian fishing's Strength and Agility challenges.
//
// Empty when the map reaches none of them, or when the tables carry no curve
// for the cascade - the same refusal the node walk makes.
gathering::Priced methods(const Tables& tables, const Nested& valid) {
  gathering::Priced priced;
  std::unordered_set<Sym> wanted;
  for (const char* fish : kCascade) wanted.insert(intern("Catch a ~|" + py::lower(fish) + "|~"));
  for (const char* skill : kAncillarySkills) {
    std::vector<gathering::NodeRate> rates;
    for (const int level : levels_from(kOpensAt))
      if (const double paid = expected(tables, level); paid > 0)
        rates.push_back({intern(""), intern(skill), level, paid * 3600.0 / (kRollTicks * kTickSeconds), paid, 1.0,
                         kRollTicks * kTickSeconds, 1.0, kBarbarianNode, "Barbarian rod", 0.0, confirmed()});
    if (rates.empty()) continue;
    for (const auto& [task, _] : sub(valid, intern(skill)))
      if (wanted.contains(task)) {
        auto& held = priced[task];
        held.insert(held.end(), rates.begin(), rates.end());
      }
  }
  return priced;
}

}  // namespace chunksim::costing::barbarian
