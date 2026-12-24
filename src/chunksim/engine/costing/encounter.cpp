// A sequence of fights and puzzles, priced as one run.
//
// **The thing raids are and single monsters are not.** Everything else in
// `costing/` that touches combat prices one kill and multiplies: a rate is a
// monster's time-to-kill plus an overhead, and the answer scales linearly. A raid
// is a *run* - an ordered set of rooms, some of which are fights and some of
// which are not, ending in one reward roll - so the unit that has a duration is
// the whole sequence and the unit that has a chance is the sequence's end. This
// module is that unit, and it knows nothing about any particular raid.
//
// ### What a stage is
//
// A `Stage` is a name, a duration and optionally some points. Three things build
// one and they are deliberately not subclasses:
//
// - **`FightPlan`** names a target `costing/dps_bridge.py` can price and how many
//   of them a room holds. Its duration is the fight, adjusted by whatever
//   `costing/mechanics.py` says about that target - see `Mechanic` for why a
//   time-to-kill is not a room's duration.
// - **`PuzzlePlan`** names a duration outright, for a room where nothing is
//   killed: a solved puzzle, a supply run, a walk between chambers. Most raid
//   puzzles are solved to a constant by their own guides, which is why this is a
//   number and not a model.
// - **`Encounter`** is the built sequence, and answers `seconds` and `points`.
//
// **A plan is not a stage until something prices it**, which is the whole reason
// for the split: `build` takes a `kill_seconds` callable, so the pure layer never
// imports the optional DPS extra and a caller without it gets `None` rather than
// a wrong number.
//
// ### What it deliberately does not decide
//
// **How a run's stages are chosen.** Theatre of Blood runs the same six rooms
// every time; Chambers of Xeric draws a random subset; Tombs of Amascut fixes the
// bosses and varies their difficulty. That is a *selector*, and it belongs to the
// raid rather than here - this module prices whatever list it is handed.
//
// **What the run yields.** A chest is a chance and a table, and the three raids'
// chests differ in every particular. `Objective` is here because it is the
// question a caller asks, but answering it is the raid's job.
//
// Pure: every input is an argument, including the clock.
#include <limits>
#include <stdexcept>

#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::encounter {

double Mechanic::seconds(double time_to_kill) const { return uptime <= 0 ? 0.0 : time_to_kill / uptime + idle_seconds; }

double Encounter::seconds() const {
  std::vector<double> all;
  for (const Stage& stage : stages) all.push_back(stage.seconds);
  return py::sum(all);
}

double Encounter::points() const {
  std::vector<double> all;
  for (const Stage& stage : stages) all.push_back(stage.points);
  return py::sum(all);
}

// One run's stages, or `None` if any fight cannot be priced.
//
// **All or nothing, and that is the point.** A raid missing one room's
// duration is not a raid that takes slightly less time; reporting the sum of
// what happened to price would be a number with a hole in it, and the hole
// would be invisible. `costing/crane.py`'s refusal, one layer up.
//
// **`attackers` divides the time-to-kill and nothing else**, which is what a
// party is: `kill_seconds` answers for one player, and three of them put a
// boss down in a third of the time. It does *not* divide a `Mechanic`'s
// `idle_seconds` or a puzzle - a maze is walked once however many are
// watching, and a phase the boss spends invulnerable is invulnerable to
// everybody. Getting that split wrong is the difference between a party
// helping and a party making the raid free.
std::optional<Encounter> build(std::string name, const std::vector<Plan>& plans, const KillSeconds& kill_seconds,
                               const Mechanics& mechanics, double attackers) {
  if (attackers <= 0) return std::nullopt;
  Encounter out{std::move(name), {}};
  for (const Plan& plan : plans) {
    if (!plan.target) {
      out.stages.push_back({plan.name, plan.seconds, plan.points, {}});
      continue;
    }
    const Sym target = intern(plan.target);
    const auto found = kill_seconds(target);
    if (!found || *found <= 0) return std::nullopt;
    const Mechanic* mechanic = mechanics.find(target);
    out.stages.push_back({plan.name, (mechanic ? *mechanic : Mechanic{}).seconds(*found / attackers) * plan.count,
                          plan.points, plan.target});
  }
  return out;
}

Objective for_unique(std::string item) { return {kUnique, std::move(item)}; }

// Runs to see something that happens with probability `chance` a run.
//
// The mean of a geometric distribution, which is the honest figure for
// something run for hours - `costing/gathering.cpp`'s reason throughout.
double expected_runs(double chance) { return chance > 0 ? 1.0 / chance : std::numeric_limits<double>::infinity(); }

// Expected runs to see **every** one of `chances` at least once.
//
// **The coupon collector's problem with unequal probabilities**, which is
// what a green log is: the answer is not the slowest item's own expectation,
// because the others are still being collected while it is awaited, and it is
// not the sum either. It is
// `integral from 0 to inf of (1 - product(1 - exp(-p_i t))) dt`, and the
// inclusion-exclusion form of that integral is exact for the handful of items
// a raid chest holds:
//
//     E = sum over non-empty subsets S of (-1)^(|S|+1) / sum(p_i for i in S)
//
// Exponential in the item count, which is why it is used here and not
// somewhere with hundreds: a raid chest holds seven.
double runs_for_all(const std::vector<double>& chances) {
  // A drop that cannot happen is never collected, so the log never closes.
  if (chances.empty() || std::ranges::any_of(chances, [](double p) { return p <= 0; }))
    return std::numeric_limits<double>::infinity();
  double total = 0.0;
  std::vector<double> subset;
  for (std::uint64_t mask = 1; mask < std::uint64_t{1} << chances.size(); ++mask) {
    subset.clear();
    for (std::size_t i = 0; i < chances.size(); ++i)
      if (mask >> i & 1) subset.push_back(chances[i]);
    total += (subset.size() % 2 == 0 ? -1.0 : 1.0) / py::sum(subset);
  }
  return total;
}

std::vector<double> chances_of(const OMap<double>& items) {
  std::vector<double> found;
  for (const auto& [_, chance] : items) found.push_back(chance);
  return found;
}

// Runs until `objective` is met, or `None` for the one no chest answers: a
// raid's combat experience is its bosses' hitpoints against a party's damage
// share, which is `costing/combat_xp.cpp`'s question.
std::optional<double> runs_for(const OMap<double>& chances, const Objective& objective) {
  if (objective.kind == kExperience) return std::nullopt;
  if (objective.kind != kUnique) return runs_for_all(chances_of(chances));
  if (objective.item.empty()) throw std::invalid_argument("a unique objective must name an item");
  const double* chance = chances.find(intern(objective.item));
  return expected_runs(chance != nullptr ? *chance : 0.0);
}

double Answer::seconds() const { return run.seconds() * runs + entry_seconds; }
double Answer::hours() const { return seconds() / 3600.0; }

std::optional<Answer> soonest(const std::vector<Answer>& found) {
  const Answer* best = nullptr;
  for (const Answer& answer : found)
    if (std::isfinite(answer.seconds()) && (best == nullptr || answer.seconds() < best->seconds())) best = &answer;
  return best != nullptr ? std::optional(*best) : std::nullopt;
}

std::unordered_set<Sym> lowered(const OMap<double>& items) {
  std::unordered_set<Sym> found;
  for (const auto& [item, _] : items) found.insert(intern(py::lower(str(item))));
  return found;
}

}  // namespace chunksim::costing::encounter
