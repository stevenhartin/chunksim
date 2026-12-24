#include "costing/heuristics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "model/pycompat.hpp"
#include "model/rates.hpp"

namespace chunksim::costing {
namespace {

using Table = std::initializer_list<std::pair<const char*, double>>;
OMap<double> table(Table entries) {
  OMap<double> out;
  for (const auto& [name, value] : entries) out[intern(name)] = value;
  return out;
}

// Units a shop sells at once, where its price is for the bundle.
const OMap<OMap<double>>& shop_bundles() {
  static const OMap<OMap<double>> bundles = [] {
    OMap<OMap<double>> out;
    out[intern("PvP Arena Rewards")] = table({{"Blighted surge sack", 50.0}});
    out[intern("Ranging Guild Ticket Exchange")] =
        table({{"Barb bolttips", 30.0}, {"Rune arrow", 50.0}, {"Adamant javelin", 20.0}});
    return out;
  }();
  return bundles;
}
double bundle(Sym shop, Sym item) {
  const OMap<double>* items = shop_bundles().find(shop);
  const double* found = items == nullptr ? nullptr : items->find(item);
  return found == nullptr ? 1.0 : *found;
}

const OMap<OMap<ShopPrice>>& default_shop_prices() {
  static const OMap<OMap<ShopPrice>> prices = [] {
    OMap<OMap<ShopPrice>> out;
    const auto shop = [&out](const char* name, const char* currency, Table items) {
      for (const auto& [item, price] : items) out[intern(name)][intern(item)] = {price, intern(currency), {}, {}};
    };
    shop("~|Castle Wars Ticket Exchange|~", "Castle Wars ticket",
         {{"Decorative helm (red)", 4.0},
          {"Decorative armour (red platebody)", 8.0},
          {"Decorative shield (red)", 6.0},
          {"Decorative helm (white)", 40.0},
          {"Decorative armour (white platebody)", 80.0},
          {"Decorative shield (white)", 60.0},
          {"Decorative helm (gold)", 400.0},
          {"Decorative armour (gold platebody)", 800.0},
          {"Decorative shield (gold)", 600.0}});
    shop("Malignius Mortifer", "Coins", {{"Magic secateurs", 40000.0}});
    shop("~|Pizazz points|~*", "Pizazz points",
         {{"Infinity hat", 4100.0},
          {"Infinity top", 5250.0},
          {"Infinity bottoms", 6400.0},
          {"Infinity gloves", 2075.0},
          {"Infinity boots", 1560.0}});
    return out;
  }();
  return prices;
}

const OMap<double>& default_kph() {
  static const OMap<double> out = table({{"boss", 20.0}, {"slayer", 60.0}, {"regular", 150.0}});
  return out;
}
Rate defaulted_kph(std::string_view kind) {
  return {*default_kph().find(intern(kind)), intern("default:" + std::string(kind))};
}

double number(const Value* value, double fallback) {
  return value != nullptr && value->is_strict_num() ? value->num() : fallback;
}
double number(const Dict& entry, std::string_view key, double fallback) { return number(get(entry, key), fallback); }
int whole(const Dict& entry, std::string_view key) { return static_cast<int>(number(entry, key, 1.0)); }
std::optional<double> optional(const Dict& entry, std::string_view key) {
  const Value* value = get(entry, key);
  if (value == nullptr || !value->is_strict_num()) return std::nullopt;
  return value->num();
}
// `str(entry.get(key) or fallback)`.
Sym text(const Dict& entry, std::string_view key, std::string_view fallback = "") {
  const Value* value = get(entry, key);
  if (value == nullptr || !value->truthy()) return intern(fallback);
  return value->is_str() ? value->s : intern(rates::py_str(*value));
}

template <class Visit>
void entries(const Dict& config, std::string_view section, Visit&& visit) {
  for (const auto& [name, value] : mapping(config, section))
    if (value.as_dict() != nullptr) visit(name, *value.dict);
}
template <class Visit>  // a list's named rows
void rows(const Dict& config, std::string_view section, Visit&& visit) {
  const Value* found = get(config, section);
  if (found == nullptr || found->as_list() == nullptr) return;
  for (const Value& row : *found->list)
    if (row.as_dict() != nullptr)
      if (const Value* name = get(*row.dict, "name"); name != nullptr && name->truthy()) visit(*row.dict);
}
void numbers(const Dict& branch, OMap<double>& out) {
  for (const auto& [name, value] : branch)
    if (value.is_strict_num()) out[name] = value.num();
}
Rate rate(const Dict& entry) {
  return {number(entry, "value", 0.0), text(entry, "source", "default"), text(entry, "match", "default")};
}

}  // namespace

const OMap<double>& rarity_probability() {
  static const OMap<double> out = table(
      {{"always", 1.0}, {"common", 1.0 / 8}, {"uncommon", 1.0 / 32}, {"rare", 1.0 / 128}, {"very rare", 1.0 / 512}});
  return out;
}
const OMap<double>& default_currency_per_hour() {
  static const OMap<double> out = table({{"Coins", 500000.0},
                                         {"Tokkul", 25000.0},
                                         {"Mark of grace", 18.1},
                                         {"Abyssal pearls", 40.0},
                                         {"Tithe", 80.0},
                                         {"Zeal Tokens", 200.0},
                                         {"Castle Wars ticket", 60.0 / 11.0},
                                         {"~|Pizazz points|~*:Pizazz points", 19385.0 / 15.7},
                                         {"Mahogany Homes Reward Shop:Points", 100.0},
                                         {"PvP Arena Rewards:Points", 360.0},
                                         {"Archery ticket", 45000.0 / 5.0}});
  return out;
}

QuestRate Heuristics::quest_hours(Sym quest) const {
  const QuestRate* found = quests.find(quest);
  return found == nullptr ? QuestRate{} : *found;
}
Rate Heuristics::kills_per_hour(Sym monster) const {
  if (const Rate* found = monsters.find(monster)) return *found;
  if (boss_monsters.contains(monster)) return defaulted_kph("boss");
  if (slayer_monsters.contains(monster)) return defaulted_kph("slayer");
  return defaulted_kph("regular");
}
std::optional<double> Heuristics::shop_seconds(Sym shop, Sym item) const {
  const OMap<ShopPrice>* items = shop_prices.find(shop);
  const ShopPrice* entry = items == nullptr ? nullptr : items->find(item);
  if (entry == nullptr) return std::nullopt;
  const std::optional<double> rate = currency_rate(entry->currency, shop);
  if (!rate || *rate <= 0) return std::nullopt;
  return entry->price * 3600.0 / *rate;
}
std::optional<double> Heuristics::currency_rate(Sym currency, Sym shop) const {
  std::string at;
  if (shop != kNoSym && !str(shop).empty()) at = str(shop) + ":" + str(currency);
  if (!at.empty())
    if (const double* found = currency_per_hour.find(intern(at))) return *found;
  if (!str(currency).empty())
    if (const double* found = currency_per_hour.find(currency)) return *found;
  const std::string first = py::lower(at), second = py::lower(str(currency));
  for (const auto& [name, rate] : currency_per_hour)
    if (const std::string lowered = py::lower(str(name)); lowered == first || lowered == second) return rate;
  return std::nullopt;
}
double Heuristics::conversion_seconds(Sym item) const {
  const ShopPrice* entry = conversion_fees.find(item);
  if (entry == nullptr) return 0.0;
  const std::optional<double> rate = currency_rate(entry->currency);
  if (!rate || *rate <= 0) return std::numeric_limits<double>::infinity();
  return entry->price * 3600.0 / *rate;
}
Rate Heuristics::xp_per_hour(Sym task, Sym skill) const {
  const OMap<Rate>* skills = training.find(task);
  const Rate* found = skills == nullptr ? nullptr : skills->find(skill);
  return found == nullptr ? Rate{kDefaultXpPerHour} : *found;
}
double Heuristics::slayer_points(Sym master) const {
  static const OMap<double> points = table({{"Turael", 0.0}, {"Spria", 0.0}, {"Mazchna", 6.0}, {"Vannaka", 8.0},
                                            {"Chaeldar", 10.0}, {"Nieve", 12.0}, {"Duradel", 15.0},
                                            {"Konar quo Maten", 18.0}, {"Krystilia", 25.0}, {"Mortimer", 0.0}});
  if (const double* found = master_points.find(master)) return *found;
  const double* found = points.find(master);
  return found == nullptr ? 0.0 : *found;
}
double Heuristics::slayer_skip_cost(Sym master) const {
  if (const double* found = master_skip_costs.find(master)) return *found;
  const std::string& name = str(master);
  if (name == "Turael" || name == "Spria") return 0.0;  // they reset the streak instead
  return name == "Mortimer" ? 100.0 : kDefaultSkipCost;
}
std::optional<double> Heuristics::rarity(std::string_view word) const {
  const double* found = rarities.find(intern(py::lower(py::strip(word))));
  if (found == nullptr) return std::nullopt;
  return *found;
}

double streak_factor(const std::map<int, double>& bonuses) {
  if (bonuses.empty()) return 1.0;
  const int cycle = bonuses.rbegin()->first;
  double total = 0.0;
  for (int task = 1; task <= cycle; ++task) {
    std::optional<double> multiple;  // only the best of the milestones hit is paid
    for (const auto& [interval, bonus] : bonuses)
      if (task % interval == 0) multiple = std::max(multiple.value_or(bonus), bonus);
    total += multiple.value_or(1.0);
  }
  return total / cycle;
}
double streak_factor() {
  static const double standard = streak_factor({{10, 5.0}, {50, 15.0}, {100, 25.0}, {250, 35.0}, {1000, 50.0}});
  return standard;
}

std::string activity_name(std::string_view task) {
  // `~\|([^|]*)\|~`: the first span with no bar inside it.
  for (std::size_t at = task.find("~|"); at != std::string_view::npos; at = task.find("~|", at + 1)) {
    const std::size_t end = task.find('|', at + 2);
    if (end != std::string_view::npos && end + 1 < task.size() && task[end + 1] == '~')
      return std::string(py::strip(task.substr(at + 2, end - at - 2)));
  }
  return std::string(py::strip(task));
}

const Dict* merge(const Dict& scraped, const Dict& overrides, Arena& arena) {
  Dict* merged = arena.dict();
  *merged = scraped;
  for (const auto& [key, value] : overrides) {
    const Value* existing = merged->find(key);
    const bool both = existing != nullptr && existing->as_dict() != nullptr && value.as_dict() != nullptr;
    const Value next = both ? Value::of(merge(*existing->dict, *value.dict, arena)) : value;
    (*merged)[key] = next;
  }
  return merged;
}

Heuristics load(const Dict& config, std::unordered_set<Sym> boss_monsters, std::unordered_set<Sym> slayer_monsters) {
  Heuristics out;
  out.boss_monsters = std::move(boss_monsters);
  out.slayer_monsters = std::move(slayer_monsters);
  entries(config, "quests", [&](Sym name, const Dict& e) {
    out.quests[name] = {number(e, "hours", kDefaultQuestHours), text(e, "length"), text(e, "difficulty"),
                        text(e, "source", "default")};
  });
  entries(config, "monsters", [&](Sym name, const Dict& e) { out.monsters[name] = rate(e); });
  entries(config, "superiors", [&](Sym name, const Dict& e) {
    if (const Value* base = get(e, "base"); base != nullptr && base->truthy())
      out.superiors[name] = {name, text(e, "base"), number(e, "spawn_rate", kDefaultSuperiorSpawnRate)};
  });
  entries(config, "training", [&](Sym task, const Dict& skills) {
    OMap<Rate>& held = out.training[task];
    for (const auto& [skill, e] : skills)
      if (e.as_dict() != nullptr) held[skill] = rate(*e.dict);
  });
  entries(config, "slayer", [&](Sym master, const Dict& tasks) {
    OMap<SlayerTask>& held = out.slayer[master];
    for (const auto& [name, value] : tasks) {
      if (value.as_dict() == nullptr) continue;
      const Dict& e = *value.dict;
      held[name] = {number(e, "mean_count", 0.0),     number(e, "xp_per_kill", 0.0), number(e, "kills_per_hour", 0.0),
                    text(e, "source", "default"), number(e, "extended_count", 0.0), flag(e, "extended")};
    }
  });
  entries(config, "wait", [&](Sym master, const Dict& tasks) { numbers(tasks, out.wait_hours[master]); });
  entries(config, "masters", [&](Sym master, const Dict& e) {
    if (const auto points = optional(e, "points")) out.master_points[master] = *points;
    if (const auto cost = optional(e, "skip_cost")) out.master_skip_costs[master] = *cost;
  });
  for (const auto& [word, value] : mapping(config, "rarities"))
    if (value.is_strict_num()) out.rarities[intern(py::lower(str(word)))] = value.num();
  rows(config, "crops", [&](const Dict& e) {
    out.crops.push_back({text(e, "name"), text(e, "patch"), whole(e, "level"), number(e, "experience", 0.0),
                         number(e, "plant_experience", 0.0), text(e, "seed"), number(e, "seeds_per_patch", 1.0)});
  });
  rows(config, "bones", [&](const Dict& e) {
    out.bones.push_back({text(e, "name"), number(e, "experience", 0.0), whole(e, "level")});
  });
  rows(config, "altars", [&](const Dict& e) {
    out.altars.push_back({text(e, "name"), number(e, "base", 1.0), number(e, "lit", 1.0)});
  });
  rows(config, "spells", [&](const Dict& e) {
    out.spells.push_back({text(e, "name"), whole(e, "level"), number(e, "experience", 0.0), text(e, "spellbook")});
  });
  numbers(mapping(config, "farming"), out.farming_schedule);
  numbers(mapping(config, "actions"), out.action_seconds);
  numbers(mapping(config, "runs"), out.run_seconds);
  numbers(mapping(config, "currencies"), out.currency_per_hour);
  for (const auto& [level, value] : mapping(config, "gotr"))
    if (const std::string& digits = str(level);
        !digits.empty() && digits.find_first_not_of("0123456789") == std::string::npos)
      out.gotr.emplace_back(std::stoi(digits), number(&value, 0.0));
  for (const auto& [log, value] : mapping(config, "burning")) out.burning[log] = number(&value, 0.0);
  entries(config, "pickpockets", [&](Sym npc, const Dict& e) {
    out.pickpockets[npc] = {whole(e, "level"), number(e, "experience", 0.0), number(e, "low", 0.0),
                            number(e, "high", 0.0)};
  });
  entries(config, "shops", [&](Sym shop, const Dict& items) {
    OMap<ShopPrice>& held = out.shop_prices[shop];
    if (const OMap<ShopPrice>* defaults = default_shop_prices().find(shop)) held = *defaults;
    for (const auto& [item, value] : items) {
      if (value.as_dict() == nullptr) continue;
      const Dict& e = *value.dict;
      std::optional<double> stock = optional(e, "stock");
      if (stock) stock = std::trunc(*stock);
      held[item] = {number(e, "price", 0.0) / bundle(shop, item), text(e, "currency"), stock,
                    optional(e, "restock_seconds")};
    }
  });
  for (const auto& [shop, items] : default_shop_prices())
    if (!out.shop_prices.contains(shop)) out.shop_prices[shop] = items;
  entries(config, "conversions", [&](Sym item, const Dict& e) {
    out.conversion_fees[item] = {number(e, "price", 0.0), text(e, "currency"), {}, {}};
  });
  entries(config, "monster_stats", [&](Sym name, const Dict& e) {
    out.monster_stats[name] = {name, number(e, "hitpoints", 0.0), number(e, "experience_bonus", 0.0),
                               number(e, "combat_level", 0.0)};
  });
  entries(config, "spell_costs", [&](Sym task, const Dict& e) {
    MaterialCost cost{number(e, "experience", 0.0), {}, text(e, "kind"), std::nullopt};
    if (cost.experience <= 0) return;
    for (const auto& [item, quantity] : mapping(e, "items"))
      if (number(&quantity, 0.0) > 0) cost.items[item] = quantity.num();
    if (const Value* ticks = get(e, "ticks"); ticks != nullptr && ticks->type != Value::Type::Null)
      cost.ticks = number(ticks, 0.0);
    out.spell_costs[task] = std::move(cost);
  });
  return out;
}

}  // namespace chunksim::costing
