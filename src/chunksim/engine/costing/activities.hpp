// One activity or one mechanic each: what `costing/<name>.cpp` answers.
//
// They are declared together because they are one shape - which tasks are
// reachable in, a rate for each level it changes at out - and defined one to a
// file because each carries its own evidence. **Read that file before trusting
// its numbers.**
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include "costing/gathering.hpp"
#include "costing/levels.hpp"
#include "costing/recipe_rates.hpp"
#include "derive/task_names.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing {

using gathering::confirmed, gathering::guess, gathering::inferred, gathering::modelled;
using gathering::Ends, gathering::Lut, gathering::Names, gathering::Steps, gathering::Tables;
using gathering::kCurveSteps, gathering::levels_from, gathering::success_chance, gathering::units_at;



int level_in(const SkillLevels& levels, std::string_view skill, int otherwise = 1);
bool offered(const Nested& valid, std::string_view skill, std::string_view task);
// This skill's reachable challenges the export defines, in `valid`'s order.
std::vector<const Challenge*> known_tasks(const ChunkInfo& info, const Nested& valid, std::string_view skill);
// And only the training methods among them, by name.
std::vector<const Challenge*> primary_tasks(const ChunkInfo& info, const Nested& valid, std::string_view skill);
// The names in one of a challenge's list fields.
std::vector<Sym> names_in(const Challenge& challenge, std::string_view field);
// `~|the marked span|~`, or the whole of a name without one.
std::string marked(std::string_view task);
// Every level this pays from: `opens`, or 1, then the curve's steps.
double success_at(int level, Ends curve);

class Offers {
 public:
  // A rate for `task`, corrected through its own entry in the overrides.
  void add(std::string_view skill, std::string_view method, double rate, std::optional<int> level, Sym match,
           std::string_view task);
  Methods found;
};
void append(Methods& into, Methods more);

namespace aerial { gathering::Priced methods(const Tables&, const Nested& valid); }
namespace artefacts { Methods methods(const Nested& valid); }
namespace barbarian { gathering::Priced methods(const Tables&, const Nested& valid); }
namespace barracuda { Methods methods(const ChunkInfo&, const Nested& valid); }
namespace barricade { Methods methods(const Nested& valid); }
namespace blackjack { Methods methods(const Nested& valid); }
namespace blastfurnace { Methods methods(const Nested& valid); }
namespace blastmine { OMap<double> action_seconds(int mining); }
namespace brimhaven { Methods methods(const Nested& valid); }
namespace calcified { Methods methods(const Nested& valid); }
namespace chambers { Methods methods(const Tables&, const Nested& valid); }
namespace courses {
Methods methods(const Nested& valid);
OMap<Sym> refused(const Nested& valid);
}
namespace courier {
inline constexpr double kSecondsPerHop = 12.0;  // see `courier.cpp`
struct Port {
  int chunk = 0;
  bool board = false;
};
struct Reach {
  std::unordered_set<Sym> usable, boards;
};
using Hops = std::unordered_map<int, int>;  // chunk -> how many away
// The water this map holds, as squares a boat can cross.
class Seas {
 public:
  Seas(const ChunkInfo& info, const Dict& held);
  bool holds(int chunk) const { return owned_.contains(chunk); }
  Hops hops_from(int source) const;

 private:
  std::unordered_set<int> owned_, open_;
};
OMap<Port> ports_from(const Dict& blob);
Reach reachable_ports(const OMap<Port>& ports, const Nested& valid, const Seas&);
Methods methods(const Nested& valid, const Dict& held, const ChunkInfo&, const Dict& blob);
}
namespace bounty {
Methods methods(const Nested& valid, const SourceTable& monsters, const Dict& held, const ChunkInfo&,
                const Dict& courier_blob, const Dict& bounty_blob, const Heuristics&);
}
namespace cox {
Methods methods(const Nested& valid);
OMap<Sym> refused(const Nested& valid);
}
namespace coxchest { Methods methods(const Nested& valid); }
namespace crane { Methods methods(const Nested& valid, const SkillLevels&, const Collect& = {}); }
namespace denserunestone { Methods methods(const std::vector<ComputedMethod>* mining, const Nested& valid); }
namespace desiccated { Methods methods(const Nested& valid); }
namespace driftnet { Methods methods(const Tables&, const Nested& valid); }
namespace firemaking { Methods methods(const ChunkInfo&, const Nested& valid, const OMap<double>& burning); }
namespace forestry { Methods methods(const Tables&, const ChunkInfo&, const Nested& valid); }
namespace foundry {
Methods methods(const Nested& valid);
OMap<Sym> refused(const Nested& valid);
}
namespace gotr {
inline constexpr std::string_view kGuardianSuffix = "with guardian essence";
Methods methods(const ChunkInfo&, const Nested& valid, const std::vector<std::pair<int, double>>& bands,
                const OMap<double>& experience);
}
namespace herbiboar { Methods methods(const Tables&, const Nested& valid); }
namespace implings { gathering::Priced methods(const Tables&, const Nested& valid); }
namespace leechfin {
Methods methods(const Nested& valid);
OMap<double> material_seconds_per_xp(const Nested& valid, const Collect&);
}
namespace library { Methods methods(const ChunkInfo&, const Nested& valid); }
namespace lightorb {
inline constexpr std::string_view kSuperseded = "Replace a ~|light orb|~ in Dorgesh-Kaan";
Methods methods(const Nested& valid, const Collect&);
}
namespace mess { Methods methods(const Nested& valid); }
namespace nagua { Methods methods(const Nested& valid, const Heuristics&); }
namespace ourania { Methods methods(const Nested& valid, const Collect& = {}); }
namespace paydirt { OMap<double> timed(const OMap<double>& gathering_seconds, int mining); }
namespace pickpocket {
Methods methods(const ChunkInfo&, const Nested& valid, const OMap<Pickpocket>& curves);
OMap<OMap<Rate>> refuse_uncharted(const OMap<OMap<Rate>>& training, const OMap<Pickpocket>& curves, const ChunkInfo&,
                                  const Nested& valid, const std::unordered_set<Sym>& pinned, OMap<Sym>& refused);
}
namespace production { OMap<MaterialCost> calculator_costs(const ChunkInfo&, const Nested& valid, const Tables&); }
namespace pyramid { Methods methods(const Nested& valid); }
namespace pyramid_plunder { Methods methods(const Nested& valid, int strength); }
namespace rumours {
double rumours_per_hour();
Methods methods(const Nested& valid);
}
namespace sacredeel {
inline constexpr std::string_view kTask = "Dissect a ~|sacred eel|~";
Methods methods(const Tables&, const ChunkInfo&, const Nested& valid, int fishing);
}
namespace sailtrim { Methods methods(const Nested& valid); }
namespace salvage {
OMap<double> action_seconds(const ChunkInfo&, const Nested& valid, int sailing);
OMap<double> material_seconds_per_xp(const ChunkInfo&, const Nested& valid, int sailing);
OMap<double> material_xp_per_xp(const ChunkInfo&, const Nested& valid);
Methods methods(const ChunkInfo&, const Nested& valid);
}
namespace sepulchre { Methods methods(const Nested& valid); }
namespace skullball { Methods methods(const Nested& valid); }
namespace sorceress { Methods methods(const Nested& valid); }
namespace stated {
Methods methods(const Nested& valid, const Tables&, const Dict& completed_quests);
OMap<double> moss_lizard_cook_material_seconds_per_xp(const Nested& valid);
}
namespace statuette { Methods methods(const Nested& valid); }
namespace strut { Methods methods(const Nested& valid); }
namespace swimming { Methods methods(const Nested& valid); }
namespace tarnished {
Methods methods(const Nested& valid);
OMap<double> material_seconds_per_xp(const ChunkInfo&, const Nested& valid, const Collect&);
}
namespace tempoross {
Methods methods(const Nested& valid, const SourceTable& available);
Methods cooking_methods(const Nested& valid);
Methods construction_methods(const Nested& valid);
OMap<double> item_seconds();
}
namespace toymouse { Methods methods(const Nested& valid); }
namespace trawler {
Methods methods(const Nested& valid, const Collect& = {});
OMap<Sym> refused(const Nested& valid, const Collect& = {});
}
namespace troublebrewing {
Methods methods(const Tables&, const ChunkInfo&, const Nested& valid, const SourceTable& available, int woodcutting);
}
namespace valetotems {
Methods methods(const Nested& valid, const SkillLevels&, const Collect& = {});
// The Fletching level the minigame opens at, and upstream's own "can this map play".
inline constexpr int kOpensAt = 20;
inline constexpr const char* kFletchingTask = "Participate in ~|Vale Totems|~ for Fletching xp";
// What each totem this level can make is offered, and the seconds it takes.
std::vector<std::pair<double, double>> offerings(int fletching, const Collect&);
}
namespace valuables { Methods methods(const Nested& valid); }
namespace wallsafe { Methods methods(const Nested& valid); }
namespace wintertodt {
Methods methods(const Nested& valid);
Methods solo_methods(const Nested& valid, int firemaking);
OMap<double> item_seconds();
}
namespace wiremachine { Methods methods(const ChunkInfo&, const Nested& valid); }

// What each of these adds is a duration the recipes leave out, by output.
namespace chisel { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace feathering { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace fremennikicons { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace gnomecooking { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace greenman { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace herblore { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace measured { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace potionsteps { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace yewtree { void stated_ticks(const Recipes&, OMap<double>& found); }
namespace fishcutting {
bool is_cut_output(Sym output);
OMap<RecipeRefs> cut_recipes(const std::vector<const Challenge*>& challenges, const std::vector<RecipeRow>& recipes);
void stated_ticks(const std::vector<const Challenge*>& challenges, const std::vector<RecipeRow>& recipes,
                  OMap<double>& found);
RecipeRefs unclaimed(const RecipeRefs& candidates, const OMap<RecipeRefs>& cuts);
}
namespace lectern {
OMap<RecipeRefs> tablet_recipes(const std::vector<const Challenge*>& challenges, const std::vector<RecipeRow>& recipes);
// The rows a lectern standing here can make.
RecipeRefs castable(const RecipeRefs& tablets, const Nested& valid);
}

namespace spells {
OMap<double> computed_rates(const ChunkInfo&, const Nested& valid, const OMap<MaterialCost>& spell_costs, const Collect&,
                            OMap<Sym>& dropped);
void apply(OMap<OMap<Rate>>& training, const OMap<double>& computed, const std::unordered_set<Sym>& pinned);
void refuse_untabled(OMap<OMap<Rate>>& training, const OMap<MaterialCost>& costs, const std::unordered_set<Sym>& tabled,
                     const std::unordered_set<Sym>& pinned);
}
namespace disclaimed {
OMap<Sym> refused();
void refuse(OMap<OMap<Rate>>& training, const std::unordered_set<Sym>& pinned);
}

}  // namespace chunksim::costing
