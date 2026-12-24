// The Theatre of Blood: six rooms in a fixed order, and one chest at the end.
//
// **The simplest of the three raids, which is why it is the one the sequencer was
// built against.** There are no puzzles, no random layout and no point system -
// just six bosses in the same order every time with a short walk between them -
// so `costing/encounter.py` can be exercised on a real raid without its shape
// having to guess at Chambers' randomness first.
//
// ### The rooms, and why the keys are a table
//
// The order is fixed: the Maiden, the Bloat, the Nylocas, Sotetseg, Xarpus and
// Verzik. Verzik is three targets rather than one, because `osrs-dps` models her
// phases separately and a run fights all three.
//
// The three modes are separate monsters in that library rather than a scaling
// input - `RaidInputs.party_size` is all `apply_tob` reads - and **their suffixes
// do not follow a rule**: the same mode is `#Normal`, `#Normal mode` and
// `#Normal Mode` across the six. So `ROOMS` spells every key out. A suffix rule
// would have looked tidier and silently missed rooms.
//
// ### Three players, and why the guide is an oracle rather than a fit
//
// `Money making guide/Theatre of Blood` is titled "Completing the Theatre of
// Blood (trio)" and states `kph = 3` - **a twenty-minute raid for a team of
// three**. It is tempting to fit this model to that, and it would be wrong.
//
// **The guide's trio is carrying a Scythe of Vitur**, which is a Theatre drop. Its
// twenty minutes describes an established raider re-running content they have
// already looted, not anybody's first raid and certainly not a chunk map's. Fitted
// to it, every map would report twenty minutes and the gear a map actually
// reached - the thing this project exists to compute - would have been divided
// out. So the guide is kept as a **floor**: no party should come out faster than
// an established one, and `tests/test_costing_theatre.py` asserts it.
//
// What the model does instead is take the map's own damage and divide by the
// party. `encounter.build`'s `attackers` divides the time-to-kill and nothing
// else, because that is what a second player is: they halve a health bar, they do
// not halve Sotetseg's maze or the phases the Bloat spends invulnerable.
//
// `UPTIME` is that second half - the share of a raid spent attacking at all -
// and it is **invented**, which is why every figure here is a `GUESS`. It is one
// number across six rooms rather than six, because nothing measures any of them
// individually and six invented numbers would only look more precise.
// `costing/encounter.Mechanic` is per-target precisely so a room somebody *does*
// measure can be given its own without disturbing the rest.
//
// ### The chest, and the third of it that is yours
//
// `Monumental chest` publishes the whole reward mechanic. A deathless team rolls
// **1/9.1** for a unique on normal mode and **1/7.7** on hard; entry mode "does
// not grant pre-rolls for uniques" at all, which is why it can never close a
// collection log however fast it runs. The roll is once per *team* - "the drop
// rate is the same regardless of the number of players completing the raid. The
// item is allocated to one player" - so a trio sees a unique as often as a solo
// would and keeps a third of them.
//
// That division is the single most important line in this module. A model that
// forgot it would report the log closing three times too fast.
//
// ### What it answers
//
// `Objective` decides which. The green log is the default and is the coupon
// collector over the seven uniques (`encounter.runs_for_all`); a named unique is
// its own expectation; experience is not yet answered here and says so rather
// than returning a plausible number.
//
// Pure: the valid set and a kill-time lookup, both handed in.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::theatre {
namespace {

struct Room {
  const char* name;
  Lut<std::vector<const char*>> targets;  // by mode
};
// Each room's monsters in each mode, as `osrs-dps` keys. **Spelled out because
// the suffixes disagree**: the same mode is `#Normal`, `#Normal mode` and
// `#Normal Mode` across the six, and a rule would silently miss rooms.
const std::vector<Room> kRooms{
    {"The Maiden",
     {{kEntry, {"The Maiden of Sugadinti#Entry Mode"}},
      {kNormal, {"The Maiden of Sugadinti#Normal"}},
      {kHard, {"The Maiden of Sugadinti#Hard Mode"}}}},
    {"The Pestilent Bloat",
     {{kEntry, {"Pestilent Bloat#Entry"}}, {kNormal, {"Pestilent Bloat#Normal"}}, {kHard, {"Pestilent Bloat#Hard"}}}},
    {"The Nylocas",
     {{kEntry, {"Nylocas Vasilias#Entry"}}, {kNormal, {"Nylocas Vasilias#Normal"}}, {kHard, {"Nylocas Vasilias#Hard"}}}},
    {"Sotetseg", {{kEntry, {"Sotetseg#Entry"}}, {kNormal, {"Sotetseg#Normal"}}, {kHard, {"Sotetseg#Hard"}}}},
    {"Xarpus", {{kEntry, {"Xarpus#Entry mode"}}, {kNormal, {"Xarpus#Normal mode"}}, {kHard, {"Xarpus#Hard mode"}}}},
    // Three phases with a health bar each, so three fights.
    {"Verzik Vitur",
     {{kEntry, {"Verzik Vitur#Entry mode, Phase 1", "Verzik Vitur#Entry mode, Phase 2", "Verzik Vitur#Entry mode, Phase 3"}},
      {kNormal,
       {"Verzik Vitur#Normal mode, Phase 1", "Verzik Vitur#Normal mode, Phase 2", "Verzik Vitur#Normal mode, Phase 3"}},
      {kHard, {"Verzik Vitur#Hard mode, Phase 1", "Verzik Vitur#Hard mode, Phase 2", "Verzik Vitur#Hard mode, Phase 3"}}}},
};
// The chance *the team* sees a unique at a deathless raid; one player's share is
// that over the party. "Entry Mode does not grant pre-rolls for uniques."
const Lut<double> kTeamUniqueChance{{kEntry, 0.0}, {kNormal, 1.0 / 9.1}, {kHard, 1.0 / 7.7}};
const Lut<Lut<double>> kUniqueTable{
    {kNormal,
     {{"Avernic defender hilt", 8.0 / 19}, {"Ghrazi rapier", 2.0 / 19}, {"Sanguinesti staff (uncharged)", 2.0 / 19},
      {"Justiciar faceguard", 2.0 / 19}, {"Justiciar chestguard", 2.0 / 19}, {"Justiciar legguards", 2.0 / 19},
      {"Scythe of Vitur (uncharged)", 1.0 / 19}}},
    {kHard,
     {{"Avernic defender hilt", 7.0 / 18}, {"Ghrazi rapier", 2.0 / 18}, {"Sanguinesti staff (uncharged)", 2.0 / 18},
      {"Justiciar faceguard", 2.0 / 18}, {"Justiciar chestguard", 2.0 / 18}, {"Justiciar legguards", 2.0 / 18},
      {"Scythe of Vitur (uncharged)", 1.0 / 18}}},
};

// Upstream's own challenge for the raid's loot.
constexpr const char* kLootTask = "Theatre of Blood loot*";
// `Sinhaza shroud tier 5`, and the export carries all five tiers as
// collection log entries - so the shroud is not optional and a Theatre green
// log cannot be closed in fewer raids than this however the chest rolls.
//
// **Missed when this module was first written**, and found by the Tombs,
// which has the same constraint under a different name. All three raids cap
// out at two thousand.
constexpr int kCapeCompletions = 2000;
// Walking between six rooms and looting the chest. Small beside `UPTIME` and
// separated from it because it is the one part of the twenty minutes that is
// not a fight at all.
constexpr double kBetweenRoomsSeconds = 20.0;
const int kRoomTransitions = static_cast<int>(kRooms.size());
// Share of a raid spent dealing damage. **Invented**, and one number across
// six rooms - see the module docstring. Two thirds is the shape of a raid
// where the Bloat spends most of its room invulnerable, Sotetseg's maze is
// walked rather than fought and Verzik's phases gate on her rather than on
// the party.
constexpr double kUptime = 0.66;

// One run's rooms, in order, with the walking between them.
std::vector<Plan> plans(std::string_view mode) {
  std::vector<Plan> found;
  for (const Room& room : kRooms) {
    const auto& targets = *room.targets.find(intern(mode));
    for (std::size_t at = 0; at < targets.size(); ++at)
      found.push_back(fight(targets.size() == 1 ? room.name : std::string(room.name) + " (phase " + std::to_string(at + 1) + ")",
                            targets[at]));
  }
  found.push_back(puzzle("between rooms", kBetweenRoomsSeconds * kRoomTransitions));
  return found;
}

// `UPTIME` against every fight of `mode`.
//
// One number across six rooms because the evidence is a raid total - see the
// module docstring. Returned per target so a room somebody measures can be
// given its own later without touching the others.
Mechanics mechanics(std::string_view mode) {
  Mechanics found;
  for (const Room& room : kRooms)
    for (const char* target : *room.targets.find(intern(mode))) found[intern(target)] = {.uptime = kUptime};
  return found;
}

// One player's chance of a unique from one raid.
//
// **The roll is once per team** - "the drop rate is the same regardless of the
// number of players ... the item is allocated to one player" - so a party does
// not roll more often, it shares one roll.
double personal_unique_chance(std::string_view mode, int party_size = kPartySize) {
  const double* team = kTeamUniqueChance.find(intern(mode));
  return team != nullptr && party_size > 0 ? *team / party_size : 0.0;
}

}  // namespace

// `{item: chance one completion gives it to this player}`.
OMap<double> item_chances(std::string_view mode, int party_size) {
  const double share = personal_unique_chance(mode, party_size);
  OMap<double> found;
  if (const auto* table = kUniqueTable.find(intern(mode)))
    for (const auto& [item, weight] : *table) found[item] = share * weight;
  return found;
}

std::optional<Encounter> run(std::string_view mode, const KillSeconds& kill_seconds, int party_size) {
  return encounter::build("Theatre of Blood (" + std::string(mode) + ")", plans(mode), kill_seconds, mechanics(mode),
                          party_size);
}

// One mode, priced for `objective`, or `None` if it cannot be.
//
// **The shroud binds a green log.** Its two thousand raids are a collection log
// entry, so once the drops ask for fewer the fastest qualifying mode wins
// whatever its table pays.
std::optional<encounter::Answer> answer(std::string_view mode, const KillSeconds& kill_seconds,
                                        const Objective& objective, int party_size) {
  auto built = run(mode, kill_seconds, party_size);
  const auto runs = encounter::runs_for(item_chances(mode, party_size), objective);
  if (!built || !runs) return std::nullopt;
  encounter::Answer found{std::string(mode), std::move(*built), *runs};
  if (objective.kind == encounter::kUnique) return found;
  if (kCapeCompletions >= *runs) found.bound_by = "cape";
  found.runs = std::max(*runs, static_cast<double>(kCapeCompletions));
  return found;
}

// Entry mode is not considered: it grants no uniques, so however fast it runs it
// can never close a collection log.
std::optional<encounter::Answer> best(const KillSeconds& kill_seconds, const Objective& objective, int party_size) {
  std::vector<encounter::Answer> found;
  for (const char* mode : {kNormal, kHard})
    if (auto got = answer(mode, kill_seconds, objective, party_size)) found.push_back(std::move(*got));
  return encounter::soonest(found);
}

}  // namespace chunksim::costing::theatre
