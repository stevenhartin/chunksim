// Sulphurous essence: a Runecraft rate whose whole clock is somebody's DPS.
//
// **A skill paid as a by-product of melee training.** Sulphur nagua drop
// sulphurous essence in Neypotzli and Eyatlalli exchanges each for 50 Runecraft
// experience; nothing about the exchange has a cadence, because the hour is spent
// killing. `Sulphurous essence`'s `{{Skill info}}` states the 50 and the page
// states the other half - "on average, players killing sulphur nagua can expect
// to receive 31,250 Runecraft experience worth of sulphurous essence for every
// 1,000,000 combat experience gained, or **12.5 Runecraft experience per kill**".
//
// **The two published figures check each other**: 12.5 against 50 is one essence
// every four kills, which is what a drop share should look like written twice.
//
//     xp an hour = 12.5 x kills an hour
//
// so the rate is not a property of this method at all - it is a property of how
// fast the map can kill, which is why `methods` takes
// `Heuristics.kills_per_hour` rather than a constant.
//
// ### Where the kill rate comes from, and the one substitution
//
// `kills_per_hour` answers from a money-making guide, from `costing/
// dps_bridge.py`, or - failing both - from `DEFAULT_KPH`, which for a Slayer
// monster is a flat 60. Nobody has measured the nagua: on all three cached maps
// the answer is that default, and 60 kills an hour is **750** Runecraft an hour
// against the page's own "roughly 2,500 to 3,400 Runecraft experience per hour".
// A default is not a measurement, and quoting one as a model would be the worst
// of both.
//
// So where the rate is only a default, the page's own figure is used instead -
// **recovered rather than stated**, `costing/strut.py`'s move: 2,500 experience
// an hour at 12.5 a kill is `PUBLISHED_KILLS_PER_HOUR`, 200, and the top of the
// band divides out to 272. That is this project's own layering applied to one
// number - `defaults < scraped < computed` - and it means the moment either a
// guide or the DPS model covers the nagua, the map's own gear takes over with
// nothing here edited.
//
// The **low end** of the published band is spent, for `costing/pyramid.py`'s
// reason: it is quoted as a range over "mid-game stats and utilising the boosts
// from moonlight potions", and the bottom of a hedged range is the honest read.
// The provenance says which happened - `CONFIRMED` off a measured kill rate,
// `INFERRED` off the recovered one, since a figure divided out of a published
// rate is this project computing rather than reading.
//
// ### What is deliberately not charged, and what is not credited
//
// **No material cost.** The essence is what the kills drop, so the hour is
// already fully spent - charging the killing again would bill it twice,
// `costing/gotr.py`'s trap. And no combat experience is credited either: it is
// enormous (80,000-110,000 an hour, the page's real subject) but
// `training.effective_xp_per_hour` credits gathering only into the **same**
// skill, and combat experience does nothing for a Runecraft climb.
//
// **The level is upstream's and the wiki disagrees.** `{{Skill info}}` states
// `skill1lvl = 1` where upstream writes `Level: 20`. Upstream's is taken - it is
// the gate the derivation applied and the number the report prints - and it is
// the conservative direction, opening the method later rather than earlier.
// `STATED_LEVEL` is the fallback and the record of the disagreement.
//
// Pure: the valid set and a kill-rate lookup, both handed in.
#include "costing/activities.hpp"

namespace chunksim::costing::nagua {
namespace {

constexpr const char* kSkill = "Runecraft";
// Upstream's one challenge.
constexpr const char* kTask = "Turn in ~|sulphurous essence|~ to Eyatlalli";
// What a band calls the activity.
constexpr const char* kMethod = "sulphurous essence";
// The drop's source, and therefore the whole clock. Upstream's spelling, which
// is the one `Heuristics.kills_per_hour` is keyed by.
constexpr const char* kMonster = "Sulphur Nagua";
// **Published**: `{{Skill info}}`'s `skill1exp`, and the page's prose.
constexpr double kXpPerEssence = 50.0;
// **Published**, in the same sentence as the 31,250-per-million figure. With
// `XP_PER_ESSENCE` it says one essence every four kills.
constexpr double kXpPerKill = 12.5;
// The page's own hourly band, "roughly 2,500 to 3,400 Runecraft experience per
// hour" with mid-game stats and moonlight potions. The low end is what
// `PUBLISHED_KILLS_PER_HOUR` is recovered from; the high end is carried so a
// test can check the division both ways.
constexpr Ends kPublishedXpPerHour = {2500.0, 3400.0};
// `{{Skill info}}`'s `skill1lvl`. Upstream says 20 and wins; this is the
// fallback and the record of the disagreement.
constexpr int kStatedLevel = 1;

constexpr double kPublishedKillsPerHour = kPublishedXpPerHour.low / kXpPerKill;

// The kill rate to spend, and the provenance that comes with it.
//
// A `Rate` still carrying `match == "default"` is `DEFAULT_KPH` standing in
// for a measurement nobody made, which the page beats. Anything else is a
// guide or the DPS model looking at this map's gear, which beats the page.
std::pair<double, Sym> kills_for(const Rate& rate) {
  static const Sym fallback = intern("default");
  if (rate.match == fallback) return {kPublishedKillsPerHour, inferred()};
  return {rate.value, confirmed()};
}

}  // namespace

// `{"Runecraft": (one band,)}` if the map can reach Eyatlalli.
//
// One band and no curve: a nagua drops what it drops at every level, and
// what moves the rate is the gear rather than the Runecraft.
Methods methods(const Nested& valid, const Heuristics& heuristics) {
  Offers out;
  const Value* challenge = sub(valid, intern(kSkill)).find(intern(kTask));
  if (challenge == nullptr || challenge->type == Value::Type::Null) return {};
  const auto [kills, match] = kills_for(heuristics.kills_per_hour(intern(kMonster)));
  if (kills <= 0) return {};
  int level = kStatedLevel;
  if (challenge->as_dict() != nullptr)
    if (const Value* said = get(*challenge->dict, "Level");
        said != nullptr && said->type == Value::Type::Int && said->i > 0)
      level = static_cast<int>(said->i);
  out.add(kSkill, kMethod, kXpPerKill * kills, level, match, kTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::nagua
