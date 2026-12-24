// A gathering action's own weight tiers, which are yields rather than drops.
//
// **`estimate._route_hours` refuses any table member that is not `Always`**, and
// that gate is right about almost everything: multiplying a *defaulted* pace by a
// real drop chance is how `Slay the ~|Alchemical Hydra|~ alt` once put Prayer at
// 11.3 hours. But it is wrong about a handful, and mining granite is the clearest
// case - the table is
//
//     Granite (500g)  20.70%    Granite (2kg)  22.15%    Granite (5kg)  25.39%
//
// which is not a drop table at all. It is *one* action handing over one of three
// weights of the thing you just mined, so a 5kg block is one mine in four and
// "1/chance actions" is a real, short loop. Contrast `Raw bass loot`, where
// `Raw bass` is `Always` and `Big bass` is a 1/1000 bonus roll beside it: there
// the gate is doing exactly its job.
//
// ### Where the boundary is, and why it is not a knob
//
// Measured over the whole export, against only the tables a gathering *model*
// paces: of the 25 unpriceable non-`Always` members, **nothing at all sits
// between 8.33% and 19.92%**.
//
// | Share | What is there |
// |---|---|
// | 19.9-26.8% | granite's three weights, sandstone's four, the Cam Torum calcified deposit |
// | 5.0-8.3% | Digsite soil finds - a vase, an old tooth, a broken staff |
// | 0.02-0.1% | the big fish and the tecu salamander |
//
// Anywhere from 9% to 19% selects the same eight items. `ORDINARY_SHARE` sits in
// the middle of that gap.
//
// ### Why this is a flat cost and not a route
//
// **Opening the certainty gate was tried twice and reverted twice.** The second
// attempt is the instructive one: gated to exactly these eight items it *still*
// failed to price `fray-uber` in three minutes. The count was never the problem.
// `_route_hours` prices an uncertain member by dividing the quantity by the
// share, and a fractional quantity is a fixpoint key nothing else ever matches -
// so the memo stops hitting and Prayer's bone walk alone reached 2.5 million
// `_item_hours` calls.
//
// A yield has no such trouble because it needs no route. The action's own pace is
// already known - `Heuristics.action_seconds` carries what the gathering model
// computed for `Mine ~|granite|~` - so the cost of one 5kg block is that over the
// share, a single number the walk reads and stops. `costing/herbs.py` is priced
// this way for its own reasons and `estimate._best_route` checks the two side by
// side.
//
// **The pace must be the model's own curve.** `Rate.match == GATHERING_MATCH`
// specifically, not merely non-default: `confirmed` and `computed` are what
// `barbarian.py`, `gotr.py` and every minigame model use, and trusting those was
// the first of the two reverted attempts.
//
// Pure: the export, the paces and the shares come in as arguments.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::yields {
namespace {

// The share below which a table member is a *find* rather than a yield. See
// the module docstring for the gap in the data this sits in.
constexpr double kOrdinaryShare = 0.10;



}  // namespace

// `{item: seconds}` for every ordinary yield of a modelled action.
//
// `rate_match` is `(task, skill) -> Rate.match` and `share_of` is
// `(activity, member) -> chance`, both passed in so this module needs
// neither a `_Walk` nor a `Heuristics` - the same seam
// `costing/herbs.py` takes.
//
// **The cheapest wins a tie.** One item can be a yield of two actions; a
// lower cost is a better route to it, exactly as `_item_hours` takes the
// `min` over routes.
OMap<double> costs(const ChunkInfo& info, const Heuristics& heuristics,
                   const std::function<double(Sym activity, Sym member)>& share_of) {
  OMap<std::pair<Sym, double>> paced;  // activity -> the task that performs it, and how long that takes
  for (const Category& category : info.categories())
    for (const ChalId id : category.members) {
      const Challenge& challenge = info.at(id);
      if (!challenge.defined || challenge.output == kNoSym) continue;
      const double* seconds = heuristics.action_seconds.find(challenge.name);
      if (seconds == nullptr || *seconds <= 0) continue;
      if (heuristics.xp_per_hour(challenge.name, category.name).match == modelled())
        paced[challenge.output] = {challenge.name, *seconds};
    }
  OMap<double> found;
  for (const auto& [skill, activities] : info.skill_items()) {
    if (activities.as_dict() == nullptr) continue;
    for (const auto& [activity, table] : *activities.dict) {
      const auto* task = paced.find(activity);
      if (task == nullptr || table.as_dict() == nullptr) continue;
      for (const auto& [member, _] : *table.dict) {
        const double share = share_of(activity, member);
        if (!(kOrdinaryShare <= share && share < 1.0)) continue;
        const double seconds = task->second / share;
        const double* held = found.find(member);
        if (held == nullptr || seconds < *held) found[member] = seconds;
      }
    }
  }
  return found;
}

}  // namespace chunksim::costing::yields
