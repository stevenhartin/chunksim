// The hand-correctable numbers behind `chunksim estimate`, and how they merge.
//
// Everything here is a **guess**, and the module is built around that admission.
// The export has no durations, no rates and no XP figures of any kind, so every
// number the estimator spends comes from the wiki, a community spreadsheet, or a
// default sitting in this file - and any of them can be wrong for a given
// player. `experience.py` is deliberately *not* part of this: the XP curve is
// the game's own arithmetic and must not be overridable, or no estimate could
// ever be checked.
//
// **Two layers, and overrides always win.**
//
//     defaults (this module)  <  scraped (cache/wiki_rates.json)  <  overrides
//                                                                 (heuristics/)
//
// The scrape is a cache blob: refetchable, gitignored, regenerated wholesale by
// `chunksim heuristics`. The overrides file is checked in, sparse, and hand-written,
// so a correction is diffable, survives a re-scrape, and travels with the repo.
// `disagreements()` reports where a fresh scrape has moved away from a value
// someone pinned by hand - the one thing a silent merge would hide.
//
// **On coverage, honestly.** The money-making guides are about money, and most
// ways of training a skill do not make any, so they have no guide at all.
// Measured against the real export: 1,015 of 1,111 guides carry a `kph`, and they
// join to **225 of the 2,657** `Primary: true` training methods and **93 of the
// 872** monsters with drops. Quests are the exception and come out complete,
// 209 of 209.
//
// **They are no longer the only source, which is the point of the layers above.**
// `remote/skill_tables.py` adds 85 Agility and Thieving methods from the wiki's
// own tables, `costing/recipe_rates.py` computes a rate for anything the recipe
// data reaches, and `costing/combat_xp.py` derives the five combat skills from
// damage. On the benchmark map that is **943 of 1,323 reachable methods priced,
// 71%**, against the 310 this file's own two layers manage.
//
// That monster count is 91 rather than 106 because **a `kph` is only a kill rate
// when its guide says so**. `Mmgtable` counts whatever its guide is about, so
// joining every guide to a monster name had `Grinding unicorn horns` pricing a
// `Unicorn` at 9,000 an hour. `MmgRates.counts_kills` is the gate; the training
// path deliberately keeps using every guide, since XP per hour is exactly what
// the non-kill ones measure. Everything unjoined gets a default, which is why
// `DEFAULT_XP_PER_HOUR` is deliberately *low* - an un-joined method should look
// slow and obvious rather than fast and invisible, so the entries worth an
// afternoon of hand-correction are the ones dominating the total. The generated
// config lists every quest, monster and training method regardless, so there is
// always a line to correct.
//
// **Joins record how they were made**, and there are only two ways. `exact`
// means the identity-bearing words are the same set - which covers `Jellies`
// against `Jelly` and `Killing General Graardor` against `General Graardor`,
// since plurals and filler words carry no identity. `contained` means every
// word of the task name appears in a longer activity name, as `Agility Pyramid`
// does inside `Climbing the Agility Pyramid`. Writing the provenance next to the
// number is what makes a wrong join findable in a 3,700-entry file instead of
// buried inside one total.
//
// Plurals get `stems`, which generates *every* singular a word might be rather
// than applying one rule. English does not have one rule - `jellies`/`jelly`,
// `axes`/`axe`, `zombies`/`zombie` - and a single rule silently loses whichever
// words it does not fit. `rstrip("s")` read `Jellies` as `jellie`, never matched
// the spreadsheet's `Jelly`, and the task reported as having no kill-rate data
// while the row sat there.
//
// **There is no fuzzy tier, and that was a measurement rather than a taste.**
// An edit-distance fallback (`search.rank`) lifted monster coverage from 105 to
// 179 - and 116 of those 179 were fuzzy matches including `Albatross` to
// `Barrows` and `Air elemental` to `Chaos Elemental`. Those are worse than no
// answer: a default announces itself as a default, while a wrong join reads as
// evidence and will be believed. The lower number is the honest one.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "model/chunkinfo.hpp"

namespace chunksim::costing {

inline constexpr double kDefaultQuestHours = 2.0;
// Four ticks: an ordinary skilling action, until a guide or a recipe says better.
inline constexpr double kDefaultActionSeconds = 4 * 0.6;
inline constexpr double kDefaultXpPerHour = 1000.0;
inline constexpr double kDefaultSkipCost = 30.0;
inline constexpr double kTasksBeforePoints = 5.0;
inline constexpr double kMultiTargetKph = 1000.0;
inline constexpr double kDefaultSlayerXpPerHour = 7000.0;
inline constexpr double kDefaultSuperiorSpawnRate = 1.0 / 200;
// Rates a guide states for a whole minigame, its materials included.
inline constexpr const char* kGotrSource = "wiki:gotr";
inline constexpr const char* kTitheSource = "wiki:tithe";

struct Rate {
  double value = 0;
  Sym source = intern("default");
  Sym match = intern("default");
};
struct ComputedMethod {
  Sym method = kNoSym;
  double xp_per_hour = 0;
  std::optional<int> level;
  Sym match = intern("computed");
  std::string knob;
};
using Methods = OMap<std::vector<ComputedMethod>>;  // by skill
struct QuestRate {
  double hours = kDefaultQuestHours;
  Sym length = intern(""), difficulty = intern(""), source = intern("default");
};
struct SlayerTask {
  double mean_count = 0, xp_per_kill = 0, kills_per_hour = 0;
  Sym source = intern("default");
  double extended_count = 0;
  bool extended = false;
  double count() const { return extended && extended_count > 0 ? extended_count : mean_count; }
  bool is_multi_target() const { return kills_per_hour >= kMultiTargetKph; }
};
struct Superior {
  Sym name, base;
  double spawn_rate;
};
struct MaterialCost {
  double experience = 0;
  OMap<double> items;
  Sym kind = intern("");
  std::optional<double> ticks;
};
struct ShopPrice {
  double price = 0;
  Sym currency = intern("");
  std::optional<double> stock, restock_seconds;
};
struct MonsterStats {
  Sym name = kNoSym;
  double hitpoints = 0, experience_bonus = 0, combat_level = 0;
  double xp_multiplier() const { return 1.0 + experience_bonus / 100.0; }
};
struct AttackSpell {
  Sym name = kNoSym;
  int level = 1;
  double experience = 0;
  Sym spellbook = kNoSym;
};
struct Bone {
  Sym name = kNoSym;
  double experience = 0;
  int level = 1;
};
struct Altar {
  Sym name = kNoSym;
  double base = 1, lit = 1;
};
struct Crop {
  Sym name = kNoSym, patch = kNoSym;
  int level = 1;
  double experience = 0, plant_experience = 0;
  Sym seed = kNoSym;
  double seeds_per_patch = 1;
};
struct Pickpocket {
  int level = 1;
  double experience = 0, low = 0, high = 0;
};

const OMap<double>& rarity_probability();
const OMap<double>& default_currency_per_hour();

struct Heuristics {
  OMap<QuestRate> quests;
  OMap<Rate> monsters;
  OMap<Superior> superiors;
  OMap<OMap<Rate>> training;  // task -> skill
  std::unordered_set<Sym> pinned;
  OMap<OMap<SlayerTask>> slayer;
  OMap<OMap<double>> wait_hours;
  OMap<double> rarities = rarity_probability();
  OMap<double> master_points, master_skip_costs;
  std::unordered_set<Sym> boss_monsters, slayer_monsters;
  OMap<MonsterStats> monster_stats;
  std::vector<AttackSpell> spells;
  OMap<MaterialCost> spell_costs;
  OMap<Rate> combat;
  Methods computed;
  OMap<double> material_seconds_per_xp;
  std::vector<Bone> bones;
  std::vector<Altar> altars;
  std::vector<Crop> crops;
  OMap<double> farming_schedule;
  OMap<OMap<ShopPrice>> shop_prices;
  OMap<double> action_seconds, run_seconds, harvest_yield, material_xp_per_xp;
  std::vector<std::pair<int, double>> gotr;  // level -> rate
  OMap<double> burning;
  OMap<Pickpocket> pickpockets;
  OMap<ShopPrice> conversion_fees;
  OMap<double> currency_per_hour = default_currency_per_hour();
  OMap<double> combat_damage;
  OMap<Sym> unroutable, refused;

  QuestRate quest_hours(Sym quest) const;
  Rate kills_per_hour(Sym monster) const;
  std::optional<double> shop_seconds(Sym shop, Sym item) const;
  std::optional<double> currency_rate(Sym currency, Sym shop = kNoSym) const;
  double conversion_seconds(Sym item) const;  // infinite when nothing earns the fee
  Rate xp_per_hour(Sym task, Sym skill) const;
  double slayer_points(Sym master) const;
  double slayer_skip_cost(Sym master) const;
  std::optional<double> rarity(std::string_view word) const;
};

// The average multiple of a task's points the streak bonuses are worth.
double streak_factor();
double streak_factor(const std::map<int, double>& bonuses);  // task interval -> multiple
// What a task is about: the marked span, or all of it.
std::string activity_name(std::string_view task);

// `overrides` laid over `scraped`, branch by branch. New dicts live in `arena`.
const Dict* merge(const Dict& scraped, const Dict& overrides, Arena& arena);
Heuristics load(const Dict& config, std::unordered_set<Sym> boss_monsters = {},
                std::unordered_set<Sym> slayer_monsters = {});

}  // namespace chunksim::costing
