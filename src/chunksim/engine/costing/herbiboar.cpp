// Herbiboar, which is a puzzle rather than a loop.
//
// **Nothing about it fits the node model and it should not be made to.** There is
// no success chance - a trail either gets solved or you misread it - no roll
// interval, and no tool tier. What there is, is a *rate of trails per hour* and a
// published experience figure that rises with Hunter level, and those two
// multiplied are the whole method. So it stays out of `gathering.PROFILES`
// entirely and is produced here, the way `costing/implings.py` is: beside the
// gathering walk, not inside it.
//
// **The experience half is read and the rate half is stated.** The `Herbiboar`
// article tabulates what a catch pays at every level from 74 to 99 - 1,950 at 80,
// rising 30 a level to 2,370 at 94, then more slowly to 2,461 at 99 - and that
// table is what makes this worth doing at all, because the scraped guide rate is
// one number applied flat across a twenty-level stretch over which the experience
// moves 26%. `CATCHES_PER_HOUR` is the other half and is a choice rather than a
// reading; see it for what that costs.
//
// The reachability gate is upstream's, as it is for Puro-Puro: the challenge
// carries `Chunks: ["Herbiboar[+]"]`, so a map without the island never sees it.
//
// Pure: the table and the level come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::herbiboar {
namespace {

// The export's own name for the method, and its reachability gate.
constexpr const char* kHerbiboarTask = "Track a ~|herbiboar|~";
// Trails solved in an hour.
//
// **The one number here that is not read off a page**, and it is a round one.
// Nothing publishes trails per hour; what the wiki publishes is 137,000
// experience an hour, which against 2,461 experience at level 99 implies 55.7.
// Sixty is the figure asked for and is what this ships, so the top of the
// climb reads about 8% above the guide it is otherwise built from - which is
// the trade: the level *shape* becomes right, and the anchor moves a little.
// Setting this to 55.7 would reproduce the guide exactly at 99 instead.
constexpr double kCatchesPerHour = 60.0;
// The level the export's challenge opens at, and the first level the table
// covers that a player can actually be at for this activity.
constexpr int kHerbiboarOpens = 80;

// What one herbiboar pays at `level`, or `0.0` off the end of the table.
//
// The table is exhaustive between 74 and 99, so this is a lookup rather than an
// interpolation - inventing a value between two published ones would be a guess
// wearing a citation.
double experience_at(const gathering::ByLevel<double>& table, int level) {
  const auto found = table.find(level);
  return found == table.end() ? 0.0 : found->second;
}

}  // namespace

// `{"Hunter": (...)}` for herbiboar, or `{}` where it is out of reach.
//
// Emitted as `ComputedMethod`s rather than as `NodeRate`s because there is no
// node: nothing here has a chance, an interval or a tool, and shaping it like
// the things that do would invite a reader to compare them.
Methods methods(const Tables& tables, const Nested& valid) {
  Offers out;
  if (!offered(valid, "Hunter", kHerbiboarTask)) return {};
  for (const int level : levels_from(kHerbiboarOpens))
    if (const double paid = experience_at(tables.herbiboar_xp, level); paid > 0)
      out.add("Hunter", "herbiboar", paid * kCatchesPerHour, level, modelled(), kHerbiboarTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::herbiboar
