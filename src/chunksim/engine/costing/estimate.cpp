#include "costing/estimate.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "costing/instanced.hpp"
#include "costing/supplies.hpp"
#include "model/experience.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

// Skills whose methods nothing published a rate for when this was written.
constexpr const char* kUnratedSkill = "Sailing";
// A group boss, mapped to the soloable variant that shares its drop table -
// so the item walk can price the drop off the encounter a player can
// actually do alone, instead of off a wiki rate that describes a team.
// `dps_bridge.GROUP_BOSSES` already refuses to *simulate* a kill time for
// these ("the wiki's rates for these describe a team, so comparing against
// them is meaningless too" - its own docstring), but that refusal only ever
// stopped `dps_bridge.price_monsters`/`kills_by_style` from running; nothing
// kept the wiki money-making-guide rate `Heuristics.kills_per_hour` still
// has for these names out of the *kill route* this module builds - so
// `Nightmare staff` priced off "The Nightmare" at a guide's 12/hr rather
// than off the real, DPS-modelled `Phosani's Nightmare` at 5.8/hr, despite
// both carrying the item on the export's own drop tables (`chunk_info.drops`
// - Phosani's is the harder, faster-percentage version: `Nightmare staff` is
// 1/533 there against 1/300 for the team fight, `Inquisitor's mace` 1/1250
// against 1/750). **Curated, not derived** - nothing in the export marks
// which pairs of monsters are the same encounter at two party sizes, and the
// other ten `GROUP_BOSSES` entries (Nex, Corporeal Beast, the five ordinary
// Theatre/Chambers/Tombs bosses) have no such solo sibling to redirect to,
// so they stay refused rather than guessed at.
constexpr std::pair<const char*, const char*> kGroupBossSoloAlternative{"The Nightmare", "Phosani's Nightmare"};

bool is_default(const Rate& rate) { return str(rate.source).starts_with("default"); }

std::shared_ptr<const World> world_of(const std::shared_ptr<const ChunkInfo>& info, const WorldIndex& index) {
  auto out = std::make_shared<World>();
  out->info = info;
  static const Sym shop = intern("shop"), spawn = intern("spawn");
  out->item_sources.reserve(index.item_sources.size());
  for (const auto& [item, sources] : index.item_sources) {
    std::vector<Route>& routes = out->item_sources[item];
    for (const ItemSource& source : sources) {
      Route route{Route::Kind::Drop, kNoSym, source.name};
      if (source.route == shop)
        route.kind = Route::Kind::Shop;
      else if (source.route == spawn)
        route.kind = Route::Kind::Spawn;
      else if (str(source.route).starts_with("task:")) {
        route.kind = Route::Kind::Task;
        route.category = intern(std::string_view(str(source.route)).substr(5));
      }
      routes.push_back(route);
    }
  }
  if (const auto* shops = index.locations.find(intern("Shop"))) out->shop_locations = *shops;
  return out;
}

std::shared_ptr<const OMap<Sym>> lowered_names(const WorldIndex& index) {
  auto out = std::make_shared<OMap<Sym>>();
  out->reserve(index.item_sources.size());
  for (const auto& [item, _] : index.item_sources) (*out)[intern(py::lower(str(item)))] = item;
  return out;
}

std::shared_ptr<const OMap<std::vector<RecipeRow>>> by_output(const RecipeBook& book) {
  auto out = std::make_shared<OMap<std::vector<RecipeRow>>>();
  for (const auto& [_, rows] : book.recipes())
    for (RecipeRow recipe : rows) {
      if (!recipe.timed()) recipe.ticks = ticks_for(recipe, book.stated_ticks());
      const Sym key = intern(py::lower(str(recipe.output)));
      (*out)[key].push_back(std::move(recipe));
    }
  return out;
}

// Which masters can send you to a monster, and after how long.
std::vector<Assignment> assignments(const TaskGate& gate, const std::vector<slayer::MasterRate>& masters,
                                    const Heuristics& heuristics) {
  std::vector<Assignment> found;
  for (const slayer::MasterRate& master : masters) {
    const Sym key = master.key_for(gate);
    if (key == kNoSym) continue;
    const auto* waits = heuristics.wait_hours.find(master.master);
    const double* override = waits == nullptr ? nullptr : waits->find(key);
    const auto wait = override != nullptr ? std::optional(*override) : master.hours_to_be_assigned(key);
    const auto* sizes = heuristics.slayer.find(master.master);
    const SlayerTask* sized = sizes == nullptr ? nullptr : sizes->find(key);
    if (wait && sized != nullptr && sized->count() > 0) found.push_back({*wait, sized->count(), master.master, key});
  }
  return found;
}

// What completing one of these challenges hands over, where a table says what is in it.
void add_unlocked_activities(OMap<bool>& available, const ChunkInfo& info, const Nested& valid, const Heuristics& heuristics) {
  std::vector<const Dict*> tables;
  for (const auto& [skill, _] : info.skill_items()) tables.push_back(&mapping(info.skill_items(), skill));
  for (const auto& [category, names] : valid)
    for (const auto& [name, ok] : names) {
      if (!ok.truthy()) continue;
      const Challenge* challenge = info.challenge(category, name);
      if (challenge == nullptr || challenge->output == kNoSym || available.contains(challenge->output)) continue;
      if (std::ranges::any_of(tables, [&](const Dict* table) { return table->contains(challenge->output); }) &&
          !is_default(heuristics.kills_per_hour(challenge->output)))
        available[challenge->output] = true;
    }
}

OMap<KillRate> kill_rates(const OMap<Rate>& monsters) {
  OMap<KillRate> out;
  out.reserve(monsters.size());
  for (const auto& [monster, rate] : monsters) out[monster] = {rate.value, is_default(rate)};
  return out;
}

// The rates a walk spends, as `heuristics` has them.
void lay_rates(WalkInputs& w, const Heuristics& heuristics) {
  w.currency_per_hour = heuristics.currency_per_hour;
  w.action_seconds = heuristics.action_seconds;
  w.harvest_yield = heuristics.harvest_yield;
  w.rarities = heuristics.rarities;
  w.shop_prices = heuristics.shop_prices;
  w.conversion_fees = heuristics.conversion_fees;
  w.monsters = kill_rates(heuristics.monsters);
  w.superiors = heuristics.superiors;
  for (const Sym boss : heuristics.boss_monsters) w.boss_monsters[boss] = true;
  for (const Sym monster : heuristics.slayer_monsters) w.slayer_monsters[monster] = true;
  w.run_seconds = instanced::all_run_seconds(heuristics.run_seconds);
  w.raids = instanced::run_priced_items(heuristics.run_seconds);
}

const slayer::MasterRate* master_named(const std::vector<slayer::MasterRate>& masters, std::string_view name) {
  const auto found = std::ranges::find_if(masters, [&](const auto& master) { return str(master.master) == name; });
  return found == masters.end() ? nullptr : &*found;
}

}  // namespace

Reference::Reference(std::shared_ptr<const ChunkInfo> export_info, std::shared_ptr<const ReferenceBlobs> reference, bool with_fights)
    : info(std::move(export_info)), blobs(std::move(reference)), heuristics(load_heuristics(*info, *blobs)),
      index(build_world_index(info)), world(world_of(info, index)), by_lower(lowered_names(index)),
      book(info, std::shared_ptr<const Recipes>(blobs, &blobs->recipes), blobs->aliases),
      superior_table(slayer::superior_table_items(*info)), fights(with_fights ? dps_bridge::load_index() : nullptr) {
  recipes_by_output = by_output(book);
  for (const Category& category : info->categories())
    for (const ChalId id : category.members)
      if (const Challenge& challenge = info->at(id); challenge.defined) challenges.try_emplace(challenge.name, &challenge);
}

Setup set_up(const Reference& reference, const MapState& state, const Derived& derived, Heuristics heuristics,
             const SkillLevels& level_overrides, OMap<std::pair<Sym, double>> made_experience, bool with_recipes) {
  const ChunkInfo& info = *reference.info;
  const Nested& valid = derived.challenges.valid;
  const SourceTable& reachable = derived.index.monsters;
  Setup out;
  out.levels = infer_levels(state);
  for (const auto& [skill, level] : level_overrides) out.levels[skill] = level;

  auto inputs = std::make_shared<WalkInputs>();
  WalkInputs& w = *inputs;
  for (const Sym provider : combat_xp::farmable_providers(derived, info)) w.available[provider] = true;
  if (w.available.contains(intern(kGroupBossSoloAlternative.second)))
    w.available.erase(intern(kGroupBossSoloAlternative.first));

  const SkillLevels goals = goal_levels(state, derived, out.levels);
  out.masters = slayer::master_rates(info, heuristics,
                                     {reachable, valid, goals, derived.expanded, derived.reachable, derived.index.npcs,
                                      level_in(goals, "Combat", kMaxLevel)});
  if (const slayer::MasterRate* best = slayer::best_master(out.masters)) out.slayer = *best;
  larran::price(heuristics, master_named(out.masters, "Krystilia"), info, reachable);
  brimstone::price(heuristics, master_named(out.masters, "Konar quo Maten"), info, reachable);
  add_unlocked_activities(w.available, info, valid, heuristics);

  w.world = reference.world;
  w.by_lower = reference.by_lower;
  if (with_recipes) w.recipes = reference.recipes_by_output;
  w.superior_table = reference.superior_table;
  lay_rates(w, heuristics);
  w.made_experience = std::move(made_experience);
  for (const auto& [item, _] : derived.challenges.available_items) w.reachable_lower[intern(py::lower(str(item)))] = true;
  std::unordered_set<Sym> expanded;
  for (const auto& [chunk, _] : derived.expanded) {
    w.unlocked_chunks[chunk] = true;
    expanded.insert(chunk);
  }
  for (const auto& [chunk, sections] : derived.reachable) {
    OMap<bool>& open = w.reachable_sections[chunk];
    for (const auto& [section, reached] : sections) open[section] = reached.truthy();
  }
  for (const auto& [monster, gate] : task_gated_monsters(info, reference.index, expanded))
    w.task_gates[monster] = assignments(gate, out.masters, heuristics);
  for (const slayer::MasterRate& master : out.masters)
    w.superior_rolls[master.master] = slayer::superior_rolls_per_hour(master, info, heuristics);

  // **The memo is shared by every stage below, as Python's is**: what one
  // stage settled stays settled when the next lays more prices on.
  auto memo = make_memo();
  ItemWalk drops(inputs, memo);  // only for its drop tables: nothing is priced on it
  if (const std::vector<Sym> grimy = herbs::herb_items(derived.index.items); !grimy.empty()) {
    const double active =
        herbs::pooled_rate(
            w.available, grimy, [&](Sym provider, const std::vector<Sym>& wanted) { return drops.pooled_yields(provider, wanted); },
            [&](Sym provider) { return heuristics.kills_per_hour(provider).value; })
            .second;
    const int patches =
        herbs::patch_count(reference.index.entity_locations(intern("Herb patch")), derived.expanded, derived.reachable);
    w.herb_seconds = herbs::costs(grimy, patches, active);
  }
  OMap<double> yielded = yields::costs(info, heuristics, [&](Sym activity, Sym member) {
    const auto rates = drops.drop_rates(activity, member);
    return rates ? rates->first : 0.0;
  });
  {
    ItemWalk partial(inputs, memo);
    const auto logs = [&](Sym item, double quantity) -> std::optional<double> {
      const Priced* priced = partial.hours(item, quantity, true, false);
      return priced == nullptr ? std::nullopt : std::optional(priced->hours * 3600.0);
    };
    for (const auto& [item, seconds] : valeoffering::costs(valid, out.levels, logs)) yielded[item] = seconds;
  }
  for (const auto& [item, seconds] : lootsack::costs(info, valid)) yielded[item] = seconds;
  w.yield_seconds = std::move(yielded);
  if (!w.made_experience.empty()) memo = make_memo();

  out.walk = std::make_unique<ItemWalk>(inputs, std::move(memo));
  out.inputs = std::move(inputs);
  out.heuristics = std::move(heuristics);
  return out;
}

const Priced* MaterialWalk::priced(Sym item, double quantity) {
  const Key key{setup.walk->resolve(item), quantity, true, false};
  if (const auto held = memo_.find(key); held != memo_.end()) return held->second;
  const Priced* found = setup.walk->hours(item, quantity, true, false);
  if (found == nullptr)
    if (const Sym* aliased = aliases_.find(item)) found = setup.walk->hours(*aliased, quantity, true, false);
  memo_.emplace(key, found);
  return found;
}
std::shared_ptr<MaterialWalk> material_seconds(const Reference& reference, const MapState& state, const Derived& derived,
                                               Heuristics heuristics, const SkillLevels& level_overrides,
                                               OMap<std::pair<Sym, double>> made_experience, bool with_recipes,
                                               OMap<Sym> aliases) {
  return std::make_shared<MaterialWalk>(set_up(reference, state, derived, std::move(heuristics), level_overrides,
                                               std::move(made_experience), with_recipes),
                                        std::move(aliases));
}
std::optional<double> MaterialWalk::seconds(Sym item, double quantity) {
  const Priced* found = priced(item, quantity);
  return found == nullptr ? std::nullopt : std::optional(found->hours * 3600.0);
}
double MaterialWalk::experience(Sym item, double quantity, Sym skill) {
  const Priced* found = priced(item, quantity);
  if (found == nullptr) return 0.0;
  std::vector<double> paid;
  for (const auto& [earned, amount] : found->experience())
    if (earned == skill) paid.push_back(amount);
  return py::sum(paid);
}

// --- the answer ---------------------------------------------------------------

namespace {

using NameSet = std::set<std::string>;
std::vector<std::string> listed(const NameSet& names) { return {names.begin(), names.end()}; }

// Boss drops, ordinary monster drops and activity unlocks, told apart by
// what `source` names.
//
// **A colon-prefixed leaf route is never a monster**, so `_is_leaf_source`'s
// own test - a colon in the string - is what keeps a `make:`/`shop:`/
// `spawn:`/`currency:`/`recipe:` route out of `monster drops` without a
// second lookup: none of those names is ever a key in
// `world.locations["Monster"]`. What is left after the boss check is a bare
// provider name, and asking the world index whether it is a monster at all
// is what used to be missing - every non-boss kill and every non-boss drop
// (`Wyrm`, say) fell into `activities` alongside real activity unlocks and
// shop/recipe routes, with nothing on screen telling them apart.
const char* bucket_for(const WorldIndex& index, const std::string& source) {
  const Sym name = find_sym(source);
  if (name != kNoSym && index.bosses.contains(name)) return "boss drops";
  const auto* monsters = index.locations.find(intern("Monster"));
  return name != kNoSym && monsters != nullptr && monsters->contains(name) ? "monster drops" : "activities";
}

// Each outstanding quest, costed by the fraction of its steps left.
//
// `other_tasks.py` groups quest steps under their `BaseQuest`, which is also
// the wiki's page title, so the group name is the join key and the group's
// active list is what remains.
std::vector<TaskEstimate> quest_tasks(const Derived& derived, const Heuristics& heuristics) {
  std::vector<TaskEstimate> found;
  std::vector<std::string> steps;
  for (const auto& [name, _] : sub(derived.challenges.valid, intern("Quest"))) steps.push_back(normalise(str(name)));
  for (const CategoryTasks& category : derived.other) {
    if (str(category.category) != "Quest") continue;
    for (const TaskGroup& group : category.groups) {
      const std::size_t remaining = group.active.size();
      if (remaining == 0) continue;
      const QuestRate rate = heuristics.quest_hours(intern(group.name));
      const std::string prefix = normalise(group.name);
      const auto known = static_cast<std::size_t>(
          std::ranges::count_if(steps, [&](const std::string& step) { return step.starts_with(prefix); }));
      const std::size_t total = std::max(remaining, known);
      found.push_back({group.name, "quests", rate.hours * static_cast<double>(remaining) / static_cast<double>(total),
                       std::to_string(remaining) + "/" + std::to_string(total) + " steps, " +
                           (str(rate.length).empty() ? "unknown length" : str(rate.length)),
                       {"quests/" + group.name}});
    }
  }
  return found;
}

// The active non-quest tasks: BiS picks still to get, plus Diary/Extra.
std::vector<Sym> item_tasks(const Derived& derived) {
  std::vector<Sym> names;
  for (const auto& [task, _] : derived.bis.active) names.push_back(task);
  for (const CategoryTasks& category : derived.other)
    if (str(category.category) != "Quest")
      for (const TaskGroup& group : category.groups) names.insert(names.end(), group.active.begin(), group.active.end());
  return names;
}

const Challenge* challenge_of(const Reference& reference, Sym task) {
  const auto found = reference.challenges.find(task);
  return found == reference.challenges.end() ? nullptr : found->second;
}

// Every item the active set needs, mapped to the tasks that want it.
//
// **The item is the unit of work, not the task.** One abyssal whip closes a
// BiS pick, a Slayer collection-log entry and a monster-drop log entry; you
// obtain it once. Keying on the item collapses that to a single cost and
// keeps the tasks it answers alongside, so the listing can still show why
// it is wanted.
//
// A BiS task names its item in its `~|...|~` span and has **no challenge
// behind it** (`bis.py` synthesises those names), so the span is the only
// handle there. Where a challenge *does* exist the span is not an item and
// must not be read as one: `~|Morytania Diary#Elite|~ Task 5` is "kill an
// abyssal demon in the Slayer Tower", and taking its span produced a
// request for an item called `Morytania Diary#Elite`, which of course had
// no route and reported as unpriced.
std::map<std::string, NameSet> required_items(const Reference& reference, ItemWalk& walk, const Derived& derived) {
  std::map<std::string, NameSet> wanted;
  const auto want = [&](std::string_view item, Sym task) { wanted[str(walk.resolve(intern(item)))].insert(str(task)); };
  for (const Sym task : item_tasks(derived)) {
    const Challenge* challenge = challenge_of(reference, task);
    if (challenge == nullptr) {
      want(activity_name(str(task)), task);
      continue;
    }
    for (const Sym item : names_in(*challenge, "Items")) want(py::replace_all(str(item), "*", ""), task);
  }
  return wanted;
}

// Tasks that want no item, only something dead, by what has to die.
//
// Several diary tasks are of this shape - "kill an abyssal demon in the
// Slayer Tower", "kill Callisto, Venenatis and Vet'ion". One kill is
// cheap, but it is not free and it is not an item, and pricing it against
// the monster means the per-source clamp folds it into whatever grind that
// monster is already part of.
std::map<std::string, NameSet> required_kills(const Reference& reference, const WalkInputs& walk, const Derived& derived) {
  const Dict& families = mapping(reference.info->code_items(), "monstersPlus");
  std::map<std::string, NameSet> wanted;
  for (const Sym task : item_tasks(derived)) {
    const Challenge* challenge = challenge_of(reference, task);
    if (challenge == nullptr) continue;
    if (const Value* items = get(*challenge->raw, "Items"); items != nullptr && items->truthy()) continue;
    for (const Sym name : names_in(*challenge, "Monsters")) {
      std::vector<Sym> members{name};
      if (str(name).find("[+]") != std::string::npos)
        if (const Value* family = families.find(name); family != nullptr && family->as_list() != nullptr) {
          members.clear();
          for (const Value& member : *family->list)
            if (member.is_str()) members.push_back(member.s);
        }
      const auto held = std::ranges::find_if(members, [&](Sym member) { return walk.available.contains(member); });
      if (held != members.end()) wanted[str(*held)].insert(str(task));
    }
  }
  return wanted;
}

// Diary/CA/Extra task name -> its display group's root name.
//
// `other_tasks.py` already computed the group each task belongs to
// (`~|Combat Achievements#Grandmaster|~ Wasn't Event Close` ->
// `Combat Achievements - Grandmaster`; a plain diary task the same way; an
// `Extra` task by its `Label`) - this is only the reverse index, task name
// to that group's `name`. `Quest` is excluded: quest steps are costed per
// task already (`_quest_tasks`), never routed through the item walk that
// calls this.
std::unordered_map<std::string, std::string> leaf_task_groups(const Derived& derived) {
  std::unordered_map<std::string, std::string> groups;
  for (const CategoryTasks& category : derived.other) {
    if (str(category.category) == "Quest") continue;
    for (const TaskGroup& group : category.groups)
      for (const auto* names : {&group.active, &group.completed})
        for (const Sym name : *names) groups[str(name)] = group.name;
  }
  return groups;
}

// Is there *any* way of training `skill`?
//
// Two different sources, because the combat skills answer differently. A
// challenge-based skill asks the export rather than the map: "this map cannot
// reach a Herblore method yet" is a floor band and a correctable gap, while
// "nothing anywhere trains Attack" is a different statement wanting a
// different answer. Measured: Attack 131 challenges and 0 primary, Defence
// 146/0, Hitpoints 11/0, Ranged 172/0.
//
// **And that used to be the whole answer, which made combat unpriceable.**
// It is not a gap in the export - combat has no training *task* because it
// does not need one, it needs a monster. So a computed combat rate counts as
// a method here, and the five skills leave `unpriced_skills` the moment
// `costing/combat_xp.py` can reach something to hit.
bool has_training_method(const ChunkInfo& info, Sym skill, const Heuristics& heuristics) {
  if (heuristics.combat.contains(skill)) return true;
  const Category* category = info.category(skill);
  return category != nullptr && std::ranges::any_of(category->members, [&](ChalId id) {
           return info.at(id).defined && info.at(id).primary;
         });
}

// Farming's climb and its calendar, which are two different quantities.
//
// **The schedule is one method among the skill's others, not the whole
// answer.** It used to be the whole answer, and that hid Tithe Farm - a
// minigame with no growing time at all, which the map may or may not reach.
//
// **Where the minigame is available it is preferred outright, and not
// because it is faster by the hour.** It is not: the schedule's blended rate
// counts only the clicking, so it reads several times higher while taking
// months of calendar to deliver. The axis that decides is the calendar, and
// on that the minigame wins by roughly six to one - so it is chosen above
// the level it opens at and the schedule keeps everything below, which is
// also what a player would really do. The wiki says the same thing from the
// other side: you tithe farm *between* the time patches take to grow.
//
// **And where the minigame is reachable the calendar is not reported at
// all.** It opens at level 34, so from there on the growing time in the
// schedule's rate is a *choice* rather than a constraint, and what the
// player spends is hours. When the minigame is locked the calendar stands,
// because then the waiting is the skill.
//
// **That limit used to bite from 34 to 74 and now does not.** The guide
// publishes one figure, at 74, so the two lower seed tiers were unrated and
// `active` was 74 - the whole stretch the minigame is actually playable over
// was priced at the schedule's blended rate, which is only achievable by
// waiting. Charging the level-74 figure from 34 was the other bias and was
// rejected for inventing a number. `skill_tables.parse_tithe` removed the
// choice: the lower tiers are now computed from the minigame's own reward
// mechanics, at roughly 23,000 and 55,000 against the top tier's 90,000, so
// `active` is 34 and the stretch is priced at what it really pays.
//
// **What is left below 34 is the schedule's rate, and that is the answer
// rather than a gap.** The minigame is locked there, so the waiting really
// is the skill - and the only legitimate *active* methods below it are
// composting and raking, which is why a band reading a few hundred an hour
// is not evidence of a missing method. Farming is trained passively and the
// schedule is that model; Tithe Farm is the one reasonable active method and
// it now opens where the game opens it. So a later pass finding 268/hr here
// and going looking for faster low-level Farming should stop: there is
// nothing to find, and the tempting fix - lending the minigame's rate down
// below 34 - prices an activity the player cannot enter.
std::pair<std::vector<TrainingBand>, double> farming_bands(const farming::Plan& plan, std::vector<TrainingOption> options,
                                                           std::int64_t start_xp, int capped) {
  static const Sym tithe = intern(kTitheSource), grown = intern("farming");
  std::optional<int> active;
  for (const TrainingOption& option : options)
    if (option.source == tithe) active = std::min(active.value_or(kMaxLevel), option.level.value_or(0) ? *option.level : 1);
  const std::vector<TrainingOption> plain = options;
  TrainingOption schedule;
  schedule.method = std::to_string(plan.runs.size()) + " patches, " + py::fixed(plan.xp_per_day(), 0, true) + " xp/day";
  schedule.level = 1;
  schedule.xp_per_hour = plan.xp_per_day() / plan.hours_per_day();
  schedule.match = grown;
  options.push_back(std::move(schedule));
  std::vector<TrainingBand> bands;
  if (!active || *active >= capped) {
    bands = training_bands(options, start_xp, capped);
  } else {
    const std::int64_t split = std::max(start_xp, xp_for_level(*active));
    bands = training_bands(options, start_xp, level_for_xp(split));
    for (TrainingBand& band : training_bands(plain, split, capped)) bands.push_back(std::move(band));
  }
  if (active && std::ranges::any_of(bands, [](const TrainingBand& band) { return band.match != grown; }))
    return {std::move(bands), 0.0};
  std::int64_t xp = 0;
  for (const TrainingBand& band : bands)
    if (band.match == grown) xp += band.xp;
  return {std::move(bands), xp > 0 ? plan.days_for(static_cast<double>(xp)) : 0.0};
}

// The overrides a climb's bands were priced off, each once.
std::vector<std::string> skill_knobs(const std::vector<TrainingBand>& bands) {
  std::vector<std::string> out;
  for (const TrainingBand& band : bands)
    if (!band.knob.empty() && !std::ranges::contains(out, band.knob)) out.push_back(band.knob);
  return out;
}

struct Climb {
  Sym skill, goal;
  int current, target;
  std::int64_t xp;
  std::int64_t xp_from_quests = 0;
  double xp_from_combat = 0, days = 0;
  int effective_level = 0;
};
// One skill's row, summarised from its bands.
//
// **`xp_per_hour` is the blended rate and `method` the band that trains the
// most XP**, which is what keeps this change additive: every existing reader -
// the CLI's `{xp} xp @ {rate}/hr = {hours}h {method}` line, the panel, the
// JSON - keeps working and keeps saying something true. The bands carry the
// detail for anyone who wants it.
//
// `defaulted` keeps its old meaning too: the *whole* climb is at the floor,
// i.e. nothing on this map has a measured rate for this skill. A climb that is
// part floored says so through `floor_xp` instead, which is the more common
// and more interesting case - on the real map the floor is 1% of Herblore's
// XP and 56% of its hours.
SkillEstimate skill_estimate(const Climb& climb, std::vector<TrainingBand> bands) {
  SkillEstimate out;
  out.skill = climb.skill;
  out.goal = climb.goal;
  out.current_level = climb.current;
  out.target_level = climb.target;
  out.xp = climb.xp;
  std::vector<double> hours;
  const TrainingBand* widest = nullptr;
  static const Sym defaulted = intern("default");
  for (const TrainingBand& band : bands) {
    hours.push_back(band.hours());
    if (band.match == defaulted) out.floor_xp += band.xp;
    if (widest == nullptr || band.xp > widest->xp) widest = &band;
  }
  out.knobs = skill_knobs(bands);
  out.hours = py::sum(hours);
  out.xp_per_hour = out.hours > 0 ? static_cast<double>(climb.xp) / out.hours : 0.0;
  out.method = widest != nullptr && !widest->method.empty() ? widest->method : "(none found)";
  out.defaulted = !bands.empty() && out.floor_xp == climb.xp;
  out.xp_from_quests = climb.xp_from_quests;
  out.xp_from_combat = climb.xp_from_combat;
  out.days = climb.days;
  out.effective_level = climb.effective_level != 0 ? climb.effective_level : climb.current;
  out.bands = std::move(bands);
  return out;
}

struct Skills {
  std::vector<SkillEstimate> priced;
  std::vector<UnpricedSkill> unpriced;
  std::vector<LampGrant> lamps;
};
Skills skill_estimates(const Reference& reference, const Derived& derived, const Heuristics& heuristics, const Setup& setup) {
  const ChunkInfo& info = *reference.info;
  static const Sym farming_skill = intern("Farming"), slayer_skill = intern("Slayer"), hitpoints = intern("Hitpoints");
  struct Standing {
    std::size_t at;
    Sym goal;
    int current, target, capped;
    std::int64_t start_xp, granted;
  };
  Skills out;
  OMap<Standing> combat_at;
  auto [grants, lamps] = quest_xp_grants(derived, info);
  out.lamps = std::move(lamps);
  std::vector<std::pair<Sym, Sym>> goals;
  for (const auto& [skill, tasks] : derived.tasks)
    if (tasks.active != kNoSym) goals.emplace_back(skill, tasks.active);
  std::ranges::sort(goals, {}, [](const auto& entry) -> const std::string& { return str(entry.first); });

  for (const auto& [skill, goal] : goals) {
    const Challenge* challenge = info.challenge(skill, goal);
    if (challenge == nullptr || !challenge->level.is_strict_num()) continue;
    const int target = static_cast<int>(challenge->level.num());
    const int current = level_in(setup.levels, str(skill));
    const int capped = std::min(target, kMaxLevel);
    const std::int64_t target_xp = xp_for_level(capped);
    const std::int64_t* grant = grants.find(skill);
    const std::int64_t granted = grant == nullptr ? 0 : *grant;
    const std::int64_t start_xp = std::min(xp_for_level(std::max(1, std::min(current, kMaxLevel))) + granted, target_xp);
    const std::int64_t xp = std::max<std::int64_t>(0, target_xp - start_xp);
    std::vector<TrainingOption> options = training_options(derived, info, heuristics, skill);
    const char* refusal = nullptr;
    if (xp > 0 && str(skill) == kUnratedSkill && options.empty())
      refusal = "no published rates for this skill yet";
    else if (xp > 0 && !has_training_method(info, skill, heuristics))
      refusal = "no training method exists for this skill";
    if (refusal != nullptr) {
      out.unpriced.push_back({skill, goal, current, target, xp, refusal});
      continue;
    }
    double days = 0;
    std::vector<TrainingBand> bands;
    if (skill == farming_skill && !heuristics.crops.empty()) {
      const farming::Plan plan =
          farming::plan_for(heuristics.crops, capped, farming::harvests_per_day(heuristics.farming_schedule));
      if (plan.xp_per_day() > 0 && plan.hours_per_day() > 0)
        std::tie(bands, days) = farming_bands(plan, options, start_xp, capped);
    }
    if (!bands.empty()) {
    } else if (skill == slayer_skill && setup.slayer && setup.slayer->xp_per_hour > 0) {
      const std::string& master = str(setup.slayer->master);
      bands.push_back({level_for_xp(start_xp), capped, xp, setup.slayer->xp_per_hour, master, intern("slayer"), 0.0,
                       "slayer/" + master});
    } else {
      bands = training_bands(options, start_xp, capped);
    }
    out.priced.push_back(skill_estimate({skill, goal, current, target, xp, std::min(granted, xp_between(current, capped)), 0.0,
                                         days, level_for_xp(start_xp)},
                                        std::move(bands)));
    if (combat_xp::combat_skills().contains(skill))
      combat_at[skill] = {out.priced.size() - 1, goal, current, target, capped, start_xp, granted};
  }

  // Fighting pays more than the skill it was done for, so what one climb earns
  // comes off the others.
  const auto rebuild = [&](Sym skill, double credited) {
    const Standing& s = *combat_at.find(skill);
    const std::int64_t target_xp = xp_for_level(s.capped);
    const auto moved = static_cast<std::int64_t>(
        std::min(static_cast<double>(s.start_xp) + credited, static_cast<double>(target_xp)));
    const std::int64_t whole = xp_between(s.current, s.capped);
    out.priced[s.at] = skill_estimate(
        {skill, s.goal, s.current, s.target, std::max<std::int64_t>(0, target_xp - moved), std::min(s.granted, whole),
         std::min(credited, static_cast<double>(whole)), 0.0, level_for_xp(moved)},
        training_bands(training_options(derived, info, heuristics, skill), moved, s.capped));
  };
  const auto slaying = std::ranges::find(out.priced, slayer_skill, &SkillEstimate::skill);
  if (slaying != out.priced.end() && setup.slayer && !combat_at.empty()) {
    const double damage = slaying->hours * setup.slayer->xp_per_hour;
    OMap<double> needs;
    for (const auto& [skill, standing] : combat_at) needs[skill] = static_cast<double>(out.priced[standing.at].xp);
    std::vector<std::pair<Sym, double>> credits;
    for (const auto& credit : combat_xp::slayer_credit(damage, needs)) credits.push_back(credit);
    std::ranges::sort(credits, {}, [](const auto& credit) -> const std::string& { return str(credit.first); });
    for (const auto& [skill, credited] : credits)
      if (credited > 0) rebuild(skill, credited + out.priced[combat_at.find(skill)->at].xp_from_combat);
  }
  if (const Standing* standing = combat_at.find(hitpoints); standing != nullptr && !heuristics.combat_damage.empty()) {
    OMap<double> hours;
    for (const SkillEstimate& entry : out.priced) hours[entry.skill] = entry.hours;
    if (const double credit = combat_xp::hitpoints_credit(hours, heuristics.combat_damage); credit > 0)
      rebuild(hitpoints, credit + out.priced[standing->at].xp_from_combat);
  }
  std::erase_if(out.priced, [](const SkillEstimate& entry) { return entry.xp <= 0; });
  return out;
}

// The display/clamping key for one item - `group` if it has one.
const std::string& group_key(const ItemEstimate& item) {
  return !item.group.empty() ? item.group : !item.source.empty() ? item.source : item.item;
}

// Farming one source yields everything it drops, so a source costs its
// slowest item rather than the sum of them.
double group_total(const std::vector<const ItemEstimate*>& items) {
  OMap<double> per_source;
  for (const ItemEstimate* item : items) {
    double& held = per_source[intern(item->source)];
    held = std::max(held, item->hours);
  }
  std::vector<double> all;
  for (const auto& [_, hours] : per_source) all.push_back(hours);
  return py::sum(all);
}

}  // namespace

std::vector<std::pair<std::pair<std::string, std::string>, double>> EstimateResult::by_source() const {
  std::vector<std::pair<std::pair<std::string, std::string>, std::vector<const ItemEstimate*>>> grouped;
  std::map<std::pair<std::string, std::string>, std::size_t> at;
  for (const ItemEstimate& item : items) {
    const std::pair<std::string, std::string> key{item.bucket, group_key(item)};
    const auto [found, fresh] = at.try_emplace(key, grouped.size());
    if (fresh) grouped.push_back({key, {}});
    grouped[found->second].second.push_back(&item);
  }
  std::vector<std::pair<std::pair<std::string, std::string>, double>> out;
  for (const auto& [key, held] : grouped) out.emplace_back(key, group_total(held));
  return out;
}

std::vector<std::pair<std::string, double>> EstimateResult::buckets() const {
  std::vector<std::pair<std::string, double>> totals;
  for (const char* bucket : kBuckets) totals.emplace_back(bucket, 0.0);
  const auto add = [&](const std::string& bucket, double hours) {
    std::ranges::find(totals, bucket, &std::pair<std::string, double>::first)->second += hours;
  };
  for (const TaskEstimate& task : tasks) add(task.bucket, task.hours);
  for (const auto& [key, hours] : by_source()) add(key.first, hours);
  std::vector<double> skilling;
  for (const SkillEstimate& skill : skills) skilling.push_back(skill.hours);
  add("skilling", py::sum(skilling));
  return totals;
}

double EstimateResult::total_hours() const {
  std::vector<double> all;
  for (const auto& [_, hours] : buckets()) all.push_back(hours);
  return py::sum(all);
}

std::vector<const ItemEstimate*> EstimateResult::items_in(std::string_view bucket) const {
  std::vector<const ItemEstimate*> out;
  for (const ItemEstimate& item : items)
    if (item.bucket == bucket) out.push_back(&item);
  std::ranges::stable_sort(out, [](const ItemEstimate* a, const ItemEstimate* b) {
    return a->hours != b->hours ? a->hours > b->hours : a->item < b->item;
  });
  return out;
}

std::vector<const TaskEstimate*> EstimateResult::in_bucket(std::string_view bucket) const {
  std::vector<const TaskEstimate*> out;
  for (const TaskEstimate& task : tasks)
    if (task.bucket == bucket) out.push_back(&task);
  std::ranges::stable_sort(out, [](const TaskEstimate* a, const TaskEstimate* b) {
    return a->hours != b->hours ? a->hours > b->hours : a->task < b->task;
  });
  return out;
}

std::vector<SourceTotal> EstimateResult::sources_in(std::string_view bucket) const {
  std::vector<SourceTotal> out;
  for (const ItemEstimate* item : items_in(bucket)) {
    const std::string& key = group_key(*item);
    auto held = std::ranges::find(out, key, &SourceTotal::source);
    if (held == out.end()) held = out.insert(out.end(), SourceTotal{key, 0.0, {}});
    held->items.push_back(item);
  }
  for (SourceTotal& source : out) source.hours = group_total(source.items);
  std::ranges::stable_sort(out, [](const SourceTotal& a, const SourceTotal& b) {
    return a.hours != b.hours ? a.hours > b.hours : a.source < b.source;
  });
  return out;
}

WantedNames wanted_names(const Reference& reference, const Derived& derived, const Heuristics& heuristics) {
  auto inputs = std::make_shared<WalkInputs>();
  inputs->world = reference.world;
  inputs->by_lower = reference.by_lower;
  ItemWalk naming(std::move(inputs), make_memo());  // only for how it spells an item
  WantedNames out;
  for (const auto& [item, _] : required_items(reference, naming, derived)) out.items.push_back(item);
  for (const TaskEstimate& quest : quest_tasks(derived, heuristics)) out.quests.push_back(quest.task);
  std::ranges::sort(out.quests);
  return out;
}

EstimateResult estimate(const Reference& reference, const MapState& state, const Derived& derived,
                        const Heuristics& heuristics, const SkillLevels& level_overrides, bool with_recipes) {
  Setup setup = set_up(reference, state, derived, heuristics, level_overrides, {}, with_recipes);
  const ChunkInfo& info = *reference.info;
  EstimateResult out;
  out.tasks = quest_tasks(derived, heuristics);

  const auto task_groups = leaf_task_groups(derived);
  for (const auto& [item, wanted_by] : required_items(reference, *setup.walk, derived)) {
    const Priced* priced = setup.walk->hours(intern(item), 1.0, false, false);
    if (priced == nullptr) {
      out.unpriced.push_back(item);
      continue;
    }
    ItemEstimate made;
    made.item = item;
    made.source = str(priced->source);
    made.bucket = bucket_for(reference.index, made.source);
    made.hours = priced->hours;
    made.detail = priced->text();
    made.tasks = listed(wanted_by);
    if (made.source.find(':') != std::string::npos) {  // a shop, a spawn or a making: nothing to share a trip with
      NameSet groups;
      for (const std::string& task : wanted_by)
        if (const auto group = task_groups.find(task); group != task_groups.end()) groups.insert(group->second);
      if (!groups.empty()) made.group = *groups.begin();
    }
    for (const Sym knob : priced->knobs()) made.knobs.push_back(str(knob));
    out.items.push_back(std::move(made));
  }

  for (const auto& [name, wanted_by] : required_kills(reference, *setup.inputs, derived)) {
    const Sym monster = intern(name);
    ItemEstimate made;
    made.item = "kill " + name;
    made.source = name;
    made.tasks = listed(wanted_by);
    const std::string knob = "monsters/" + name;
    if (const auto run = instanced::kill_seconds(monster, heuristics.run_seconds)) {
      const Sym place = instanced::place_of_boss(monster);
      made.source = str(place);
      made.hours = *run / 3600.0;
      made.detail = py::lower(made.source) + ": one completion";
      made.knobs = {instanced::knob_for(place)};
    } else {
      const double kph = heuristics.kills_per_hour(monster).value;
      if (kph <= 0) continue;
      made.hours = 1 / kph;
      made.detail = "one kill at " + py::general(kph) + "/hr";
      made.knobs = {knob};
      if (const auto* masters = setup.inputs->task_gates.find(monster)) {
        const auto [hours, sent] = on_task(*masters, 1.0, kph);
        if (sent == nullptr) {
          out.unpriced.push_back(made.item);
          continue;
        }
        made.hours = hours;
        made.detail += " on " + str(sent->task) + " task";
        made.knobs.push_back("wait/" + str(sent->master) + "/" + str(sent->task));
      }
    }
    made.bucket = bucket_for(reference.index, made.source);
    out.items.push_back(std::move(made));
  }

  Skills skills = skill_estimates(reference, derived, heuristics, setup);
  out.skills = std::move(skills.priced);
  out.unpriced_skills = std::move(skills.unpriced);
  out.unallocated_quest_xp = std::move(skills.lamps);
  std::ranges::sort(out.unpriced);
  out.superior_rolls = setup.inputs->superior_rolls;
  for (const slayer::MasterRate& master : setup.masters)
    out.superior_spawns[master.master] = slayer::superior_spawns_per_hour(master, info, heuristics);
  out.slayer = std::move(setup.slayer);
  out.slayer_masters = std::move(setup.masters);
  return out;
}

}  // namespace chunksim::costing
