// The Hallowed Sepulchre, counted in ticks rather than quoted in rates.
//
// **One activity, two skills and two regimes.** A lap runs floors 1 to N in
// order - you cannot start on floor 5 - so what an hour of it pays is decided by
// the *lap*, and the two regimes differ only in whether you stop to loot:
//
// - **No looting** is the Agility answer. `Hallowed Sepulchre/Strategies`
//   publishes a tick-perfect time for every entrance of every floor, "assuming no
//   looting and no mistakes made", and the main page publishes the experience a
//   floor pays.
// - **Looting** is the Thieving answer, and it is the whole reason this module
//   stopped quoting the published column. A coffin pays 200 Thieving experience
//   and the export carries two challenges for them, and no rate table anywhere
//   states an hourly figure for *Thieving* here - the wiki's rates are all
//   Agility. Priced off the same lap, a coffin costs the detour to reach it and
//   pays what the wiki says it pays.
//
// ### What is published and what is not
//
// Published: every floor time in `FLOOR_TIMES`, every floor's experience in
// `FLOORS`, the coffin's 200 experience, and its `{{Skilling success chart}}`.
//
// Not published, and therefore what makes every rate here a `GUESS`:
// `BETWEEN_FLOORS_TICKS`, `BETWEEN_LAPS_SECONDS`, `MISTAKE_FACTOR`, and - for
// the looting regime - `COFFIN_DETOUR_TICKS` and `COFFINS_PER_FLOOR`. That is
// `costing/tempoross.py`'s rule: one invented factor makes the product invented,
// however many of the others are read off a page.
//
// ### Tick-perfect is not a rate, and the gap is not one term
//
// The tick-perfect table says outright that it assumes "no mistakes made", so
// spending it raw prices perfect play: floor 5 comes out at 118,768 an hour
// against the main page's "Realistic No looting XP/hour" of 88,500, and floors 1
// to 4 at 1.16x to 1.54x their own rows. The page's only quantitative statement
// about perfect play is a note - "It is possible to reach rates above 100,000
// XP/hr at maximum efficiency without mistakes" - which that clears, and which is
// the check that the raw arithmetic is right rather than that it is the answer.
//
// **Nothing reconciles the two as a missing term, which is how we know they are
// different quantities.** Solving the published column for a constant inter-floor
// overhead gives 21.8, 19.5, 10.8, 12.8 and 27.9 seconds - no single number fits,
// because the gap is mistakes and mistakes do not scale with the count of
// staircases. So the model carries `MISTAKE_FACTOR` on the floor time instead,
// calibrated to put a five-floor no-looting lap at **91,805**, inside the
// 90,000-95,000 a good player sustains. That is 1.04x the wiki's own floor-5
// figure, which is a second and independent check on the same number.
//
// **The lower floors then read 0.84x to 0.95x their published rows**, and that is
// the `BETWEEN_LAPS_SECONDS` twenty seconds doing its job rather than a defect:
// a floor-1 lap is 37.5 seconds of running and the lobby return is twenty of
// them, where on floor 5 the same twenty seconds is 4% of the lap. A short lap
// really is mostly overhead.
//
// **So the published column is the oracle rather than the source**, the
// relationship `costing/barracuda.py` describes:
// `tests/test_costing_sepulchre.py` pins both the table and the ratios, so the
// day the wiki's figures move the next run fails a test instead of letting the
// two drift silently.
//
// **Floor 5's published pair moved under this project and nobody noticed**,
// which is the reason that test exists. This module used to carry 90,000 and
// 98,500; the page now states 75,800 and 88,500, and the 90,000 is a *footnote*
// about looting only the Grand Hallowed Coffin. Read into the table it made the
// fastest Agility method in the game 11% quick.
//
// ### Two things the level axis has to get right
//
// **A floor is gated on Agility and a coffin on Thieving**, so the looting rate
// is a function of both: which floors you can run decides how many coffins a lap
// holds, and your Thieving level decides how often one opens. The bands carry the
// *Thieving* level, because that is what upstream gates the challenge on, and the
// Agility level is handed in - the same split `costing/wintertodt.py` makes for
// its solo regime and `costing/sacredeel.py` for its Fishing.
//
// **A lap always runs to the deepest floor the map holds**, which is the
// activity every guide describes and is *not* the best coffin rate a player
// could get: a floor-1 lap is 70.1 seconds for one coffin where a five-floor lap
// is 503.8 for five, so shallow laps still open more an hour - 7,663 against
// 5,331 at Thieving 99. **`BETWEEN_LAPS_SECONDS` is most of what closes that
// gap**, and it is why the twenty seconds matters more than its size suggests:
// without it a shallow lap is nearly free to repeat and wins by a factor of two.
// The depth is still taken rather than maximised over, because a maximum would
// be resting the whole answer on one invented number.
//
// **And the looting lap pays Agility too, more slowly.** It is deliberately not
// offered as an Agility method: `training_bands` takes a running maximum, so the
// no-looting lap wins everywhere and a second, slower Agility band for the same
// activity would be noise. The wiki agrees from the other side - "generally not
// worth looting anything on Floors 1 and 2".
//
// Pure: the valid set and one level come in.
#include "costing/activities.hpp"

namespace chunksim::costing::sepulchre {
namespace {

struct Floor {
  int level;
  double experience, slow, fast;
};

constexpr const char* kSkill = "Agility";
constexpr const char* kThieving = "Thieving";
constexpr double kTickSeconds = 0.6;
// Floor -> `(Agility level, experience for the floor, looting xp/hr,
// no-looting xp/hr)`, off the main page's `Experience rates` table. **The two
// hourly columns are the oracle, not the source** - see the module docstring.
const std::map<int, Floor> kFloors = {
  {1, {52, 575.0, 30000.0, 40000.0}},
  {2, {62, 925.0, 40000.0, 50000.0}},
  {3, {72, 1600.0, 63000.0, 71700.0}},
  {4, {77, 2875.0, 73000.0, 81000.0}},
  {5, {87, 5725.0, 75800.0, 88500.0}},
};
// Floor -> every tick-perfect time `Hallowed Sepulchre/Strategies` states for
// it, in seconds, one per entrance-and-pattern row. The mean is what this
// spends: which entrance a run gets is not the player's choice, so an hour is
// a mix of them and the fastest row would be a claim about luck.
//
// **Floor 4 states ranges rather than times** - `1:22 - 1:34` from the north
// and `1:30 - 1:38` from the south - so each contributes its midpoint, which
// is the same reading of a range the rest of this file takes of a mean.
const std::map<int, std::vector<double>> kFloorTimes = {
  {1, {31.8, 27.6, 28.8, 29.4, 32.4}},
  {2, {38.4, 39.6, 43.8, 33.6, 39.6}},
  {3, {51.0, 54.0, 54.6, 60.6, 51.0}},
  {4, {(82.0 + 94.0) / 2, (90.0 + 98.0) / 2}},
  {5, {122.4, }},
};
// Ticks between one floor and the next: recharge run, click the staircase.
// **Invented**, and one of the three reasons every rate here is a `GUESS`.
constexpr double kBetweenFloorsTicks = 6.0;
// Seconds between one lap and the next: the timer runs out, you are put back
// in the lobby and you start again. **Invented**, and it is what makes a
// shallow lap cost something - see the note on depth in the module docstring.
constexpr double kBetweenLapsSeconds = 20.0;
// What a real run costs over the tick-perfect one. **Invented, and calibrated
// rather than fitted**: the tick-perfect table assumes "no mistakes made", and
// a quarter more time is what puts a five-floor no-looting lap at **91,805
// an hour**, inside the 90,000-95,000 a good player sustains. It lands 1.04x
// the wiki's own `Realistic No looting XP/hour` for floor 5 (88,500), which is
// a second and independent check on the same number rather than the thing it
// was fitted to.
//
// **Applied to the floor time alone**, not to the staircase or the lobby: a
// mistake is a tick lost inside a floor, and the two overheads are already
// estimates of a whole action rather than of a perfect one. Nor to the coffin
// detour - failing a lock is already the success chart's business.
constexpr double kMistakeFactor = 1.25;
// Ticks to leave the route for a coffin, open it and get back on it.
// **Invented**, like the figure above.
constexpr double kCoffinDetourTicks = 15.0;
// How many coffins a lap actually stops at, per floor. **Invented**: the
// Strategies page lists where the coffins are and does not say how many a run
// takes, which depends on the route the entrance gives you.
constexpr double kCoffinsPerFloor = 1.0;
// Experience for opening a coffin, stated on both coffin pages and again in
// the Strategies page's skill-challenge note: "Each skill challenge awards 200
// Thieving experience for opening the coffin".
constexpr double kCoffinXp = 200.0;
// The `Coffin opening success chance` chart's **plain** series - no lockpick.
// The page charts two better ones, a lockpick and the strange old lockpick,
// and neither is an item this project may assume a map holds. Same split
// `costing/pickpocket.py` makes between what a published figure is calibrated
// on and what an estimate here is allowed to spend.
constexpr Ends kCoffinCurve = {-60.0, 190.0};
// The export's own challenge per floor. Upstream spells the ordinal out.
const std::map<int, const char*> kTasks = {
  {1, "Access the first floor of the ~|Hallowed Sepulchre|~"},
  {2, "Access the second floor of the ~|Hallowed Sepulchre|~"},
  {3, "Access the third floor of the ~|Hallowed Sepulchre|~"},
  {4, "Access the fourth floor of the ~|Hallowed Sepulchre|~"},
  {5, "Access the fifth floor of the ~|Hallowed Sepulchre|~"},
};
// The coffin challenges, and the Thieving level upstream gates each on. The
// Grand Hallowed Coffin sits at the end of floor 5 and is one per lap; the
// ordinary coffins are on every floor.
constexpr const char* kCoffinTask = "Steal from a ~|coffin (Hallowed Sepulchre)|~";
constexpr const char* kGrandTask = "Steal from the ~|Grand Hallowed Coffin|~";
constexpr int kCoffinLevel = 66;
constexpr int kGrandLevel = 84;

int level_for(int floor) { return kFloors.at(floor).level; }

// The mean tick-perfect time for one floor, in seconds.
double floor_seconds(int floor) {
  const std::vector<double>& times = kFloorTimes.at(floor);
  return py::sum(times) / static_cast<double>(times.size());
}

// The last floor the map can reach, or `0` for none.
//
// **Read off upstream's own `Access the Nth floor` challenges rather than
// off an Agility level**, for `costing/wintertodt.py`'s reason: the export
// census `chunksim training` runs with no map infers no level at all, and a
// model comparing `1 < 52` there reports a genuinely priced method as
// unpriced. Upstream already states the gate, once, per floor.
int deepest_floor(const Dict& reachable) {
  int deepest = 0;
  for (const auto& [floor, task] : kTasks)
    if (reachable.contains(intern(task))) deepest = floor;
  return deepest;
}

// One lap through floors 1 to `floors`, in seconds.
//
// Every floor carries `BETWEEN_FLOORS_TICKS` including the first, which is
// the descent into it; `looting` adds the coffin detour on each; and the lap
// as a whole carries `BETWEEN_LAPS_SECONDS`, the return to the lobby.
//
// **Only the floor time is inflated by `MISTAKE_FACTOR`** - see its note.
double lap_seconds(int floors, bool looting = false) {
  const double overhead = kBetweenFloorsTicks + (looting ? kCoffinDetourTicks * kCoffinsPerFloor : 0.0);
  std::vector<double> parts;
  for (int floor = 1; floor <= floors; ++floor)
    parts.push_back(floor_seconds(floor) * kMistakeFactor + overhead * kTickSeconds);
  return kBetweenLapsSeconds + py::sum(parts);
}

// What one lap ending on `floors` pays: every floor on the way counts.
double agility_xp(int floors) {
  std::vector<double> parts;
  for (int floor = 1; floor <= floors; ++floor) parts.push_back(kFloors.at(floor).experience);
  return py::sum(parts);
}

// Agility experience an hour, running laps that end on `floors`.
double agility_rate(int floors) {
  const double seconds = lap_seconds(floors);
  return seconds > 0 ? agility_xp(floors) * 3600.0 / seconds : 0.0;
}

// What one coffin attempt is worth at `level`, the locks that hold included.
double coffin_xp(int level) { return kCoffinXp * success_at(level, kCoffinCurve); }

// Thieving experience an hour looting coffins on a lap of `floors`.
//
// `coffins` is how many a lap opens, defaulting to one per floor reached -
// the Grand Hallowed Coffin passes `1.0`, being one per lap however deep the
// lap goes.
double thieving_rate(int level, int floors, std::optional<double> coffins = {}) {
  if (floors <= 0) return 0.0;
  const double seconds = lap_seconds(floors, true);
  const double taken = coffins ? *coffins : floors * kCoffinsPerFloor;
  return seconds > 0 ? taken * coffin_xp(level) * 3600.0 / seconds : 0.0;
}

// One band per level the coffin's own curve is worth re-reading at.
void banded(Offers& out, const char* task, int opens, int floors, std::optional<double> coffins = {}) {
  for (const int level : levels_from(opens))
    if (const double rate = thieving_rate(level, floors, coffins); rate > 0)
      out.add(kThieving, "Hallowed Sepulchre (coffins)", rate, level, guess(), task);
}

}  // namespace

// `{skill: bands}` for whichever floors and coffins a map can reach.
//
// How deep a lap goes is read off the `Access the Nth floor` challenges the
// map holds, which is what a coffin's rate is a function of - see
// `deepest_floor` for why that is upstream's gate rather than a level.
Methods methods(const Nested& valid) {
  Offers out;
  const int floors = deepest_floor(sub(valid, intern(kSkill)));
  for (const auto& [floor, task] : kTasks)
    if (offered(valid, kSkill, task))
      out.add(kSkill, "Hallowed Sepulchre (floor " + std::to_string(floor) + ")", agility_rate(floor),
              level_for(floor), guess(), task);
  if (offered(valid, kThieving, kCoffinTask)) banded(out, kCoffinTask, kCoffinLevel, floors);
  if (offered(valid, kThieving, kGrandTask) && floors >= 5) banded(out, kGrandTask, kGrandLevel, floors, 1.0);
  return std::move(out.found);
}

}  // namespace chunksim::costing::sepulchre
