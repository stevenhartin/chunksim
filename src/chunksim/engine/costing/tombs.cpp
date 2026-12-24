// The Tombs of Amascut: an invocation dial, and the level that pays best.
//
// Phase three, and the raid whose reward is a *function of a setting* rather
// than of a mode. Raising the invocation level makes every room harder and every
// unique likelier, so the answer is an optimisation over the dial rather than a
// choice between two doors - which is the thing neither the Theatre nor the
// Chambers asked for.
//
// ### Points are damage here, and that is the contrast worth keeping
//
// `costing/xeric.py` had to take its point total from a guide because the
// Chambers' points come mostly from braziers and grubs. The Tombs states the
// opposite outright: "room points are awarded per damage dealt to every NPC in
// the raid. For most NPCs, 1 damage dealt equates to 1 room point", and then
// tabulates the exceptions - Ba-Ba at 2x, Zebak at 1.5x, the Wardens at 2x and
// 2.5x across their phases, Kephri's scarabs at 0.5x and the Warden's core at
// **zero**.
//
// So this model *derives* its points from the health it is already scaling, and
// the two raids' modules read differently for a reason rather than by accident.
//
// Three caps ride on top, all published: 20,000 room points a room, 64,000
// reward points overall, and the 5,000 a player starts with being subtracted
// again at the end.
//
// **The known understatement, and it is large.** `ROOMS` is six health bars and
// a raid scores on *every* NPC in it - Kephri's scarabs and swarms, the Apmeken
// baboons, the obelisks, Het's seal, the core - so the points here are a floor
// rather than the total. Measured against the published 64,000 cap the gap is
// about fourfold, which pushes the unique chance down and the raids-for-a-drop
// up.
//
// Which direction that biases the *answer* is worth stating, because it is the
// safe one: understated points make drops look slower, so they make the cape
// look **less** likely to bind. Every conclusion below of the form "the cape
// binds" is therefore conservative, and closing the gap would only strengthen
// it.
//
// **And the gap is now measured rather than estimated.** `Money making guide/
// Tombs of Amascut (Expert)` prices a level-300 solo raid and states its Lily of
// the Sands yield as `3 * ((1/27) * 19) * regchance`. Nineteen is
// `Points / 1100 * 1.15` by the chest's own common-loot formula, so the guide is
// asserting **18,174 points** where `points_for` derives 7,475 - the six health
// bars are 41% of a raid's score.
//
// That is recorded and **not** corrected by a multiplier, because a fitted factor
// would bury the missing rooms inside a constant nobody could audit. What the
// guide *is* used for is the item walk below, where it answers directly.
//
// ### The unique chance, which is where the dial bites
//
// "Players will have a 1% chance to receive a unique item for every
// `10,500 - 20 x RL` total reward points", where `RL` is the raid level bent
// through a piecewise function that flattens twice - once above 310 and again
// above 430. `scaled_raid_level` is that function and the wiki's own worked
// example checks it: raid level 400 gives 3,700 points per percent.
//
// **Unlike the Chambers, excess points do not roll again.** The chest caps at
// 55% and stops - "excess points will not contribute towards a second roll" - so
// a Tombs raid is worth at most one unique however well it goes.
//
// The unique *table* moves with the level too, and in the player's favour: the
// fang and the lightbearer thin out above 305 while everything else thickens, so
// a higher level is better twice over. `WEIGHTS` is that table as published, at
// the five levels the wiki gives, and `weights_at` interpolates nothing - it
// takes the nearest published row at or below the level, because a table with
// five rows is a set of measurements rather than a curve.
//
// ### What actually decides it
//
// `Icthlarin's shroud (tier 5)` wants **2,000 completions**, and the export
// carries all five tiers as collection log entries - so the shroud is not
// optional and entry mode cannot count towards it. That is why `TIERS` exists
// and why entry is excluded from the defaults: a raid level below 150 is faster
// and worth nothing towards the only constraint that binds.
//
// The model computes both bounds and reports which won, rather than assuming.
//
// Pure: the valid set and a stat lookup, both handed in.
#include <limits>

#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::tombs {
namespace {

constexpr const char *kEntry = "entry", *kNormal = "normal", *kExpert = "expert";
struct Tier {
  int low, high;
};
// The bands the game names, by raid level.
const Lut<Tier> kTiers{{kEntry, {0, 149}}, {kNormal, {150, 299}}, {kExpert, {300, 600}}};

struct Room {
  const char *name, *target;
  double points;  // per hitpoint of damage
};

constexpr const char* kLootTask = "Loot a mask of rebirth from the Tombs of Amascut*";
// The four path bosses and then the Wardens, with the point multiplier each
// pays. **Published**, and the zero is as load-bearing as the rest: the
// Warden's core is fought and scores nothing.
const std::vector<Room> kRooms = {
  {"Akkha", "Akkha", 1.0},
  {"Ba-Ba", "Ba-Ba", 2.0},
  {"Kephri", "Kephri#Aggressive", 1.0},
  {"Zebak", "Zebak#Normal", 1.5},
  {"Wardens (phase 2)", "Tumeken's Warden#Active", 2.0},
  {"Wardens (phase 3)", "Elidinis' Warden#Enraged", 2.5},
};
// Walking, looting and the puzzle rooms between the bosses. **Invented.**
constexpr double kOverheadSeconds = 300.0;
// Share of a raid spent dealing damage, as the other two use it. **Invented.**
constexpr double kUptime = 0.66;
// "At the end of the raid, the starting 5,000 points are subtracted when
// calculating loot", and both caps are on the points before that.
constexpr double kStartingPoints = 5000.0;
constexpr double kRoomPointCap = 20000.0;
constexpr double kTotalPointCap = 64000.0;
// Completions the tier-five shroud asks for, and a collection log entry.
constexpr int kCapeCompletions = 2000;
// The levels `best` tries.
constexpr int kSearchLevels[] = {150, 200, 250, 300, 350, 400, 450, 500, 550, 600};
// "A maximum rate of 55% to see a unique", and unlike the Chambers there is
// no second roll: "excess points will not contribute towards a second roll".
constexpr double kMaxUniqueChance = 0.55;
// The published weights, per raid level, as `1/n` chances that sum to one.
const std::map<int, Lut<double>> kWeights = {
  {150, {
      {"Osmumten's fang", 1.0 / 3.43}, {"Lightbearer", 1.0 / 3.43},
      {"Elidinis' ward", 1.0 / 8}, {"Masori mask", 1.0 / 12},
      {"Masori body", 1.0 / 12}, {"Masori chaps", 1.0 / 12},
      {"Tumeken's shadow (uncharged)", 1.0 / 24},
  }},
  {350, {
      {"Osmumten's fang", 1.0 / 3.67}, {"Lightbearer", 1.0 / 3.67},
      {"Elidinis' ward", 1.0 / 7.33}, {"Masori mask", 1.0 / 11},
      {"Masori body", 1.0 / 11}, {"Masori chaps", 1.0 / 11},
      {"Tumeken's shadow (uncharged)", 1.0 / 22},
  }},
  {400, {
      {"Osmumten's fang", 1.0 / 4.75}, {"Lightbearer", 1.0 / 3.8},
      {"Elidinis' ward", 1.0 / 6.33}, {"Masori mask", 1.0 / 9.5},
      {"Masori body", 1.0 / 9.5}, {"Masori chaps", 1.0 / 9.5},
      {"Tumeken's shadow (uncharged)", 1.0 / 19},
  }},
  {450, {
      {"Osmumten's fang", 1.0 / 4.5}, {"Lightbearer", 1.0 / 4.5},
      {"Elidinis' ward", 1.0 / 6}, {"Masori mask", 1.0 / 9},
      {"Masori body", 1.0 / 9}, {"Masori chaps", 1.0 / 9},
      {"Tumeken's shadow (uncharged)", 1.0 / 18},
  }},
  {500, {
      {"Osmumten's fang", 1.0 / 5.5}, {"Lightbearer", 1.0 / 4.71},
      {"Elidinis' ward", 1.0 / 5.5}, {"Masori mask", 1.0 / 8.25},
      {"Masori body", 1.0 / 8.25}, {"Masori chaps", 1.0 / 8.25},
      {"Tumeken's shadow (uncharged)", 1.0 / 16.5},
  }},
};
// The lowest level that counts towards the shroud, and therefore the lowest
// worth running at all for a collection log.
constexpr int kLowestCountingLevel = 150;
// The common reward table's size, **read out of the guides** rather than
// counted off the page: they all write `(1/27)`, where the chest lists 26
// items plus the cache of runes that does not follow the quantity formula.
constexpr int kCommonTableSize = 27;
// Rolls on the common table when no unique came out. **Published**: "three
// rolls are also made on the common drop table".
constexpr int kCommonRolls = 3;
// The same guide's stated per-roll quantities, which are what make the item
// walk's answer published rather than derived. Only the entries something
// else in this project asks for are carried; the table has 27.
const Lut<double> kGuideQuantities = {
  {"Lily of the Sands", 19.0},
};

// `10,500 - 20 x RL` - points bought for one percent of a unique.
double points_per_percent(double raid_level) { return 10500.0 - 20.0 * scaled_raid_level(raid_level); }

// `1 - unique_chance`, the guides' `regchance`.
double regular_chance(int raid_level, double points) { return 1.0 - unique_chance(points, raid_level); }

// The multiplier on a common item's quantity at `raid_level`.
double common_bonus(int raid_level) { return raid_level < 300 ? 1.0 : 1.15 + 0.01 * (raid_level - 300) / 5; }

// Seconds of raiding for one `item` from the common table, or `None`.
//
// **Published end to end.** The guide states the yield as
// `3 * ((1/27) * q) * regchance` and the raid rate beside it, so this is
// those two divided rather than anything modelled - the reason it exists at
// all is that `estimate.material_seconds` runs *before* the DPS enrichment
// and so has no raid duration of its own to use.
//
// `points` overrides the guide's own implied total, for a caller that has a
// better one; omitted, the guide's raid level and its 55%-capped chance are
// used, which is what makes the answer the guide's rather than a blend.
std::optional<double> guide_item_seconds(Sym item, std::optional<double> points = {}) {
  const double* quantity = kGuideQuantities.find(item);
  if (quantity == nullptr) return std::nullopt;
  const double per_raid =
      kCommonRolls * *quantity / kCommonTableSize * regular_chance(kGuideRaidLevel, points.value_or(guide_implied_points()));
  if (per_raid <= 0) return std::nullopt;
  return 3600.0 / kGuideRaidsPerHour / per_raid;
}

// One run's rooms, in the order the raid fights them.
std::vector<Plan> plans() {
  std::vector<Plan> found;
  for (const Room& room : kRooms) found.push_back(fight(room.name, room.target));
  found.push_back(puzzle("paths and walking", kOverheadSeconds));
  return found;
}

Mechanics mechanics() {
  Mechanics found;
  for (const Room& room : kRooms) found[intern(room.target)] = {.uptime = kUptime};
  return found;
}

// `{item: chance one completion gives it}` at `raid_level`.
OMap<double> item_chances(const OMap<Stats>& stats, int raid_level) {
  const double chance = unique_chance(points_for(stats), raid_level);
  OMap<double> found;
  for (const auto& [item, weight] : weights_at(raid_level)) found[item] = chance * weight;
  return found;
}

}  // namespace

const char* tier_of(int raid_level) {
  for (const auto& [tier, band] : kTiers)
    if (band.low <= raid_level && raid_level <= band.high) return str(tier).c_str();
  return kExpert;
}

// `RL`, the raid level bent through the chest's own piecewise function.
//
// It flattens twice - above 310 and again above 430 - which is what makes a
// very high invocation worth less than it looks and the optimisation
// interesting rather than monotone-obvious.
double scaled_raid_level(double raid_level) {
  if (raid_level <= 310) return raid_level;
  if (raid_level <= 430) return 310 + (raid_level - 310) / 3;
  return 350 + (raid_level - 430) / 6;
}

// The chance one raid gives a unique, capped and never rolled twice.
double unique_chance(double points, double raid_level) {
  const double per = points_per_percent(raid_level);
  return per <= 0 || points <= 0 ? 0.0 : std::min(kMaxUniqueChance, points / (per * 100.0));
}

// The points the guide's own Lily quantity implies at its raid level.
//
// **A measurement of this module's understatement**, kept because it is the
// only number anywhere that says how much of a raid's score the six boss
// health bars are: 18,174 against `points_for`'s 7,475, so 41%.
double guide_implied_points() {
  return *kGuideQuantities.find(intern("Lily of the Sands")) * 1100.0 / common_bonus(kGuideRaidLevel);
}

// The published table at or below `raid_level`.
//
// **Nearest published row, not an interpolation.** Five rows is a set of
// measurements; drawing a curve through them would invent weights the game
// never stated and hide which of the five a figure came from.
const OMap<double>& weights_at(int raid_level) {
  const auto past = kWeights.upper_bound(std::max(raid_level, kLowestCountingLevel));
  return past == kWeights.begin() ? past->second : std::prev(past)->second;
}

// `{item: seconds}` to merge into `estimate._Walk.yield_seconds`.
//
// Upstream spells the lily with a small `s` and the wiki now capitalises it -
// see `recipe_rates.MATERIAL_ALIASES` - so **both spellings are emitted**.
// The walk is keyed by the export's vocabulary and the recipe layer by the
// wiki's, and one entry each is cheaper than making either guess.
OMap<double> item_seconds() {
  OMap<double> found;
  for (const auto& [item, _] : kGuideQuantities)
    if (const auto seconds = guide_item_seconds(item)) {
      found[item] = *seconds;
      found[intern(py::replace_all(str(item), "of the Sands", "of the sands"))] = *seconds;
    }
  return found;
}

// Points one raid scores, from the health its rooms hold.
//
// "1 damage dealt equates to 1 room point", with the exceptions `kRooms`
// tabulates - **the contrast with the Chambers**, whose points are mostly its
// skilling rooms and so cannot be derived.
double points_for(const OMap<Stats>& stats) {
  double total = 0.0;
  for (const Room& room : kRooms)
    if (const Stats* found = stats.find(intern(room.target)))
      total += std::min(kRoomPointCap, found->second * room.points);
  return std::max(0.0, std::min(kTotalPointCap, total + kStartingPoints) - kStartingPoints);
}

std::optional<Encounter> run(int raid_level, const KillSeconds& kill_seconds, double party_size) {
  return encounter::build("Tombs of Amascut (" + std::to_string(raid_level) + ")", plans(), kill_seconds, mechanics(),
                          party_size);
}

// One raid level, priced for `objective`, or `None` if it cannot be.
//
// Entry raids do not advance the shroud, so a faster raid below 150 buys a log
// that never closes.
std::optional<encounter::Answer> answer(int raid_level, const StatsFor& stats_for, const Objective& objective,
                                        int party_size) {
  OMap<Stats> stats;
  for (const Room& room : kRooms) {
    const auto found = stats_for(intern(room.target));
    if (!found) return std::nullopt;
    stats[intern(room.target)] = *found;
  }
  auto built = run(raid_level, [&](Sym target) -> std::optional<double> { return stats.find(target)->first; }, party_size);
  const auto runs = encounter::runs_for(item_chances(stats, raid_level), objective);
  if (!built || !runs) return std::nullopt;
  encounter::Answer found{"raid level " + std::to_string(raid_level), std::move(*built), *runs};
  if (objective.kind == encounter::kUnique) return found;
  const double cape = raid_level < kLowestCountingLevel ? std::numeric_limits<double>::infinity() : kCapeCompletions;
  if (cape >= *runs) found.bound_by = "cape";
  found.runs = std::max(*runs, cape);
  return found;
}

// `stats_at` is asked per level because every level is the same monsters at
// different health.
std::optional<encounter::Answer> best(const StatsAt& stats_at, const Objective& objective, int party_size) {
  std::vector<encounter::Answer> found;
  for (const int level : kSearchLevels)
    if (auto got = answer(level, stats_at(level), objective, party_size)) found.push_back(std::move(*got));
  return encounter::soonest(found);
}

}  // namespace chunksim::costing::tombs
