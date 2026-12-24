// Hunters' Rumours, where the experience is exact and the pace is not.
//
// **The payout is a formula, not a table**, and it is stated outright:
//
//     experience = (Hunter level + 5) x modifier
//
// with the modifier 50 for a Novice or Adept rumour, 55 for an Expert one and 60
// for a Master one, and the level being the one held *after* the turn-in. That
// reproduces the wiki's own reward table exactly at both ends - a Master rumour
// is quoted as 5,760-6,240, which is `(91 + 5) x 60` and `(99 + 5) x 60` - so
// nothing here is fitted and nothing is approximated.
//
// **What no page states is how many rumours an hour**, and that is the whole
// difference between this module and `costing/herbiboar.py`, where a published
// 137,000/hr anchored the pace. Here the throughput is the entire answer and
// nothing constrains it: a rumour is assigned, travelled to, caught and returned,
// and none of those four is tabulated anywhere.
//
// So `RUMOURS_PER_HOUR` is a **guess**, it is marked as one on every rate this
// produces, and it is deliberately conservative. It is the one number to change,
// and changing it scales every tier linearly - there is no other moving part.
//
// Pure: the level and the tier come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::rumours {
namespace {

struct Tier {
  const char* task;
  double modifier;
  int opens;
};

// `(task, modifier)` per tier, and the level the export opens each at.
const std::vector<Tier> kTiers = {
  {"Complete a novice ~|Hunters' Rumour|~", 50.0, 46},
  {"Complete an adept ~|Hunters' Rumour|~", 50.0, 57},
  {"Complete an expert ~|Hunters' Rumour|~", 55.0, 72},
  {"Complete a master ~|Hunters' Rumour|~", 60.0, 91},
};
// Added to the Hunter level before the modifier multiplies it.
constexpr int kLevelBonus = 5;
// Rumours turned in per hour.
//
// **The only invented number in this module, and it decides everything.** A
// rumour is assigned, travelled to, caught and returned, and no page tabulates
// any of those four - so unlike herbiboar, where a published hourly figure
// pinned the pace, there is nothing here to check against. Twelve is a
// deliberately cautious reading of a five-minute round trip; every rate this
// module produces is marked `GUESS` because of it, and doubling this doubles
// them all.
constexpr double kRumoursPerHour = 12.0;

// What one rumour pays, off the wiki's own formula.
double experience_at(int level, double modifier) { return (level + kLevelBonus) * modifier; }



}  // namespace

double rumours_per_hour() { return kRumoursPerHour; }

// `{"Hunter": (...)}` for every rumour tier a map can reach.
//
// Emitted as `ComputedMethod`s rather than `NodeRate`s, as herbiboar is:
// there is no node, no chance and no interval, so shaping it like the things
// that have all three would invite a comparison that does not hold.
Methods methods(const Nested& valid) {
  Offers out;
  for (const auto& [task, modifier, opens] : kTiers) {
    if (!offered(valid, "Hunter", task)) continue;
    std::string_view rest(task);  // "Complete a novice ..." is a novice rumour
    for (int word = 0; word < 2; ++word) rest.remove_prefix(rest.find(' ') + 1);
    const std::string method = std::string(rest.substr(0, rest.find(' '))) + " rumour";
    for (const int level : levels_from(opens))
      out.add("Hunter", method, experience_at(level, modifier) * kRumoursPerHour, level, guess(), task);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::rumours
