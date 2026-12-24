// Larran's small and big chests: what a key really costs.
//
// Same shape of gap `costing/keyed_chests.py` already closed for Bryophyta's
// and Obor's lairs - both chests are `skillItems.Nonskill` activities
// (`Larran's small chest`/`Larran's big chest`) the item walk reaches directly
// whenever something inside wants pricing, reading the chest as an ordinary
// monster-shaped source and asking `Heuristics.kills_per_hour` how often it
// opens. Neither chest has a stat block, so that call fell to
// `DEFAULT_KPH["regular"]`, 150/hr, and every item inside - an uncut ruby, a
// rune platebody, a dragon arrowtip - priced as though the chest opened on
// demand.
//
// **The key is the whole cost, and there is exactly one way to earn one:
// "Wilderness Slayer tasks from Krystilia"** (the wiki's own words). So unlike
// `keyed_chests`' fixed per-monster fraction (Bryophyta drops a Mossy key at a
// flat 1/16), a Larran's key's rate is Krystilia's *entire* weighted task
// table, run through the wiki's own published formula
// (`https://oldschool.runescape.wiki/w/Larran%27s_key`, fetched 2026-08-27):
//
//     P(L) = 1 / (floor(0.3 * (80-L)^2) + 100)   for 0 < L <= 80
//     P(L) = 1 / (floor(-5/27 * L) + 115)        for 80 < L <= 350
//     P(L) = 1/50                                for L > 350
//
// where `L` is the killed monster's combat level - `key_drop_chance` below,
// checked against the page's own worked points: level 1 reads 1/1972, level 80
// and 81 both read 1/100 (the two pieces agree exactly at the seam), and level
// 350 reads 1/50. **Two modifiers the page states, both applied**: a monster
// "that requires a certain Slayer level to kill" - `chunk_info.slayer_monsters`
// is exactly that list - drops a key 20% more often, checked against a widely
// quoted community figure this validates rather than invents: an abyssal demon
// (level 124, Slayer-gated) computes to 1/92 unmodified and 1/76.6 with the
// bonus, matching "roughly 1 in 76" without either figure being fed in by
// hand. And "superior slayer monsters... will always drop a key on death" is
// folded in as a flat addition of `slayer.superior_spawns_per_hour` - already
// computed for the shared superior-drop-table pricing, and exactly the rate of
// "an extra guaranteed key" this wants.
//
// **What is deliberately not modelled: the Wilderness Slayer Cave's further
// 15%.** The bonus is about *where* a kill happens, not which monster it is,
// and nothing this project reads says which of a task's several fighting spots
// counts as that specific sub-area - `task_monsters` already collapses Konar's
// "category - place" naming for the opposite reason (the monster is the same
// wherever it stands). Modelling this would mean guessing which location a
// player chooses, which is exactly the shape of invented factor
// `costing/__init__.py`'s ordering warns against. Its omission makes this an
// **underestimate** of the true rate, stated here rather than hidden.
//
// **Which monster's combat level, per task.** A task can cover several
// monsters (`Dwarves` names eight), and nothing states how kills split between
// them. Where `slayer.best_modelled_candidate` names the one monster this
// map's own kill rate is actually computed from, its combat level is used
// alone - the same monster the rate already represents. Failing that (the
// ordinary case: most tasks have no `dps_bridge` simulation at all), every
// reachable candidate's chance is averaged equally, for want of a real
// kill-share to weight by.
//
// A monster the wiki's `infobox_monster` scrape carries no combat level for
// (`MonsterStats.combat_level == 0.0`) contributes nothing to its task's
// average rather than a guessed level - understating the true rate again, in
// the same direction as the cave omission, never overstating it.
//
// **Independent of the `dps` extra, unlike `keyed_chests`.** That module is
// wired through `dps_bridge._apply_gated_bosses` because its one candidate
// monster's kill time has to come from the fully DPS-resolved rate table this
// pipeline stage happens to hold. Krystilia's own economy
// (`slayer.master_rates`) needs no such thing - `slayer.task_kills_per_hour`
// already falls back to the spreadsheet's own figure with no simulation at
// all - so this is wired directly in `estimate.py`'s own builder instead,
// where a `MasterRate` for Krystilia is already in hand, and prices a chest
// whether or not `osrs-dps` is installed.
//
// Pure arithmetic; the caller supplies the master's rate and every lookup.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::larran {
namespace {

// Upstream's own names for the two chests - `skillItems.Nonskill` keys and
// `Heuristics.monsters` keys alike.
constexpr const char* kSmallChest = "Larran's small chest";
constexpr const char* kBigChest = "Larran's big chest";
// One click to use a key once it is in hand - mirrors, rather than imports,
// `keyed_chests.OPEN_SECONDS` (itself a mirror of
// `costing.estimate.DEFAULT_ACTION_SECONDS`): four game ticks, the same
// stand-in every module in this layer spends for "an action nothing states
// a pace for".
constexpr double kOpenSeconds = 4 * 0.6;
// The formula's own seam, in combat levels.
constexpr double kLowCutoff = 80.0;
constexpr double kHighCutoff = 350.0;
// The Slayer-requirement bonus - "the drop chance is increased by 20%".
constexpr double kSlayerMonsterBonus = 1.20;

// The wiki's own piecewise formula, before either modifier.
//
// `combat_level <= 0` is "unknown", not "level zero", and returns `0.0` -
// a caller must treat that as a missing figure rather than an impossible
// monster.
double key_drop_chance(double combat_level) {
  if (combat_level <= 0) return 0.0;
  double denominator = 0;
  if (combat_level <= kLowCutoff)
    denominator = std::floor(0.3 * std::pow(kLowCutoff - combat_level, 2)) + 100;
  else if (combat_level <= kHighCutoff)
    denominator = std::floor(-5.0 / 27.0 * combat_level) + 115;
  else
    return 1.0 / 50.0;
  return denominator > 0 ? 1.0 / denominator : 0.0;
}

// One key's worth of slaying, plus opening the chest with it - nothing where
// nothing prices a key at all.
std::optional<double> effective_seconds(double rate_per_hour) {
  if (rate_per_hour <= 0) return std::nullopt;
  return 3600.0 / rate_per_hour + kOpenSeconds;
}

// Whether `monster` is one the wiki means by "requires a certain Slayer level
// to kill": `slayer_monsters`'s own membership, keyed by a bare name or by
// `name#variant`.
bool requires_slayer_level(const ChunkInfo& info, std::string_view monster) {
  return std::ranges::any_of(info.slayer_monsters(), [&](const auto& entry) {
    const std::string_view key = str(entry.first);
    return py::strip(key.substr(0, key.find('#'))) == monster;
  });
}

// One kill's key chance for `monster`, or nothing where the wiki states no
// combat level for it at all.
std::optional<double> monster_key_chance(const ChunkInfo& info, const Heuristics& heuristics, Sym monster,
                                         const KeyChance& chance_at) {
  const MonsterStats* stats = heuristics.monster_stats.find(monster);
  if (stats == nullptr || stats->combat_level <= 0) return std::nullopt;
  const double chance = chance_at(stats->combat_level);
  return requires_slayer_level(info, str(monster)) ? chance * kSlayerMonsterBonus : chance;
}

}  // namespace

// Expected Larran's keys per hour slaying for `master`.
//
// Shaped exactly like `slayer.superior_rolls_per_hour`: a weight-share
// average over every assignable task, divided by the master's own average
// assignment length so a long task's kills count for longer than a short
// one's. The guaranteed key off a superior spawn is a flat addition on top
// - see the module docstring on why it is not folded into the per-kill
// average instead.
double keys_per_hour(const slayer::MasterRate& master, const ChunkInfo& info, const Heuristics& heuristics,
                     const SourceTable& reachable_monsters, const KeyChance& chance_at) {
  if (master.average_hours() <= 0) return 0.0;
  const auto task_chance = [&](Sym task) {
    std::vector<Sym> names;
    for (const Sym monster : slayer::task_monsters(info, task))
      if (reachable_monsters.contains(monster)) names.push_back(monster);
    if (names.empty()) return 0.0;
    std::ranges::sort(names, {}, [](Sym name) -> const std::string& { return str(name); });
    if (const auto modelled = slayer::best_modelled_candidate(info, heuristics, task, reachable_monsters))
      names = {modelled->first};
    std::vector<double> chances;
    for (const Sym name : names)
      if (const auto chance = monster_key_chance(info, heuristics, name, chance_at)) chances.push_back(*chance);
    return chances.empty() ? 0.0 : py::sum(chances) / static_cast<double>(chances.size());
  };
  std::vector<double> weights;
  for (const slayer::TaskRate& task : master.tasks) weights.push_back(task.weight);
  const double total_weight = py::sum(weights);
  if (total_weight <= 0) return 0.0;
  double per_assignment = 0.0;
  for (const slayer::TaskRate& task : master.tasks)
    if (const double chance = task_chance(task.task); chance > 0)
      per_assignment += task.weight / total_weight * task.mean_count * chance;
  return per_assignment / master.average_hours() + slayer::superior_spawns_per_hour(master, info, heuristics);
}

void price(Heuristics& heuristics, const slayer::MasterRate* master, const ChunkInfo& info,
           const SourceTable& reachable_monsters) {
  if (master == nullptr) return;
  const auto total = effective_seconds(keys_per_hour(*master, info, heuristics, reachable_monsters, key_drop_chance));
  const double value = total ? 3600.0 / *total : 0.0;
  const Rate rate{value, intern("derived:Larran's key"), intern("keyed")};
  heuristics.monsters[intern(kSmallChest)] = rate;
  heuristics.monsters[intern(kBigChest)] = rate;
}

}  // namespace chunksim::costing::larran
