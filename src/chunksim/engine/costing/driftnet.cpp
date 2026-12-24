// Drift net fishing, which pays two skills and stops paying at 70.
//
// **The wiki costs it as an hourly rate rather than as a loop**, and this reads
// it that way rather than re-deriving one. Its table already multiplies the
// per-shoal experience by its own assumption of 1,150 shoals an hour, so
// computing that again would only give this project a chance to disagree with the
// page it is reading.
//
// Three things make it unlike anything else here:
//
// - **it pays Hunter and Fishing at once**, which only aerial fishing also does;
// - **it stops scaling at 70** in both skills, so the climb is flat above that
//   where every other method here keeps rising - which is a fact about the
//   activity and not a gap in the table;
// - **the two requirements differ**, 44 Hunter against 47 Fishing, which is why
//   the opening row pairs two different numbers and every later one pairs equal
//   ones.
//
// The reachability gate is upstream's: the challenge is `Catch a ~|fish shoal|~`,
// which carries the drift net in its `Items`.
//
// Pure: the table and the level come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::driftnet {
namespace {

// The export's own name for it, under both skills.
constexpr const char* kDriftNetTask = "Catch a ~|fish shoal|~";
// The skills a shoal pays, in the order the scraped pair holds them.
const std::vector<const char*> kDriftNetSkills = {"Hunter", "Fishing"};

// Experience an hour at `level`, or `0.0` below the requirement.
//
// **The last row at or below the level**, since the table is a ladder rather
// than a formula - and it tops out at 70, which is where the activity itself
// stops scaling.
double rate_at(const Tables& tables, std::string_view skill, int level) {
  const auto at = std::ranges::find(kDriftNetSkills, skill);
  if (at == kDriftNetSkills.end()) return 0.0;
  double found = 0.0;
  for (const auto& [step, pair] : tables.drift_net)
    if (level >= step) found = at == kDriftNetSkills.begin() ? pair.first : pair.second;
  return found;
}

}  // namespace

// `{skill: (...)}` for each skill a reachable shoal pays.
Methods methods(const Tables& tables, const Nested& valid) {
  Offers out;
  for (const char* skill : kDriftNetSkills)
    if (offered(valid, skill, kDriftNetTask))
      for (const auto& [level, _] : tables.drift_net)
        if (const double rate = rate_at(tables, skill, level); rate > 0)
          out.add(skill, "drift net fishing", rate, level, confirmed(), kDriftNetTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::driftnet
