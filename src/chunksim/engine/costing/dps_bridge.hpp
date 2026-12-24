// Pricing a kill with the DPS calculator instead of a money-making guide.
//
// `heuristics` gets its kills-per-hour from the OSRS wiki's money-making
// guides, which cover **225 of the export's 2,657 training methods** - most ways
// of killing a thing do not make money and so have no guide. Everything else
// falls back to a flat `DEFAULT_KPH`. This module computes the number instead,
// from the gear `bis` says the map can actually reach, using the `osrs-dps`
// library.
//
// **The dependency is optional and must stay optional.** Not for a licence
// reason any more - this project is GPL-3.0-or-later, the same as `osrs-dps` -
// but because `chunksim` has no required runtime dependencies at all and this
// would be the first. It is something a user installs deliberately (`pip install
// -e ../osrs-dps`). Every entry point here checks `DPS_AVAILABLE` and the
// estimator falls back to the scraped rates without it. Import this module freely - importing is safe when the library is
// absent; only calling is not.
//
// **Time-to-kill is not a kill cycle.** The library returns seconds of
// *fighting*; a kills-per-hour figure also carries banking and respawn, which is
// what the wiki's guides bake in and the calculator cannot know. That gap is
// `KillEstimate.overhead`, built from two measured parts rather than assumed -
// read it before quoting a rate.
//
// **How well it works, measured, and it is uneven.** Against the 81 monsters the
// wiki also rates, the median is 0.95 and 44 of 81 fall within a factor of two.
// The spread - mean absolute log ratio, which counts both directions - has come
// down from 0.91 to 0.81 as the mechanical costs went in. The halves still
// diverge, and knowing which half a number is in matters more than the median:
//
// - **Non-bosses land at 1.46**, i.e. this still reports them faster than the
//   wiki. Trash takes almost no damage, so the banking term is near zero and
//   respawn is zero by construction, leaving the tick costs to carry the whole
//   overhead. Walking any distance between spawns is not charged for.
// - **Bosses land at 0.71.** The gap is the gear: the wiki assumes a maximum
//   account with protection prayers and mid-fight style switching, and this map
//   fights with what `bis` could reach.
//
// Neither tail is silently wrong. The numbers are honest about the fight they
// describe, which is one without protection prayers and without walking time.
//
// **Item stats come from this project's own export, not the library's.** The
// library takes resolved stat blocks precisely so a caller with its own
// equipment data does not need a second copy joined by name. That keeps the
// numbers consistent with the gear `bis` picked - it would be incoherent to
// choose a whip using one stat table and price the kill with another. The cost
// is that where the export disagrees with the wiki, this follows the export:
// measured examples are the Occult necklace's magic attack (10 here, 12
// upstream) and its prayer bonus (3 here, 2 upstream). Neither moves a kill time
// much; both are the export's to fix.
//
// **Two conversions the export needs on the way in**, and the first is the one
// that bites:
//
// 1. `magic_damage` is a **display percentage** here and **tenths of a percent**
//    in the library, matching upstream's `magic_str`. Occult necklace is `5`
//    in the export and `50` upstream; Master wand `10` and `100`. Copying the
//    field straight through under-reports every magic hit tenfold, and it is the
//    one field where the otherwise field-for-field copy breaks.
// 2. `slot: "2h"` is the export's way of saying two-handed; the library carries
//    it as a separate `two_handed` flag beside an ordinary weapon slot.
//
// **Worn gear is a fraction of what decides a kill.** Prayers, potions, the
// spell being cast and defence draining are each worth more than an equipment
// upgrade, and a fight priced without them is not the fight anyone has - the
// map's BiS takes 6,789 seconds to kill Nex on bare gear. `Kit` carries all four
// and `assemble_kit` derives them from what the map reaches, so they are gated
// on availability like everything else rather than assumed. Passing no `Kit`
// gives the bare-gear number, which is a floor and not an estimate.
//
// **Magic needs a named spell or it does not work at all.** Without one the
// library has no max hit to compute and refuses the loadout, so before `Kit`
// existed the magic style silently priced *nothing* - `best_kill` caught the
// refusal and moved on. A style that contributes nothing looks exactly like a
// style that never wins, which is why this went unnoticed.
//
// **All three styles are always tried.** A monster's defences are wildly uneven
// and the right style is a property of the fight, not of the gear: Zulrah's
// magma form takes nothing whatever from melee.
//
// **What is still not supplied**, each of which makes the estimate
// *conservative* rather than wrong - a missing bonus lengthens the kill:
//
// - **Attack boosts.** The export's `boostItems` has no `Attack` table at all,
//   so a melee attack roll never boosts. See `_BOOSTED_SKILLS`.
// - **The Bandos godsword's drain.** See `_DRAIN_WEAPONS`.
// - **Weapon category.** The export has no `category` field, so the effects
//   keyed off one - `Polearm` reaching flying monsters, `Pickaxe` against
//   Guardians, `Salamander` bypassing some melee immunities - never fire.
// - **Prayer sustainability.** Prayers are applied for the whole fight however
//   long it runs, which nothing restores in the model.
//
// **Where the fight happens is part of the loadout.** The wilderness weapons are
// worth +50% damage, gated on being in the wilderness *and* on the weapon being
// charged - and the export expresses charge state as a name suffix where the
// library expresses it as `weapon_version`. Both gates were failing at once: the
// map's BiS had picked `Webweaver bow (u)` over the identically-statted
// `Webweaver bow`, whose name is the one the library's special case looks for.
// Fixing the pair took the Chaos Elemental from 149 to 78 seconds and the Chaos
// Fanatic from 110 to 56. See `_WILDERNESS_WEAPONS` and `wilderness_monsters`.
//
// **Group bosses are refused, not priced.** A solo kill time for team content is
// not a number worth having, and the wiki's rate for one describes a team rather
// than a player. See `GROUP_BOSSES`.
//
// **Slayer's holes are the other thing this fills.** `slayer` folds a task it
// has no data for back in at a flat 7,000 XP an hour, deliberately poor so a
// master full of gaps looks slow rather than quietly fast. `price_slayer_tasks`
// computes those, **and now every other task too**: the sheet's rates are real
// observations of the *best* method, and the best method for a stackable task is
// chinning or bursting, which wants a box trap or Desert Treasure I. On a map
// without them that number describes an activity the player cannot perform. The
// three reachable masters land at Krystilia 18,609 against the sheet's 50,126,
// Vannaka 16,939 against 32,044, and Mazchna 14,780 against 14,569 - the last
// barely moving, its list holding one multi-target row against Krystilia's seven.
//
// Read `price_slayer_tasks` on why the XP comes from hitpoints, on why the
// monster is chosen by XP an hour rather than by speed, and on why a master's
// rate can *fall* when a guess is replaced by a number.
//
// **Quote a master only after gating on its NPC.** `master_rates` takes
// `reachable_masters` and defaults it to `None`, meaning "do not filter", which
// is right for fixtures and wrong for every real map - this one holds three of
// the ten masters, so an ungated table puts Konar at the top of a list of
// masters the player cannot walk up to. `price_slayer_tasks` takes the same set
// for the same reason: pricing a master's list is wasted work if nobody can be
// assigned from it.
//
// The tasks that are not priced are the ones whose monsters this map cannot
// reach, and they are now counted as *skips* rather than as unpriced work - a
// task you are handed and must cancel, which is what `slayer` always meant by
// the word. That fell out of `slayer.task_monsters` reading the export's own
// task-to-monster list, which gives its reachability test something to test.
#pragma once
#include <map>

#include "costing/fightscripts.hpp"
#include "costing/levels.hpp"
#include "derive/pipeline.hpp"

namespace chunksim::costing::dps_bridge {

// Whether this build has the calculator in it.
extern const bool kAvailable;

struct Unavailable : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// The linked `osrs-dps`' version, empty without it. An estimate computed with the
// calculator and one computed without are different numbers, and nothing else on
// `chunksim show` would say so.
std::string library_version();

// How much of a map the calculator actually answered for.
struct Coverage {
  int monsters = 0, offered = 0, slayer_tasks = 0;
  std::vector<std::string> styles;  // sorted
  int pinned = 0;
  // Whether the calculator contributed anything at all.
  bool priced_anything() const { return monsters != 0 || slayer_tasks != 0; }
};

// The calculator's monsters, with the export's `Name#version` keys grouped.
// Built once for a run and read by every thread of it.
struct Index;
std::shared_ptr<const Index> load_index();

// One priced target, for a style.
//
// **Damage an hour, never kills**: experience is paid per point of damage, so the
// quickest kill on a map is routinely its worst training.
struct CombatRate {
  Sym monster = kNoSym;
  double damage_per_hour = 0;  // `kills_per_hour * hitpoints * xp_multiplier`
  double kills_per_hour = 0;   // after the spawn's own cap
  double hitpoints = 0, xp_multiplier = 1.0;
  Sym match = kNoSym;          // as `KillEstimate::match`
};

// What one state's fights came to, for the next to start from. **A fight
// depends on the kit and the monster and on nothing else about the map**, so a
// roll that changes neither has nothing to fight again.
struct Fights;

// Runs `work(0)` to `work(count - 1)` on whatever threads the caller has to
// lend, returning when all are done. Unset is one after another.
using Spread = std::function<void(std::size_t, const std::function<void(std::size_t)>&)>;

// One state's kit, ready to be asked what it kills and how fast.
class Session {
 public:
  Session(const ChunkInfo& info, const Derived& derived, const SkillLevels& levels, const Index& index,
          std::shared_ptr<const Fights> previous = {}, Spread spread = {});
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // Lays kill rates and slayer tasks onto `heuristics`, less what is pinned.
  Coverage enrich(Heuristics& heuristics, const std::unordered_set<Sym>& pinned_monsters,
                  const OMap<std::unordered_set<Sym>>& pinned_slayer);
  // The best experience target in each style, in the order `monsters` finds one.
  OMap<CombatRate> price_combat(const std::vector<Sym>& monsters, const OMap<MonsterStats>& stats,
                                const OMap<double>& caps);
  // Damage an hour against `monster` at every level of `skill`.
  std::map<int, double> combat_curve(Sym monster, Sym style, Sym skill, std::optional<double> cap, double multiplier);
  // Seconds a run of each instanced place takes, never below what is published.
  OMap<double> run_seconds();
  // Everything above, for the next state.
  std::shared_ptr<const Fights> fights() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace chunksim::costing::dps_bridge
