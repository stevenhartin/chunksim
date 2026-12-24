// How fast a resource comes out of the ground, computed rather than looked up.
//
// **One model for five skills, because the game has one.** Fishing, Mining,
// Woodcutting, Hunter and Thieving are the same loop wearing different animations:
// stand at a node, roll every so many ticks, sometimes get the thing, and lose
// time when the node runs out. Three numbers decide the rate and
// `remote/gathering.py` reads all three off the wiki, so this module is arithmetic
// over a config file and nothing else:
//
//     xp/hr = experience * 3600 / (
//         max(respawn, roll_seconds / chance / units / duty + stun * failures)
//         + bank_share
//     )
//
// **What it replaces is a published figure, not a gap.** `remote/skill_tables.py`
// joins hourly rates off training guides, which is real data but somebody else's -
// their level, their axe, their account - and it reaches only the methods somebody
// wrote a guide about. A computed rate answers for *every* method the chart data
// covers, at *this* map's level and with *this* map's best reachable tool, which
// is the thing a published number structurally cannot do. That is why this layer
// sits **above** the scrape where `costing/recipe_rates.py` sits below it: a recipe
// and a money-making guide answer different questions, but a success curve and a
// guide answer the same one, and the curve knows whose account it is describing.
//
// **The three inputs, and which is easy to forget.**
//
// 1. *Roll interval.* Fixed per skill for four of the five - a tree rolls every
//    four ticks whatever you swing at it. Mining is the exception and the wiki
//    states why: "Your level affects the chance of getting ore each time the game
//    rolls; your pickaxe affects how often that happens" (Mod Ash, 28 October
//    2019). So one skill reads its interval off the tool and the rest read a
//    constant, which `SkillProfile.tool_axis` is the whole of.
// 2. *Success chance.* `success_chance` below, exact game arithmetic.
// 3. *Inactivity.* **This is the one that looks optional and is not.** Priced with
//    rolls alone, a normal tree reads 37,500 xp/hr against the wiki's published
//    12,500 - because a normal tree hands over one log and vanishes. Charge the
//    despawn/respawn cycle and it is 12,162, which is 0.97x the published figure.
//    Measured across the nine tabulated trees, rolls-alone runs 1.05x to 3.00x
//    fast and the published rate always lands *between* the no-downtime bound and
//    the single-node one; how many of them you work at once is what picks a point
//    between them, and it is `SkillProfile.worked`.
//
// **Inactivity has four published shapes, not one**, and which one a node has is
// the difference between a model and a fitted constant:
//
// - a *duty cycle*, for a node that yields for a window and then regrows - every
//   tree the Woodcutting page tabulates;
// - a *flat charge per resource*, for a node that hands over one thing and
//   vanishes - every rock, and every tree below oak, whose downtime nothing
//   publishes and which is therefore fitted;
// - a *restock floor*, for a node that is empty until it comes back. A stall is
//   this and the wiki tabulates all thirty, so `max(respawn, rolling)` is the
//   whole of Thieving's stall half and there is nothing left to fit;
// - a *stun*, for a loop where failing costs more than trying. A failed
//   pickpocket locks you out for eight ticks against a two-tick attempt, both
//   stated on the Pickpocketing page.
//
// **And one loop rolls more than once per action.** `Skilling success rate`
// documents a *cascade*: the best outcome is rolled, and on failing it the next,
// until one lands or all fail. Barbarian fishing is sturgeon, then salmon, then
// trout, and pricing it as a single roll left two thirds of what the action pays
// uncounted - it read 0.73x and was refused for it. `SkillProfile.cascades` names
// the order, and the expectation over the whole thing is what `xp_per_hour`
// prices, while the *marginal* branch is what `seconds_per_item` charges, so the
// item walk still knows a sturgeon is not an average fish. Herbiboar is the other
// cascade in the game and is not modelled.
//
// **Throughput is not always one node at a time, and that is one idea rather than
// a per-skill quirk.** `units_worked` resolves a single count - a per-node figure
// where a location publishes one, else a published level table, else the skill's
// default - and `rate_at` spends it against whatever that node makes you wait for:
//
// - a *cycle* node fills its gap, via `duty_cycle`, capped at having no wait. Two
//   trees is Woodcutting's fitted answer.
// - a *restock* node divides its wait, **but only where you can get back before
//   it finishes**. Three chests share one room at the Rogues' Castle, so 20.4
//   seconds of restock becomes 6.8 and stops binding at all; Ardougne market
//   holds several stalls of one type too far apart to be worth the walk, so they
//   wait. That test is a fact about a route rather than about a node, nothing
//   publishes it and the export cannot supply it - see `SkillProfile.worked_at`,
//   which is therefore a hand entry per method and defaults to one.
// - a **simultaneous** loop divides the *rolling*, the only one of the three that
//   beats one-at-a-time throughput. Box trapping, net trapping and bird snaring
//   run 1 to 5 traps across levels 1 to 80 off the Hunter page's table, with a
//   sixth in the Wilderness, and it is most of why hunting speeds up with level -
//   none of which is in a success curve.
//
// Rotation never makes the *action* quicker: you swing at one tree and open one
// chest at a time. Letting the count reach the rolling was a real regression when
// these were unified, and the fit is what found it - every untabulated tree
// chopped twice as fast, and `node_seconds` moved 2.4 -> 3.7 to absorb it.
//
// **Banking is deliberately not charged here.** A published gathering rate is
// quoted for a player dropping what they gather, and that is also how the item
// walk wants it: when Fletching buys its logs from this model, the trip that
// carries them is the *production* action's overhead and is charged there. Adding
// it to both is how a material gets billed twice, which is the mistake
// `costing/training._material_cost` already exists to prevent.
//
// **Per-skill quirks are properties, not branches.** `SkillProfile` carries them
// and every gathering skill has one, so a quirk that turns out to matter for a
// second skill costs a field value rather than an `if`. `tool_tiers` is the
// clearest case: a `Willow tree` chart's nine series are axe tiers, where a
// `Warrior (Thieving)` chart's four are equipment bonuses and a `Black
// chinchompa` chart's three are different creatures - so exactly one skill reads
// series as tools, and the rest take the first series, which is the unassisted
// case and the same conservative reading `remote/skill_tables.parse_hunter` takes.
//
// **A published figure is quoted for a player, and three things follow from
// that.** It carries a bank run where the method banks and none where the method
// drops - `bank_seconds` against `unbanked`, which is the difference between
// ordinary fishing and barbarian fishing *inside one skill*. It is quoted at the
// level the method opens at, which is why a cascade must be compared at one level
// and counted once: the three barbarian challenges are one action, and scoring
// them separately at 99 triple-counts one observation against two figures
// describing other players. And it assumes whatever facility the guide's author
// had - a Wilderness three-chest rotation, for instance, which is a fact about
// the location rather than about the method and has to be modelled as one:
// `parallel_bonus` carries the count, and for a restock-bound loop it divides the
// *wait* rather than the clicking, because three chests do not let you open any
// faster - they mean the first has restocked by the time you are back at it.
//
// **Every success chance says where it came from**, in three words and no more:
// `confirmed` for a reading - a chart, or prose stating the odds outright -
// `inferred` for one constructed from a measurement of the same kind of thing,
// and `guess` for a number chosen so the method has one. It rides on the
// `NodeRate` because by the time a chance has been through the arithmetic nobody
// downstream could tell the three apart, and the scraped tables carry it too so
// the file says what it is. There are three guesses today, all of them pitfall
// cats, and they are the first thing to replace.
//
// **A rate is only as good as its weakest half**, so an interval borrowed from a
// sibling loop caps the provenance too: rabbit snaring has a measured success
// chance and box trapping's cadence, and reports `inferred` for it. Where the
// calculator's own `type` is blank or a grab-bag, `loop_at` says which loop a node
// really belongs to - the export names the trap in `Items`, which is the better
// authority than a column meant for grouping a table.
//
// **A curve can be borrowed, which is one of two places this model assumes rather
// than reads.** The wiki keeps `Category:Needs skilling success chart` - its own list
// of what nobody has measured - and three butterflies on it are methods a map can
// actually train. What makes a borrow defensible is that the charted butterflies
// climb *identically*: black warlock, sunlight moth and moonlight moth all gain
// `276/98` of a catch per level and differ only in what they are worth where they
// open, 0.57, 0.79 and 0.82. So the line is real and only its position is unknown,
// and `assumed_curves` moves the worst of the three sideways until it opens where
// the borrower does. It is the only inference here that is not a reading, it is
// marked `assumed: <donor>` in the rate it produces, and an entry should be
// deleted rather than updated when a real chart appears.
//
// **Two of the five reproduce their published figures by construction, and that is
// not agreement.** Thieving's fifteen tabulated stalls come out at exactly 1.00x
// because the wiki's own column is `3600 / respawn * xp` and so is this - the
// model cannot be wrong about them and cannot be shown right either. What it buys
// there is *coverage*, thirty stalls against the fifteen the scrape reached, and
// the half the published column cannot express: where the restock is faster than
// the rolling, the rolling is what you wait for. Mining's single fitted row is the
// same standing for the opposite reason - one parameter, one observation, exactly
// identified.
//
// Pure: the caller supplies the tables and the reachable-item set, so nothing here
// reads disk or network and no module-level state survives a call.
#pragma once
#include <initializer_list>
#include <map>
#include <memory>

#include "costing/heuristics.hpp"
#include "derive/sources.hpp"

namespace chunksim::costing::gathering {

inline constexpr double kTickSeconds = 0.6;
inline constexpr int kCurveSteps[] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 99};

// A table written down in the source, looked up by name.
template <class V>
class Lut : public OMap<V> {
 public:
  Lut() = default;
  Lut(std::initializer_list<std::pair<const char*, V>> entries) {
    for (const auto& [name, value] : entries) (*this)[intern(name)] = value;
  }
};
class Names {
 public:
  Names() = default;
  Names(std::initializer_list<const char*> names) {
    for (const char* name : names) held_.insert(intern(name));
  }
  bool contains(Sym name) const { return held_.contains(name); }
  bool empty() const { return held_.empty(); }

 private:
  std::unordered_set<Sym> held_;
};
using Steps = std::vector<std::pair<int, double>>;  // the level each value opens at
template <class V>
using ByLevel = std::map<int, V>;

struct FixedChance {
  double chance = 0;
  Sym provenance = kNoSym;
};
struct Ends {
  double low = 0, high = 0;
};

// How one skill's loop differs from the others. Each default is the common
// case; what every field is for is written where Python declares it.
struct SkillProfile {
  double roll_ticks = 4.0;
  Lut<double> roll_ticks_by_kind;
  bool strict_kinds = false;
  Lut<const char*> refuses, refused_kinds;
  std::string_view tool_axis;
  bool tool_tiers = false;
  double worked = 1.0;
  Lut<double> worked_at;
  double node_seconds = 0.0;
  Lut<double> node_seconds_at;
  bool hops = false;
  Names parallel_kinds;
  Lut<double> worked_by_kind;
  Names certain_kinds, restock_kinds, unbanked;
  Lut<const char*> loop_at;
  Names inferred_loops;
  Lut<FixedChance> fixed_chances;
  Lut<const char*> assumed_curves;
  Lut<Ends> stated_curves;
  Lut<double> stated_experience;
  Names interpolated;
  std::vector<const char*> curve_ladder;
  Lut<double> yields;
  Lut<Ends> stated_cycles;
  Lut<double> fixed_interval;
  Lut<Steps> stepped_interval;
  Lut<double> fail_experience, stated_respawns;
  Lut<const char*> shared_curves;
  Lut<Steps> stated_experience_at;
  Names endless;
  Lut<std::vector<const char*>> cascades;
  Lut<double> parallel_bonus;
  double fail_seconds = 0.0;
  Lut<double> fail_seconds_by_kind;
  bool depletes = true;
  double bank_seconds = 0.0;
  double carry = 27.0;
};
const Lut<SkillProfile>& profiles();

struct NodeRate {
  Sym task = kNoSym, skill = kNoSym;
  int level = 1;
  double xp_per_hour = 0, experience = 0, chance = 0, roll_seconds = 0, duty = 0;
  std::string node, tool;
  double bank_seconds_per_item = 0;
  Sym provenance = kNoSym;
  // What one resource costs, trip excluded: the item walk charges its own.
  double seconds_per_item() const {
    return xp_per_hour <= 0 || experience <= 0 ? 0.0 : experience * 3600.0 / xp_per_hour - bank_seconds_per_item;
  }
  double training_seconds() const {
    return xp_per_hour <= 0 || experience <= 0 ? 0.0 : experience * 3600.0 / xp_per_hour;
  }
};
using Priced = OMap<std::vector<NodeRate>>;  // by task

struct Coverage {
  OMap<std::pair<int, int>> skills;  // priced, offered
  std::vector<Sym> no_curve, no_experience;
  OMap<Sym> refused;
};

struct Curve {
  std::string label;
  double low = 0, high = 0;
  int requirement = 1;
  Sym provenance = kNoSym;
};
struct Paid {
  double experience = 0;
  Sym kind = kNoSym;
};
struct AerialFish {
  Sym name = kNoSym;
  int fishing = 0;
  double fishing_xp = 0;
  int hunter = 0;
  double hunter_xp = 0;
};
using Shares = std::vector<std::pair<Sym, double>>;

struct Tables {
  OMap<std::vector<Curve>> curves;  // by lower-cased page
  OMap<double> tool_ticks;
  OMap<Ends> cycles;                // despawn, respawn
  OMap<OMap<Paid>> experience;      // skill -> lower-cased action
  OMap<OMap<Shares>> materials;
  OMap<double> respawns;
  ByLevel<double> herbiboar_xp;
  std::vector<AerialFish> aerial_fish;
  ByLevel<std::pair<double, double>> drift_net;
  OMap<ByLevel<double>> forestry;
  int forestry_events = 0;
  OMap<OMap<std::pair<int, double>>> skill_info;
  OMap<OMap<Sym>> skill_loops;
  OMap<Shares> spawn_tiers;
  OMap<OMap<Steps>> parallel;
  bool empty() const { return curves.empty(); }

  const std::vector<Curve>* curve(std::string_view name) const;  // any case
  const Paid* paid(std::string_view skill, std::string_view name) const;
};
Tables load_tables(const Dict& raw);

double success_chance(int level, double low, double high);
double units_at(const Steps& steps, int level);
double duty_cycle(double despawn, double respawn, double nodes);
// `opens`, then every curve step above it.
std::vector<int> levels_from(int opens);
Sym confirmed();
Sym inferred();
Sym guess();
Sym modelled();
// The series a chart gives this tool, or this opening level.
const Curve& tool_curve(const std::vector<Curve>& curves, const SkillProfile& profile, Sym tool, int opens = 0);

using Families = OMap<std::vector<Sym>>;
Families expand_families(const ChunkInfo& info);
// The best member of a `[+]` tool family this level and map can hold.
Sym best_tool(const ChunkInfo& info, Sym family, int level, const std::unordered_set<Sym>& available_lower);
std::unordered_set<Sym> lowered(const SourceTable& items);

// One challenge joined to the tables: everything about it no level changes.
class Node {
 public:
  Node(const Tables& tables, const Families& families, const SkillProfile& profile, Sym task, Sym skill,
       const Dict& challenge);
  std::optional<NodeRate> rate_at(int level, Sym tool = kNoSym) const;
  const char* refusal() const { return refusal_; }  // null when it is not refused
  bool charted() const { return curves_ != nullptr; }
  bool paid() const { return listed_experience_ > 0; }

 private:
  struct Named {
    std::string name;
    double low = 0, high = 0;
  };
  const Tables& tables_;
  const SkillProfile& profile_;
  Sym task_, skill_;
  int opens_ = 0;
  double listed_experience_ = 0, experience_ = 0;
  const Steps* banded_pay_ = nullptr;
  Sym kind_ = kNoSym;
  std::string first_key_, respawn_key_, curve_node_, shared_node_, borrowed_label_, fixed_node_;
  const std::vector<Curve>*curves_ = nullptr, *shared_ = nullptr;
  std::optional<FixedChance> fixed_;
  std::optional<Named> stated_, borrowed_, laddered_;
  const char* refusal_ = nullptr;
};

std::pair<Priced, Coverage> priced_methods(const ChunkInfo& info, const Nested& valid, const Tables& tables,
                                           const SourceTable& available);
void apply(OMap<OMap<Rate>>& training, const Priced& priced, const std::unordered_set<Sym>& pinned);
Methods banded_methods(const Priced& priced, bool keep_first = false);

}  // namespace chunksim::costing::gathering
