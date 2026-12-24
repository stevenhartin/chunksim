// How long the outstanding work would take, in the roughest useful terms.
//
// Five buckets - quests, boss drops, monster drops, activity unlocks and
// skilling, the set `BUCKETS` names. Every number spent here comes from
// `heuristics.py` and is a guess;
// the only exact arithmetic is `experience.py`'s XP curve. Read both before
// quoting a total.
//
// **Scope is the active set, not everything valid.** One goal per skill
// (`active_tasks.py`'s winner), the outstanding BiS picks, and the valid
// uncompleted Diary/Quest/Extra tasks - about a hundred things rather than the
// ~2,700 valid ones. "How long to finish this chunk" is a question about what
// you are actually working towards; the superseded tiers below each winner are
// not work you will ever do.
//
// **The item is the unit of work, not the task.** Tasks overlap heavily: an
// abyssal whip answers a BiS pick, a Slayer collection-log entry *and* the
// Abyssal Sire's own log entry, and you obtain one whip. Costing per task
// charged for it three times - 1,035 of the real map's hours were that
// duplication, across seven items. `ItemEstimate` therefore keys on the item and
// carries the tasks it satisfies alongside. Quests are the exception and stay
// per-task, a quest not being something you can get twice over.
//
// **Items from one source are earned in parallel, and the total says so.**
// Killing abyssal demons for a dagger at 1/32,000 hands you the head at 1/6,000
// long before you finish, so the pair costs the dagger's 533 hours and not their
// 633. Every `ItemEstimate` therefore records the `source` it comes off, and
// `EstimateResult.buckets` takes the **longest** item per source rather than the
// sum - a superior counting as its base monster, since that is what you are
// actually killing. This was the estimate's largest single overstatement:
// correcting it took the real map from 10,673 hours to 3,849. The per-item hours
// are untouched and still printed, because "how long for this one thing" and
// "how long for all of it" are different questions.
//
// **A leaf item's display groups under the task that wants it, not under its
// own recipe.** `source` is "what you kill or do for it", and for a real drop
// that is a monster or a minigame - a fine display heading. For a made or
// bought item it is `make:Craft a coif` or `shop:General Store`: true, but a
// one-off name that never groups with anything, so a Diary/CA task needing
// several such items showed as that many disconnected headings instead of one.
// `ItemEstimate.group` (set by `_leaf_group`, off `_leaf_task_groups`'
// task-name -> `other_tasks` group-name index) is the fix: a leaf item's
// display key becomes its Diary/CA/Extra group when it has a real task behind
// it, so `Coif` reads as a line under `Varrock Diary - Medium` rather than as
// its own heading. `EstimateResult.buckets`/`by_source` clamp on the same key
// (`_group_key`), so the displayed grouping and the totalled hours can never
// disagree about what counts as one thing. A group's heading is `_group_total`'s
// **max within a source, summed across sources**: items sharing one real
// `source` are earned in parallel and max (unchanged from before `group`
// existed - `test_items_from_different_sources_still_add_up` already pins that
// distinct sources add, and a shared `group` must not silently turn that into
// a clamp), and a Diary/CA cluster can hold both at once if two of its leaf
// items happen to route through the same shop or recipe.
//
// **The item walk.** A task needs items; an item has routes (`search.py`'s
// `WorldIndex`, the whole-world index of all five); a route has a rate. The
// cheapest route wins and its cost is `(1 / p) / kills_per_hour`. Rates come
// from `drops`/`skillItems` and are parsed by `rates.parse_ratio`, falling back
// to `Heuristics.rarity` for the ~1,200 entries the export words rather than
// numbers (`Always`, `Common`, ...). Drop tables compose multiplicatively, the
// same expansion `sources.py` does for the unlocked case.
//
// **Three gates stand between a drop and its price, and skipping any of them
// prices a game nobody is playing.**
//
// 1. *The provider has to be reachable.* `WorldIndex` spans the whole world,
//    so without a check the walk costs every drop in OSRS. `SourceIndex`'s
//    monsters, objects *and* NPCs are the answer - all placed in an unlocked
//    chunk and past their `taskUnlocks` gates. `Colossal Hydra` is what taught
//    the check: a `skillItems.Slayer` activity with 43 drops and no chunk
//    anywhere, priced as though you could go and fight one. `Larran's big
//    chest` taught the breadth of it: a `skillItems` activity is only
//    *usually* a monster, and a monsters-only gate refused its 34 drops.
// 2. *A task-gated monster has to be assigned.* `taskUnlocks['Monsters']` names
//    a `<X> task` Nonskill requirement per location - Grotesque Guardians want
//    a gargoyle task - and being sent one costs far more than the fighting
//    does. `task_gated_monsters` reads them; `_task_hours` prices the wait. If
//    no reachable master can assign it, the route has **no** price rather than
//    a free one.
// 3. *The master has to be reachable too.* That gate lives in `slayer.py`, and
//    its absence had this module quoting Duradel on a map holding none of him.
//
// **Superiors are the exception that proves the first gate.** A superior slayer
// monster is never in a chunk - it replaces a normal counterpart on death, on
// task, at 1/200 - so gate 1 correctly refuses it and `_superior_hours` then
// prices it through its base monster, which carries gates 2 and 3 itself.
//
// **The four items superiors *share* are priced differently again.** Imbued
// heart, eternal gem and the two battlestaves sit on `SuperiorDropTable+`,
// which every superior rolls, so they are one source and not thirty-one: you
// never hunt a particular superior, you take a master's assignments and price
// whatever turns up. `slayer.superior_rolls_per_hour` aggregates the rate over
// everything that master can send you to - Krystilia's abyssal demons, jellies
// and nechryaels feeding one pool - and does it **per master**, because you
// serve one at a time and combining two would describe nobody's game. A
// superior's *own* drops stay attributed to its base monster.
//
// **A `make:` route inherits its material's source when that material *is*
// the cost.** `Imbue a ~|granite ring|~ at Dom Onion's Reward Shop` needs
// nothing beyond a `Granite ring` and a shop trip, so pricing it under its own
// `make:Imbue a granite ring...` heading hid it from the same-source clamp
// above: the ring priced once under `Grotesque Guardians` and the imbue priced
// the same hours again under a one-off heading, on `fray` doubling a chunk of
// the estimate that was never two grinds. `_route_hours` now checks whether one
// required material accounts for `_DOMINANT_MATERIAL_SHARE` (99%) of the
// route's own cost and, when it does, stamps the route with that material's
// source instead - so the imbue folds into `Grotesque Guardians`' own group and
// clamps against it like any other drop would. **Deliberately narrow**: a
// recipe drawing from two different real sources stays summed (you cannot
// grind two bosses at once, so that time is genuinely sequential), and a
// `make:` chain - a bar smelted before being smithed - never qualifies as the
// "material," because propagating through an intermediate would misattribute a
// further processing step's own time to whatever fed it.
//
// **Where the time goes, and what was tried.** Pricing every reachable
// method's materials was 60.6s on the reference map and is 0.6s, entirely from three
// caches that live on the `_Walk` or the `material_seconds` closure and die
// with the call: `reachable_lower` and `skill_tables`, which were rebuilt per
// *route*, and `_drop_rates`, whose answers do not depend on the quantity being
// priced though the walk asks once per quantity - 134,451 calls for 3,661
// distinct questions, one pair asked 754 times.
//
// What is *not* done, having been measured: skipping a route whose cheapest
// possible cost already exceeds the best found so far. It is sound - every
// class has an admissible bound, `1/kills_per_hour` for a kill and
// `action_seconds` for a `task:` - but it must skip on a strict `>` and must
// not reorder, because the winner is the *first* route achieving the minimum
// and `EstimateResult.buckets` clamps per source, so a changed tie-break moves
// a bucket total. With the caches in place the profile is flat - no single
// function is above a quarter of it - and the remaining upside is a fraction of
// 0.6s for the only change here that would need that proof. The bound is
// written down so the next person measures before building it.
//
// **Two deliberate limits, both of which would otherwise bite.**
//
// - *An item made from other items recurses*, and can cycle: A is the output of
//   a challenge needing B, which needs A. Cycles are discarded by a visited
//   set, and anything hitting either is reported `unpriced` rather than guessed
//   at - the posture `challenges.py` takes with `unsupported`.
// - *A task can want a kill rather than a drop.* Several diary tasks are of
//   that shape - "kill an abyssal demon in the Slayer Tower" - with `Monsters`
//   and no `Items`. They cost one kill, attributed to the monster, so the
//   per-source clamp folds them into any grind already happening there. Only a
//   BiS task, which has no challenge at all, has its item read out of its
//   `~|...|~` span; doing that to a challenge produced a request for an item
//   called `Morytania Diary#Elite`.
// - *Quantity is ignored.* Drop quantities are strings this project has never
//   parsed (`"25-30 (noted)"`, `"1,3"`, `"104-194"`), and every task here is
//   "obtain one", so the first drop ends it. A task wanting fifty of something
//   is therefore under-costed; none of the active-set tasks currently are.
//
// **The skilling bucket, and the honest gap in it.** Time to a level is
// `xp_between(current, target) / rate`, where the rate is the fastest *reachable*
// `Primary: true` method - reachable meaning present in `ChallengeResult.valid`,
// so an unlocked chunk adding a faster method shortens the estimate. Slayer
// takes `slayer.best_master` instead, because its rate is a distribution rather
// than a method you pick.
//
// `current` is the problem, and it reaches further than this bucket. **The map
// records no skill levels.** `maxSkill` is a *cap* the player declared, not a
// level they hold; `passiveSkill` is what is reachable *without* a training
// method (`worker.js:5114`) and names five skills on the real map. Neither is
// "what I am now".
//
// `infer_levels` reads it out of the ledger instead: **a completed challenge is
// proof of its own level requirement.** `Buy the ~|Defence cape|~` is not
// something a player under 99 Defence has ticked off, so the highest `Level`
// among a skill's completions is a floor on that skill. On the real map that
// gives 22 skills real numbers - Defence 99, Cooking 99, Mining 99, Attack 75 -
// where `passiveSkill` alone gave five.
//
// It is still a floor. A player at 99 Attack who has ticked nothing above 75
// reads as 75, and every skill row prints the level it assumed so a wrong one
// is visible. `levels` in `heuristics/overrides.json` replaces it outright.
//
// **`goal_levels` raises that floor to where the chunk is going.** An active
// goal carries the level it needs, and finishing the chunk means reaching it -
// Slayer here is inferred at 45 and aiming at 92. What a slayer master offers
// is judged at *those* levels, because that list is the one that holds for the
// tail of the chunk and the tail is where the time goes. The XP still to earn
// is measured from the floor up, which is the whole point of the climb.
//
// `slayer.py` reads these numbers to decide what a master will offer, and that
// is where they matter most: Vannaka's basilisks want Defence 20, which
// `passiveSkill` could not confirm, so the task read as "never offered" - free -
// instead of "offered and unreachable", which costs a 30-point skip.
//
// ### The item walk is a fixpoint over a table, not a path search
//
// It used to be depth-first with a visited set and a depth bound, and the cost
// of that shape was measured before it was replaced: the same subproblem was
// re-priced once per *path context* - 284,260 recursive `_item_hours` calls on
// the reference map for 3,591 distinct questions, `Pickaxe[+]` alone asked
// 11,816 times - and without the depth bound the every-rollable-chunk map hung
// outright on simple-path enumeration, because a visited set prunes cycles per
// path and the paths are factorial.
//
// Now each `(item, quantity, amortise)` question settles once per round into
// `_Fixpoint.settled`. A route that closes on a key still on the stack reads
// *last round's* answer for it (`_Fixpoint.belief`) instead of exploring around
// itself - `None` on the first round, which discards the cyclic path exactly as
// the visited set did while every acyclic chain still prices. A question that
// read no stale belief is exact in one round, which is nearly every question;
// otherwise it re-runs with settled answers promoted to beliefs until the
// reads hold. Positive route costs make that converge: a derivation
// through a cycle costs more than the acyclic derivation it would have to
// beat. `_MAX_ACTIVE` and `_MAX_ROUNDS` are work bounds in the old
// `_MAX_DEPTH`'s honest sense - seatbelts, not semantics.
//
// **`_Walk.leaf_routes`** sits under it: the hundreds of kill/shop/spawn routes
// per item read nothing recursive, so their best is computed once per question
// and only `task:` routes stay live. What remains hot afterwards is not this
// module: it is `dps_bridge.enrich`, whose ~5,700 monster pricings are measured
// 83% distinct.
#pragma once
#include "costing/combat_xp.hpp"
#include "costing/inputs.hpp"
#include "costing/item_walk.hpp"
#include "costing/recipe_rates.hpp"
#include "costing/slayer.hpp"
#include "costing/training.hpp"

namespace chunksim::costing {

// Everything an estimate needs that no map changes: the export, indexed, and
// the reference files, joined to it.
//
// **Built once for a run, however many worlds it prices**, and read by every
// thread of one. The Python rebuilt most of it per world.
struct Reference {
  std::shared_ptr<const ChunkInfo> info;
  std::shared_ptr<const ReferenceBlobs> blobs;
  Heuristics heuristics;  // `load_heuristics`
  WorldIndex index;
  std::shared_ptr<const World> world;
  std::shared_ptr<const OMap<Sym>> by_lower;
  std::shared_ptr<const OMap<std::vector<RecipeRow>>> recipes_by_output;  // timed where anything says how long
  RecipeBook book;
  OMap<double> superior_table;
  std::unordered_map<Sym, const Challenge*> challenges;  // by name, the first category that has it
  std::shared_ptr<const dps_bridge::Index> fights;       // unset: price combat from the scrape alone

  Reference(std::shared_ptr<const ChunkInfo> info, std::shared_ptr<const ReferenceBlobs> blobs,
            bool with_fights = dps_bridge::kAvailable);
};

// One map's walk, ready to be asked.
struct Setup {
  Heuristics heuristics;  // with the slayer chests' opens an hour laid on
  std::shared_ptr<WalkInputs> inputs;
  std::unique_ptr<ItemWalk> walk;
  SkillLevels levels;
  std::vector<slayer::MasterRate> masters;
  std::optional<slayer::MasterRate> slayer;
};
Setup set_up(const Reference& reference, const MapState& state, const Derived& derived, Heuristics heuristics,
             const SkillLevels& level_overrides, OMap<std::pair<Sym, double>> made_experience = {},
             bool with_recipes = true);

// What a method's materials cost, off one walk.
class MaterialWalk {
 public:
  // `aliases` is a recipe's word for a material -> the export's.
  explicit MaterialWalk(Setup setup, OMap<Sym> aliases = material_aliases())
      : setup(std::move(setup)), aliases_(std::move(aliases)) {}
  // `(item, quantity) -> seconds`, or `None` where there is no route.
  std::optional<double> seconds(Sym item, double quantity);
  // `(item, quantity, skill) -> experience in that skill along the route`.
  double experience(Sym item, double quantity, Sym skill);
  // What it is priced off: the rates as `set_up` left them, and the world.
  const Heuristics& heuristics() const { return setup.heuristics; }
  const WalkInputs& inputs() const { return *setup.inputs; }
  Setup setup;

 private:
  const Priced* priced(Sym item, double quantity);
  OMap<Sym> aliases_;
  std::unordered_map<Key, const Priced*, KeyHash> memo_;
};

// What this map's materials cost, and what making them pays.
std::shared_ptr<MaterialWalk> material_seconds(const Reference& reference, const MapState& state, const Derived& derived,
                                               Heuristics heuristics, const SkillLevels& level_overrides,
                                               OMap<std::pair<Sym, double>> made_experience = {}, bool with_recipes = true,
                                               OMap<Sym> aliases = material_aliases());

// One task's cost, and the single most expensive thing behind it.
struct TaskEstimate {
  std::string task;
  const char* bucket = "";
  double hours = 0;
  std::string detail;
  // The entries behind `hours`, as override-file paths. See `_Priced.knobs`.
  std::vector<std::string> knobs;
};
// One item's cost, and every active task that wants it.
//
// The unit of the boss-drop, monster-drop and activity buckets. Tasks overlap heavily -
// an abyssal whip is a BiS pick *and* two separate log entries - and the
// work of getting one is done once, so the cost is counted once.
struct ItemEstimate {
  std::string item;
  const char* bucket = "";
  double hours = 0;
  std::string detail, source;
  std::vector<std::string> tasks;
  // The `Diary`/`Extra` root this item's display groups under, when it has
  // one - see `_leaf_task_groups` and `EstimateResult.sources_in`. Empty
  // for everything priced off a real, repeatable source (a monster, a
  // minigame): those already group correctly under `source`, and giving
  // them a `group` too would only add a second name for the same thing.
  std::string group;
  // The `Heuristics` entries behind `hours`, as override paths - see
  // `_Priced.knobs`. This is what makes the number arguable: `detail` says
  // what was assumed in prose, and this says where to go and change it.
  std::vector<std::string> knobs;
};
// One skill's climb to its current goal.
struct SkillEstimate {
  Sym skill = kNoSym, goal = kNoSym;
  int current_level = 1, target_level = 1;
  std::int64_t xp = 0;
  double xp_per_hour = 0;
  std::string method;
  double hours = 0;
  // True when the *whole* climb is at the un-joined floor. A climb that is
  // only part floored reports `floor_xp` instead - see `_skill_estimate`.
  bool defaulted = false;
  // The climb split where the rate changes, in order. Empty for a skill
  // already at its goal.
  std::vector<TrainingBand> bands;
  // How much of `xp` is priced at the floor rather than at a measured rate.
  // Defaulted so every existing constructor stays valid.
  std::int64_t floor_xp = 0, xp_from_quests = 0;
  // Calendar days this climb takes, where that is the real constraint
  // rather than the hours. Farming only - see `costing/farming.py`.
  double days = 0, xp_from_combat = 0;
  // The entries behind the climb, one per band that has one. See
  // `_skill_knobs`, which is where the three cases are decided.
  std::vector<std::string> knobs;
  // The level the quest XP leaves you at, which is where the climb starts.
  // Equal to `current_level` when no quest pays into this skill.
  int effective_level = 0;
};
// A skill goal this project refuses to put a number on, and why.
//
// **Not zero, and not the floor.** `Attack`, `Defence`, `Hitpoints` and
// `Ranged` carry no `Primary: true` challenge anywhere in the export - there
// is no "train Attack" entry, because you train it by fighting - so the old
// code divided by a zero rate and reported the climb as **free**, and pricing
// it at the floor instead would put 288 hours on five levels of Attack, wrong
// by two orders of magnitude and in the headline.
//
// Refusing is the posture this module already takes for an item it cannot
// route (`unpriced`), and it keeps the same total while making it honest.
struct UnpricedSkill {
  Sym skill = kNoSym, goal = kNoSym;
  int current_level = 1, target_level = 1;
  std::int64_t xp = 0;
  const char* reason = "";
};
struct SourceTotal {
  std::string source;
  double hours = 0;
  std::vector<const ItemEstimate*> items;
};

// The buckets, in the order `chunksim estimate` reports them.
inline constexpr std::array<const char*, 5> kBuckets{"quests", "boss drops", "monster drops", "activities", "skilling"};

// Per-bucket hours, the detail behind them, and what could not be priced.
struct EstimateResult {
  // Quest-bucket entries. Quests are the one thing costed per *task*, since
  // a quest is not an item you can get twice over.
  std::vector<TaskEstimate> tasks;
  // The boss-drop, monster-drop and activity buckets, one entry per unique item.
  std::vector<ItemEstimate> items;
  std::vector<SkillEstimate> skills;
  // The master the Slayer estimate used - the fastest reachable one.
  std::optional<slayer::MasterRate> slayer;
  // **Every** reachable master, fastest first. The estimate has to pick
  // one, but XP rate is not the only reason to choose: coverage, how much
  // of the list is unpriced, and how often supers turn up all differ, and
  // a player may reasonably want a slower master for any of them. Shown in
  // full rather than collapsed to the winner.
  std::vector<slayer::MasterRate> slayer_masters;
  OMap<double> superior_spawns, superior_rolls;
  // Items with no priceable route - the honest coverage figure.
  std::vector<std::string> unpriced;
  // Skill goals with no trainable method anywhere in the export. Reported
  // rather than priced; see `UnpricedSkill`.
  std::vector<UnpricedSkill> unpriced_skills;
  // Quest XP that may go to one of several skills, left unspent. See
  // `training.LampGrant`.
  std::vector<LampGrant> unallocated_quest_xp;

  // Hours per bucket, **clamped per source**.
  //
  // Items from the same source are earned at the same time, not one after
  // another: the hours that get you an abyssal dagger at 1/32,000 have
  // long since got you the abyssal head at 1/6,000, so the pair costs the
  // dagger's time and not their sum. Summing them was the estimate's
  // largest single overstatement - on the real map it turned a 2,400-hour
  // Abyssal demon grind into nearly 4,000.
  //
  // The per-item hours are untouched and still reported: "how long for
  // this one thing" and "how long for all of it" are different questions
  // and both are worth answering.
  std::vector<std::pair<std::string, double>> buckets() const;
  // `(bucket, display key) -> hours` - see `_group_total`.
  std::vector<std::pair<std::pair<std::string, std::string>, double>> by_source() const;  // (bucket, source)
  // Each display group in `bucket`: what it costs, and what it yields.
  //
  // Grouped by `ItemEstimate.group` where an item has one, else by its
  // `source` - `_group_key`. `Abyssal dagger` and `Abyssal head` group
  // under `Abyssal demon` either way; `Coif` (`source="make:Craft a
  // coif"`, no real repeatable source of its own) groups under whichever
  // Diary/CA task wants it instead of standing as its own one-off
  // heading. `_group_total` decides max vs sum per group.
  std::vector<SourceTotal> sources_in(std::string_view bucket) const;
  double total_hours() const;
  std::vector<const ItemEstimate*> items_in(std::string_view bucket) const;
  std::vector<const TaskEstimate*> in_bucket(std::string_view bucket) const;
};

// Estimate the outstanding active work. See the module docstring first.
EstimateResult estimate(const Reference& reference, const MapState& state, const Derived& derived,
                        const Heuristics& heuristics, const SkillLevels& level_overrides, bool with_recipes = true);

// What an estimate of this state would be asked to price: the items its
// active tasks need, and its quests. Two states that want the same things
// differ by nothing a run's step could cost. **Kills are not among them** - a
// task wanting only something dead changes neither set.
struct WantedNames {
  std::vector<std::string> items, quests;  // sorted
  bool operator==(const WantedNames&) const = default;
};
WantedNames wanted_names(const Reference& reference, const Derived& derived, const Heuristics& heuristics);

}  // namespace chunksim::costing
