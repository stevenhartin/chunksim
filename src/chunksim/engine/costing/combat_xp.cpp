#include "costing/combat_xp.hpp"

#include <algorithm>

#include "costing/instanced.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing::combat_xp {
namespace {

// Experience per point of damage, by the skill the style trains.
constexpr double kXpPerDamage = 4.0;
constexpr double kMagicXpPerDamage = 2.0;
constexpr double kHitpointsXpPerDamage = 4.0 / 3.0;
constexpr double kCastSeconds = 5 * 0.6;
// Seconds before a killed monster comes back. **An assumption, and the only
// one here** - the export has no respawn timer and neither does
// `infobox_monster`, so this is the ordinary NPC figure rather than a
// measurement. It exists to stop a kill rate assuming an endless queue: a
// chunk holding two of something cannot be farmed at 900 an hour whatever
// the gear says. Where a map holds plenty of spawns the cap does not bind
// and the number is unchanged.
constexpr double kRespawnSeconds = 30.0;

const std::string& by_name(Sym name) { return str(name); }

// The monster a combat skill would be trained on, and how fast.
struct CombatTarget {
  Sym monster = kNoSym;
  double damage_per_hour = 0;
};

// The reachable monster paying the most damage per hour, or `None`.
//
// **`chunk_info` is optional and should not be**, which is the honest state
// of this seam: without it `farmable_providers` resolves no numbered squares
// and a map holding `9551` rather than `Fight Caves` reads Tz-Kih as
// farmable. Every production caller passes one - `costing/inputs.py` does -
// and the default exists so the hand-built fixtures in
// `tests/test_combat_xp.py` need not carry an export to ask about two
// monsters. See `instanced.place_ids`.
//
// Reachability is `reachable_providers`, the same gate every other bucket is
// held to, and a monster whose kill rate is only a default is passed over -
// see the module docstring on why a guessed rate must not be multiplied by
// real hitpoints.
std::optional<CombatTarget> best_target(const Derived& derived, const Heuristics& heuristics, const OMap<double>& caps,
                                        const ChunkInfo& info) {
  std::optional<CombatTarget> best;
  for (const Sym monster : farmable_providers(derived, info)) {
    const MonsterStats* entry = heuristics.monster_stats.find(monster);
    if (entry == nullptr || entry->hitpoints <= 0) continue;
    const Rate found = heuristics.kills_per_hour(monster);
    if (found.value <= 0 || str(found.source).starts_with("default")) continue;
    const double* cap = caps.find(monster);
    const double rate = cap != nullptr && *cap > 0 ? std::min(found.value, *cap) : found.value;
    const double damage = rate * entry->hitpoints * entry->xp_multiplier();
    if (!best || damage > best->damage_per_hour) best = {monster, damage};
  }
  return best;
}

// The highest-paying spell castable at `magic_level`.
//
// By experience rather than by level: the two mostly agree, but Fire Surge
// (95, 50.5) pays less than Ice Barrage (94, 52) and picking "the highest
// level I can cast" would quietly take the worse one.
const AttackSpell* best_spell(const std::vector<AttackSpell>& spells, int magic_level) {
  const AttackSpell* best = nullptr;
  for (const AttackSpell& spell : spells) {
    if (spell.level > magic_level) continue;
    if (best == nullptr || std::tuple(spell.experience, -spell.level, std::string_view(str(spell.name))) >
                               std::tuple(best->experience, -best->level, std::string_view(str(best->name))))
      best = &spell;
  }
  return best;
}

}  // namespace

const OMap<double>& combat_skills() {
  static const OMap<double> held = [] {
    OMap<double> out;
    for (const char* skill : {"Attack", "Strength", "Defence", "Ranged"}) out[intern(skill)] = kXpPerDamage;
    out[intern("Magic")] = kMagicXpPerDamage;
    out[intern("Hitpoints")] = kHitpointsXpPerDamage;
    return out;
  }();
  return held;
}

Sym style_for(Sym skill) {
  const std::string& name = str(skill);
  if (name == "Attack" || name == "Strength" || name == "Defence") return intern("Melee");
  return name == "Ranged" || name == "Magic" ? skill : kNoSym;
}

std::vector<Sym> farmable_providers(const Derived& derived, const ChunkInfo& info) {
  const std::unordered_set<Sym> places = instanced::place_ids(info);
  std::vector<Sym> found;
  for (const Sym monster : reachable_providers(derived)) {
    const auto* where = derived.index.monsters.find(monster);
    if (where != nullptr && !where->empty() &&
        std::ranges::all_of(*where, [&](const auto& place) { return places.contains(place.first); }))
      continue;
    found.push_back(monster);
  }
  std::ranges::sort(found, {}, by_name);
  return found;
}

OMap<double> spawn_caps(const ChunkInfo& info, const Derived& derived) {
  OMap<double> caps;
  for (const auto& [monster, where] : derived.index.monsters) {
    double spawns = 0.0;
    for (const auto& [chunk, _] : where)
      if (const Value* count = mapping(info.chunk(chunk), "Monster").find(monster); count != nullptr && count->is_strict_num())
        spawns += count->num();
    if (spawns > 0) caps[monster] = spawns * 3600.0 / kRespawnSeconds;
  }
  return caps;
}

CombatRates combat_rates(const Derived& derived, const Heuristics& heuristics, const SkillLevels& levels,
                         const OMap<StyleRate>& by_style, const OMap<double>& caps, const ChunkInfo& info) {
  const auto fallback = best_target(derived, heuristics, caps, info);
  CombatRates out;
  if (by_style.empty() && !fallback) return out;
  static const Sym hitpoints = intern("Hitpoints"), magic = intern("Magic"), computed = intern("computed");
  for (const auto& [skill, per_damage] : combat_skills()) {
    const Sym style = style_for(skill);
    const StyleRate* found = style == kNoSym ? nullptr : by_style.find(style);
    double damage = 0;
    Sym monster = kNoSym;
    if (found != nullptr) {
      damage = found->damage_per_hour;
      monster = found->monster;
    } else if (skill == hitpoints && !by_style.empty()) {
      const StyleRate* best = nullptr;
      for (const auto& [_, rate] : by_style)
        if (best == nullptr || rate.damage_per_hour > best->damage_per_hour) best = &rate;
      damage = best->damage_per_hour;
      monster = best->monster;
    } else if (fallback) {
      damage = fallback->damage_per_hour;
      monster = fallback->monster;
    } else {
      continue;
    }
    double value = damage * per_damage;
    std::string source = "combat:" + str(monster);
    if (skill == magic) {
      const int* level = levels.find(magic);
      if (const AttackSpell* spell = best_spell(heuristics.spells, level == nullptr ? 1 : *level)) {
        value += spell->experience * 3600.0 / kCastSeconds;
        source += " casting " + str(spell->name);
      }
    }
    if (value > 0) {
      out.rates[skill] = {value, intern(source), computed};
      out.damages[skill] = damage;
    }
  }
  return out;
}

Methods combat_curves(const OMap<StyleRate>& styled, const Curve& curve, const std::vector<AttackSpell>& spells) {
  Methods found;
  for (const char* name : {"Attack", "Strength", "Ranged", "Magic"}) {
    const Sym skill = intern(name), style = style_for(skill);
    const StyleRate* rate = styled.find(style);
    if (rate == nullptr) continue;
    const double per_damage = *combat_skills().find(skill);
    std::vector<ComputedMethod> bands;
    for (const auto& [level, damage] : curve(rate->monster, style, skill)) {
      double value = damage * per_damage;
      std::string method = str(rate->monster);
      if (skill == intern("Magic"))
        if (const AttackSpell* spell = best_spell(spells, level)) {
          value += spell->experience * 3600.0 / kCastSeconds;
          method += " casting " + str(spell->name);
        }
      if (value > 0) bands.push_back({intern(method), value, level, intern("computed"), "monster_stats/" + str(rate->monster)});
    }
    if (!bands.empty()) found[skill] = std::move(bands);
  }
  return found;
}

OMap<double> slayer_credit(double damage, const OMap<double>& needs) {
  OMap<double> credit;
  if (damage <= 0) return credit;
  static const Sym hitpoints = intern("Hitpoints"), magic = intern("Magic");
  if (const double* need = needs.find(hitpoints); need != nullptr && *need > 0)
    credit[hitpoints] = std::min(*need, kHitpointsXpPerDamage * damage);
  std::vector<std::pair<double, Sym>> attacking;
  for (const auto& [skill, need] : needs)
    if (skill != hitpoints && need > 0) attacking.emplace_back(need, skill);
  std::ranges::sort(attacking, [](const auto& a, const auto& b) {
    return a.first != b.first ? a.first < b.first : str(a.second) < str(b.second);
  });
  double remaining = damage;
  for (const auto& [need, skill] : attacking) {
    if (remaining <= 0) break;
    const double per_damage = skill == magic ? kMagicXpPerDamage : kXpPerDamage;
    const double spent = std::min(remaining, need / per_damage);
    credit[skill] = spent * per_damage;
    remaining -= spent;
  }
  return credit;
}

double hitpoints_credit(const OMap<double>& hours, const OMap<double>& damage) {
  std::vector<double> all;
  for (const auto& [skill, _] : combat_skills()) {
    if (str(skill) == "Hitpoints") continue;
    const double *spent = hours.find(skill), *dealt = damage.find(skill);
    all.push_back((spent == nullptr ? 0.0 : *spent) * (dealt == nullptr ? 0.0 : *dealt) * kHitpointsXpPerDamage);
  }
  return py::sum(all);
}

}  // namespace chunksim::costing::combat_xp
