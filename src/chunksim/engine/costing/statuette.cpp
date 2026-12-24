// Chipping a blessed bone statuette, whose rate is an hour of somebody else's
// minigame.
//
// **Everything is published and none of it is a Crafting figure.** Upstream
// carries `Chip a ~|blessed bone statuette|~ into blessed bone shards` as a
// `Primary` Crafting method, and the statuette's own page states what one chip
// pays: "players may break them down with a chisel to obtain 125 blessed bone
// shards ... and **5 Crafting experience**". The chip itself is instant - the
// `{{Recipe}}` states `ticks = 0` - so nothing about the *action* bounds the
// rate. What bounds it is how many statuettes an hour of Stealing valuables
// hands over, and that is two numbers neither of which is Crafting's:
//
// - **upstream's own share**: `3/520.8` on the `Varlamore thieving` loot table,
//   which is the three statuettes - eagle, fox and buffalo - at 1/520.8 each.
//   The table's other `Always` member is `Valuables`, so the roll unit is one
//   valuable rather than one house or one search.
// - **the wiki's throughput**: "players can expect to obtain about **1,600-2,300
//   valuables** from 18-19 houses per hour".
//
// Multiplied out that is 9.2 to 13.2 statuettes an hour and **46 to 66 Crafting
// experience**. The low end is carried, which is `costing/pyramid.py`'s rule for
// a range the page hedges.
//
// ### Two things it deliberately does not do
//
// **No material cost.** The statuettes/hour figure already *is* an hour of the
// minigame, so the thieving is inside the rate rather than beside it - charging
// it again through `Heuristics.material_seconds_per_xp` would bill the same hour
// twice, which is the trap `costing/gotr.py` fell into. That also means the
// number is the same under either reading: an hour of stealing valuables pays
// its Thieving *and* about 46 Crafting, and the chip costs no time at all.
//
// **No item walk.** `estimate._route_hours`' certainty gate refuses a
// non-`Always` table member by design and would leave this `unpriced` for ever;
// the share is spent directly here instead, the way `costing/yields.py` spends a
// weight tier rather than routing it.
//
// ### Worth stating even though it decides nothing
//
// 46/hr is the slowest Crafting method there is and cannot win a band anywhere.
// It is carried because every term in it is published and because `unpriced` is
// the wrong word for a method whose rate is known - the same reason this project
// removed the floor that used to hide `steel dragon (Construction)` at 3/hr.
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::statuette {
namespace {

constexpr const char* kSkill = "Crafting";
// Upstream's own challenge, and the Thieving one that supplies it.
constexpr const char* kTask = "Chip a ~|blessed bone statuette|~ into blessed bone shards";
constexpr const char* kGateTask = "Participate in ~|Varlamore thieving|~";
constexpr const char* kGateSkill = "Thieving";
// What one chip pays, from the statuette's own page. The 125 shards it also
// makes are Prayer's and are priced nowhere here.
constexpr double kExperience = 5.0;
// Upstream's share on the `Varlamore thieving` table: three statuettes at
// 1/520.8 each, rolled once per valuable.
constexpr double kStatuettesPerValuable = 3.0 / 520.8;
// "About 1,600-2,300 valuables from 18-19 houses per hour." The low end is
// what this carries.
constexpr Ends kValuablesPerHour = {1600.0, 2300.0};
// The level upstream gates the chip at - the minigame's Thieving 50 is
// enforced by `GATE_TASK` being valid rather than compared here, which is
// `costing/wintertodt.py`'s rule.
constexpr int kOpensAt = 1;
constexpr const char* kActivity = "blessed bone statuette";



double statuettes_per_hour(double valuables) { return valuables * kStatuettesPerValuable; }

double xp_per_hour(double valuables = kValuablesPerHour.low) { return statuettes_per_hour(valuables) * kExperience; }

}  // namespace

// `{"Crafting": (band,)}` where a map can play the minigame.
//
// **Gated on the Thieving challenge**, which is where upstream states the
// Fortis chunks and the Thieving 50; the Crafting copy carries neither, and
// a rate written against it alone would offer statuettes to a map that
// cannot reach a house.
Methods methods(const Nested& valid) {
  Offers out;
  if (offered(valid, kSkill, kTask) && offered(valid, kGateSkill, kGateTask))
    out.add(kSkill, kActivity, xp_per_hour(), kOpensAt, confirmed(), kTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::statuette
