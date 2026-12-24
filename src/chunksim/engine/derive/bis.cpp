#include "derive/bis.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_set>

#include "derive/task_names.hpp"
#include "model/pycompat.hpp"

namespace chunksim {
namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr Stat kMelee[] = {Stat::AttackCrush, Stat::AttackSlash, Stat::AttackStab};

// Every score a style ranks by; `stat` picks the one a substyle reads.
enum class Score : std::uint8_t {
  MeleeWeapon, MeleeArmour, StyleWeapon, StyleArmour, RangedWeapon, RangedArmour, MagicWeapon,
  MagicArmour, Total, One, FlinchWeapon, FlinchArmour, StyleFlinchWeapon, StyleFlinchArmour, Weight
};
struct Style {
  const char* name;
  Score weapon, armour;
  Stat stat = Stat::Count;
  bool requires_weight = false, requires_positive = false;
};

double total_defence(const Equip& e) {
  const double parts[] = {e[Stat::DefenceCrush], e[Stat::DefenceMagic], e[Stat::DefenceRanged],
                          e[Stat::DefenceSlash], e[Stat::DefenceStab]};
  return py::sum(parts);
}
double best_melee(const Equip& e) {
  return std::max({e[Stat::AttackCrush], e[Stat::AttackSlash], e[Stat::AttackStab]});
}
double all_melee(const Equip& e) { return e[Stat::AttackCrush] + e[Stat::AttackSlash] + e[Stat::AttackStab]; }

double score(Score kind, Stat stat, const Equip& e, double ammo) {
  switch (kind) {
    case Score::MeleeWeapon: return (best_melee(e) + e[Stat::MeleeStrength] + 64) / e[Stat::AttackSpeed];
    case Score::MeleeArmour:
      return 100000 * e[Stat::MeleeStrength] + 1000 * all_melee(e) + total_defence(e);
    case Score::StyleWeapon: return (e[stat] + e[Stat::MeleeStrength] + 64) / e[Stat::AttackSpeed];
    case Score::StyleArmour: return 100000 * e[Stat::MeleeStrength] + 1000 * e[stat] + total_defence(e);
    case Score::RangedWeapon:
      return (e[Stat::AttackRanged] + e[Stat::RangedStrength] + ammo + 64) / (e[Stat::AttackSpeed] - 1);
    case Score::RangedArmour:
      return 100000 * e[Stat::RangedStrength] + 1000 * e[Stat::AttackRanged] + total_defence(e);
    case Score::MagicWeapon: return 1000 * e[Stat::MagicDamage] + e[Stat::AttackMagic];
    case Score::MagicArmour:
      return 100000 * e[Stat::MagicDamage] + 1000 * e[Stat::AttackMagic] + total_defence(e);
    case Score::Total: return total_defence(e);
    case Score::One: return e[stat];
    case Score::FlinchWeapon: return best_melee(e) + e[Stat::MeleeStrength];
    case Score::FlinchArmour: return 1000 * e[Stat::MeleeStrength] + all_melee(e);
    case Score::StyleFlinchWeapon: return e[stat] + e[Stat::MeleeStrength];
    case Score::StyleFlinchArmour: return 1000 * e[Stat::MeleeStrength] + e[stat];
    case Score::Weight: return -e[Stat::Weight];
  }
  return 0;
}

std::vector<Style> active_styles(const Dict& rules) {
  const bool split = flag(rules, "Show Best in Slot Melee Style Tasks");
  std::vector<Style> out;
  if (split) {
    out.push_back({"Stab", Score::StyleWeapon, Score::StyleArmour, Stat::AttackStab});
    out.push_back({"Slash", Score::StyleWeapon, Score::StyleArmour, Stat::AttackSlash});
    out.push_back({"Crush", Score::StyleWeapon, Score::StyleArmour, Stat::AttackCrush});
  } else {
    out.push_back({"Melee", Score::MeleeWeapon, Score::MeleeArmour});
  }
  out.push_back({"Ranged", Score::RangedWeapon, Score::RangedArmour});
  out.push_back({"Magic", Score::MagicWeapon, Score::MagicArmour});
  if (flag(rules, "Show Best in Slot Prayer Tasks"))
    out.push_back({"Prayer", Score::One, Score::One, Stat::Prayer, false, true});
  if (flag(rules, "Show Best in Slot Defensive Tasks")) {
    if (split) {
      out.push_back({"Stab Tank", Score::One, Score::One, Stat::DefenceStab});
      out.push_back({"Slash Tank", Score::One, Score::One, Stat::DefenceSlash});
      out.push_back({"Crush Tank", Score::One, Score::One, Stat::DefenceCrush});
    } else {
      out.push_back({"Melee Tank", Score::Total, Score::Total});
    }
    out.push_back({"Ranged Tank", Score::One, Score::One, Stat::DefenceRanged});
    out.push_back({"Magic Tank", Score::One, Score::One, Stat::DefenceMagic});
  }
  if (flag(rules, "Show Best in Slot Flinching Tasks")) {
    if (split) {
      out.push_back({"Stab Flinch", Score::StyleFlinchWeapon, Score::StyleFlinchArmour, Stat::AttackStab});
      out.push_back({"Slash Flinch", Score::StyleFlinchWeapon, Score::StyleFlinchArmour, Stat::AttackSlash});
      out.push_back({"Crush Flinch", Score::StyleFlinchWeapon, Score::StyleFlinchArmour, Stat::AttackCrush});
    } else {
      out.push_back({"Flinch", Score::FlinchWeapon, Score::FlinchArmour});
    }
  }
  if (flag(rules, "Show Best in Slot Weight Tasks"))
    out.push_back({"Weight Reducing", Score::Weight, Score::Weight, Stat::Count, true});
  return out;
}

struct Held {  // what a slot wears, and the ammo it was scored with
  Sym item = kNoSym, ammo = kNoSym;
};
struct Winner : Held {
  double score = 0;
};
using Slots = OMap<Held>;

struct SetEffect {
  std::vector<Sym> armour, weapons, slots;
  Sym amplifier = kNoSym;
  double bare = 1, amplified = 1;
};

// `codeItems.ammoTools` (`ammo -> {weapon: True}`) turned round, once: weapon -> what it fires.
OMap<std::vector<Sym>> build_ammo_index(const Dict& ammo_tools) {
  OMap<std::vector<Sym>> index;
  for (const auto& [ammo, weapons] : ammo_tools) {
    if (str(ammo) == "No ammo" || weapons.as_dict() == nullptr) continue;
    for (const auto& [weapon, _] : *weapons.dict) index[weapon].push_back(ammo);
  }
  return index;
}

// An item's `formatted_name`, or its lowercased name; `equip` is null for what is not worn.
std::string format_equip(const Equip* equip, std::string_view item_name) {
  return equip != nullptr ? str(equip->formatted) : py::lower(item_name);
}
std::string bis_task_name(std::string_view item_name, const Equip* equip) {
  return "Obtain" + article_for(item_name) + "~|" + format_equip(equip, item_name) + "|~";
}

std::vector<Sym> syms(std::initializer_list<const char*> names) {
  std::vector<Sym> out;
  for (const char* name : names) out.push_back(intern(name));
  return out;
}

double melee_dps(const std::vector<const Equip*>& worn, std::span<const Stat> stats, double speed,
                 double multiplier) {
  const auto sum = [&worn](Stat stat) {
    std::vector<double> parts;
    for (const Equip* e : worn) parts.push_back((*e)[stat]);
    return py::sum(parts);
  };
  double attack = -kInf;
  for (const Stat stat : stats) attack = std::max(attack, sum(stat));
  const double strength = sum(Stat::MeleeStrength);
  const double max_hit = std::floor(std::floor(0.5 + 110 * (strength + 64) / 640) * multiplier);
  const double roll = std::floor(107 * (attack + 64)) * multiplier;
  const double chance = 1 - 578 / (2 * (roll + 1));
  return chance * (max_hit / 2) / ((speed != 0 ? speed : 4) * 0.6);
}

// `re.compile(r"~\|(.+?)\|~").search`
std::optional<std::string_view> marked_item(std::string_view text) {
  const std::size_t at = text.find("~|");
  if (at == std::string_view::npos) return std::nullopt;
  const std::size_t end = text.find("|~", at + 3);
  if (end == std::string_view::npos) return std::nullopt;
  return text.substr(at + 2, end - at - 2);
}

class Picker {
 public:
  Picker(const ChunkInfo& info, const SourceTable& items, const Nested& valid, const BisInputs& in)
      : info_(info), items_(items), valid_(valid), in_(in) {
    unarmed_[intern("Built-in")] = intern("secondary-Nonskill");
    order_completed_first();
    ammo_ = build_ammo_index(mapping(info.code_items(), "ammoTools"));
    for (const Equip* e : equipment_) usable_[e->name] = candidate(*e);
    effect_.armour = syms({"Obsidian helmet", "Obsidian platebody", "Obsidian platelegs"});
    effect_.weapons = syms({"Toktz-xil-ek", "Toktz-xil-ak", "Tzhaar-ket-em", "Tzhaar-ket-om"});
    effect_.slots = syms({"head", "body", "legs", "weapon", "2h"});
    effect_.amplifier = intern("Berserker necklace");
    effect_.bare = 1.1;
    effect_.amplified = 1.3;
  }

  BisResult run();

 private:
  const Equip& equip(Sym name) const {
    static const Equip none;
    const Equip* found = name == kNoSym ? nullptr : info_.equipment().find(name);
    return found == nullptr ? none : *found;
  }
  const Sources* sources(Sym name) const {
    if (const Sources* found = items_.find(name)) return found;
    return name == unarmed_name_ ? &unarmed_ : nullptr;
  }
  bool wearable(Sym name) const {
    const bool* found = usable_.find(name);
    return found != nullptr && *found;
  }

  // Ticked items come first, so a tie goes to the one already owned.
  void order_completed_first() {
    for (const auto& [_, e] : info_.equipment())
      if (e.slot != kNoSym) by_text_[py::lower(str(e.formatted))] = &e;
    std::unordered_set<Sym> placed;
    for (const auto& [task, _] : in_.completed_bis) {
      const auto item = marked_item(str(task));
      if (!item) continue;
      const auto found = by_text_.find(py::lower(*item));
      if (found != by_text_.end() && placed.insert(found->second->name).second)
        equipment_.push_back(found->second);
    }
    for (const auto& [name, e] : info_.equipment())
      if (!placed.contains(name)) equipment_.push_back(&e);
    // The later of two items spelled alike is the one a name resolves to, in
    // whichever order they now stand.
    by_text_.clear();
    for (const Equip* e : equipment_)
      if (e->slot != kNoSym) by_text_[py::lower(str(e->formatted))] = e;
  }

  bool candidate(const Equip& e) const {
    const Sources* from = sources(e.name);
    return from != nullptr && requirements_met(e) && unlocked(e.name) && consumable_met(e, *from) &&
           reachable(*from);
  }
  bool requirements_met(const Equip& e) const {
    if (!e.requirements.empty() && flag(in_.rules, "Skiller")) return false;
    for (const auto& [skill, level] : e.requirements) {
      if (sub(valid_, skill).empty()) {
        const Value* passive = in_.passive_skill.find(skill);
        if (passive == nullptr || !passive->is_num() || passive->num() < level) return false;
      }
      const Value* cap = in_.max_skill.find(skill);
      if (cap != nullptr && cap->is_num() && cap->num() < level) return false;
    }
    return true;
  }
  bool unlocked(Sym item) const {
    const Value* entries = unlocks_.find(item);
    if (entries == nullptr || entries->as_list() == nullptr) return true;
    for (const Value& entry : *entries->list) {
      if (entry.as_dict() == nullptr) continue;
      for (const auto& [task, skill] : *entry.dict)
        if (!skill.is_str() || !sub(valid_, skill.s).contains(task)) return false;
    }
    return true;
  }
  bool consumable_met(const Equip& e, const Sources& from) const {
    if (!e.consumable || !flag(in_.rules, "Consumable Primary BiS")) return true;
    return std::ranges::any_of(from, [](const auto& s) { return !str(s.second).starts_with("secondary-"); });
  }
  bool reachable(const Sources& from) const {
    for (const auto& [source, tag] : from) {
      const std::string& text = str(tag);
      const std::size_t dash = text.find('-');
      if (dash == std::string::npos || crafted_) return true;
      const Sym skill = intern(std::string_view(text).substr(dash + 1));
      if (!is_processing_skill(skill)) return true;
      const Challenge* c = info_.challenge(skill, source);
      if (c != nullptr && flag(*c->raw, "NoXp")) return true;
    }
    return false;
  }

  OMap<Winner> best_for(const Style& style) const {
    OMap<Winner> winners;
    const bool ranged = std::string_view(style.name) == "Ranged";
    for (const Equip* e : equipment_) {
      if ((style.requires_weight && !e->has_weight) || !wearable(e->name) || e->slot == kNoSym) continue;
      const bool weapon = (*e)[Stat::AttackSpeed] > 0;
      Winner made{{e->name, kNoSym}, 0};
      double ammo = 0;
      if (ranged && weapon) {
        if (const auto* choices = ammo_.find(e->name)) {
          double best = -kInf;
          for (const Sym choice : *choices) {
            if (!wearable(choice)) continue;
            if (const double strength = equip(choice)[Stat::RangedStrength]; strength > best) {
              best = strength;
              made.ammo = choice;
            }
          }
          if (made.ammo == kNoSym) continue;
          ammo = best;
        }
      }
      made.score = score(weapon ? style.weapon : style.armour, style.stat, *e, ammo);
      if (style.requires_positive && made.score <= 0) continue;
      const Winner* held = winners.find(e->slot);
      if (held == nullptr || made.score > held->score) winners[e->slot] = made;
    }
    return winners;
  }

  // Either the two-handed weapon or the weapon and shield, never both; `saved`
  // is the loser, which `1H and 2H` still lists.
  std::pair<Slots, Slots> finalize(const OMap<Winner>& winners, const Style& style, bool dual) const {
    const Winner *two = winners.find(two_), *weapon = winners.find(weapon_), *shield = winners.find(shield_);
    Slots out, saved;
    for (const auto& [slot, held] : winners)
      if (slot != two_ && slot != weapon_ && slot != shield_ && slot != ammo_slot_) out[slot] = held;
    const auto power = [&](const Equip& e, Sym ammo) {
      return e[Stat::AttackSpeed] > 0
                 ? score(style.weapon, style.stat, e, equip(ammo)[Stat::RangedStrength])
                 : 0.0;
    };
    const double two_power = two == nullptr ? -kInf : power(equip(two->item), two->ammo);
    double pair_power = 0;
    if (weapon != nullptr) {
      Equip both = equip(weapon->item);
      if (shield != nullptr) {
        const Equip& other = equip(shield->item);
        for (std::size_t i = 0; i < both.stats.size(); ++i)
          if (i != static_cast<std::size_t>(Stat::AttackSpeed)) both.stats[i] += other.stats[i];
      }
      pair_power = power(both, weapon->ammo);
    }
    Sym paired = kNoSym;
    if (two != nullptr && two_power > pair_power) {
      out[dual ? two_ : weapon_] = *two;
      paired = two->ammo;
      if (dual && weapon != nullptr) saved[weapon_] = *weapon;
      if (dual && shield != nullptr) saved[shield_] = {shield->item, kNoSym};
    } else {
      if (weapon != nullptr) {
        paired = weapon->ammo;
        out[weapon_] = *weapon;
      }
      if (shield != nullptr) out[shield_] = {shield->item, kNoSym};
      if (dual && two != nullptr) saved[two_] = *two;
    }
    if (paired != kNoSym) out[ammo_slot_] = {paired, kNoSym};
    return {std::move(out), std::move(saved)};
  }

  Slots with_set_effect(Slots worn, const Style& style) const {
    std::vector<Stat> stats;
    const std::string_view name = style.name;
    if (name == "Melee") stats.assign(std::begin(kMelee), std::end(kMelee));
    else if (name == "Stab" || name == "Slash" || name == "Crush") stats = {style.stat};
    else return worn;
    for (const Sym piece : effect_.armour)
      if (!wearable(piece)) return worn;
    const auto speed_of = [&](Sym item) {
      const double speed = equip(item)[Stat::AttackSpeed];
      return speed != 0 ? speed : 4.0;
    };
    Sym weapon = kNoSym;
    double rank = -kInf;
    for (const Sym choice : effect_.weapons) {
      if (!wearable(choice)) continue;
      const Equip& e = equip(choice);
      const double power = (best_melee(e) + e[Stat::MeleeStrength] + 64) / speed_of(choice);
      if (weapon == kNoSym || power > rank) {
        weapon = choice;
        rank = power;
      }
    }
    if (weapon == kNoSym) return worn;
    std::vector<const Equip*> before;
    for (const auto& [_, held] : worn) before.push_back(&equip(held.item));
    double speed = 4;
    if (const Held* held = worn.find(two_)) speed = speed_of(held->item);
    else if (const Held* one = worn.find(weapon_)) speed = speed_of(one->item);

    std::vector<Sym> pieces = effect_.armour, claimed = effect_.slots;
    pieces.push_back(weapon);
    const bool amplified = wearable(effect_.amplifier);
    if (amplified) {
      pieces.push_back(effect_.amplifier);
      claimed.push_back(intern("neck"));
    }
    Slots replaced;
    std::vector<const Equip*> after;
    for (const auto& [slot, held] : worn)
      if (std::ranges::find(claimed, slot) == claimed.end()) {
        replaced[slot] = held;
        after.push_back(&equip(held.item));
      }
    for (const Sym piece : pieces) after.push_back(&equip(piece));
    if (melee_dps(after, stats, speed_of(weapon), amplified ? effect_.amplified : effect_.bare) <=
        melee_dps(before, stats, speed, 1.0))
      return worn;
    for (const Sym piece : pieces)
      if (const Sym slot = equip(piece).slot; slot != kNoSym) replaced[slot] = {piece, kNoSym};
    return replaced;
  }

  void outdated(BisResult& out) const;

  const ChunkInfo& info_;
  const SourceTable& items_;
  const Nested& valid_;
  const BisInputs& in_;
  const Dict& unlocks_ = mapping(mapping(info_.data(), "taskUnlocks"), "Items");
  const bool crafted_ = flag(in_.rules, "Wield Crafted Items");
  const Sym unarmed_name_ = intern("Unarmed"), two_ = intern("2h"), weapon_ = intern("weapon"),
            shield_ = intern("shield"), ammo_slot_ = intern("ammo");
  Sources unarmed_;
  std::vector<const Equip*> equipment_;
  std::unordered_map<std::string, const Equip*> by_text_;
  OMap<std::vector<Sym>> ammo_;
  OMap<bool> usable_;
  SetEffect effect_;
};

void Picker::outdated(BisResult& out) const {
  for (const auto& [task, _] : in_.completed_bis) {
    if (out.tasks.contains(task)) continue;
    const auto item = marked_item(str(task));
    if (!item) continue;
    const auto found = by_text_.find(py::lower(*item));
    if (found == by_text_.end()) continue;
    const Equip& old = *found->second;
    const Sym slot = old.slot == two_ ? weapon_ : old.slot;
    std::map<std::string, Sym> upgrades;
    for (const auto& [key, pick] : out.picks) {
      const std::string& text = str(key);
      const std::size_t dash = text.rfind('-');
      if (std::string_view(text).substr(dash + 1) == str(slot) && pick != old.name)
        upgrades[text.substr(0, dash)] = pick;
    }
    if (upgrades.empty()) continue;
    std::string note = "superseded by ";
    for (const auto& [style, pick] : upgrades) {
      if (note.size() > 14) note += ", ";
      note += style + ": " + str(pick);
    }
    out.outdated[task] = intern(note);
    out.slots[task] = slot;
  }
}

BisResult Picker::run() {
  BisResult out;
  struct Shared {
    Sym slot, item;
    std::string styles;
  };
  std::vector<Shared> shared;
  const bool dual = flag(in_.rules, "Show Best in Slot 1H and 2H");
  for (const Style& style : active_styles(in_.rules)) {
    auto [won, saved] = finalize(best_for(style), style, dual);
    Slots worn = with_set_effect(std::move(won), style);
    for (const auto& [slot, held] : saved) worn[slot] = held;
    for (const auto& [slot, held] : worn) {
      out.picks[intern(py::replace_all(style.name, " ", "_") + "-" + str(slot))] = held.item;
      const auto at = std::ranges::find_if(
          shared, [&](const Shared& s) { return s.slot == slot && s.item == held.item; });
      // The zero-width space is upstream's, and lets a long label wrap.
      if (at != shared.end()) at->styles += std::string("/\u200b") + style.name;
      else shared.push_back({slot, held.item, style.name});
    }
  }
  for (const Shared& pick : shared) {
    const std::string& name = str(pick.item);
    const Equip* e = info_.equipment().find(pick.item);
    const Sym task = intern(bis_task_name(name, e));
    out.tasks[task] = intern(pick.styles + " BiS " + str(pick.slot));
    out.slots[task] = pick.slot;
  }
  for (const auto& [task, label] : out.tasks)
    (in_.completed_bis.contains(task) ? out.completed : out.active)[task] = label;
  outdated(out);
  for (const auto& [task, _] : in_.checked_bis)
    if (out.completed.contains(task) || out.outdated.contains(task)) out.current_chunk.push_back(task);
  return out;
}

}  // namespace

std::string article_for(std::string_view name) {
  const std::string lower = py::lower(name);
  if (lower.ends_with('s')) return " ";
  if (lower.ends_with(')') &&
      py::strip(std::string_view(lower).substr(0, lower.find('('))).ends_with('s'))
    return " ";
  return !lower.empty() && std::string_view("aeiou").find(lower[0]) != std::string_view::npos ? " an " : " a ";
}

std::string bis_display_name(std::string_view task, std::string_view slot, bool current_chunk) {
  std::string out = strip_task_markup(task);
  if (!slot.empty()) out = "[" + std::string(slot) + "] " + out;
  if (current_chunk) out += " " + std::string(kCurrentChunkSuffix);
  return out;
}

BisResult compute_bis(const ChunkInfo& info, const SourceTable& items, const Nested& valid,
                      const BisInputs& in) {
  return Picker(info, items, valid, in).run();
}

}  // namespace chunksim
