// What the item walk is handed rather than works out: supplies whose price is
// a rate over a whole map and not a route through one source. One namespace
// per module, as `activities.hpp` is.
#pragma once
#include "costing/activities.hpp"
#include "costing/slayer.hpp"

namespace chunksim::costing {

// Two chests opened with keys a slayer master's monsters drop. Each lays its
// chest's opens per hour onto `monsters`, and leaves it alone without a master.
namespace larran {
void price(Heuristics&, const slayer::MasterRate* master, const ChunkInfo&, const SourceTable& reachable_monsters);
double keys_per_hour(const slayer::MasterRate&, const ChunkInfo&, const Heuristics&, const SourceTable& reachable_monsters,
                     double (*key_drop_chance)(double));
}
namespace brimstone {
void price(Heuristics&, const slayer::MasterRate* master, const ChunkInfo&, const SourceTable& reachable_monsters);
}

namespace herbs {
std::vector<Sym> herb_items(const SourceTable& items);  // sorted by name
int patch_count(const std::vector<Sym>& locations, const Dict& unlocked, const Nested& sections);
OMap<double> costs(const std::vector<Sym>& herbs, int patches, double active_per_hour);
}
namespace lootsack { OMap<double> costs(const ChunkInfo&, const Nested& valid); }
namespace yields {
OMap<double> costs(const ChunkInfo&, const Heuristics&, const std::function<double(Sym activity, Sym member)>& share_of);
}
namespace valeoffering { OMap<double> costs(const Nested& valid, const SkillLevels&, const Collect&); }

namespace farming {
inline constexpr double kHerbsPerSeed = 8.8;
inline constexpr double kHarvestSeconds = 60.0;
struct Run {
  Sym key = kNoSym, crop = kNoSym;
  int level = 1;
  double experience = 0, harvests_per_day = 0;
  double xp_per_day() const { return experience * harvests_per_day; }
};
struct Plan {
  std::vector<Run> runs;
  double xp_per_day() const;
  double harvests_per_day() const;
  double hours_per_day() const { return harvests_per_day() * kHarvestSeconds / 3600.0; }
  double days_for(double experience) const;
};
// The default schedule with a map's own corrections over it.
OMap<double> harvests_per_day(const OMap<double>& schedule);
Plan plan_for(const std::vector<Crop>& crops, int level, const OMap<double>& harvests_per_day);
OMap<double> harvest_yields(const ChunkInfo&, const Nested& valid);
OMap<Sym> refused(const Nested& valid, const std::vector<Crop>& crops, const ChunkInfo&, const OMap<double>& harvests_per_day);
}
namespace prayer {
std::vector<ComputedMethod> methods(const ChunkInfo&, const Derived&, const std::vector<Bone>&, const std::vector<Altar>&,
                                    const SkillLevels&, const Collect&);
}
namespace shortcuts { OMap<Sym> refused(); }

}  // namespace chunksim::costing
