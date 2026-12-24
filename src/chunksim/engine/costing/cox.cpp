// The two Chambers of Xeric methods the ordinary layers cannot reach.
//
// **Almost all of the raid is priced without this module.** Its seven bats and
// eight fish go through the node walk, its sixteen cooks through recipes, its
// kindling chop through the node walk again and its grubs through
// `costing/coxchest.py`. What is left is the raid's **herb patches**, which no
// `{{Recipe}}` describes because growing a herb is not a production, and its
// **braziers**, which are refused here for a reason worth writing down.
//
// ### The herb patches, where every term is published
//
// `Chambers of Xeric` states the mechanic in one sentence - "there are **two
// farming plots** in each resource room for players to grow herbs. Due to the
// magic of the chambers, herbs grow faster and are fully grown in **30
// seconds**" - and each plant's own `{{Farming info}}` states what a cycle pays:
//
//     plant     level   plant xp   harvest xp   total
//     Golpar       27          4           10      14
//     Buchu        39          6           15      21
//     Noxifer      55         12           30      42
//
// Two plots grow at once, so a 30-second cycle yields two of whatever is
// planted: **240 an hour**, and 3,360 / 5,040 / 10,080 experience.
//
// **A ceiling rather than a rate**, in `costing/trawler.py`'s sense, and for two
// reasons stated rather than hidden. The 30 seconds is the *growing* time and
// the four clicks a cycle costs - two harvests and two plants - are not added,
// which is worth perhaps five seconds in thirty. And the **seeds are not
// charged**: they come from boss drops and from raking weeds, and nothing
// anywhere states how fast either supplies them. A player short of seeds gets
// less than this and there is no published figure for how much less.
//
// **It is small enough that the ceiling costs nothing.** Golpar's 3,360/hr is
// below the Sorceress's Garden at 8,500 and a quarter of Tithe Farm's opening
// band, so no climb turns on it either way.
//
// ### The braziers, and why 48 experience is not enough
//
// `Burn ~|kindling (Chambers of Xeric)|~` has its payout published exactly -
// `{{Firemaking info}}` on the kindling states level 1 and **48 experience** -
// and **nothing anywhere states how fast one burns**. The infobox carries no
// `time`, the brazier's page states only the chance of *lighting* one (8% at
// level 1 rising to 78% at 99) and the kindling's own page times the *chopping*
// instead.
//
// **That gap decides bands here, which is what makes it a refusal rather than a
// guess.** The chop is modelled at 38,398 Woodcutting an hour, and at the
// experience the wiki's own table implies per kindling that is on the order of
// two thousand kindling an hour - so 48 experience each is a six-figure
// Firemaking rate before any cadence is charged at all. `costing/toymouse.py`
// carries an invented cadence precisely because its whole plausible range loses
// to everything; this one would win outright on an invented number, which is the
// opposite case. See `coverage.REFUSED`: a refusal says the decision was made,
// where `unpriced` says nobody looked.
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::cox {
namespace {

struct Herb {
  const char *task, *name;
  int level;
  double plant_experience, harvest_experience;
  double experience() const { return plant_experience + harvest_experience; }  // one seed, planted and picked
};

constexpr const char* kSkill = "Farming";
constexpr double kSecondsPerHour = 3600.0;
// "There are two farming plots in each resource room for players to grow
// herbs." One resource room, which is the conservative reading.
constexpr int kPlots = 2;
// "Due to the magic of the chambers, herbs grow faster and are fully grown in
// 30 seconds."
constexpr double kGrowSeconds = 30.0;
const std::vector<Herb> kHerbs = {
  Herb{"Grow a ~|grimy golpar|~", "golpar", 27, 4.0, 10.0},
  Herb{"Grow a ~|grimy buchu|~", "buchu", 39, 6.0, 15.0},
  // Upstream does not mark this one `Primary`, so it is carried for
  // completeness rather than because the report shows it.
  Herb{"Grow a ~|grimy noxifer|~", "noxifer", 55, 12.0, 30.0},
};
// The brazier, which is refused - see the module docstring.
constexpr const char* kKindlingTask = "Burn ~|kindling (Chambers of Xeric)|~";
constexpr const char* kKindlingSkill = "Firemaking";
constexpr double kKindlingExperience = 48.0;
constexpr const char* kKindlingReason = "48 experience a kindling is published and nothing states how fast one"
" burns - and a guessed cadence here would decide bands";

double cycles_per_hour() { return kSecondsPerHour / kGrowSeconds * kPlots; }
double rate_for(const Herb& herb) { return cycles_per_hour() * herb.experience(); }

}  // namespace

// `{"Farming": (...)}` for whichever of the three a map can reach.
Methods methods(const Nested& valid) {
  Offers out;
  for (const Herb& herb : kHerbs)
    if (offered(valid, kSkill, herb.task))
      out.add(kSkill, std::string("Chambers of Xeric (") + herb.name + ")",
              rate_for(herb), herb.level,
              confirmed(), herb.task);
  return std::move(out.found);
}

// `{task: why}` for the brazier, which this declines to price.
OMap<Sym> refused(const Nested& valid) {
  OMap<Sym> out;
  if (offered(valid, kKindlingSkill, kKindlingTask)) out[intern(kKindlingTask)] = intern(kKindlingReason);
  return out;
}

}  // namespace chunksim::costing::cox
