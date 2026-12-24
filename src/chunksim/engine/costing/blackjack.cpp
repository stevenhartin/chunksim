// Blackjacking, where one knockout buys two pickpockets and no stun at all.
//
// **An ordinary pickpocket is a roll against a stun; a blackjacked one is not a
// roll at all.** You knock the target unconscious and take their pocket *twice*
// while they are down, so the success chart that matters is the **knockout**
// chart and the pickpockets are free. `costing/pickpocket.py` prices the awake
// method - the wiki's own `np/(10-8p)` over a pickpocket chance - and for these
// three NPCs nobody does that: the Menaphite Thug read 104,422/hr awake against
// a published **265,000** blackjacked, and the two Pollnivneach bandits were
// refused outright as uncharted, which they are only for a method nobody uses.
//
// ### The loop, and the one number that fixes it
//
// `Thieving training` states it: "knock out the bandit and pickpocket them twice
// while they are unconscious. **The timing is right when the player receives
// experience drops every two ticks**". So a cycle is one knockout attempt and
// two pickpockets at two ticks each, and a failed knockout costs another attempt
// - the page says to "keep trying to knock them out again", which is what stops
// it becoming a stun.
//
// That is the whole model, and it lands on the page's own ceiling exactly. Two
// thug pickpockets at 137.5 over six ticks is **275,000 an hour**, against
// "at maximum efficiency, it is possible to gain up to 270,000-275,000
// experience per hour at level 99".
//
// ### Three NPCs, and the level is which one you use
//
//     45-55   Bearded Pollnivnian bandit    65 xp     knockout pays 10
//     55-65   Pollnivnian bandit, no beard  84.3 xp   knockout pays 10
//     65+     Menaphite Thug                137.5 xp  knockout pays nothing stated
//
// The bandits' page states the knockout experience outright - "knocking out
// either bandit rewards 10 Thieving experience" - and the thug's does not, so
// the thug's cycle pays only its two pickpockets. That is the reading the
// ceiling confirms: with a knockout bonus the thug would be 285,000 at perfect
// play, above the page's own maximum.
//
// ### What it comes out at, and the residual
//
// Against `Thieving training`'s brews column the model runs **1.02x to 1.16x**,
// tightest at the top:
//
//     level 45    114,331   published  99,000    1.16x
//     level 55    152,436   published 136,000    1.12x
//     level 65    243,794   published 230,000    1.06x
//     level 99    269,388   published 265,000    1.02x
//
// **Nothing is fitted to close that**, and the reason is that nothing could: a
// constant multiplier cannot produce a residual that shrinks from 16% to 2%, and
// neither can a constant overhead - solving the published column for extra ticks
// per cycle gives 1.14 at level 45 down to 0.10 at 99. The page says what the
// shape is in its own hidden comment: the rates "assume having good practice and
// include resupply time ... Lower levels scale down more to factor in that you
// fail more often and likely make more mistakes". Practice is not a term this
// model has, so the published column is carried as the **oracle** and the
// mechanic is what is spent - `costing/barracuda.py`'s relationship, and
// `tests/test_costing_blackjack.py` pins both ends of the band.
//
// ### Two assumptions, both named
//
// **The no-beard bandit shares the bearded one's knockout chart**, because the
// page draws one `Knock-Out chance` chart for both and anchors it at 45. A level
// 56 NPC is probably harder to knock down than a level 41 one, so this is
// optimistic by however much that is - and it is very likely part of why the
// residual is widest in that bracket.
//
// **A blackjack and partial completion of `The Feud` are not checked here.**
// Upstream gates the thug on the quest and gates each NPC on its own level; the
// blackjack itself is a shop item in Pollnivneach, which is where the NPCs are,
// so a map that can reach them can buy one.
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::blackjack {
namespace {

struct Target {
  const char* task = "";
  int opens = 1;
  double experience = 0, knockout = 0;
  Ends curve;
};

constexpr const char* kSkill = "Thieving";
// What a band calls the activity.
constexpr const char* kActivity = "blackjacking";
// Ticks in an hour.
constexpr double kTicksPerHour = 6000.0;
// Ticks one action costs, whether it is a knockout attempt or a pickpocket.
// **Stated**: "the timing is right when the player receives experience drops
// every two ticks".
constexpr double kActionTicks = 2.0;
// Pickpockets taken per successful knockout, stated in the same sentence.
constexpr double kPocketsPerKnockout = 2.0;
// The three, in the order `Thieving training` introduces them.
const std::vector<Target> kTargets = {
  [] {
    Target p;
    p.task = "Pickpocket a ~|bandit (Pollnivneach)#Bearded|~";
    p.opens = 45;
    p.experience = 65.0;
    p.knockout = 10.0;
    p.curve = {80.0, 240.0};
    return p;
  }(),
  // **The same chart, which is the assumption this module is least sure of**
  // - see the module docstring. The page draws one `Knock-Out chance` for
  // both bandits and anchors it at 45.
  [] {
    Target p;
    p.task = "Pickpocket a ~|bandit (Pollnivneach)#No beard|~";
    p.opens = 55;
    p.experience = 84.3;
    p.knockout = 10.0;
    p.curve = {80.0, 240.0};
    return p;
  }(),
  [] {
    Target p;
    p.task = "Pickpocket a ~|Menaphite Thug|~";
    p.opens = 65;
    p.experience = 137.5;
    // **Nothing states one**, where the bandits' page states 10 outright.
    // The ceiling confirms the silence: with a bonus the thug would be
    // 285,000 at perfect play, above the page's own 270,000-275,000.
    p.knockout = 0.0;
    p.curve = {78.0, 240.0};
    return p;
  }(),
};

// The chance one blackjack swing puts the target down.
double knockout_chance(const Target& target, int level) { return success_at(level, target.curve); }

// Ticks one knockout-and-two-pockets cycle costs on average.
//
// A failed swing costs another swing and nothing else: the page's own advice
// is to "keep trying to knock them out again", which is what avoids the stun
// an awake pickpocket would take.
double cycle_ticks(double chance) {
  return chance <= 0 ? 0.0 : kActionTicks / chance + kActionTicks * kPocketsPerKnockout;
}
double cycle_ticks(const Target& target, int level) { return cycle_ticks(knockout_chance(target, level)); }

// What one cycle pays: the knockout, where it pays, and two pockets.
double cycle_experience(const Target& target) { return target.knockout + kPocketsPerKnockout * target.experience; }

double paid_over(const Target& target, double ticks) {
  return ticks <= 0 ? 0.0 : cycle_experience(target) * kTicksPerHour / ticks;
}

// Thieving experience an hour blackjacking `target` at `level`.
double xp_per_hour(const Target& target, int level) { return paid_over(target, cycle_ticks(target, level)); }

// What the target pays with a knockout that never misses.
//
// The thug's is 275,000, which is the page's own stated maximum - the check
// that the cycle is the right shape before any chance is applied to it.
[[maybe_unused]] double ceiling(const Target& target) { return paid_over(target, cycle_ticks(1.0)); }

}  // namespace

// `{"Thieving": bands}` for whichever of the three a map can reach.
//
// Bands rather than one rate, because the knockout chance climbs: the thug
// is 243,794/hr where it opens and 269,388 at 99.
Methods methods(const Nested& valid) {
  Offers out;
  for (const Target& target : kTargets)
    if (offered(valid, kSkill, target.task))
      for (const int level : levels_from(target.opens))
        out.add(kSkill, kActivity, xp_per_hour(target, level), level, confirmed(), target.task);
  return std::move(out.found);
}

}  // namespace chunksim::costing::blackjack
