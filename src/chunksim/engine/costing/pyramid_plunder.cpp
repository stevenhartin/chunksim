// Pyramid Plunder: a five-minute game, priced from what one game holds.
//
// **Everything about this activity is published except one number, and the one
// number turns out not to matter.** That is unusual enough to be the reason this
// module exists rather than a scraped rate for three of the eight rooms and
// nothing at all for the other five.
//
// What the wiki states outright:
//
// - experience per urn, per chest and per door, for each of the eight rooms, and
//   the Strength experience a sarcophagus pays;
// - "Every room contains exactly 13 lootable urns (bar the third room, which
//   contains one fewer)", one Grand Gold Chest and one sarcophagus;
// - four tomb doors a room, one of which leads onward;
// - 10 Thieving experience for disarming the spear trap;
// - "a timer of five minutes will commence";
// - rooms opening at Thieving 21, 31, 41, 51, 61, 71, 81 and 91.
//
// And four `{{Skilling success chart}}`s, all already scraped by
// `chunksim gather-tables`: the urn, the chest, the tomb door, and the
// sarcophagus - the last against **Strength** level and with its own curve per
// room, which is the only chart in the project that gets *harder* the further in
// you go.
//
// **The strategy priced is the wiki's own**, not one chosen here: "the golden
// chests in room 4 and beyond" and "all urns in the second to last and last
// possible room". Sarcophagi are excluded from the Thieving side because they
// pay no Thieving experience at all.
//
// ### The two unknowns, and why neither needed a guess
//
// *Seconds per action.* The plan needs 72 actions at level 91 and 68 at 71, so
// in 300 seconds it wants 4.2 seconds each. Anything **faster** than about seven
// ticks finishes the plan, so the answer is flat over the whole plausible range
// and this module never picks a cadence. The number nobody published is the one
// the rate does not depend on.
//
// *Between-game overhead.* The rate is `experience per game * 3600 / (300 +
// overhead)`, and the overhead is the only fitted quantity here. It is fitted on
// two rows and checked on a third:
//
//     room 6 implies 35.4s      fitted:  35.1s
//     room 7 implies 34.7s
//     room 8 implies 21.2s      held out
//
// Rooms 6 and 7 land within 2% of each other without being made to, and with
// `OVERHEAD_SECONDS` the model reads 1.00x, 1.00x and **0.96x** against the
// three published rows. One parameter, two rows fitted, the third reproduced -
// which is why the rates here are `CONFIRMED` rather than `INFERRED`. Thirty-five
// seconds is a teleport, a word with the mummy and the occasional resupply; it
// moves the answer by a tenth and an efficient player moves it back.
//
// Room 8's residual is not noise and the page names its cause: "a Pharaoh's
// sceptre will nullify the time spent entering the pyramid", and a sceptre is
// what farming room 8 is *for*. A player deep enough to run it has less overhead
// than one who is not, which is exactly the 21 seconds that row implies.
//
// ### Strength, and the honest thing about it
//
// A sarcophagus pays Strength and nothing else, and the wiki is explicit that
// the Thieving-optimal route skips them: they "grant no Thieving experience and
// take some time to open". So the two rates here are **not simultaneously
// achievable at their full value** - a run that maximises Thieving opens no
// sarcophagi and pays no Strength at all.
//
// What `strength_rate` gives is the ceiling for a player who opens the one
// sarcophagus in every room they pass through anyway, and it is small: 9,884/hr
// at 99 in both skills, against combat's hundreds of thousands. It will never
// open a band, and that is the answer - it is here so the activity is described
// completely, not because anybody should train Strength this way.
//
// **And it is a ceiling in a second sense: the Strength level decides *whether*
// a sarcophagus pays, not how much.** A sarcophagus always grants its experience
// when it opens, so a low level buys retries rather than a smaller reward - and
// the retries cost time this module does not price, because the timer is not
// modelled as a constraint at all. Measured, that matters: at 99 Strength the
// eight sarcophagi take about ten attempts between them and at 40 they take
// twenty-seven, on top of a plan that already wants seventy-two. So a
// low-Strength player really does pay for them in Thieving experience, and the
// figure here does not say so. The level shows up only where the chart clamps to
// no chance at all, which is rooms 7 and 8 at Strength 1.
//
// There is no Strength *task* in the export for any of this, which is why it
// reaches `costing/training.py` through `Heuristics.computed` the way combat and
// Prayer do, rather than through a challenge.
//
// Pure: every level comes in as an argument.
#include "costing/activities.hpp"

namespace chunksim::costing::pyramid_plunder {
namespace {

struct Room {
  int level;
  double urn, chest, door, strength;
};

// Room -> `(Thieving level, urn xp, chest xp, door xp, sarcophagus Strength
// xp)`, straight off the wiki's experience table. Room 8's doors are `0`
// because there are none to pick: "If a player tries to pick the doors in the
// final room, they will instead cause the player to exit the minigame."
const std::map<int, Room> kRooms = {
  {1, {21, 60.0, 40.0, 40.0, 20.0}},
  {2, {31, 90.0, 60.0, 60.0, 30.0}},
  {3, {41, 150.0, 100.0, 100.0, 50.0}},
  {4, {51, 215.0, 140.0, 140.0, 70.0}},
  {5, {61, 300.0, 200.0, 200.0, 100.0}},
  {6, {71, 450.0, 300.0, 300.0, 150.0}},
  {7, {81, 675.0, 450.0, 450.0, 225.0}},
  {8, {91, 825.0, 550.0, 0.0, 275.0}},
};
// The export's own name for each room, which is what a rate is written to.
const std::map<int, const char*> kTasks = {
  {1, "Access the first room of ~|Pyramid Plunder|~"},
  {2, "Access the second room of ~|Pyramid Plunder|~"},
  {3, "Access the third room of ~|Pyramid Plunder|~"},
  {4, "Access the fourth room of ~|Pyramid Plunder|~"},
  {5, "Access the fifth room of ~|Pyramid Plunder|~"},
  {6, "Access the sixth room of ~|Pyramid Plunder|~"},
  {7, "Access the seventh room of ~|Pyramid Plunder|~"},
  {8, "Access the eighth room of ~|Pyramid Plunder|~"},
};
// `(low, high)` for the three Thieving charts. The door pair is the *normal*
// series rather than the lockpick one, because "experience for opening doors
// is halved when using a lockpick" - a better chance bought with half the
// numerator is not obviously the faster method, and the plain one is the
// conservative reading.
constexpr Ends kUrnCurve = {100.0, 180.0};
constexpr Ends kChestCurve = {130.0, 220.0};
constexpr Ends kDoorCurve = {130.0, 220.0};
// Room -> the sarcophagus's `(low, high)`, against **Strength**. The only
// chart here that gets harder deeper in - room 1 opens at 59 and room 8 at
// -11, which clamps to no chance at all for a low-level player.
const std::map<int, Ends> kSarcophagusCurves = {
  {1, {59.0, 249.0}},
  {2, {49.0, 239.0}},
  {3, {39.0, 229.0}},
  {4, {29.0, 219.0}},
  {5, {19.0, 209.0}},
  {6, {9.0, 199.0}},
  {7, {-1.0, 189.0}},
  {8, {-11.0, 179.0}},
};
// Disarming the spear trap, once a room.
constexpr double kTrapExperience = 10.0;
// "The player will appear in the first room, and a timer of five minutes will
// commence."
constexpr double kGameSeconds = 300.0;
// **The one fitted number in this module.** See the module docstring: fitted
// on rooms 6 and 7, which independently imply 35.4 and 34.7, and checked
// against room 8.
constexpr double kOverheadSeconds = 35.1;
// Doors opened before the right one is found. Four a room, one correct, so
// the number you open is uniform on 1-4 and averages this. You are paid for
// the wrong ones too - "players can fail in opening the doors, although no
// consequences will occur if they fail" is about *failing*, not about opening
// a dead end.
constexpr double kDoorsOpened = 2.5;
// The first room the chests are worth looting, per the wiki's strategy: "the
// golden chests in room 4 and beyond. With low Thieving, it is advisable to
// also search chests in earlier rooms."
constexpr int kChestFromRoom = 4;
// How many rooms' urns are looted: "all urns in the second to last and last
// possible room".
constexpr int kUrnRooms = 2;

// The deepest room `level` can reach, or `0` below 21 Thieving.
int top_room(int level) {
  int top = 0;
  for (const auto& [room, entry] : kRooms)
    if (level >= entry.level) top = room;
  return top;
}

int urns_in(int room) { return room == 3 ? 12 : 13; }

// Thieving experience from one five-minute game at `level`.
//
// The timer is not modelled as a constraint - see the module docstring: the
// plan fits inside 300 seconds for any cadence up to about seven ticks, so
// what one game holds is what the strategy names rather than what the clock
// allows.
double thieving_per_game(int level) {
  const int top = top_room(level);
  if (top < 1) return 0.0;
  const double chest_chance = success_at(level, kChestCurve);
  double paid = 0.0;
  for (int room = 1; room <= top; ++room) {
    const Room& entry = kRooms.at(room);
    paid += kTrapExperience;
    if (room < top) paid += kDoorsOpened * entry.door;
    if (room >= kChestFromRoom || top < kChestFromRoom) paid += entry.chest * chest_chance;
    if (room > top - kUrnRooms) paid += urns_in(room) * entry.urn;
  }
  return paid;
}

// Strength experience from the sarcophagi of every room passed through.
//
// Not simultaneously achievable with `thieving_per_game` at full value - see
// the module docstring. A sarcophagus always pays when it opens, so the
// chance costs time rather than experience and does not appear here.
double strength_per_game(int thieving_level, int strength_level) {
  std::vector<double> parts;
  for (int room = 1; room <= top_room(thieving_level); ++room)
    if (success_at(strength_level, kSarcophagusCurves.at(room)) > 0.0) parts.push_back(kRooms.at(room).strength);
  return py::sum(parts);
}

// How many five-minute games an hour holds, overhead included.
double games_per_hour() { return 3600.0 / (kGameSeconds + kOverheadSeconds); }

double strength_rate(int thieving_level, int strength_level) {
  return strength_per_game(thieving_level, strength_level) * games_per_hour();
}
double thieving_rate(int level) { return thieving_per_game(level) * games_per_hour(); }

}  // namespace

// `{skill: (...)}` for whichever rooms a map can reach.
//
// One Thieving band per room, opening where that room does, because the rate
// steps every ten levels as a room unlocks and that is the shape the band
// walk wants. Strength gets a single series over the same rooms.
Methods methods(const Nested& valid, int strength) {
  Offers out;
  int deepest = 0;
  for (const auto& [room, task] : kTasks) {
    if (!offered(valid, "Thieving", task)) continue;
    deepest = room;
    const int level = kRooms.at(room).level;
    if (const double rate = thieving_rate(level); rate > 0)
      out.add("Thieving", "Pyramid Plunder (room " + std::to_string(room) + ")", rate, level, confirmed(), task);
  }
  if (deepest == 0) return {};
  if (const double paid = strength_rate(kRooms.at(deepest).level, strength); paid > 0)
    out.add("Strength", "Pyramid Plunder sarcophagi", paid, std::nullopt, confirmed(), "");
  return std::move(out.found);
}

}  // namespace chunksim::costing::pyramid_plunder
