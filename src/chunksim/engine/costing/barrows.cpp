// Barrows: six brothers, any order, one chest - no party, no scripted boss.
//
// **The simplest of the export's "monster with no drop table" gaps.** Each of
// the six brothers - `Ahrim the Blighted`, `Dharok the Wretched`, `Guthan the
// Infested`, `Karil the Tainted`, `Torag the Corrupted`, `Verac the Defiled` -
// already carries its own real table in the export (a `Brimstone key` at
// 1/100 apiece), so killing one is priced correctly today. **`Chest (Barrows)`
// - the sarcophagus every brother's crypt holds, and the only source of any
// Barrows equipment at all - is entirely absent from `drops`.** Nothing prices
// `[[Karil's coif]]` or any of the other twenty-three pieces without this
// module, the same gap `costing/raids.py` closes for the three raids and
// `costing/moons.py` for the Moons' chest.
//
// ### No `FightScript` needed here
//
// Unlike the Moons, the six brothers' own melee defences are close together -
// within about fifteen points of each other across stab/slash/crush for the
// four melee-armoured brothers, and Ahrim/Karil deal no melee damage of their
// own at all (mage and ranged respectively) without carrying a matching
// melee-defence gap either. `dps_bridge.best_kill`'s ordinary style search
// already picks Magic against Dharok's `defence_magic=-11` and the rest
// correctly; none of the six needs `Phase.styles`' exclusion the way the
// Moons do.
//
// ### The run: six 100-hit-point kills plus the crypt itself
//
// **`hp=100` for every brother** (measured against `osrs_dps`), so the six
// kills are fast beside the published run. `Money making guide/Barrows`
// publishes `kph = 12` - a **300-second run** - and the six brothers' own
// combined health is a small fraction of that: the rest is walking six
// crypts, killing enough trash (`Bloodworm`, `Crypt rat`/`spider`, `Giant
// crypt rat`/`spider`, `Skeleton (Barrows)`) to build **reward potential**,
// digging, and banking. `CRYPT_OVERHEAD_SECONDS` is this project's own figure
// for that remainder, in the same shape `costing/theatre.py`'s
// `BETWEEN_ROOMS_SECONDS` is: at an ordinary, unremarkable kill speed the six
// brothers plus this overhead land at or above the published 300-second run
// (`tests/test_costing_barrows.py`'s sanity check), which is the direction a
// guessed remainder should err in without being fitted to hit 300 exactly.
//
// ### The chest, straight off the guide's own arithmetic
//
// `[[Chest (Barrows)]]`'s own reward-mechanics section states the run this
// project also assumes - **all six brothers killed, full reward potential
// (1,012 points)** - is what every rarity on the page is quoted against, and
// the money-making guide's `Output` fields give the arithmetic already
// resolved: every one of the twenty-four unique pieces is `7/2448` (seven
// rolls, since a sixth brother killed grants the seventh and final roll, at
// 1/2448 each), matching the page's own "chance of receiving a specific piece
// of equipment is approximately 1/350.14" almost exactly. `Bolt rack` shares
// the same `rolls=7` shape at `125/1012` per roll and is the export's other
// `(Barrows Chests)` collection-log entry - twenty-five items total, and
// `UNIQUE_CHANCE` covers them uniformly because the wiki's own numbers do.
//
// **The key halves and Dragon med helm are on the page but not gated by the
// export.** `Loop half of key`/`Tooth half of key`/`Dragon med helm` all have
// published main-table rarities, but none of the three names a
// `(Barrows Chests)` collection-log task - checked against
// `ChunkInfo.challenges["Extra"]` directly - so this module does not price
// them: the point of this module is closing what the export actually asks
// for, not everything a reward table happens to list.
//
// Pure: `FightPlan`/`PuzzlePlan` construction only, no `osrs_dps` import.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::barrows {
namespace {

const std::vector<const char*> kBrothers{"Ahrim the Blighted", "Dharok the Wretched", "Guthan the Infested",
                                         "Karil the Tainted",  "Torag the Corrupted", "Verac the Defiled"};
// Guessed - see the module docstring. Walking six crypts, clearing enough
// trash for full reward potential, digging and banking - everything the
// published 300-second run spends beyond the six brothers' own kill times.
constexpr double kCryptOverheadSeconds = 200.0;
const Lut<std::vector<const char*>> kUniqueTable{
    {"Ahrim the Blighted", {"Ahrim's hood", "Ahrim's robetop", "Ahrim's robeskirt", "Ahrim's staff"}},
    {"Dharok the Wretched", {"Dharok's helm", "Dharok's platebody", "Dharok's platelegs", "Dharok's greataxe"}},
    {"Guthan the Infested", {"Guthan's helm", "Guthan's platebody", "Guthan's chainskirt", "Guthan's warspear"}},
    {"Karil the Tainted", {"Karil's coif", "Karil's leathertop", "Karil's leatherskirt", "Karil's crossbow"}},
    {"Torag the Corrupted", {"Torag's helm", "Torag's platebody", "Torag's platelegs", "Torag's hammers"}},
    {"Verac the Defiled", {"Verac's helm", "Verac's brassard", "Verac's plateskirt", "Verac's flail"}},
};

// Upstream's own challenge for the chest's loot.
constexpr const char* kLootTask = "Chest Barrows loot*";
// `Money making guide/Barrows`: `kph = 12`.
constexpr double kPublishedRunsPerHour = 12.0;
constexpr double kPublishedSeconds = 3600.0 / kPublishedRunsPerHour;
// Rolls at full reward potential with all six brothers slain - one plus one
// per brother killed, capped at seven. `Money making guide/Barrows`'s own
// `Output` fields.
constexpr int kRolls = 7;
// Per-roll chance of a specific unique piece, published on `[[Chest
// (Barrows)]]`'s per-brother tables - `1/2448` for every one of the
// twenty-four, `rolls=7`. `7/2448` is the guide's own aggregate, matched
// almost exactly by the page's separately-stated "approximately 1/350.14".
constexpr double kUniqueChance = kRolls / 2448.0;
// `Bolt rack`'s own per-roll share on the main table, same `rolls=7` shape.
constexpr double kBoltRackChance = kRolls * 125.0 / 1012.0;


// `{item: chance one completion gives it}`: the twenty-four pieces, then the
// racks - all twenty-five collection log entries.
OMap<double> item_chances() {
  OMap<double> found;
  for (const auto& [_, items] : kUniqueTable)
    for (const char* item : items) found[intern(item)] = kUniqueChance;
  found[intern("Bolt rack")] = kBoltRackChance;
  return found;
}

// `encounter::runs_for_all` over twenty-four equal chances and one other, in
// closed form: 2^25 subsets collapse to how many pieces are in one.
double full_log_runs() {
  constexpr int kPieces = 24;
  double choose[kPieces + 1] = {1.0};
  for (int k = 1; k <= kPieces; ++k) choose[k] = choose[k - 1] * (kPieces - k + 1) / k;
  double total = 0.0;
  for (int k = 1; k <= kPieces; ++k) total += (k % 2 == 1 ? 1.0 : -1.0) * choose[k] / (k * kUniqueChance);
  for (int k = 0; k <= kPieces; ++k)
    total += (k % 2 == 0 ? 1.0 : -1.0) * choose[k] / (k * kUniqueChance + kBoltRackChance);
  return total;
}

std::vector<Plan> plans() {
  std::vector<Plan> found;
  for (const char* brother : kBrothers) found.push_back(fight(brother, brother));
  found.push_back(puzzle("crypts, digging and banking", kCryptOverheadSeconds));
  return found;
}

}  // namespace

std::optional<Encounter> run(const KillSeconds& kill_seconds) {
  return encounter::build(kBarrows, plans(), kill_seconds);
}

std::optional<encounter::Answer> answer(const KillSeconds& kill_seconds, const Objective& objective) {
  auto built = run(kill_seconds);
  if (!built) return std::nullopt;
  const auto runs = objective.kind == encounter::kGreenLog ? std::optional(full_log_runs())
                                                           : encounter::runs_for(item_chances(), objective);
  return runs ? std::optional(encounter::Answer{kBarrows, std::move(*built), *runs}) : std::nullopt;
}

// `{item: seconds}` for the item walk, at `PUBLISHED_SECONDS` - see
// `costing/raids.item_seconds` for the shape and the reason it is
// published rather than modelled at this point in the pipeline.
OMap<double> item_seconds() {
  OMap<double> found;
  for (const auto& [item, chance] : item_chances()) found[item] = kPublishedSeconds / chance;
  return found;
}

Sym activity_for(Sym item) {
  static const auto priced = encounter::lowered(item_chances());
  return priced.contains(intern(py::lower(str(item)))) ? intern(kBarrows) : kNoSym;
}

}  // namespace chunksim::costing::barrows
