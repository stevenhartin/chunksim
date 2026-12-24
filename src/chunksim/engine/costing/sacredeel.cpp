// Dissecting a sacred eel, whose whole cost is the catching.
//
// **A Cooking method with no Cooking time in it.** You catch a sacred eel, you
// cut it with a knife, and the knife pays Cooking - but the cut is not
// tick-gated at all (`Zulrah's scales` states `0 (0s)`, the same spammable shape
// as `heuristics.DART_CYCLE_SECONDS`), so an hour of this is an hour of
// *fishing*. That makes the rate a product of two things measured on two
// different level axes, and getting the axes the right way round is the whole
// of this module.
//
//     throughput   catches an hour     depends on **Fishing**
//     pay          experience a catch  depends on **Cooking**
//
// **Throughput is the Fishing model's own roll, read a second time**, exactly as
// `costing/barbarian.py` reads the barbarian cascade. The gathering tables carry
// a `Sacred eel` curve (`low` 0, `high` 60, `confirmed`), and
// `gathering.success_chance` at level 87 gives **21.09%** and at 99 **23.83%** -
// which is the wiki's own published pair to two decimal places. At Fishing's
// five-tick roll that is 253.1 catches an hour rising to 285.9, so nothing new is
// modelled here and the Fishing figure cannot drift from the node walk's.
//
// **The pay is a step function of Cooking level**, because the number of scales
// a dissection yields is. The page gives 100 base experience plus 3 a scale, and
// the scale count rises in eight-level intervals:
//
//     Cooking  72-79    4 scales    112 xp
//              80-87    5           115
//              88-95    6           118
//              96-103   7           121
//             104+      8           124   (needs a boost; a climb never sees it)
//
// which reproduces the production template's stated `109-127` range at its ends
// (3 scales and 9).
//
// **So the bands are Cooking's and the Fishing level is handed in.** That is the
// opposite assignment to `barbarian.py`, where which fish you catch depends on
// Fishing and the rate is therefore flat in Strength - and it is the same
// question answered from the other side. Fishing enters only as a scale factor
// and is worth **13% across its entire range**, so a map whose Fishing is
// unusually low is not badly served by this; below the requirement the method is
// not available at all, which is what `FISHING_REQUIREMENT` floors.
//
// **The rate this replaces was double-counted.** `mmg:Money making guide/
// Catching sacred eels` published 26,620/hr for the Cooking, and the item walk
// then charged the eel *again* - because a guide quotes a method with its
// materials to hand and this one does not have them - which read 13,002. Both
// halves were wrong in the same direction: the guide's figure is the catching
// and the walk's charge is the catching. Removing the material cost is therefore
// part of this model rather than a tweak to it, exactly as it is for Guardians
// of the Rift, and `inputs.priced_heuristics` drops the entry.
//
// Pure: the tables, the challenges and the levels all come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::sacredeel {
namespace {

constexpr const char* kSkill = "Cooking";
// What a band calls it, and what its rates are labelled.
constexpr const char* kActivity = "Sacred eel";
constexpr const char* kSacredEelMatch = "modelled";
// The curve's own key in `Tables.curves`, which is the fish rather than the
// spot - the same name the node walk looks it up under.
constexpr const char* kCurve = "sacred eel";
// Fishing level the eel opens at. Floors the level handed in, since a player
// below it has no eels to cut.
constexpr int kFishingRequirement = 87;
// Ticks between rolls at a fishing spot - Fishing's own figure, repeated
// rather than imported for the reason `barbarian.ROLL_TICKS` is.
constexpr double kRollTicks = 5.0;
// One game tick, in seconds.
constexpr double kTickSeconds = 0.6;
// Cooking experience a dissection pays before the scales: the page's own
// "100 base xp".
constexpr double kBaseExperience = 100.0;
// And what each scale adds.
constexpr double kExperiencePerScale = 3.0;
// `(Cooking level the tier opens at, scales it averages)`, off the sacred
// eel page's own table. **The average rather than the range**, which is what
// the table publishes beside each: 3-5 averages 4, 4-6 averages 5, and so on
// in eight-level steps.
const std::vector<std::pair<int, int>> kScaleTiers = {
  {72, 4},
  {80, 5},
  {88, 6},
  {96, 7},
  {104, 8},
};
// The highest level a climb can reach unaided, so the 104 tier is data rather
// than a band.
constexpr int kMaxLevel = 99;

// Scales one dissection averages, or `0` below the first tier.
int scales(int cooking) {
  int found = 0;
  for (const auto& [opens, count] : kScaleTiers)
    if (cooking >= opens) found = count;
  return found;
}

// Cooking experience one eel pays, scales included.
double experience(int cooking) {
  const int count = scales(cooking);
  return count == 0 ? 0.0 : kBaseExperience + kExperiencePerScale * count;
}

// Sacred eels landed in an hour at `fishing_level`.
//
// `0.0` when the tables carry no curve for the fish, which is the same
// refusal the node walk makes rather than a stand-in.
double catches_per_hour(const Tables& tables, int fishing) {
  const auto* curves = tables.curve(kCurve);
  if (curves == nullptr || curves->empty()) return 0.0;
  const double chance =
      success_chance(std::max(fishing, kFishingRequirement), curves->front().low, curves->front().high);
  return chance * 3600.0 / (kRollTicks * kTickSeconds);
}

double xp_per_hour(const Tables& tables, int fishing, int cooking) {
  return catches_per_hour(tables, fishing) * experience(cooking);
}

}  // namespace

// `{skill: bands}` for the dissection, or empty where the map cannot reach it.
//
// One band per scale tier, since that is the only thing about the activity
// that moves as a Cooking climb goes on. The 104 tier is skipped: it needs a
// boost, and a band that can never open is noise in a climb.
Methods methods(const Tables& tables, const ChunkInfo& info, const Nested& valid, int fishing) {
  Offers out;
  const Challenge* challenge = info.challenge(intern(kSkill), intern(kTask));
  if (challenge == nullptr || !challenge->primary || !offered(valid, kSkill, kTask)) return {};
  for (const auto& [opens, _] : kScaleTiers) {
    if (opens > kMaxLevel) continue;
    const double rate = xp_per_hour(tables, fishing, opens);
    if (rate > 0) out.add(kSkill, kActivity, rate, opens, modelled(), kTask);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::sacredeel
