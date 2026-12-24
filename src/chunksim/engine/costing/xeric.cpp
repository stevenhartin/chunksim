// The Chambers of Xeric: a random layout, a point system, and 2,000 raids.
//
// Phase two of the raid work, and the one that exercises what the Theatre never
// did - `costing/encounter.py` handles a run whose rooms are *drawn* rather than
// fixed, and a reward that is a function of points rather than a flat chance.
//
// ### The layout, and why this prices a mean rather than a draw
//
// A normal raid is three floors: two of rooms and one holding the Great Olm. Each
// of the first two carries "one resource room, one or two scavenger rooms, and
// two or three combat and/or skilling rooms", so a raid fights **four to six** of
// the twelve combat and skilling rooms and always ends at Olm.
//
// This prices the *expected* raid: every room contributes its duration times the
// chance it appears. That is what a rate wants - a player running 2,000 raids
// gets the mean, not a layout - and it is why there is no random draw here and
// nothing seeded. `costing/runs/` is where this project simulates; a cost model
// integrates.
//
// **Challenge Mode has no layout at all.** Every combat and puzzle room is
// present, over four floors rather than three, and every enemy but Olm has its
// stats and health raised - `osrs-dps` implements that as
// `RaidInputs.challenge_mode` and it comes out at exactly 1.5x health on
// everything except Olm, who is untouched, which is what the wiki says in words.
// There are no `#Challenge Mode` monsters in the library and there should not be.
//
// ### Points, which are not damage
//
// The obvious model is wrong and worth recording. A solo normal raid's rooms and
// Olm come to about 4,300 hitpoints, and `Money making guide/Chambers of Xeric`
// says "a solo deathless raid will generally yield around 30,000 points" - seven
// times more. Points are dominated by the *skilling* sources, not the fighting:
// the Ice Demon's braziers alone cap "at about 6050 points", the Thieving room
// pays "115 points per grub" against a 30-grub solo minimum, and potions, food,
// shortcuts and the storage unit are all capped sources on top.
//
// So `SOLO_NORMAL_POINTS` is the guide's own 30,000 rather than anything derived,
// and the check is that it reproduces the guide's other two figures: 30,000 over
// `POINTS_PER_PERCENT` is 3.46%, against its stated "roughly a 3.4% chance" and
// "~1/33 drop rate".
//
// **Challenge Mode's points are not published**, and this is the weakest number
// in the module. It fights every room instead of five of twelve and adds a floor,
// so `CM_POINT_MULTIPLIER` scales the normal figure by the room count and says so;
// the 5,000 the wiki *does* publish for a fast completion is added on top of it.
//
// ### The chest
//
// Fully published, and the arithmetic is exact rather than approximate. "For
// every 8,676 total points obtained, a 1% chance to obtain a unique loot is
// given", capped at **65.7%** at 570,000 points, after which the surplus rolls
// again - the wiki's own worked example is 855,000 points giving 65.7% then
// 32.85% - to a maximum of six rolls. `unique_rolls` is that, and it is a *sum of
// chances* rather than one chance, which is why a raid can be worth more than one
// unique.
//
// ### What decides the answer, which is not the drop rate
//
// Two rewards exist only in Challenge Mode - the twisted ancestral colour kit at
// 1/75 and metamorphic dust at 1/400, both gated on finishing inside the time the
// wiki tabulates - so a collection log cannot be closed by normal raids however
// fast they run. And `Xeric's champion` wants **2,000 Challenge Mode
// completions**, counted separately from normal ones.
//
// At 1/75 those 2,000 raids are worth about 26 colour kits, so the kit is not the
// constraint and neither is any unique: **the cape is**, and the green-log answer
// is very nearly "how fast can 2,000 Challenge Mode raids be run". The model says
// so by computing both and taking the larger, rather than by asserting it.
//
// Pure: the valid set and a kill-time lookup, both handed in.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::xeric {
namespace {

constexpr int kNormalRoomsLow = 7, kNormalRoomsHigh = 9;

constexpr const char* kLootTask = "Chambers of Xeric loot*";
// The seven combat rooms, each as the targets one clear fights. Muttadile is
// two crocodiles and Vespula's room holds her portal; the library models both
// apart, and a raid kills all of them.
const Lut<std::vector<const char*>> kCombatRooms = {
  {"Tekton", {"Tekton#Normal"}},
  {"Muttadile", {"Muttadile#Small", "Muttadile#Large"}},
  {"Vespula", {"Vespula#Normal", "Abyssal portal#Normal"}},
  {"Vasa Nistirio", {"Vasa Nistirio#Normal"}},
  {"Vanguards", {"Vanguard#Melee", "Vanguard#Ranged", "Vanguard#Magic"}},
  {"Lizardman shamans", {"Lizardman shaman (Chambers of Xeric)#Normal"}},
  {"Skeletal mystics", {"Skeletal Mystic#Normal"}},
};
// The four skilling rooms, timed outright. **Invented**, which is one of the
// reasons every figure here is a `GUESS` - the wiki's guides solve each of
// these to a routine but publish no clock for any of them.
const Lut<double> kPuzzleRooms = {
  // **The Guardians are a mining room, not a fight**, which `osrs-dps`
  // says by refusing to price one: they take no damage from a weapon and
  // are broken down with a pickaxe, which is why `RaidInputs` carries a
  // `party_sum_mining_level` at all. Listing them as combat priced the
  // whole raid at nothing, since one unpriceable room drops the run.
  {"Guardians", 120.0},
  {"Crabs", 60.0},
  {"Ice demon (braziers)", 150.0},
  {"Tightrope", 60.0},
  {"Thieving", 120.0},
};
// The Great Olm, always the last room and three targets.
const std::vector<const char*> kOlm = {
  "Great Olm#Left claw (Normal)",
  "Great Olm#Right claw (Normal)",
  "Great Olm#Head (Normal)",
};
// Seconds of walking, banking and scavenging a raid carries whatever it
// fights. **Invented**, and deliberately the same figure `tombs.py` spends
// on the identical kind of time rather than a second invented number for
// the same thing.
constexpr double kOverheadSeconds = 300.0;
// Share of a raid spent dealing damage, as `costing/theatre.py` uses it and
// for the same reason. **Invented**, and deliberately *not* Great Olm's own
// figure - see `OLM_UPTIME`.
constexpr double kUptime = 0.66;
// **Great Olm's own uptime, far below the other six bosses'.** A real
// raider's account: Olm alone is "almost 50%" of a whole raid, both modes -
// which the shared `UPTIME` above could not reproduce without also making
// every other boss room implausibly slow, or the shared `OVERHEAD_SECONDS`
// implausibly large (mechanically, over half the raid spent walking rather
// than fighting). Olm's own fight is unusually mechanic-heavy even by raid-
// boss standards - the hand phase's own downtime, dodging the crystals,
// prayer-flicking the head phase, healing-pool detours - none of which a
// plain time-to-reduce-health-to-zero figure prices at all. **Invented**,
// like `UPTIME` itself, and lower for exactly the reason `UPTIME` is a
// mean across six far less mechanically demanding rooms.
constexpr double kOlmUptime = 0.15;
// The same guide: "a solo deathless raid will generally yield around 30,000
// points". **Published**, and the anchor the whole reward half rests on.
constexpr double kSoloNormalPoints = 30000.0;
// "For every 8,676 total points obtained, a 1% chance ... is given."
//
// **The two pages disagree by one point** - `Ancient chest` writes 8,676 and
// `Chambers of Xeric/Strategies` writes 8,675 - and the cap does not settle
// it, since 570,000 over either rounds to the 65.7% both quote. The chest's
// figure is taken, being the page about the chest; the difference is a
// thousandth of a percent on a roll.
constexpr double kPointsPerPercent = 8676.0;
// The cap, and the points that reach it.
constexpr double kMaxRollChance = 0.657;
constexpr double kPointsPerRoll = 570000.0;
// "Up to six unique rewards can be obtained per raid."
constexpr int kMaxRolls = 6;
// Points a Challenge Mode completion inside the time adds. **Published.**
constexpr double kCmCompletionPoints = 5000.0;
// The unique tables, as `Ancient chest` publishes them.
const Lut<Lut<double>> kUniqueTable = {
  {kNormal, {
      {"Dexterous prayer scroll", 14.0 / 60},
      {"Arcane prayer scroll", 14.0 / 60},
      {"Twisted buckler", 4.0 / 60},
      {"Dragon hunter crossbow", 4.0 / 60},
      {"Dinh's bulwark", 3.0 / 60},
      {"Ancestral hat", 4.0 / 60},
      {"Ancestral robe top", 4.0 / 60},
      {"Ancestral robe bottom", 4.0 / 60},
      {"Dragon claws", 3.0 / 60},
      {"Elder maul", 2.0 / 60},
      {"Kodai insignia", 2.0 / 60},
      {"Twisted bow", 2.0 / 60},
  }},
  {kChallenge, {
      {"Dexterous prayer scroll", 12.0 / 56},
      {"Arcane prayer scroll", 12.0 / 56},
      {"Twisted buckler", 4.0 / 56},
      {"Dragon hunter crossbow", 4.0 / 56},
      {"Dinh's bulwark", 3.0 / 56},
      {"Ancestral hat", 4.0 / 56},
      {"Ancestral robe top", 4.0 / 56},
      {"Ancestral robe bottom", 4.0 / 56},
      {"Dragon claws", 3.0 / 56},
      {"Elder maul", 2.0 / 56},
      {"Kodai insignia", 2.0 / 56},
      {"Twisted bow", 2.0 / 56},
  }},
};
// `Xeric's champion`, and the reason this raid's answer is a completion count
// rather than a drop rate. Counted separately from normal raids.
constexpr int kCapeCompletions = 2000;

// The effective share of the twelve tracked rooms one normal raid
// costs, on average - see `NORMAL_ROOMS_LOW`/`HIGH`'s own docstring on why
// this is not simply "how many fights the wiki says a floor draws".
double expected_normal_rooms() { return (kNormalRoomsLow + kNormalRoomsHigh) / 2.0; }

double all_rooms() { return static_cast<double>(kCombatRooms.size() + kPuzzleRooms.size()); }

// The chance any one room is in a raid of `mode`.
//
// One for Challenge Mode, which fights all of them; the drawn fraction
// otherwise. **A mean rather than a draw** - see the module docstring.
double room_share(std::string_view mode) { return mode == kChallenge ? 1.0 : expected_normal_rooms() / all_rooms(); }

// One expected run's rooms, ending at Olm.
std::vector<Plan> plans(std::string_view mode) {
  const double share = room_share(mode);
  std::vector<Plan> found;
  for (const auto& [room, targets] : kCombatRooms)
    for (const char* target : targets) found.push_back(fight(str(room), target, share));
  for (const auto& [room, seconds] : kPuzzleRooms) found.push_back(puzzle(str(room), seconds * share));
  for (const char* target : kOlm) found.push_back(fight("Great Olm", target));
  found.push_back(puzzle("walking and scavenging", kOverheadSeconds));
  return found;
}

// `UPTIME` against the six ordinary boss rooms, `OLM_UPTIME` against
// Great Olm - see `OLM_UPTIME`'s own docstring for why Olm is not "one
// number across every fight" the way the Theatre and the Tombs each are.
Mechanics mechanics() {
  Mechanics found;
  for (const auto& [_, targets] : kCombatRooms)
    for (const char* target : targets) found[intern(target)] = {.uptime = kUptime};
  for (const char* target : kOlm) found[intern(target)] = {.uptime = kOlmUptime};
  return found;
}

// What a challenge raid's points are taken to be, against a normal one's.
// **Inferred**: the wiki says only "much higher", points scale with how many
// rooms were cleared, and a challenge raid clears every one.
double cm_point_multiplier() { return all_rooms() / expected_normal_rooms(); }

// Team points one raid of `mode` scores.
//
// `fast` is whether a Challenge Mode raid finished inside the tabulated
// time, which is what the published 5,000 rides on.
double points_for(std::string_view mode, bool fast = true) {
  if (mode != kChallenge) return kSoloNormalPoints;
  return kSoloNormalPoints * cm_point_multiplier() + (fast ? kCmCompletionPoints : 0.0);
}

// Expected uniques from `points`, as `Ancient chest` describes them.
//
// **A sum of chances, not one chance**, which is what lets a raid be worth
// more than one unique: each full `POINTS_PER_ROLL` is a capped roll and the
// surplus rolls once more at its own rate, to `MAX_ROLLS`.
double unique_rolls(double points) {
  double total = 0.0, left = points;
  for (int roll = 0; roll < kMaxRolls && left > 0; ++roll) {
    total += std::min(kMaxRollChance, left / (kPointsPerPercent * 100.0));
    left -= kPointsPerRoll;
  }
  return total;
}

}  // namespace

const OMap<double>& challenge_only() {
  static const Lut<double> held{{"Twisted ancestral colour kit", 1.0 / 75}, {"Metamorphic dust", 1.0 / 400}};
  return held;
}

// `{item: expected number of it per raid}`.
//
// Challenge Mode's two exclusives ride alongside the shared table rather
// than inside it: they are separate rolls on the same chest.
OMap<double> item_chances(std::string_view mode, bool fast) {
  const double rolls = unique_rolls(points_for(mode, fast));
  OMap<double> found;
  for (const auto& [item, weight] : *kUniqueTable.find(intern(mode)))
    found[item] = rolls * weight;
  for (const auto& [item, chance] : challenge_only()) found[item] = mode == kChallenge && fast ? chance : 0.0;
  return found;
}

std::optional<Encounter> run(std::string_view mode, const KillSeconds& kill_seconds, double party_size) {
  return encounter::build("Chambers of Xeric (" + std::string(mode) + ")", plans(mode), kill_seconds, mechanics(),
                          party_size);
}

// One mode, priced for `objective`, or `None` if it cannot be.
//
// `kill_seconds_for` is asked per mode because Challenge Mode's monsters are the
// normal ones scaled, not monsters of their own. Its cape wants two thousand
// completions counted apart from normal raids, and only it can close the log.
std::optional<encounter::Answer> answer(std::string_view mode, const KillSecondsFor& kill_seconds_for,
                                        const Objective& objective, int party_size) {
  auto built = run(mode, kill_seconds_for(mode), party_size);
  if (!built) return std::nullopt;
  const auto runs = encounter::runs_for(item_chances(mode, built->seconds() <= kCmSoloTimeLimitSeconds), objective);
  if (!runs) return std::nullopt;
  encounter::Answer found{std::string(mode), std::move(*built), *runs};
  if (objective.kind == encounter::kUnique || mode != kChallenge) return found;
  if (kCapeCompletions >= *runs) found.bound_by = "cape";
  found.runs = std::max(*runs, static_cast<double>(kCapeCompletions));
  return found;
}

std::optional<encounter::Answer> best(const KillSecondsFor& kill_seconds_for, const Objective& objective, int party_size) {
  std::vector<encounter::Answer> found;
  for (const char* mode : {kNormal, kChallenge})
    if (auto got = answer(mode, kill_seconds_for, objective, party_size)) found.push_back(std::move(*got));
  return encounter::soonest(found);
}

}  // namespace chunksim::costing::xeric
