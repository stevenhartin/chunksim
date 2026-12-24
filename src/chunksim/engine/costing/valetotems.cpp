// Vale Totems, a Fletching minigame that pays a little Construction too.
//
// **Two published tables, and this module is the arithmetic between them.**
// `Vale Totems/Strategies` states the per-totem experience by log type and the
// Construction experience by level, and both close exactly:
//
// | Log | Fletching | Build/carve | Decorate | Per totem | Published |
// |---|---|---|---|---|---|
// | Oak | 20 | 12.5 | 51.2 | 254.8 | 254.8 |
// | Willow | 35 | 31.7 | 126.9 | 634.4 | 634.4 |
// | Maple | 50 | 50.8 | 201 | 1,007.2 | 1,007.2 |
// | Yew | 65 | 82.6 | 326.2 | 1,635.2 | 1,635.2 |
// | Magic | 80 | 156.1 | 619.8 | 3,103.6 | 3,103.6 |
// | Redwood | 90 | 221.3 | 725.5 | 3,787.2 | 3,787.2 |
//
// The per-totem column is **`4 x (build/carve + decorate)`** and the page says
// why: "the result of the building action, three carvings, and four
// decorations" - four building/carving actions and four decorations, all six
// rows to the tenth of an experience point.
//
// **Construction is one experience point per level, per totem built.** "When
// building a totem, the player receives one Construction experience point per
// level, e.g., 70XP at level 70, unaffected by totem type." Its published
// per-hour table is `104 x level` on all nine rows, 1 through 99 - which is
// where `TOTEMS_PER_HOUR` comes from, and it agrees with the page's own "13
// loops (104 totems) per hour as a standard for comparison".
//
// **The Fletching per-hour table checks the same constant, and catches a typo.**
// `104 x` the per-totem column reproduces five of its six rows exactly; redwood
// is published as 393,686.8 where the arithmetic gives **393,868.8**, a digit
// transposition on the wiki rather than a disagreement about the mechanic. The
// other five agreeing to the decimal is what makes that readable as a typo.
//
// ### What this charges that the published figure does not
//
// Every rate above assumes the logs and decorations were **bought**: the
// calculator's own assumptions say "all logs and bow strings are purchased from
// GE". A chunk map cannot, so `LOGS_PER_TOTEM` five - "one to build the totem
// and four fletched items for decorations" - is charged through the item walk,
// and at 104 totems an hour that is 520 logs an hour. It is usually the binding
// constraint and always the larger term: chopping is slower than the minigame.
//
// **What is excluded on both sides is fletching the decorations.** Doing that
// during the loop costs time and pays its own ordinary Fletching experience, and
// the page prices the pair together - "slightly lower for fletching, and possibly
// around 10-15% lower rates if both fletching and stringing". Charging the raw
// log without crediting the fletch is the conservative half of that, and the
// honest description of this rate is *the minigame's own experience for the
// minigame's own actions*.
//
// ### The two skills want different logs
//
// Fletching's payout scales hard with the log - redwood is fifteen times oak -
// so it wants the best tier its level allows. Construction's does not scale with
// the log **at all**, so it wants the *cheapest*: oak, whatever the player's
// Fletching level. That is why `rate_at` picks per skill rather than sharing one
// answer, and it is the same shape as `costing/crane.py`'s two skills reading
// different levels.
//
// **The Construction gate is the Fletching one.** Upstream gives its Construction
// challenge `Level: 1`, because what actually gates the minigame is Fletching 20
// and the miniquest - so a rate written against that level would offer it to a
// player who cannot enter, which is `costing/gotr.py`'s lesson and
// `costing/wintertodt.py`'s. The Fletching challenge's own validity is the gate,
// and the Construction one additionally needs a house, which upstream states as
// a `Player-owned house` chunk and the derivation already enforces.
//
// Pure: the levels and the item walk come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::valetotems {
namespace {

struct Totem {
  const char* log;
  int requirement;
  double build_carve, decorate, offerings;
  double fletching_xp() const { return 4.0 * (build_carve + decorate); }
};

// Totems built an hour: "13 loops (104 totems) per hour as a standard for
// comparison", and the constant the Construction table divides out exactly.
constexpr double kTotemsPerHour = 104.0;
// "Each complete totem requires five logs (one to build the totem and four
// fletched items for decorations)."
constexpr double kLogsPerTotem = 5.0;
// Construction experience a build pays, per level of Construction.
constexpr double kConstructionXpPerLevel = 1.0;
// `Vale Totems/Strategies`' "Base Totem XP and Offerings", cheapest first.
//
// **The offerings column is per totem, and the page's hourly one beside it
// disagrees with the page.** That table divides by **112** on every row -
// 20 x 112 is 2,240, 105 x 112 is 11,760 - where the prose says "13 loops
// (104 totems) per hour as a standard for comparison" and the Construction
// table divides out to exactly 104 on all nine of its rows. So the per-totem
// figure is the primitive and `TOTEMS_PER_HOUR` is this file's own constant
// for both, which is also the conservative reading of the two.
const std::vector<Totem> kTotems = {
  Totem{"Oak logs", 20, 12.5, 51.2, 20.0},
  Totem{"Willow logs", 35, 31.7, 126.9, 30.0},
  Totem{"Maple logs", 50, 50.8, 201.0, 40.0},
  Totem{"Yew logs", 65, 82.6, 326.2, 65.0},
  Totem{"Magic logs", 80, 156.1, 619.8, 90.0},
  Totem{"Redwood logs", 90, 221.3, 725.5, 105.0},
};
const Lut<const char*> kTasks = {
  {"Fletching", kFletchingTask},
  {"Construction", "Participate in ~|Vale Totems|~ for Construction xp"},
};
// What the band is called wherever a rate is shown.
constexpr const char* kMethod = "Vale Totems";

// One totem's share of an hour, and the logs it eats; nothing where they have no route.
std::optional<double> seconds_per_totem(const Totem& totem, const Collect& collect) {
  const double playing = 3600.0 / kTotemsPerHour;
  if (!collect) return playing;
  const auto logs = collect(intern(totem.log), kLogsPerTotem);
  if (!logs) return std::nullopt;
  return playing + *logs;
}

// `_affordable`, exported for `costing/valeoffering.py`.
//
// The offerings a totem leaves are decided by the totem, so pricing one
// needs exactly the same "which tiers can this map build, and what does each
// cost once its five logs are charged" answer this file already computes.
std::vector<std::pair<const Totem*, double>> affordable(int level, const Collect& collect) {
  std::vector<std::pair<const Totem*, double>> found;
  for (const Totem& totem : kTotems) {
    if (totem.requirement > level) continue;
    if (const auto seconds = seconds_per_totem(totem, collect); seconds && *seconds > 0)
      found.emplace_back(&totem, *seconds);
  }
  return found;
}

// Fletching an hour at `level`, on the best tier it allows.
//
// **Best after the logs are charged**, which is not always the highest tier:
// redwood pays fifteen times oak and costs far more chopping, so which wins
// is a property of the map rather than of the minigame.
double fletching_rate(int level, const Collect& collect = {}) {
  double best = 0.0;
  for (const auto& [totem, seconds] : affordable(level, collect))
    best = std::max(best, totem->fletching_xp() * 3600.0 / seconds);
  return best;
}

// Construction an hour, on the *cheapest* totem `fletching` allows: a build
// pays the same whatever it is made of.
double construction_rate(int construction, int fletching, const Collect& collect = {}) {
  double cheapest = 0.0;
  for (const auto& [_, seconds] : affordable(fletching, collect))
    if (cheapest == 0.0 || seconds < cheapest) cheapest = seconds;
  return cheapest <= 0 ? 0.0 : kConstructionXpPerLevel * construction * 3600.0 / cheapest;
}

}  // namespace

// `{skill: bands}` for whichever of the two the map can reach.
//
// **Both gate on the Fletching challenge**, which is upstream's own "can this
// map play the minigame" - see the module docstring on why its Construction
// twin's `Level: 1` is not one.
Methods methods(const Nested& valid, const SkillLevels& levels, const Collect& collect) {
  Offers out;
  const char* fletching = *kTasks.find(intern("Fletching"));
  const char* construction = *kTasks.find(intern("Construction"));
  if (!offered(valid, "Fletching", fletching)) return {};
  for (const Totem& totem : kTotems)
    if (const double rate = fletching_rate(totem.requirement, collect); rate > 0)
      out.add("Fletching", kMethod, rate, totem.requirement, confirmed(), fletching);
  if (!offered(valid, "Construction", construction)) return std::move(out.found);
  const int held = std::max(level_in(levels, "Fletching"), kOpensAt);
  for (const int step : levels_from(1))
    if (const double rate = construction_rate(step, held, collect); rate > 0)
      out.add("Construction", kMethod, rate, step, confirmed(), construction);
  return std::move(out.found);
}

std::vector<std::pair<double, double>> offerings(int level, const Collect& collect) {
  std::vector<std::pair<double, double>> out;
  for (const auto& [totem, seconds] : affordable(level, collect))
    out.emplace_back(totem->offerings, seconds);
  return out;
}

}  // namespace chunksim::costing::valetotems
