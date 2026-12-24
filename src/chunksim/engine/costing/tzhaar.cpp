// The Fight Caves and the Inferno: one wave schedule, two rosters.
//
// **A wave minigame is a run, not a monster**, and the export files it as a
// monster. `TzKal-Zuk` carries the `Jal-nib-rek` drop at 1/100, so
// `Heuristics.kills_per_hour` fell back to `DEFAULT_KPH` and the item walk read
// **twenty Zuk kills an hour** - the pet at 5.0 hours, when each kill is a
// forty-to-sixty minute Inferno from wave 1 and a hundred of them is closer to
// eighty hours. That is `costing/raids.py`'s defect exactly, one activity over,
// and it is fixed the same way: price the goal as the run it actually is.
//
// ### The two are the same schedule
//
// The Inferno is "a successor to the TzHaar Fight Cave", and the wave tables say
// so more precisely than the prose does. Count each minigame's rank-and-file
// across every wave:
//
// | tier | Fight Caves | n | Inferno | n |
// |---|---|---|---|---|
// | 1 | `Tz-Kih` (bat) | 48 | `Jal-MejRah` (bat) | 48 |
// | 2 | `Tz-Kek` (blob) | 40 | `Jal-Ak` (blob) | 40 |
// | 3 | `Tok-Xil` (ranger) | 36 | `Jal-ImKot` (meleer) | 36 |
// | 4 | `Yt-MejKot` (meleer) | 34 | `Jal-Xil` (ranger) | 34 |
// | 5 | `Ket-Zek` (mager) | 33 | `Jal-Zek` (mager) | 33 |
//
// **Identical, and the roles do not match** - the third monster introduced is a
// ranger in the caves and a meleer in the Inferno, the fourth the other way
// round. So what the two share is the *escalation*, one more tier every so many
// waves, not the creatures filling it. That is why this is one module with two
// rosters rather than two modules that would have duplicated the schedule and
// then drifted.
//
// The Inferno spreads the same five tiers over 66 waves where the caves use 62,
// and adds three of its own: wave 67 is one `JalTok-Jad`, 68 is three, 69 is
// `TzKal-Zuk`. It also puts three `Jal-Nib` in almost every wave, which is 210
// of them - a tenth of the run's fighting on this map's gear, and the single
// biggest difference between the two rosters.
//
// ### A multiset, not an ordering
//
// **The per-wave breakdown is deliberately not carried.** A run's duration is a
// sum over everything it kills plus a per-wave cost, and a sum does not care
// what order the terms arrive in - so the published tables are reduced to their
// totals here and `tests/test_costing_tzhaar.py` pins those totals against the
// counts read off the wiki.
//
// What that costs is real and worth stating: **nothing per-wave can be
// modelled** - not that early waves are faster than late ones, not a death on
// wave 50 costing more than one on wave 5, not the pillars. A model wanting any
// of those needs the ordering back, and the wave tables are on the wiki.
//
// ### What a run kills that the wave table does not list
//
// Four spawn mechanics add monsters no wave announces, all published, all folded
// into the roster counts here:
//
// - Every `Tz-Kek` (level 45) splits into **two** level-22 ones when it dies:
//   40 becomes 80 more.
// - Every `Jal-Ak` splits into **three** smaller ones, one per attack style:
//   40 becomes 120.
// - `TzTok-Jad` summons four `Yt-HurKot` at half health. `JalTok-Jad` summons
//   five, or **three** on waves 68 and 69 - so the Inferno's four Jads summon
//   5 + 3 + 3 + 3 = 14 between them.
// - `TzKal-Zuk` summons four `Jal-MejJak` below 240 hitpoints.
//
// ### The Zuk wave is a floor, and says so
//
// Zuk's room spawns a `Jal-Xil` and a `Jal-Zek` on a repeating 3:30 timer, and a
// `JalTok-Jad` once he is below 480. **How many sets appear depends on how long
// the fight takes, which is what this model is computing** - a genuine
// circularity, and the sort this project refuses rather than approximates. What
// is counted instead is the one guaranteed Jad and a single set, which is the
// *fastest* the wave can go. A slower map really does fight more of them, so the
// Inferno's figure here is a **ceiling on the speed**, not an expectation.
//
// ### Where the numbers come from, and which one is invented
//
// The schedule, the hitpoints, the split mechanics and the drop chances are all
// published. The kill times are this project's own, from `costing/dps_bridge.py`
// against the map's own gear - which is the whole point, and why a poorly
// equipped map should read hours where a well equipped one reads minutes.
//
// `PER_WAVE_SECONDS` is **invented**: the spawn delay, the walk to whatever
// spawned and the repositioning between waves are not published anywhere this
// project could find, and one constant across sixty-nine waves is a stand-in for
// sixty-nine unknowns. Every figure this module produces from the sequencer is
// therefore a `GUESS`, by the rule that one invented factor makes the product
// invented.
//
// `RUN_SECONDS` is worse than invented and is labelled so: it is a **maintainer's
// own figure**, not a publication. The Inferno's 45-60 minutes at best-in-slot,
// ~30 for a world record and two hours on bad gear, and the caves' 30-45, come
// from someone who has done them. `item_seconds` spends the band's midpoint
// because the goal walk runs before any DPS-derived rate exists - the same
// compromise `raids.item_seconds` documents, and the same honest fix: price
// goals after the enrichment rather than fudge a multiplier here.
//
// **`run`/`answer` are the sequencer - a real per-map figure - and until
// `costing/inputs.py`'s `_tzhaar_run_seconds` they had no caller at all.**
// `instanced.kill_seconds` reached only the *function* `run_seconds` below,
// whose own name this paragraph used to conflate with the sequencer's: it is
// the flat band plus a hand override, nothing gear-sensitive, and every map
// read the identical 45-60 minutes regardless of what it could actually kill
// with. `_tzhaar_run_seconds` closes that: it calls `run` with a real
// `dps_bridge.tzhaar_kill_seconds`, floors the result at `RUN_SECONDS` (an
// invented `UPTIME` makes the sequencer's own answer a ceiling, not a
// promise), and writes it into `Heuristics.run_seconds` - the very dict
// `overrides` below reads - so a real map's pace reaches `run_seconds`
// without needing a hand-set correction to get there. `tests/test_dps_bridge.py`
// and `tests/test_costing_inputs.py` cover the sequencer and the wiring
// respectively; nothing in this file's own suite ever compared the two,
// which is what let the claim above stand unchecked as long as it did.
//
// Pure: a kill-time lookup handed in, like every other encounter module.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::tzhaar {
namespace {

struct RunBand {
  double fast, usual, slow;
};
// Seconds for one run: at a world-record pace, at best-in-slot, and on gear
// that can barely do it. The middle one is what is spent.
const Lut<RunBand> kRunBand{
    {kInferno, {30 * 60.0, 52.5 * 60.0, 120 * 60.0}},
    {kFightCaves, {30 * 60.0, 37.5 * 60.0, 75 * 60.0}},
};

const Lut<double> kRunSeconds{{kInferno, kRunBand.find(intern(kInferno))->usual},
                              {kFightCaves, kRunBand.find(intern(kFightCaves))->usual}};

// Waves per run, as the wiki states them: 63 and 69.
const Lut<int> kWaves = {{kFightCaves, 63}, {kInferno, 69}};
// What the **wave tables** give, as `osrs-dps` keys, with the two published
// split mechanics folded in. Totals rather than a per-wave breakdown - see
// the module docstring.
//
// **Kept apart from `ZUK_ROOM` on purpose.** Folding Zuk's own spawns in here
// put a 35th `Jal-Xil` among the wave counts and broke the one claim this
// module is built on - that the two schedules' five tiers are identical.
// `tests/test_costing_tzhaar.py` caught it, and the split is what keeps the
// published half checkable against the wiki.
const Lut<Lut<int>> kWaveRoster = {
  {kFightCaves, {
      {"Tz-Kih", 48},
      {"Tz-Kek#Level 45", 40},
      // Two per level-45 killed.
      {"Tz-Kek#Level 22", 80},
      {"Tok-Xil#Standard", 36},
      {"Yt-MejKot#Standard", 34},
      {"Ket-Zek#Standard", 33},
      {"TzTok-Jad", 1},
      // Jad's four healers, at half health.
      {"Yt-HurKot#Level 108", 4},
  }},
  {kInferno, {
      {"Jal-Nib", 210},
      {"Jal-MejRah", 48},
      {"Jal-Ak", 40},
      // Three per blob, one per attack style.
      {"Jal-AkRek-Xil", 40},
      {"Jal-AkRek-Mej", 40},
      {"Jal-AkRek-Ket", 40},
      {"Jal-ImKot", 36},
      {"Jal-Xil", 34},
      {"Jal-Zek", 33},
      // Wave 67 is one, wave 68 is three.
      {"JalTok-Jad", 4},
      // 5 for wave 67's Jad, 3 each for wave 68's three.
      {"Yt-HurKot#Level 141", 14},
  }},
};
// Wave 69's own spawns, over and above the wave table. **A floor, not an
// expectation** - see the module docstring: the `Jal-Xil`/`Jal-Zek` set
// repeats on a 3:30 timer, so a slower map fights more of them, and how many
// depends on the answer being computed.
const Lut<int> kZukRoom = {
  {"TzKal-Zuk#Normal", 1},
  // Four, below 240 hitpoints.
  {"Jal-MejJak", 4},
  // One guaranteed below 480, and its three healers.
  {"JalTok-Jad", 1},
  {"Yt-HurKot#Level 141", 3},
  // A single set, which is the fastest the wave can go.
  {"Jal-Xil", 1},
  {"Jal-Zek", 1},
};
// The five tiers in the order each run introduces them. **The counts match
// across the two and the roles do not**: the caves' third monster is a ranger
// and the Inferno's is a meleer.
const Lut<std::vector<const char*>> kTiers = {
  {kFightCaves, {"Tz-Kih", "Tz-Kek#Level 45", "Tok-Xil#Standard", "Yt-MejKot#Standard", "Ket-Zek#Standard"}},
  {kInferno, {"Jal-MejRah", "Jal-Ak", "Jal-ImKot", "Jal-Xil", "Jal-Zek"}},
};
// Spawn delay, approach and repositioning, per wave. **Invented** - nothing
// publishes it, and one number stands for sixty-nine unknowns. Its size is
// chosen to be small beside the fighting rather than fitted to a total: a
// wave spawns, the spawns walk to the player, the player moves.
constexpr double kPerWaveSeconds = 9.0;
// Share of a run spent attacking. **Invented**, one number across the whole
// run, for `theatre.UPTIME`'s reason: nothing measures it, and five invented
// numbers would only look more precise. Lower than a raid's because a wave
// minigame spends real time waiting for spawns to become reachable.
constexpr double kUptime = 0.8;
// The cape each run awards, and the pet each has a chance at.
const Lut<const char*> kCape = {{kFightCaves, "Fire cape"}, {kInferno, "Infernal cape"}};
const Lut<const char*> kPet = {{kFightCaves, "Tzrek-jad"}, {kInferno, "Jal-nib-rek"}};

const Lut<double> kPetChance = {{kFightCaves, 1.0 / 200.0}, {kInferno, 1.0 / 100.0}};
// The bosses whose death is a completion.
const Lut<const char*> kFinalBoss = {{kFightCaves, "TzTok-Jad"}, {kInferno, "TzKal-Zuk"}};

// One completed run's chance at the pet: a roll at the end, and one more for
// handing the cape back in.
//
// `1 - (1 - p)^2` rather than `2p`: two independent rolls at the same
// chance, which is very nearly but not exactly twice as likely.
double pet_chance(std::string_view variant) { return 1.0 - std::pow(1.0 - *kPetChance.find(intern(variant)), 2); }

// Everything one completed run kills - the wave table plus, for the
// Inferno, Zuk's room.
OMap<int> roster(std::string_view variant) {
  OMap<int> found = *kWaveRoster.find(intern(variant));
  if (variant == kInferno)
    for (const auto& [target, count] : kZukRoom) found[target] += count;
  return found;
}

std::vector<Plan> plans(std::string_view variant) {
  std::vector<Plan> found;
  for (const auto& [target, count] : roster(variant)) found.push_back(fight(str(target), str(target).c_str(), count));
  found.push_back(puzzle("between waves", kPerWaveSeconds * *kWaves.find(intern(variant))));
  return found;
}

Mechanics mechanics(std::string_view variant) {
  Mechanics found;
  for (const auto& [target, _] : roster(variant)) found[target] = {.uptime = kUptime};
  return found;
}

// What entering `variant` costs before the first run of it: the Inferno asks
// for a fire cape, once.
double entry_seconds(std::string_view variant, const OMap<double>& overrides = {}) {
  return variant == kInferno ? run_seconds(kFightCaves, overrides) : 0.0;
}

// Which run `monster` ends, or `None`.
Sym variant_of_boss(std::string_view monster) {
  for (const auto& [variant, boss] : kFinalBoss)
    if (monster == boss) return variant;
  return kNoSym;
}

}  // namespace

// How long one completed `variant` takes, correction applied.
//
// **`RUN_SECONDS` is this project's own figure and nothing publishes a
// better one**, which is precisely why it is overridable: `overrides` is
// `Heuristics.run_seconds` - populated two ways now, not one.
// `costing/inputs.py`'s `_tzhaar_run_seconds` writes a real per-map figure
// from the sequencer (`run`) here first; the `runs` branch of
// `heuristics/overrides.json` or a map's own file, a hand correction,
// still wins over it (`priced_heuristics`' own merge order). A correction
// here - hand-set or computed - moves every answer that spends a run - the
// pet, the cape, the boss kill - at once, because they all come through
// here.
double run_seconds(std::string_view variant, const OMap<double>& overrides) {
  const double* got = overrides.find(intern(variant));
  return got != nullptr && *got > 0 ? *got : *kRunSeconds.find(intern(variant));
}

// Seconds for **one** kill of a run's final boss, or `None`.
//
// **A task wanting a kill is not cheaper than a task wanting the drop.**
// `costing/estimate.py` prices an ordinary kill goal at `1 / kills_per_hour`,
// which is right for something you can walk up to and wrong by three orders
// of magnitude for something guarded by sixty-eight waves: four Combat
// Achievements naming `TzKal-Zuk` came out at **0.05 hours** between them.
//
// The Inferno's figure carries a Fight Caves run, that being the published
// entry fee, so it is the honest cost of a first kill on a map holding
// neither cape.
//
// **Only the two final bosses are answered.** The rank-and-file are just as
// unreachable without a run, but the cheapest way to reach one is to fight
// up to its first wave - and the wave ordering is exactly what this module
// does not carry (see the module docstring). Refusing them is
// `None`; they keep whatever the kill-rate layer left, and a map that
// actually needs one should be the reason the ordering comes back.
std::optional<double> kill_seconds(std::string_view monster, const OMap<double>& overrides) {
  const Sym variant = variant_of_boss(monster);
  if (variant == kNoSym) return std::nullopt;
  return run_seconds(str(variant), overrides) + entry_seconds(str(variant), overrides);
}

// One completed run, or `None` if a monster cannot be priced.
std::optional<Encounter> run(std::string_view variant, const KillSeconds& kill_seconds) {
  return encounter::build(std::string(variant), plans(variant), kill_seconds, mechanics(variant));
}

// `variant` priced for `objective`, entry fee and all. The green log is the pet:
// a cape is one run, and everything else a run gives is not a log entry.
std::optional<encounter::Answer> answer(std::string_view variant, const KillSeconds& kill_seconds,
                                        const Objective& objective) {
  auto built = run(variant, kill_seconds);
  if (!built || objective.kind == encounter::kExperience) return std::nullopt;
  double entry = 0.0;
  if (variant == kInferno) {
    const auto caves = run(kFightCaves, kill_seconds);
    if (!caves) return std::nullopt;
    entry = caves->seconds();
  }
  double runs = encounter::expected_runs(pet_chance(variant));
  if (objective.kind == encounter::kUnique) {
    if (objective.item == *kCape.find(intern(variant))) runs = 1.0;
    else if (objective.item != *kPet.find(intern(variant))) return std::nullopt;
  }
  return encounter::Answer{std::string(variant), std::move(*built), runs, "drops", entry};
}

// `{item: seconds}` for the item walk: both capes and both pets. **The entry fee
// is paid once**, so a pet carries one caves run and not fifty.
OMap<double> item_seconds(const OMap<double>& overrides) {
  const double caves = run_seconds(kFightCaves, overrides), inferno = run_seconds(kInferno, overrides);
  const double entry = entry_seconds(kInferno, overrides);
  const auto named = [](const Lut<const char*>& table, const char* variant) {
    return intern(*table.find(intern(variant)));
  };
  OMap<double> found;
  found[named(kCape, kFightCaves)] = caves;
  found[named(kPet, kFightCaves)] = caves / pet_chance(kFightCaves);
  found[named(kCape, kInferno)] = entry + inferno;
  found[named(kPet, kInferno)] = entry + inferno / pet_chance(kInferno);
  return found;
}

// Which run hands `item` over, or `None`.
Sym activity_for(Sym item) {
  const std::string wanted = py::lower(str(item));
  for (const char* variant : {kFightCaves, kInferno})
    for (const auto* table : {&kCape, &kPet})
      if (wanted == py::lower(*table->find(intern(variant)))) return intern(variant);
  return kNoSym;
}

}  // namespace chunksim::costing::tzhaar
