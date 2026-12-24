// Chambers of Xeric: whichever creature your level allows.
//
// **You do not choose, you are given the best one you qualify for.**
//
// **The gate is one skill and used to be two, which was a misreading of the
// sentence it came from.** Every page states two requirements - `Psykk bat` says
// "they require a **Hunter** level of 90 to catch and grant 29 Hunter
// experience. Once caught, raw psykk bats can be **cooked** into a psykk bat
// (6), requiring a **Cooking** level of 90" - and this module read the pair as a
// compound gate, `min(skill, Cooking) >= requirement`. It is two requirements
// for two actions. `{{Hunter info}}` states `level = 90` and no Cooking, and
// upstream agrees: `Catch a ~|psykk bat|~` is Hunter 90 and `Cook a ~|psykk
// bat|~` is a separate Cooking 90 challenge priced by its own recipe.
//
// **What the misreading cost was the report rather than a rate.** The ladders
// happen to match tier for tier, so on a map whose Cooking keeps up nothing
// moved - but the band for a tier the map's Cooking could not reach was never
// emitted at all, so its challenge got no knob and read **`unpriced`**: the one
// word meaning "nothing reached this" about a method this module knows exactly
// how to price. On the export census, which borrows a map's progress and infers
// Cooking in the thirties, that hid six of the seven bats and six of the eight
// fish.
//
// Two families, one mechanic. Seven bats netted for Hunter and seven fish caught
// for Fishing, on the same ladder of requirements - 1, 15, 30, 45, 60, 75, 90.
//
// That makes each of them one method stepping through seven tiers rather than
// seven methods competing, which is why they sit beside the gathering walk like
// Puro-Puro and aerial fishing. No roll to fail and no supply to run out: four
// ticks a catch, 1,500 an hour, times the tier's experience.
//
// The reachability gate is upstream's: every one of these challenges carries
// `Chunks: ["Chambers of Xeric"]`.
//
// Pure: the table and the two levels come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::chambers {
namespace {

struct Family {
  const char* skill = "";
  std::vector<std::pair<const char*, const char*>> members;  // creature, the page that rates it
};

// Ticks to catch one. Fixed, and there is no roll to fail.
constexpr double kCatchTicks = 4.0;
const std::vector<Family> kFamilies = {
  [] {
    Family p;
    p.skill = "Hunter";
    p.members = {
      {"guanic bat", "raw guanic bat (0)"},
      {"prael bat", "raw prael bat (1)"},
      {"giral bat", "raw giral bat (2)"},
      {"phluxia bat", "raw phluxia bat (3)"},
      {"kryket bat", "raw kryket bat (4)"},
      {"murng bat", "raw murng bat (5)"},
      {"psykk bat", "raw psykk bat (6)"},
    };
    return p;
  }(),
  [] {
    Family p;
    p.skill = "Fishing";
    p.members = {
      {"pysk fish", "raw pysk fish (0)"},
      {"suphi fish", "raw suphi fish (1)"},
      {"leckish fish", "raw leckish fish (2)"},
      {"brawk fish", "raw brawk fish (3)"},
      {"mycil fish", "raw mycil fish (4)"},
      {"roqed fish", "raw roqed fish (5)"},
      {"kyren fish", "raw kyren fish (6)"},
    };
    return p;
  }(),
};

// 1,500 - four ticks each, continuously.
double catches_per_hour() { return 3600.0 / (kCatchTicks * 0.6); }

// `(creature, experience)` for the best one `level` allows, or `None`.
//
// **One skill, not two** - see the top of this file on the sentence that
// used to be read as a compound gate.
std::optional<std::pair<const char*, double>> best(const Tables& tables, const Family& family, int level) {
  std::optional<std::pair<const char*, double>> found;
  if (const auto* entries = tables.skill_info.find(intern(family.skill)))
    for (const auto& [name, page] : family.members)
      if (const auto* entry = entries->find(intern(page));
          entry != nullptr && level >= entry->first && entry->second > 0)
        found = {name, entry->second};
  return found;
}

}  // namespace

// `{skill: (...)}` stepping through the tiers this map can reach.
Methods methods(const Tables& tables, const Nested& valid) {
  Offers out;
  for (const Family& family : kFamilies)
    for (const int level : levels_from(1)) {
      const auto found = best(tables, family, level);
      if (!found) continue;
      const auto [name, paid] = *found;
      const std::string task = std::string("Catch a ~|") + name + "|~";
      if (offered(valid, family.skill, task))
        out.add(family.skill, name, paid * catches_per_hour(), level, confirmed(), task);
    }
  return std::move(out.found);
}

}  // namespace chunksim::costing::chambers
