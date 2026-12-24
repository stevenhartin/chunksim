#include "costing/inputs.hpp"

#include "costing/activities.hpp"
#include "costing/combat_xp.hpp"
#include "costing/estimate.hpp"
#include "costing/supplies.hpp"
#include "costing/slayer.hpp"
#include "model/rates.hpp"

namespace chunksim::costing {
namespace {

// What a guardian essence rune pays, from the plain recipe for it.
OMap<double> guardian_experience(const Recipes& recipes) {
  static const Sym essence = intern("Guardian essence"), plain = intern("");
  OMap<double> found;
  if (const auto* rows = recipes.find(intern("Runecraft")))
    for (const RecipeRow& recipe : *rows)
      if (recipe.variant == plain && std::ranges::contains(recipe.materials, essence, &RecipeMaterial::name))
        found[recipe.output] = recipe.experience;
  return found;
}

std::unordered_set<Sym> keys(const Dict& table) {
  std::unordered_set<Sym> out;
  for (const auto& [name, _] : table) out.insert(name);
  return out;
}

double number_or(const Dict& row, std::string_view field, double otherwise) {
  const Value* found = get(row, field);
  return found != nullptr && found->is_num() && found->num() != 0 ? found->num() : otherwise;
}
Sym text_or_empty(const Dict& row, std::string_view field) {
  const Value* found = get(row, field);
  return found == nullptr || !found->truthy() ? intern("") : found->is_str() ? found->s : intern(rates::py_str(*found));
}

}  // namespace

std::shared_ptr<const ReferenceBlobs> load_reference(const cache::Root& root, std::optional<std::string_view> map_id) {
  auto out = std::make_shared<ReferenceBlobs>();
  auto arena = std::make_shared<Arena>();
  const auto blob = [&](const char* name) -> const Dict* {
    try {
      const cache::Document read = cache::read_blob(name, root, "run: chunksim heuristics");
      return deep_copy(*get(*read, "data"), *arena).dict;
    } catch (const cache::Miss&) {
      return nullptr;
    }
  };
  const auto held = [](const Dict* found) { return found != nullptr ? found : &kEmptyDict; };
  const Dict* scraped = blob(cache::kWikiRatesBlob);
  out->scraped_found = scraped != nullptr;
  out->scraped = held(scraped);
  out->overrides = deep_copy(Value::of(cache::read_overrides(root).data), *arena).dict;
  if (map_id) {
    const cache::Document own = cache::read_map_overrides(*map_id, root);
    out->overrides = merge(*out->overrides, *deep_copy(Value::of(own.data), *arena).dict, *arena);
    if (const auto player = cache::read_player(*map_id, root)) {
      out->linked_experience = player->linked;
      out->set_experience = player->set;
      out->rsn = intern(player->rsn);
    }
  }
  if (const Dict* recipes = blob(cache::kRecipesBlob)) out->recipes = recipes_from(*recipes);
  out->aliases = hand_aliases();
  if (const Dict* renamed = blob(cache::kAliasesBlob))
    for (const auto& [alias, target] : *renamed)
      if (target.is_str()) out->aliases[alias] = target.s;
  out->gathering = gathering::load_tables(*cache::read_gathering(root));
  out->courier = held(blob(cache::kCourierBlob));
  out->bounty = held(blob(cache::kBountyBlob));
  out->arena = std::move(arena);
  return out;
}

SkillLevels ReferenceBlobs::levels() const {
  SkillLevels out;
  for (const auto& [skill, level] : mapping(*overrides, "levels"))
    if (level.type == Value::Type::Int) out[skill] = static_cast<int>(level.i);
  return out;
}
std::unordered_set<Sym> ReferenceBlobs::pinned_training() const { return keys(mapping(*overrides, "training")); }
std::unordered_set<Sym> ReferenceBlobs::pinned_monsters() const { return keys(mapping(*overrides, "monsters")); }
OMap<std::unordered_set<Sym>> ReferenceBlobs::pinned_slayer() const {
  OMap<std::unordered_set<Sym>> out;
  for (const auto& [master, tasks] : mapping(*overrides, "slayer"))
    if (tasks.as_dict() != nullptr) out[master] = keys(*tasks.dict);
  return out;
}

Recipes recipes_from(const Dict& blob) {
  Recipes out;
  for (const auto& [skill, rows] : blob) {
    if (rows.as_list() == nullptr) continue;
    std::vector<RecipeRow>& kept = out[skill];
    for (const Value& entry : *rows.list) {
      if (entry.as_dict() == nullptr) continue;
      const Dict& row = *entry.dict;
      const Value *output = get(row, "output"), *experience = get(row, "experience"), *ticks = get(row, "ticks");
      if (output == nullptr || !output->truthy() || experience == nullptr || !experience->is_num()) continue;
      RecipeRow recipe{text_or_empty(row, "page"), text_or_empty(row, "output"), skill,
                       number_or(row, "output_quantity", 1.0), experience->num(), {}, {}, 1, intern("")};
      if (ticks != nullptr && ticks->is_num()) recipe.ticks = std::trunc(ticks->num());
      if (const Value* materials = get(row, "materials"); materials != nullptr && materials->as_list() != nullptr)
        for (const Value& material : *materials->list)
          if (material.as_dict() != nullptr)
            if (const Sym name = text_or_empty(*material.dict, "name"); !str(name).empty())
              recipe.materials.push_back({name, number_or(*material.dict, "quantity", 1.0)});
      recipe.level = static_cast<int>(number_or(row, "level", 1));
      recipe.variant = text_or_empty(row, "variant");
      kept.push_back(std::move(recipe));
    }
  }
  return out;
}

SkillLevels effective_levels(const MapState& state, const ReferenceBlobs& blobs) {
  return levels_from(resolve_levels(state, blobs.levels(), blobs.linked_experience, blobs.set_experience));
}

Heuristics load_heuristics(const ChunkInfo& info, const ReferenceBlobs& blobs) {
  Arena arena;
  return load(*merge(*blobs.scraped, *blobs.overrides, arena), keys(mapping(info.code_items(), "bossMonsters")),
              keys(info.slayer_monsters()));
}

Gathered gathered(const MapState& state, const Derived& derived, Heuristics heuristics, const ReferenceBlobs& blobs) {
  Gathered out;
  if (blobs.gathering.empty()) {
    out.heuristics = std::move(heuristics);
    return out;
  }
  const SkillLevels levels = effective_levels(state, blobs);
  const ChunkInfo& info = *state.info;
  const Nested& valid = derived.challenges.valid;
  const SourceTable& items = derived.challenges.available_items;
  const Tables& tables = blobs.gathering;
  auto [priced, coverage] = gathering::priced_methods(info, valid, tables, items);

  gathering::Priced nodeless;
  for (gathering::Priced layer : {implings::methods(tables, valid), aerial::methods(tables, valid),
                                  barbarian::methods(tables, valid)})
    for (auto& [task, rates] : layer) nodeless[task] = std::move(rates);

  OMap<double> timed;
  for (const auto& [task, rates] : priced) {
    const int held = level_in(levels, str(rates.front().skill));
    const gathering::NodeRate *best = nullptr, *lowest = nullptr;
    for (const gathering::NodeRate& rate : rates) {
      if (rate.level <= held && (best == nullptr || rate.level > best->level)) best = &rate;
      if (lowest == nullptr || rate.level < lowest->level) lowest = &rate;
    }
    if (const double seconds = (best == nullptr ? lowest : best)->seconds_per_item(); seconds > 0) timed[task] = seconds;
  }
  const auto update = [&](const OMap<double>& more) {
    for (const auto& [task, seconds] : more) timed[task] = seconds;
  };
  update(salvage::action_seconds(info, valid, level_in(levels, "Sailing")));
  update(paydirt::timed(timed, level_in(levels, "Mining")));
  update(blastmine::action_seconds(level_in(levels, "Mining")));

  // **The order is part of the answer**: a tie goes to whichever came first.
  Methods banded = gathering::banded_methods(priced);
  append(banded, gathering::banded_methods(nodeless, true));
  append(banded, herbiboar::methods(tables, valid));
  append(banded, denserunestone::methods(banded.find(intern("Mining")), valid));
  append(banded, library::methods(info, valid));
  append(banded, salvage::methods(info, valid));
  append(banded, barracuda::methods(info, valid));
  append(banded, firemaking::methods(info, valid, heuristics.burning));
  append(banded, pickpocket::methods(info, valid, heuristics.pickpockets));
  append(banded, wiremachine::methods(info, valid));
  append(banded, gotr::methods(info, valid, heuristics.gotr, guardian_experience(blobs.recipes)));
  append(banded, rumours::methods(valid));
  append(banded, forestry::methods(tables, info, valid));
  append(banded, wintertodt::methods(valid));
  append(banded, wintertodt::solo_methods(valid, level_in(levels, "Firemaking")));
  append(banded, pyramid_plunder::methods(valid, level_in(levels, "Strength")));
  for (const auto& layer : {swimming::methods, sorceress::methods, strut::methods, calcified::methods,
                            blastfurnace::methods, sailtrim::methods, desiccated::methods, coxchest::methods,
                            blackjack::methods, wallsafe::methods, sepulchre::methods, pyramid::methods,
                            brimhaven::methods, skullball::methods, toymouse::methods, courses::methods,
                            foundry::methods, valuables::methods, artefacts::methods})
    append(banded, layer(valid));
  append(banded, tempoross::methods(valid, items));
  append(banded, tempoross::cooking_methods(valid));
  append(banded, tempoross::construction_methods(valid));
  append(banded, troublebrewing::methods(tables, info, valid, items, level_in(levels, "Woodcutting")));
  append(banded, driftnet::methods(tables, valid));
  append(banded, stated::methods(valid, tables, mapping(*state.completed_challenges, "Quest")));
  append(banded, chambers::methods(tables, valid));
  const SkillLevels goals = goal_levels(state, derived, levels);
  append(banded, slayer::methods(slayer::master_rates(info, heuristics,
                                                      {derived.index.monsters, valid, goals, derived.expanded,
                                                       derived.reachable, derived.index.npcs,
                                                       level_in(goals, "Combat", 126)}),
                                 info, valid));
  append(banded, sacredeel::methods(tables, info, valid, level_in(levels, "Fishing")));

  heuristics.pinned = blobs.pinned_training();
  gathering::apply(heuristics.training, priced, heuristics.pinned);
  for (const auto& [task, seconds] : timed) heuristics.action_seconds[task] = seconds;
  out.heuristics = std::move(heuristics);
  out.banded = std::move(banded);
  out.coverage = std::move(coverage);
  return out;
}

namespace {

OMap<double> priced_materials(const OMap<MaterialCost>& stated, const Collect& collect) {
  OMap<double> costs;
  for (const auto& [task, cost] : stated) {
    if (cost.experience <= 0) continue;
    double total = 0.0;
    for (const auto& [item, quantity] : cost.items) {
      if (quantity <= 0) continue;
      const auto priced = collect(item, quantity);
      if (!priced) {
        total = -1.0;
        break;
      }
      total += *priced;
    }
    if (total > 0) costs[task] = total / cost.experience;
  }
  return costs;
}

OMap<double> hand_material_costs(const Dict& overrides, const Collect& collect) {
  OMap<MaterialCost> stated;
  for (const auto& [task, entry] : mapping(overrides, "materials")) {
    if (entry.as_dict() == nullptr) continue;
    const double experience = number_or(*entry.dict, "experience", 0.0);
    if (experience <= 0) continue;
    MaterialCost& cost = stated[task];
    cost.experience = experience;
    for (const auto& [item, quantity] : mapping(*entry.dict, "items"))
      if (quantity.is_num() && quantity.num() > 0) cost.items[item] = quantity.num();
  }
  return priced_materials(stated, collect);
}

template <class V>
void lay(OMap<V>& into, const OMap<V>& more) {
  for (const auto& [name, value] : more) into[name] = value;
}

}  // namespace

std::pair<Heuristics, RecipeCoverage> recipe_priced(const Reference& reference, const MapState& state,
                                                    const Derived& derived) {
  const ReferenceBlobs& blobs = *reference.blobs;
  const ChunkInfo& info = *reference.info;
  const Nested& valid = derived.challenges.valid;
  const std::unordered_set<Sym> pinned = blobs.pinned_training();
  const SkillLevels levels = blobs.levels(), effective = effective_levels(state, blobs);

  Gathered base = gathered(state, derived, reference.heuristics, blobs);
  Heuristics heuristics = std::move(base.heuristics);
  lay(heuristics.harvest_yield, farming::harvest_yields(info, valid));
  const auto walk = material_seconds(reference, state, derived, heuristics, levels, reference.book.challenge_experience(valid));
  MaterialWalk& walked = *walk;
  heuristics.monsters = walked.heuristics().monsters;
  const Collect seconds = [&](Sym item, double quantity) { return walked.seconds(item, quantity); };

  // **The order is part of the answer**, as it is in `gathered` - and these are
  // laid in the order they were asked, because the walk remembers.
  Methods prayed;
  if (!heuristics.bones.empty())
    if (auto found = prayer::methods(info, derived, heuristics.bones, heuristics.altars, levels, seconds); !found.empty())
      prayed[intern("Prayer")] = std::move(found);
  Methods craned = crane::methods(valid, effective, seconds);
  Methods totemed = valetotems::methods(valid, effective, seconds);
  Methods trawled = trawler::methods(valid, seconds);
  Methods lamped = lightorb::methods(valid, seconds);
  Methods zmi = ourania::methods(valid, seconds);
  Methods merged = std::move(prayed);
  append(merged, std::move(craned));
  append(merged, std::move(totemed));
  append(merged, std::move(trawled));
  append(merged, tarnished::methods(valid));
  append(merged, mess::methods(valid));
  append(merged, leechfin::methods(valid));
  append(merged, statuette::methods(valid));
  append(merged, cox::methods(valid));
  append(merged, std::move(base.banded));
  append(merged, std::move(zmi));
  append(merged, nagua::methods(valid, heuristics));
  append(merged, courier::methods(valid, derived.expanded, info, *blobs.courier));
  append(merged, std::move(lamped));
  append(merged, barricade::methods(valid));

  const OMap<double> by_hand = hand_material_costs(*blobs.overrides, seconds);
  const OMap<double> by_spell = priced_materials(heuristics.spell_costs, seconds);
  OMap<double> per_xp = priced_materials(production::calculator_costs(info, valid, blobs.gathering), seconds);
  lay(per_xp, by_spell);
  if (blobs.recipes.empty()) {
    lay(per_xp, by_hand);
    heuristics.computed = std::move(merged);
    heuristics.material_seconds_per_xp = std::move(per_xp);
    return {std::move(heuristics), RecipeCoverage{}};
  }

  auto [computed, coverage] = reference.book.computed_rates(valid, seconds);
  OMap<double> timed;
  for (const ActionRate& rate : computed) {
    timed[rate.task] = rate.performing_seconds();
    if (rate.experience > 0 && rate.input_seconds > 0) per_xp[rate.task] = rate.input_seconds / rate.experience;
  }
  lay(timed, heuristics.action_seconds);
  lay(per_xp, by_hand);
  lay(per_xp, stated::moss_lizard_cook_material_seconds_per_xp(valid));
  lay(per_xp, leechfin::material_seconds_per_xp(valid, seconds));
  lay(per_xp, tarnished::material_seconds_per_xp(info, valid, seconds));
  lay(per_xp, salvage::material_seconds_per_xp(info, valid, level_in(effective, "Sailing")));
  OMap<double> credited = salvage::material_xp_per_xp(info, valid);
  for (const ActionRate& rate : computed) {
    if (rate.experience <= 0) continue;
    std::vector<double> each;
    for (const Sym material : rate.materials) each.push_back(walked.experience(material, 1.0, rate.skill));
    if (const double paid = py::sum(each); paid > 0) credited[rate.task] = paid / rate.experience;
  }
  per_xp.erase(intern(lightorb::kSuperseded));
  credited.erase(intern(lightorb::kSuperseded));
  OMap<double> charged;
  for (const auto& [task, cost] : per_xp)
    if (str(task).find(gotr::kGuardianSuffix) == std::string::npos && str(task) != sacredeel::kTask) charged[task] = cost;

  apply(heuristics.training, computed, pinned);
  OMap<Sym> unroutable;
  spells::apply(heuristics.training, spells::computed_rates(info, valid, heuristics.spell_costs, seconds, unroutable), pinned);
  refuse_dropped(heuristics.training, coverage.dropped, pinned);
  std::unordered_set<Sym> tabled;
  for (const ActionRate& rate : computed) tabled.insert(rate.task);
  spells::refuse_untabled(heuristics.training, heuristics.spell_costs, tabled, pinned);
  OMap<Sym> uncharted;
  heuristics.training =
      pickpocket::refuse_uncharted(heuristics.training, heuristics.pickpockets, info, valid, pinned, uncharted);
  disclaimed::refuse(heuristics.training, pinned);
  lay(unroutable, coverage.dropped);

  OMap<Sym> refused = disclaimed::refused();
  lay(refused, base.coverage.refused);
  lay(refused, uncharted);
  lay(refused, foundry::refused(valid));
  lay(refused, courses::refused(valid));
  lay(refused, shortcuts::refused());
  lay(refused, trawler::refused(valid));
  lay(refused, cox::refused(valid));
  lay(refused, farming::refused(valid, heuristics.crops, info, farming::harvests_per_day(heuristics.farming_schedule)));

  heuristics.action_seconds = std::move(timed);
  heuristics.computed = std::move(merged);
  heuristics.material_seconds_per_xp = std::move(charged);
  heuristics.material_xp_per_xp = std::move(credited);
  heuristics.unroutable = std::move(unroutable);
  heuristics.refused = std::move(refused);
  return {std::move(heuristics), std::move(coverage)};
}

PricedState priced_heuristics(const Reference& reference, const MapState& state, const Derived& derived,
                         std::shared_ptr<const dps_bridge::Fights> previous, const dps_bridge::Spread& spread) {
  const ReferenceBlobs& blobs = *reference.blobs;
  const ChunkInfo& info = *reference.info;
  PricedState out;
  out.heuristics = recipe_priced(reference, state, derived).first;
  Heuristics& priced = out.heuristics;
  const SkillLevels goals = goal_levels(state, derived, effective_levels(state, blobs));
  const OMap<double> caps = combat_xp::spawn_caps(info, derived);
  OMap<combat_xp::StyleRate> by_style;
  Methods curves;
  if (reference.fights) {
    dps_bridge::Session session(info, derived, goals, *reference.fights, std::move(previous), spread);
    out.coverage = session.enrich(priced, blobs.pinned_monsters(), blobs.pinned_slayer());
    for (const auto& [style, rate] :
         session.price_combat(combat_xp::farmable_providers(derived, info), priced.monster_stats, caps))
      by_style[style] = {rate.monster, rate.damage_per_hour};
    curves = combat_xp::combat_curves(
        by_style,
        [&](Sym monster, Sym style, Sym skill) {
          const MonsterStats* stats = priced.monster_stats.find(monster);
          const double* cap = caps.find(monster);
          return session.combat_curve(monster, style, skill, cap != nullptr ? std::optional(*cap) : std::nullopt,
                                      stats != nullptr ? stats->xp_multiplier() : 1.0);
        },
        priced.spells);
    OMap<double> runs = session.run_seconds();
    lay(runs, priced.run_seconds);  // what somebody wrote down still wins
    priced.run_seconds = std::move(runs);
    out.fights = session.fights();
  }
  combat_xp::CombatRates combat = combat_xp::combat_rates(derived, priced, goals, by_style, caps, info);
  append(priced.computed, bounty::methods(derived.challenges.valid, derived.index.monsters, derived.expanded, info,
                                          *blobs.courier, *blobs.bounty, priced));
  append(priced.computed, curves);
  for (const auto& [skill, rate] : combat.rates) {
    // A curve answers for the whole climb, so its flat twin would only repeat it.
    if (curves.contains(skill) || rate.value <= 0) continue;
    const std::string target = str(rate.source).substr(std::string_view("combat:").size());
    priced.computed[skill].push_back({intern(target), rate.value, std::nullopt, rate.match, "monster_stats/" + target});
  }
  priced.combat = std::move(combat.rates);
  priced.combat_damage = std::move(combat.damages);
  return out;
}

}  // namespace chunksim::costing
