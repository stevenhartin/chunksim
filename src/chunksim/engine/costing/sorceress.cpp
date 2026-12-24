// The Sorceress's Garden: four gardens, and the level picks which.
//
// **The simplest activity in this directory, and the only one where the wiki
// publishes both the rate and the arithmetic behind it.** You run a lap to the
// tree at the centre, pick a sq'irk, squeeze several into a juice and hand the
// juice to Osman for a flat lump of Thieving experience. There is no success
// chance anywhere in it, nothing scales with level, and the four gardens are
// strictly ordered - so a level does not make you faster, it opens a better
// garden.
//
// Each garden page states its lap time and what an hour of it yields, and the
// two agree through a mechanic neither states outright: **one sq'irk a lap, and
// a fixed number of sq'irks to a juice.**
//
//     garden  level  lap     sq'irks   3600/lap/n   the page says
//     winter      1  21.0s         5         34.3              34
//     spring     25  36.0s         4         25.0              25
//     autumn     45  48.5s         3         24.7              24
//     summer     65  36.0s         2         50.0              50
//
// Three land on the stated figure and spring lands inside the "between 35 to 40
// seconds" its page gives. That is the check; what this module actually spends
// is the stated juice an hour, because it is the number the wiki wrote down.
//
// The experience per juice is the calculator's - 350, 1,350, 2,350 and 3,000 -
// and two garden pages check it independently: spring's says 21 juice an hour is
// "about 28,350 xp/h", which is 21 x 1,350, and summer's says "the maximum
// experience possible per hour is 150,000", which is 50 x 3,000. So both halves
// of every row are published and nothing here is fitted.
//
//     winter   34 x   350 =  11,900/hr
//     spring   25 x 1,350 =  33,750/hr
//     autumn   24 x 2,350 =  56,400/hr
//     summer   50 x 3,000 = 150,000/hr
//
// **Upstream's level for the autumn turn-in is wrong and this uses the wiki's.**
// The export gates `Turn-in ~|autumn sq'irkjuice|~ to Osman` at 25, where the
// Autumn Garden page says "available starting at level 45 Thieving" - and the
// other three agree exactly, which is what makes this a slip rather than a
// different question. Opening a 56,400/hr band twenty levels early would be the
// worst kind of error here, since the band walk would spend the whole of 25-45
// on a garden the player cannot enter. Upstream still owns *reachability*: a
// garden is offered only where its challenge is valid.
//
// ### The Farming half is the same lap with something else picked
//
// **"You can only pick one fruit per trip, *or* if you pick herbs instead, you
// will always get two clean herbs at once before you are teleported out of the
// garden"** - so a herb trip is not a detour, it is the trip. And what it pays
// is published without a single caveat: "picking them will always yield **50
// Farming experience**, or 25 experience per herb, **regardless of which garden
// is chosen**".
//
// So the Farming rate is the lap rate this module already has, times fifty. The
// laps come from the same place the Thieving rates do - the *stated* juice an
// hour times the sq'irks a juice - so the two halves cannot disagree about how
// fast the garden is run, which is `costing/barbarian.py`'s rule.
//
// **Which garden is not a choice, and that is the pleasant part.** The herb
// payout is flat, so the best Farming rate is simply the fastest lap - and the
// fastest lap is the **winter** garden's, which is also the one with no Thieving
// requirement at all. So a map that can enter the garden gets 170 trips an hour
// and **8,500 Farming experience**, whatever its Thieving level.
//
// **It does not scale**, which is the shape to expect: 25 experience a herb is
// 25 at level 99. What it is for is the bottom of a skill that has almost
// nothing active below Tithe Farm's 34.
//
// *(Squeezing a sq'irk also pays 5 Cooking, and the export carries no challenge
// for it.)*
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::sorceress {
namespace {

struct Garden {
  int level;
  double lap_seconds;
  int sqirks_per_juice;
  double juice_per_hour, experience;
  const char* task;
};

const Lut<Garden> kGardens = {
  {"winter", [] {
      Garden p;
      p.level = 1;
      p.lap_seconds = 21.0;
      p.sqirks_per_juice = 5;
      p.juice_per_hour = 34.0;
      p.experience = 350.0;
      p.task = "Turn-in ~|winter sq'irkjuice|~ to Osman";
      return p;
    }()},
  {"spring", [] {
      Garden p;
      // "between 35 to 40 seconds", and 36 is where its own stated yield of
      // 25 juice an hour puts it.
      p.level = 25;
      p.lap_seconds = 36.0;
      p.sqirks_per_juice = 4;
      p.juice_per_hour = 25.0;
      p.experience = 1350.0;
      p.task = "Turn-in ~|spring sq'irkjuice|~ to Osman";
      return p;
    }()},
  {"autumn", [] {
      Garden p;
      p.level = 45;
      p.lap_seconds = 48.5;
      p.sqirks_per_juice = 3;
      p.juice_per_hour = 24.0;
      p.experience = 2350.0;
      p.task = "Turn-in ~|autumn sq'irkjuice|~ to Osman";
      return p;
    }()},
  {"summer", [] {
      Garden p;
      p.level = 65;
      p.lap_seconds = 36.0;
      p.sqirks_per_juice = 2;
      p.juice_per_hour = 50.0;
      p.experience = 3000.0;
      p.task = "Turn-in ~|summer sq'irkjuice|~ to Osman";
      return p;
    }()},
};
constexpr const char* kSkill = "Thieving";
// The other skill the garden pays, and upstream's own challenge for it.
constexpr const char* kFarmingSkill = "Farming";
constexpr const char* kHerbTask = "Pick herbs or fruit in the ~|Sorceress's Garden|~";
// What one herb trip pays - two clean herbs at 25 each, "regardless of which
// garden is chosen".
constexpr double kHerbExperience = 50.0;



double rate_at(const Garden& garden) { return garden.juice_per_hour * garden.experience; }
// The laps behind a stated yield: one sq'irk each.
double laps_per_hour(const Garden& garden) { return garden.juice_per_hour * garden.sqirks_per_juice; }
// The herbs, picked in whichever garden is lapped fastest.
double farming_rate() {
  double laps = 0;
  for (const auto& [_, garden] : kGardens) laps = std::max(laps, laps_per_hour(garden));
  return laps * kHerbExperience;
}

}  // namespace

// `{skill: (...)}` for whichever gardens a map can reach.
//
// Thieving per garden, and Farming once: upstream carries one challenge for
// the herbs where it carries four for the juice, which matches the game -
// the herbs pay the same in every garden.
Methods methods(const Nested& valid) {
  Offers out;
  for (const auto& [name, garden] : kGardens)  // written in level order
    if (offered(valid, kSkill, garden.task))
      out.add(kSkill, "Sorceress's Garden (" + str(name) + ")", rate_at(garden), garden.level, confirmed(), garden.task);
  if (offered(valid, kFarmingSkill, kHerbTask))
    out.add(kFarmingSkill, "Sorceress's Garden (herbs)", farming_rate(), 1, confirmed(), kHerbTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::sorceress
