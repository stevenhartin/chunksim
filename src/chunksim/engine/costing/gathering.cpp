#include "costing/gathering.hpp"

#include <algorithm>
#include <cmath>

#include "model/pycompat.hpp"
#include "model/rates.hpp"

namespace chunksim::costing::gathering {
namespace {

Sym low(std::string_view text) { return intern(py::lower(text)); }
Sym low(Sym name) { return low(str(name)); }
bool digits(std::string_view text) {
  return !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos;
}
bool blank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
std::string_view rstrip(std::string_view text) {
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  return text;
}
std::string text_of(const Dict& row, std::string_view key) {
  const Value* value = get(row, key);
  return value == nullptr ? "" : rates::py_str(*value);
}
double num(const Dict& row, std::string_view key) { return get(row, key)->num(); }
bool has(const Dict& row, std::string_view key) { return get(row, key) != nullptr; }

// `name.split('#')[0].replace('[+]', '').replace('*', '').strip()`.
std::string clean(std::string_view name) {
  const std::string out = py::replace_all(py::replace_all(name.substr(0, name.find('#')), "[+]", ""), "*", "");
  return std::string(py::strip(out));
}

// Drops a trailing ` (Skill)`, which is how a wiki page is told from another.
std::string undisambiguated(const std::string& key) {
  static constexpr std::string_view kSkills[] = {
      "hunter", "prayer", "construction", "crafting", "cooking",     "farming", "firemaking", "fishing",
      "fletching", "magic", "mining", "runecraft", "slayer", "smithing", "thieving", "woodcutting",
      "agility", "attack", "defence", "strength", "hitpoints", "ranged", "sailing"};
  const std::string_view text = rstrip(key);
  if (text.ends_with(')')) {
    const std::size_t open = text.rfind('(');
    if (open != std::string_view::npos) {
      const std::string inside = py::lower(text.substr(open + 1, text.size() - open - 2));
      if (std::ranges::find(kSkills, inside) != std::end(kSkills)) return std::string(py::strip(text.substr(0, open)));
    }
  }
  return std::string(py::strip(key));
}

// `key` without its last word, where that is one of `words` after a space.
std::optional<std::string> without_suffix(std::string_view key, std::initializer_list<std::string_view> words) {
  const std::string lowered = py::lower(key);
  for (const std::string_view word : words)
    if (lowered.ends_with(word) && lowered.size() > word.size() && blank(lowered[lowered.size() - word.size() - 1]))
      return std::string(py::strip(key.substr(0, key.size() - word.size())));
  return std::nullopt;
}

struct JoinKey {
  std::string text;
  Sym lower;
};
using JoinKeys = std::vector<JoinKey>;

std::vector<std::string_view> raw_names(const Dict& challenge, std::string_view field) {
  std::vector<std::string_view> out;
  const Value* value = get(challenge, field);
  if (value == nullptr) return out;
  if (value->is_str()) out.push_back(str(value->s));
  if (value->as_list() != nullptr)
    for (const Value& name : *value->list)
      if (name.is_str()) out.push_back(str(name.s));
  std::erase_if(out, [](std::string_view name) { return py::strip(name).empty(); });
  return out;
}

// Upstream's name for a node the wiki files under another.
const Lut<const char*> kAliases{
    {"rocks (barronite)", "Barronite rocks"},
    {"crystals (ancient essence)", "Ancient essence crystals"},
    {"kharidian cactus (healthy)", "Kharidian cactus"},
    {"al-kharid warrior", "Al Kharid warrior"},
    {"guard (h.a.m. storeroom)", "Guard (H.A.M. Storerooms)"},
    {"underground pass", "Cage (Underground Pass, slave)"},
    {"chest (chaos druid tower)", "Chest (blood runes)"},
    {"ore stall", "Ore stall (Mor Ul Rek)"},
};
// The tasks whose own fields name nothing the wiki does.
const Lut<const char*> kTaskNodes{{"Unlock the ~|paladin|~ door", "Door (Ardougne Castle)"}};
// Where a challenge names its node, most telling first.
constexpr const char* kNameFields[] = {"Output", "Objects", "NPCs", "Monsters"};

JoinKeys join_keys(const Dict& challenge, const Families& families, std::string_view skill, std::string_view task) {
  if (const char* const* node = kTaskNodes.find(intern(task))) return {{*node, low(*node)}};
  std::vector<std::string> keys;
  const auto each = [&keys](auto&& visit) {
    for (std::size_t i = 0, held = keys.size(); i < held; ++i) visit(std::string(keys[i]));
  };
  for (const char* field : kNameFields)
    for (const std::string_view name : raw_names(challenge, field)) {
      if (const std::vector<Sym>* members = families.find(intern(py::strip(name))))
        for (const Sym member : *members) keys.push_back(str(member));
      keys.push_back(clean(name));
    }
  each([&](const std::string& key) { keys.push_back(undisambiguated(key)); });
  each([&](const std::string& key) {
    if (key.ends_with(" loot")) keys.push_back(key.substr(0, key.size() - 5));
  });
  if (const std::size_t open = task.find("~|"); open != std::string_view::npos)
    if (const std::size_t end = task.find("|~", open + 3); end != std::string_view::npos)
      keys.emplace_back(py::strip(task.substr(open + 2, end - open - 2)));
  each([&](const std::string& key) {
    keys.push_back(key.ends_with('s') && !key.ends_with("ss") ? key.substr(0, key.size() - 1) : key + "s");
  });
  if (skill == "Woodcutting")
    each([&](const std::string& key) {
      if (const auto tree = without_suffix(key, {"tree", "trees"})) keys.push_back(*tree + " logs");
    });
  if (skill == "Mining") {
    std::vector<std::string> stems;
    each([&](const std::string& key) {
      stems.push_back(without_suffix(key, {"ore", "rock", "rocks"}).value_or(std::string(py::strip(key))));
    });
    for (const char* suffix : {"", " rock", " rocks"})
      for (const std::string& stem : stems) keys.push_back(stem + suffix);
  }
  each([&](const std::string& key) {
    if (const char* const* found = kAliases.find(low(key))) keys.emplace_back(*found);
  });
  if (!skill.empty())
    each([&](const std::string& key) {
      if (key.find('(') == std::string::npos) keys.push_back(key + " (" + std::string(skill) + ")");
    });
  JoinKeys out;
  std::unordered_set<Sym> seen;
  for (std::string& key : keys)
    if (!key.empty() && seen.insert(intern(key)).second) out.push_back({key, low(key)});
  return out;
}

// The first key `find` answers for, as `(key, answer)`.
template <class Find>
auto first_of(const JoinKeys& keys, Find&& find) {
  std::pair<const JoinKey*, decltype(find(Sym{}))> out{nullptr, {}};
  for (const JoinKey& key : keys)
    if (const auto found = find(key.lower)) return std::pair{&key, found};
  return out;
}

Sym loop_for(const Tables& tables, Sym skill, Sym key) {
  const OMap<Sym>* loops = tables.skill_loops.find(skill);
  const Sym* found = loops == nullptr ? nullptr : loops->find(key);
  return found == nullptr ? intern("") : *found;
}

// What one action pays and which loop it is: the calculator's row under any
// key, before the infobox's under any.
Paid experience_for(const Tables& tables, Sym skill, const JoinKeys& keys) {
  const OMap<Paid>* by_name = tables.experience.find(skill);
  if (const auto listed = first_of(keys, [&](Sym key) { return by_name == nullptr ? nullptr : by_name->find(key); }); listed.first)
    return *listed.second;
  if (const auto* info = tables.skill_info.find(skill))
    if (const auto found = first_of(keys, [&](Sym key) { return info->find(key); }); found.first)
      return {found.second->second, loop_for(tables, skill, found.first->lower)};
  return {0.0, intern("")};
}

double geometric(double start, double end, double weight) {
  constexpr double kFloor = 0.01;
  return std::exp(std::log(std::max(start, kFloor)) * (1.0 - weight) + std::log(std::max(end, kFloor)) * weight);
}

// Several rolls inside one action: this node's share, what it pays, and the
// chance of catching anything at all.
struct Cascade {
  double marginal, experience, caught;
};
std::optional<Cascade> cascade(const Tables& tables, Sym skill, const std::vector<const char*>& order,
                               std::string_view node, int level) {
  const std::string wanted = py::lower(node);
  double survive = 1.0, expected = 0.0, marginal = 0.0;
  for (const char* name : order) {
    const std::vector<Curve>* curves = tables.curve(name);
    const Paid* figure = tables.paid(str(skill), name);
    if (curves == nullptr || figure == nullptr) return std::nullopt;
    const double chance = success_chance(level, curves->front().low, curves->front().high);
    expected += survive * chance * figure->experience;
    if (py::lower(name) == wanted) marginal = survive * chance;
    survive *= 1.0 - chance;
  }
  if (marginal <= 0 || expected <= 0) return std::nullopt;
  return Cascade{marginal, expected / marginal, 1.0 - survive};
}

double units_worked(const Tables& tables, const SkillProfile& profile, Sym skill, Sym kind, Sym node, int level) {
  if (const double* found = profile.worked_at.find(node)) return *found;
  const double* extra = profile.parallel_bonus.find(node);
  const double bonus = extra == nullptr ? 0.0 : *extra;
  if (const double* flat = profile.worked_by_kind.find(kind)) return *flat + bonus;
  double units = profile.worked;
  if (profile.parallel_kinds.contains(kind))
    if (const OMap<Steps>* loops = tables.parallel.find(skill)) {
      const Steps* steps = loops->find(kind);
      if (steps == nullptr) steps = loops->find(intern(""));
      if (steps != nullptr) units = units_at(*steps, level);
    }
  return units + bonus;
}

// The challenge's own `Axe[+]` or `Pickaxe[+]`, when it asks for one.
Sym tool_family(const Dict& challenge) {
  for (const std::string_view name : raw_names(challenge, "Items"))
    if (const std::string bare = clean(name); bare == "Axe" || bare == "Pickaxe") return intern(bare + "[+]");
  return kNoSym;
}

}  // namespace

Sym confirmed() { static const Sym s = intern("confirmed"); return s; }
Sym inferred() { static const Sym s = intern("inferred"); return s; }
Sym modelled() { static const Sym s = intern("modelled"); return s; }
Sym guess() { static const Sym s = intern("guess"); return s; }

double success_chance(int level, double low, double high) {
  const int capped = std::max(1, std::min(level, 99));
  const double raw = low * (99 - capped) / 98 + high * (capped - 1) / 98 + 0.5;
  return std::max(0.0, std::min(1.0, (1 + std::floor(raw)) / 256));
}
const Curve& tool_curve(const std::vector<Curve>& curves, const SkillProfile& profile, Sym tool, int opens) {
  if (profile.tool_tiers && tool != kNoSym) {
    const std::string lowered = py::lower(str(tool));
    const std::string tier = lowered.substr(0, lowered.find(' '));
    for (const Curve& series : curves)
      if (py::lower(py::strip(series.label)) == tier) return series;
    return curves.front();
  }
  if (opens > 0)
    for (const Curve& series : curves)
      if (series.requirement == opens) return series;
  return curves.front();
}

double units_at(const Steps& steps, int level) {
  double allowed = 1.0;
  for (const auto& [opens, units] : steps)
    if (level >= opens) allowed = units;
  return allowed;
}
double duty_cycle(double despawn, double respawn, double nodes) {
  if (despawn <= 0 || respawn <= 0 || nodes <= 0) return 1.0;
  const double active = nodes * despawn;
  const double waiting = std::max(0.0, respawn - (nodes - 1.0) * despawn);
  return active + waiting > 0 ? active / (active + waiting) : 1.0;
}
std::vector<int> levels_from(int opens) {
  std::vector<int> out{opens};
  for (const int step : kCurveSteps)
    if (step > opens) out.push_back(step);
  return out;
}

// A node listed with no series has no chart, which is not the same as having an empty one.
const std::vector<Curve>* series_of(const OMap<std::vector<Curve>>& curves, Sym name) {
  const std::vector<Curve>* found = curves.find(name);
  return found == nullptr || found->empty() ? nullptr : found;
}
const std::vector<Curve>* Tables::curve(std::string_view name) const { return series_of(curves, low(name)); }
const Paid* Tables::paid(std::string_view skill, std::string_view name) const {
  const OMap<Paid>* held = experience.find(intern(skill));
  return held == nullptr ? nullptr : held->find(low(name));
}

Tables load_tables(const Dict& raw) {
  Tables out;
  for (const auto& [page, series] : mapping(raw, "curves")) {
    if (series.as_list() == nullptr) continue;
    std::vector<Curve> read;
    for (const Value& entry : *series.list) {
      if (entry.as_dict() == nullptr || !has(*entry.dict, "low") || !has(*entry.dict, "high")) continue;
      const Dict& e = *entry.dict;
      const Value *needs = get(e, "requirement"), *from = get(e, "provenance");
      read.push_back({text_of(e, "label"), num(e, "low"), num(e, "high"),
                      needs != nullptr && needs->truthy() ? static_cast<int>(needs->num()) : 1,
                      from != nullptr && from->truthy() ? from->s : confirmed()});
    }
    if (!read.empty()) out.curves[low(page)] = std::move(read);
  }
  for (const auto& [name, entry] : mapping(raw, "cycles"))
    if (entry.as_dict() != nullptr && has(*entry.dict, "despawn") && has(*entry.dict, "respawn"))
      out.cycles[low(name)] = {num(*entry.dict, "despawn"), num(*entry.dict, "respawn")};
  for (const auto& [skill, rows] : mapping(raw, "actions")) {
    if (rows.as_list() == nullptr) continue;
    OMap<Paid> by_name;
    OMap<Shares> consumed;
    for (const Value& entry : *rows.list) {
      if (entry.as_dict() == nullptr) continue;
      const Dict& row = *entry.dict;
      const Value *action = get(row, "name"), *paid = get(row, "experience");
      if (action == nullptr || !action->is_str() || paid == nullptr || !paid->is_num() || paid->num() <= 0) continue;
      const Sym name = low(action->s);
      if (by_name.contains(name)) continue;
      by_name[name] = {paid->num(), intern(text_of(row, "kind"))};
      Shares& used = consumed[name];
      if (const Value* materials = get(row, "materials"); materials != nullptr && materials->as_list() != nullptr)
        for (const Value& material : *materials->list) {
          if (material.as_dict() == nullptr) continue;
          const Value *item = get(*material.dict, "name"), *quantity = get(*material.dict, "quantity");
          if (item != nullptr && item->is_str() && quantity != nullptr && quantity->is_num() && quantity->num() > 0)
            used.emplace_back(item->s, quantity->num());
        }
    }
    if (by_name.empty()) continue;
    out.experience[skill] = std::move(by_name);
    out.materials[skill] = std::move(consumed);
  }
  for (const auto& [name, value] : mapping(raw, "tool_ticks"))
    if (value.is_num()) out.tool_ticks[name] = value.num();
  for (const auto& [name, value] : mapping(raw, "respawns"))
    if (value.is_num() && value.num() >= 0) out.respawns[low(name)] = value.num();
  for (const auto& [level, paid] : mapping(raw, "herbiboar_xp"))
    if (paid.is_num() && paid.num() > 0 && digits(str(level))) out.herbiboar_xp[std::stoi(str(level))] = paid.num();
  if (const Value* fish = get(raw, "aerial_fish"); fish != nullptr && fish->as_list() != nullptr)
    for (const Value& row : *fish->list)
      if (row.as_list() != nullptr && row.list->size() == 5) {
        const List& r = *row.list;
        out.aerial_fish.push_back({intern(rates::py_str(r[0])), static_cast<int>(r[1].num()), r[2].num(),
                                   static_cast<int>(r[3].num()), r[4].num()});
      }
  for (const auto& [level, pair] : mapping(raw, "drift_net"))
    if (digits(str(level)) && pair.as_list() != nullptr && pair.list->size() == 2)
      out.drift_net[std::stoi(str(level))] = {(*pair.list)[0].num(), (*pair.list)[1].num()};
  for (const auto& [skill, by_level] : mapping(raw, "forestry")) {
    ByLevel<double> read;
    if (by_level.as_dict() != nullptr)
      for (const auto& [level, paid] : *by_level.dict)
        if (digits(str(level)) && paid.is_num()) read[std::stoi(str(level))] = paid.num();
    if (!read.empty()) out.forestry[skill] = std::move(read);
  }
  if (const Value* events = get(raw, "forestry_events"); events != nullptr && events->type == Value::Type::Int)
    out.forestry_events = static_cast<int>(events->i);
  for (const auto& [skill, entries] : mapping(raw, "skill_info")) {
    OMap<std::pair<int, double>> read;
    if (entries.as_dict() != nullptr)
      for (const auto& [name, entry] : *entries.dict)
        if (entry.as_list() != nullptr && entry.list->size() == 2 && (*entry.list)[1].num() > 0)
          read[low(name)] = {static_cast<int>((*entry.list)[0].num()), (*entry.list)[1].num()};
    if (!read.empty()) out.skill_info[skill] = std::move(read);
  }
  for (const auto& [skill, entries] : mapping(raw, "skill_loops")) {
    OMap<Sym> read;
    if (entries.as_dict() != nullptr)
      for (const auto& [name, kind] : *entries.dict)
        if (kind.is_str() && kind.truthy()) read[low(name)] = kind.s;
    if (!read.empty()) out.skill_loops[skill] = std::move(read);
  }
  for (const auto& [tier, entries] : mapping(raw, "spawn_tiers")) {
    Shares read;
    if (entries.as_list() != nullptr)
      for (const Value& entry : *entries.list)
        if (entry.as_list() != nullptr && entry.list->size() == 2 && (*entry.list)[1].num() > 0)
          read.emplace_back(intern(rates::py_str((*entry.list)[0])), (*entry.list)[1].num());
    if (!read.empty()) out.spawn_tiers[tier] = std::move(read);
  }
  for (const auto& [skill, loops] : mapping(raw, "parallel")) {
    if (loops.as_dict() == nullptr) continue;
    for (const auto& [loop, steps] : *loops.dict) {
      Steps read;
      if (steps.as_list() != nullptr)
        for (const Value& step : *steps.list)
          if (step.as_list() != nullptr && step.list->size() == 2 && (*step.list)[0].is_num() &&
              (*step.list)[1].is_num() && (*step.list)[1].num() > 0)
            read.emplace_back(static_cast<int>((*step.list)[0].num()), (*step.list)[1].num());
      if (read.empty()) continue;
      std::ranges::sort(read);
      out.parallel[skill][loop] = std::move(read);
    }
  }
  return out;
}

Families expand_families(const ChunkInfo& info) {
  Families out;
  for (const char* branch : {"objectsPlus", "npcsPlus", "monstersPlus", "itemsPlus"})
    for (const auto& [family, members] : mapping(info.code_items(), branch)) {
      if (members.as_list() == nullptr || out.contains(family)) continue;
      std::vector<Sym>& held = out[family];
      for (const Value& member : *members.list)
        if (member.is_str()) held.push_back(member.s);
    }
  return out;
}
std::unordered_set<Sym> lowered(const SourceTable& items) {
  std::unordered_set<Sym> out;
  for (const auto& [name, _] : items) out.insert(low(name));
  return out;
}
Sym best_tool(const ChunkInfo& info, Sym family, int level, const std::unordered_set<Sym>& available_lower) {
  const Value* members = mapping(info.code_items(), "itemsPlus").find(family);
  const Dict& levels = mapping(mapping(info.data(), "toolLevels"), family);
  if (members == nullptr || members->as_list() == nullptr) return kNoSym;
  Sym best = kNoSym;
  int best_level = -1;
  for (const Value& member : *members->list) {
    if (!member.is_str() || !available_lower.contains(low(member.s))) continue;
    const Value* stated = levels.find(member.s);
    const int needs = stated != nullptr && stated->is_num() ? static_cast<int>(stated->num()) : 1;
    if (needs <= level && needs >= best_level) {
      best = member.s;
      best_level = needs;
    }
  }
  return best;
}

Node::Node(const Tables& tables, const Families& families, const SkillProfile& profile, Sym task, Sym skill,
           const Dict& challenge)
    : tables_(tables), profile_(profile), task_(task), skill_(skill) {
  const JoinKeys keys = join_keys(challenge, families, str(skill), str(task));
  const auto first = [&keys](auto&& find) { return first_of(keys, find); };
  const Value* stated_level = get(challenge, "Level");
  const bool levelled = stated_level != nullptr && stated_level->is_num();
  opens_ = levelled ? static_cast<int>(stated_level->num()) : 0;
  if (!keys.empty()) first_key_ = keys.front().text;

  const Paid listed = experience_for(tables, skill, keys);
  listed_experience_ = listed.experience;
  kind_ = listed.kind;
  experience_ = listed_experience_;
  if (const auto paid = first([&](Sym key) { return profile.stated_experience.find(key); }); paid.first)
    experience_ = *paid.second;
  banded_pay_ = first([&](Sym key) { return profile.stated_experience_at.find(key); }).second;
  if (const auto loop = first([&](Sym key) { return profile.loop_at.find(key); }); loop.first) kind_ = intern(*loop.second);

  if (const auto curve = first([&](Sym key) { return series_of(tables.curves, key); }); curve.first) {
    curve_node_ = curve.first->text;
    curves_ = curve.second;
  }
  if (const auto fixed = first([&](Sym key) { return profile.fixed_chances.find(key); }); fixed.first) {
    fixed_node_ = fixed.first->text;
    fixed_ = *fixed.second;
  }
  if (const auto stated = first([&](Sym key) { return profile.stated_curves.find(key); }); stated.first)
    stated_ = Named{stated.first->text, stated.second->low, stated.second->high};
  if (const auto shared = first([&](Sym key) { return profile.shared_curves.find(key); }); shared.first) {
    shared_node_ = shared.first->text;
    shared_ = tables.curve(*shared.second);
  }
  if (const auto lent = first([&](Sym key) { return profile.assumed_curves.find(key); }); lent.first && levelled && stated_level->num() >= 1)
    if (const std::vector<Curve>* donor = tables.curve(*lent.second)) {
      const auto opening = [](const Curve& s) { return s.low + (s.high - s.low) * (s.requirement - 1) / 98.0; };
      const Curve& easiest = *std::ranges::min_element(*donor, {}, opening);
      const double slope = (easiest.high - easiest.low) / 98.0;
      const double moved = easiest.low + slope * (easiest.requirement - 1) - slope * (opens_ - 1);
      borrowed_ = Named{lent.first->text, moved, moved + (easiest.high - easiest.low)};
      borrowed_label_ = std::string("assumed: ") + *lent.second;
    }
  if (!profile.curve_ladder.empty() && levelled && stated_level->num() >= 1)
    for (const JoinKey& key : keys) {
      if (!profile.interpolated.contains(key.lower)) continue;
      const Curve *same = nullptr, *below = nullptr, *above = nullptr;
      for (const char* name : profile.curve_ladder) {
        const std::vector<Curve>* series = tables.curve(name);
        if (series == nullptr) continue;
        const Curve& rung = series->front();
        if (rung.requirement == opens_ && same == nullptr) same = &rung;
        if (rung.requirement < opens_ && (below == nullptr || rung.requirement > below->requirement)) below = &rung;
        if (rung.requirement > opens_ && (above == nullptr || rung.requirement < above->requirement)) above = &rung;
      }
      if (same != nullptr) {
        laddered_ = Named{key.text, same->low, same->high};
      } else if (below != nullptr && above != nullptr) {
        const double weight = static_cast<double>(opens_ - below->requirement) / (above->requirement - below->requirement);
        laddered_ = Named{key.text, geometric(below->low, above->low, weight), geometric(below->high, above->high, weight)};
      }
      break;
    }
  if (const auto respawn = first([&](Sym key) { return tables.respawns.find(key); }); respawn.first)
    respawn_key_ = respawn.first->text;
  if (const auto why = first([&](Sym key) { return profile.refuses.find(key); }); why.first) refusal_ = *why.second;
  else if (!profile.refused_kinds.empty())
    if (const auto by_kind = first([&](Sym key) { return profile.refused_kinds.find(loop_for(tables, skill, key)); }); by_kind.first)
      refusal_ = *by_kind.second;
}

std::optional<NodeRate> Node::rate_at(int level, Sym tool) const {
  const SkillProfile& profile = profile_;
  double experience = banded_pay_ != nullptr ? units_at(*banded_pay_, level) : experience_;
  if (experience <= 0) return std::nullopt;
  std::string node = curve_node_, label;
  Sym provenance = confirmed();
  double chance = 0;
  const auto named = [&](const Named& curve, std::string_view as) {
    node = curve.name;
    label = as;
    provenance = inferred();
    chance = success_chance(level, curve.low, curve.high);
  };
  if (fixed_) {
    node = fixed_node_;
    chance = fixed_->chance;
    provenance = fixed_->provenance;
  } else if (curves_ != nullptr) {
    const Curve& curve = tool_curve(*curves_, profile, tool, opens_);
    label = curve.label;
    provenance = curve.provenance;
    chance = success_chance(level, curve.low, curve.high);
  } else if (stated_) {
    named(*stated_, "derived from published rates");
  } else if (shared_ != nullptr) {
    const Curve& curve = tool_curve(*shared_, profile, tool, opens_);
    named({shared_node_, curve.low, curve.high}, curve.label + ", assumed as " + shared_node_);
  } else if (borrowed_) {
    named(*borrowed_, borrowed_label_);
  } else if (laddered_) {
    named(*laddered_, "interpolated");
  } else if (profile.certain_kinds.contains(kind_)) {
    if (!respawn_key_.empty()) node = respawn_key_;
    if (node.empty()) node = first_key_;
    if (node.empty()) return std::nullopt;
    chance = 1.0;
  } else {
    return std::nullopt;
  }
  if (refusal_ != nullptr) return std::nullopt;
  const Sym at = low(node);
  const double* published = tables_.respawns.find(at);
  if (published == nullptr) published = profile.stated_respawns.find(at);
  if (profile.restock_kinds.contains(kind_) && published == nullptr) return std::nullopt;
  if (chance <= 0) return std::nullopt;
  const std::vector<const char*>* order = profile.cascades.find(at);
  double caught = 0.0;
  if (order != nullptr) {
    const auto rolled = cascade(tables_, skill_, *order, node, level);
    if (!rolled) return std::nullopt;
    chance = rolled->marginal;
    experience = rolled->experience;
    caught = rolled->caught;
  }
  const double* ticks = profile.roll_ticks_by_kind.find(kind_);
  if (ticks == nullptr && profile.strict_kinds) return std::nullopt;
  double roll_seconds = (ticks != nullptr ? *ticks : profile.roll_ticks) * kTickSeconds;
  if (const Steps* stepped = profile.stepped_interval.find(at)) {
    roll_seconds = units_at(*stepped, level) * kTickSeconds;
  } else if (const double* fixed_ticks = profile.fixed_interval.find(at)) {
    roll_seconds = *fixed_ticks * kTickSeconds;
  } else if (profile.tool_axis == "interval") {
    const double* pace = tool == kNoSym ? nullptr : tables_.tool_ticks.find(tool);
    if (pace == nullptr || *pace <= 0) return std::nullopt;
    roll_seconds = *pace * kTickSeconds;
  }
  const double units = units_worked(tables_, profile, skill_, kind_, at, level);
  if (units <= 0) return std::nullopt;
  if (provenance == confirmed() && (profile.inferred_loops.contains(kind_) || profile.node_seconds_at.contains(at)))
    provenance = inferred();
  double duty = 1.0, per_resource = 0.0;
  const double rolling_units = profile.parallel_kinds.contains(kind_) ? units : 1.0;
  const bool endless = profile.endless.contains(at);
  const Ends* cycle = nullptr;
  if (profile.depletes && !endless) {
    cycle = tables_.cycles.find(at);
    if (cycle == nullptr) cycle = profile.stated_cycles.find(at);
  }
  const double* restock = endless || cycle != nullptr ? nullptr : published;
  const auto or_else = [at](const Lut<double>& table, double fallback) {
    const double* found = table.find(at);
    return found == nullptr ? fallback : *found;
  };
  const double per_depletion = std::max(1.0, or_else(profile.yields, 1.0));
  if (cycle != nullptr) {
    duty = duty_cycle(cycle->low, cycle->high, units);
  } else if (profile.depletes && !endless && (restock == nullptr || profile.hops)) {
    per_resource = or_else(profile.node_seconds_at, profile.node_seconds) / per_depletion;
  }
  const double failures = 1.0 / chance - 1.0;
  const double* stunned = profile.fail_seconds_by_kind.find(kind_);
  const double stun = stunned == nullptr ? profile.fail_seconds : *stunned;
  double banking = profile.carry > 0 ? profile.bank_seconds / profile.carry : 0.0;
  if (profile.unbanked.contains(at)) banking = 0.0;
  else if (order != nullptr) banking = banking * caught / chance;
  double working = roll_seconds / chance / duty / rolling_units + stun * failures + per_resource;
  if (restock != nullptr) working = std::max(*restock / units / per_depletion, working);
  const double seconds = working + banking;
  if (seconds <= 0) return std::nullopt;
  const double paid = experience + or_else(profile.fail_experience, 0.0) * failures;
  const std::string held = tool == kNoSym ? "" : str(tool);
  return NodeRate{task_,        skill_, level, paid * 3600.0 / seconds,     experience, chance,
                  roll_seconds, duty,   node,  held.empty() ? label : held, banking,    provenance};
}

std::pair<Priced, Coverage> priced_methods(const ChunkInfo& info, const Nested& valid, const Tables& tables,
                                           const SourceTable& available) {
  const Families families = expand_families(info);
  const std::unordered_set<Sym> held = lowered(available);
  std::pair<Priced, Coverage> out;
  auto& [priced, coverage] = out;
  for (const char* name : {"Fishing", "Hunter", "Mining", "Thieving", "Woodcutting"}) {
    const Sym skill = intern(name);
    const SkillProfile& profile = *profiles().find(skill);
    std::vector<Sym> tasks;
    for (const auto& [task, _] : sub(valid, skill)) tasks.push_back(task);
    std::ranges::sort(tasks, {}, [](Sym s) -> const std::string& { return str(s); });
    std::pair<int, int> counts;
    for (const Sym task : tasks) {
      const Challenge* challenge = info.challenge(skill, task);
      if (challenge == nullptr || !challenge->primary) continue;
      ++counts.second;
      const Node node(tables, families, profile, task, skill, *challenge->raw);
      const Sym family = tool_family(*challenge->raw);
      std::vector<NodeRate> rates;
      for (const int level : levels_from(challenge->level.is_num() ? static_cast<int>(challenge->level.num()) : 1)) {
        const Sym tool = family == kNoSym ? kNoSym : best_tool(info, family, level, held);
        if (family != kNoSym && tool == kNoSym) continue;
        if (auto rate = node.rate_at(level, tool); rate && rate->xp_per_hour > 0) rates.push_back(std::move(*rate));
      }
      if (!rates.empty()) {
        ++counts.first;
        priced[task] = std::move(rates);
      } else if (node.refusal() != nullptr) {
        coverage.refused[task] = intern(node.refusal());
      } else if (!node.charted()) {
        coverage.no_curve.push_back(task);
      } else if (!node.paid()) {
        coverage.no_experience.push_back(task);
      }
    }
    if (counts.second != 0) coverage.skills[skill] = counts;
  }
  for (std::vector<Sym>* names : {&coverage.no_curve, &coverage.no_experience})
    std::ranges::sort(*names, {}, [](Sym s) -> const std::string& { return str(s); });
  return out;
}

void apply(OMap<OMap<Rate>>& training, const Priced& priced, const std::unordered_set<Sym>& pinned) {
  static const Sym source = intern("computed:gathering"), match = intern("modelled");
  for (const auto& [task, rates] : priced) {
    if (rates.empty() || pinned.contains(task)) continue;
    const NodeRate& opening = *std::ranges::min_element(rates, {}, &NodeRate::level);
    training[task][opening.skill] = {opening.xp_per_hour, source, match};
  }
}

Methods banded_methods(const Priced& priced, bool keep_first) {
  Methods out;
  for (const auto& [task, rates] : priced) {
    if (rates.empty()) continue;
    const int opening = keep_first ? -1 : std::ranges::min_element(rates, {}, &NodeRate::level)->level;
    const Sym activity = intern(activity_name(str(task)));
    for (const NodeRate& rate : rates)
      if (rate.level > opening)
        out[rate.skill].push_back({activity, rate.xp_per_hour, rate.level, intern("modelled"),
                                   "training/" + str(task) + "/" + str(rate.skill)});
  }
  for (auto& [_, methods] : out)
    std::ranges::stable_sort(methods, [](const ComputedMethod& a, const ComputedMethod& b) {
      return a.level != b.level ? *a.level < *b.level : str(a.method) < str(b.method);
    });
  return out;
}

}  // namespace chunksim::costing::gathering
