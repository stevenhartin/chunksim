#include "derive/sources.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <unordered_map>

#include "model/pycompat.hpp"
#include "model/rates.hpp"

namespace chunksim {
namespace {

struct Ratio {  // everything a raw rate string is asked, answered once
  double value;
  bool always, non_numeric, has_slash;
};

struct Table {  // one `codeItems.dropTables` row
  Sym item;
  Sym rate_raw;
  Sym quantity;  // after the `@`
};

class Gather {
 public:
  Gather(const ChunkInfo& info, const GatherInputs& in)
      : info_(info),
        in_(in),
        drops_(mapping(info.data(), "drops")),
        drop_tables_(mapping(info.code_items(), "dropTables")),
        bosses_(mapping(info.code_items(), "bossMonsters")),
        minigame_shops_(mapping(info.code_items(), "minigameShops")),
        shop_items_(mapping(info.data(), "shopItems")),
        slayer_tables_(mapping(info.skill_items(), "Slayer")),
        unlocks_(mapping(info.data(), "taskUnlocks")),
        backlog_items_(mapping(in.backlogged_sources, "items")),
        backlog_monsters_(mapping(in.backlogged_sources, "monsters")),
        backlog_shops_(mapping(in.backlogged_sources, "shops")),
        backlog_objects_(mapping(in.backlogged_sources, "objects")),
        backlog_npcs_(mapping(in.backlogged_sources, "npcs")),
        rare_drop_(flag(in.rules, "Rare Drop")),
        rdt_(flag(in.rules, "RDT")),
        boss_(flag(in.rules, "Boss")),
        skiller_(flag(in.rules, "Skiller")),
        minigame_(flag(in.rules, "Minigame")) {
    if (flag(in.rules, "KeyItem Bosses"))
      throw NotPorted(
          "the 'KeyItem Bosses' rate-boosting pass is not ported; gather_chunks_info's "
          "results would be incomplete under this rule");
    const auto rule = [&in](std::string_view name, std::string fallback) {
      const Value* found = get(in.rules, name);
      return found == nullptr ? fallback : rates::py_str(*found);
    };
    rare_drop_num_ = rates::build_rare_drop_num(rule("Rare Drop Amount", "0"));
    const std::string secondary = rule("Secondary Primary Amount", "1");
    secondary_num_ = rates::build_secondary_primary_num(secondary);
    secondary_denominator_ = rates::secondary_primary_denominator(secondary);
  }

  SourceIndex run() {
    overrides();
    slayer_outputs();
    for (const auto& [item, _] : in_.manual_equipment)
      out_.items[item][intern("Manually Added Equipment")] = secondary_drop_;
    const Sym puro = intern("Puro-Puro"), k_sections = intern("Sections");
    const bool puro_open = flag(in_.rules, "Puro-Puro");
    for (const auto& [chunk_id, _] : in_.chunk_ids) {
      const Dict& entry = mapping(info_.chunks(), chunk_id);
      if (entry.empty() || (chunk_id == puro && !puro_open)) continue;
      if (const Dict& sections = mapping(entry, k_sections); !sections.empty()) {
        const Dict& reachable = sub(in_.reachable_sections, chunk_id);
        for (const auto& [section_id, section] : sections) {
          const Value* open = reachable.find(section_id);
          if (open == nullptr || !open->truthy() || section.as_dict() == nullptr) continue;
          place(*section.dict, intern(str(chunk_id) + "-" + str(section_id)));
        }
      }
      place(entry, chunk_id);
    }
    manual();
    task_unlocks();
    return std::move(out_);
  }

  LootTable measure(const Dict& table, Sym entity, bool multiply) {
    multiply_ = multiply;
    resolve_table(table, entity);
    LootTable out;
    if (auto* rates = out_.drop_rates.find(entity)) out.rates = std::move(*rates);
    if (auto* quantities = out_.drop_quantities.find(entity)) out.quantities = std::move(*quantities);
    return out;
  }

 private:
  static bool held_back(const Dict& bucket, Sym name) {
    const Value* found = bucket.find(name);
    return found != nullptr && found->is_true();
  }

  const Ratio& ratio(Sym raw) {
    const auto it = ratios_.find(raw);
    if (it != ratios_.end()) return it->second;
    const std::string& text = str(raw);
    return ratios_
        .emplace(raw, Ratio{rates::parse_ratio(text), text == "Always",
                            rates::looks_non_numeric(text), text.find('/') != std::string::npos})
        .first->second;
  }

  Sym fraction(double rate, bool rounded) {
    auto& memo = rounded ? rounded_fractions_ : fractions_;
    const auto bits = std::bit_cast<std::uint64_t>(rate);
    const auto it = memo.find(bits);
    if (it != memo.end()) return it->second;
    return memo.emplace(bits, intern(rates::find_fraction(rate, rounded))).first->second;
  }

  // `droprateOverrides`: a rate that changes with the chunks held. Only the
  // overridden monsters are copied; the rest are read from the export.
  void overrides() {
    const Sym k_chunks = intern("Chunks"), k_new = intern("NewRate"), k_old = intern("OldRate");
    for (const auto& [monster, per_drop] : mapping(info_.code_items(), "droprateOverrides")) {
      if (per_drop.as_dict() == nullptr) continue;
      const Value* existing = drops_.find(monster);
      if (existing != nullptr && existing->as_dict() == nullptr) continue;
      Dict& drops = overridden_[monster];
      if (existing != nullptr) drops = *existing->dict;
      for (const auto& [drop, choices] : *per_drop.dict) {
        if (choices.as_list() == nullptr) continue;
        for (const Value& choice : *choices.list) {
          if (choice.as_dict() == nullptr) continue;
          bool use_new = true;
          const Value* chunks = choice.dict->find(k_chunks);
          if (chunks != nullptr && chunks->as_list() != nullptr)
            for (const Value& ref : *chunks->list) use_new = holds_section(ref) && use_new;
          const Value* rate = choice.dict->find(use_new ? k_new : k_old);
          drops[drop] = rate == nullptr ? Value{} : *rate;
        }
      }
    }
  }
  bool holds_section(const Value& ref) const {
    if (!ref.is_str()) return false;
    const std::string& text = str(ref.s);
    const std::size_t dash = text.find('-');
    if (dash == std::string::npos) return false;
    const Sym chunk = find_sym(std::string_view(text).substr(0, dash));
    const Sym section = find_sym(std::string_view(text).substr(dash + 1));
    if (chunk == kNoSym || section == kNoSym || !in_.chunk_ids.contains(chunk)) return false;
    const Value* open = sub(in_.reachable_sections, chunk).find(section);
    return open != nullptr && open->truthy();
  }

  void slayer_outputs() {
    slayer_ = intern("Slayer");
    outputs_ = slayer_output_tasks(info_);
    valid_slayer_ = in_.valid_tasks.find(slayer_);
  }

  bool slayer_opens(Sym monster) const {
    const Value* required = info_.slayer_monsters().find(monster);
    if (required != nullptr && required->is_strict_num()) {
      const Value* cap = in_.max_skill.find(slayer_);
      const bool training = in_.slayer_trainable &&
                            (cap == nullptr || !cap->is_num() || required->num() <= cap->num());
      const Value* passive = in_.passive_skill.find(slayer_);
      const bool floor =
          passive != nullptr && passive->is_strict_num() && required->num() <= passive->num();
      if (!training && !floor) return false;
    }
    const Sym* task = outputs_.find(monster);
    return task == nullptr || (valid_slayer_ != nullptr && valid_slayer_->contains(*task));
  }

  void classify(Sym item, Sym monster, bool primary) {
    Sources& bucket = out_.items[item];
    if (primary) {
      bucket[monster] = primary_drop_;
    } else if (!bucket.contains(monster)) {
      bucket[monster] = secondary_drop_;
    }
  }

  Sym calced_quantity(Sym table_quantity, Sym monster_quantity) {
    const std::uint64_t key = (std::uint64_t{table_quantity} << 32) | monster_quantity;
    const auto it = quantities_.find(key);
    if (it != quantities_.end()) return it->second;
    const std::string& text = str(table_quantity);
    std::string base = text, suffix;
    const bool f2p = text.find(" (F2P)") != std::string::npos;
    if (const std::size_t noted = text.find(" (noted)"); noted != std::string::npos) {
      base = text.substr(0, noted);
      suffix = f2p ? " (noted) (F2P)" : " (noted)";
    } else if (f2p) {
      base = text.substr(0, text.find(" (F2P)"));
      suffix = " (F2P)";
    }
    return quantities_
        .emplace(key, intern(rates::js_multiply(base, str(monster_quantity)) + suffix))
        .first->second;
  }

  const std::vector<Table>& table_rows(Sym drop, const Dict& table) {
    const auto it = tables_.find(drop);
    if (it != tables_.end()) return it->second;
    std::vector<Table> rows;
    for (const auto& [item, raw] : table) {
      if (!raw.is_str()) continue;
      const std::string& text = str(raw.s);
      const std::size_t at = text.find('@');
      rows.push_back({item, intern(std::string_view(text).substr(0, at)),
                      intern(at == std::string::npos ? std::string_view{}
                                                     : std::string_view(text).substr(at + 1))});
    }
    return tables_.emplace(drop, std::move(rows)).first->second;
  }

  void expand(Sym monster, Sym drop, Sym raw, Sym quantity, const Dict& table) {
    const Ratio outer = ratio(raw);
    const bool seeds = str(drop).find("GeneralSeedDropTable") != std::string::npos;
    if (!boss_ && bosses_.contains(monster)) return;
    for (const Table& row : table_rows(drop, table)) {
      const Ratio inner = ratio(row.rate_raw);
      const double combined = outer.value * inner.value;
      if (!(rare_drop_ || std::isnan(outer.value) || combined > rare_drop_num_)) continue;
      if (held_back(backlog_items_, row.item)) continue;
      const bool primary =
          (outer.always && inner.always) ||
          (secondary_denominator_ > 50 && (outer.non_numeric || inner.non_numeric)) ||
          combined >= secondary_num_;
      classify(row.item, monster, primary);
      const Sym rate = fraction(combined, seeds);
      out_.drop_rates[monster][row.item] = rate;
      const Sym value = std::isnan(combined) ? raw : rate;
      const Sym count = multiply_ ? calced_quantity(row.quantity, quantity) : quantity;
      out_.drop_quantities[monster][row.item][count] = value;
    }
  }

  void single(Sym monster, Sym drop, Sym raw, Sym quantity) {
    const Ratio rate = ratio(raw);
    if (!(rare_drop_ || std::isnan(rate.value) || rate.value > rare_drop_num_)) return;
    if ((!boss_ && bosses_.contains(monster)) || held_back(backlog_items_, drop)) return;
    const bool primary = rate.always || (secondary_denominator_ > 50 && rate.non_numeric) ||
                         (!rate.has_slash && secondary_num_ < 1) ||
                         (rate.has_slash && rate.value >= secondary_num_);
    classify(drop, monster, primary);
    const bool seeds = str(drop).find("GeneralSeedDropTable") != std::string::npos;
    const Sym recorded = rate.has_slash ? fraction(rate.value, seeds) : raw;
    out_.drop_rates[monster][drop] = recorded;
    out_.drop_quantities[monster][drop][quantity] = recorded;
  }

  void resolve_drop(Sym monster, Sym drop, Sym raw, Sym quantity) {
    const Value* found = drop_tables_.find(drop);
    const Dict* table = found == nullptr ? nullptr : found->as_dict();
    const bool legends = drop == legends_table_;
    const bool family = drop == rdt_table_ || drop == gem_table_ || legends;
    if (table != nullptr && (!family || rdt_) && !legends) {
      expand(monster, drop, raw, quantity, *table);
    } else {
      single(monster, drop, raw, quantity);
    }
    if (table != nullptr && family && rdt_) expand(monster, drop, raw, quantity, *table);
  }

  void resolve_monster(Sym monster, Sym source) {
    const bool backlogged = held_back(backlog_monsters_, monster);
    if (!backlogged) out_.monsters[monster][source] = kNoSym;
    if (skiller_ || backlogged) return;
    const Dict* drops = overridden_.find(monster);
    if (drops == nullptr)
      if (const Value* found = drops_.find(monster)) drops = found->as_dict();
    if (drops == nullptr) {
      const Value* found = slayer_tables_.find(monster);
      if (found != nullptr && found->as_dict() != nullptr && slayer_opens(monster))
        drops = found->dict;
    }
    if (drops == nullptr) return;
    // The drops depend on the monster and nothing about where it stands, and
    // every write below is an overwrite with the same value, so a monster met
    // in a second chunk has nothing left to add.
    if (!resolved_.emplace(monster, true).second) return;
    resolve_table(*drops, monster);
  }
  void resolve_table(const Dict& drops, Sym monster) {
    for (const auto& [drop, quantities] : drops) {
      if (quantities.as_dict() == nullptr) continue;
      for (const auto& [quantity, raw] : *quantities.dict)
        if (raw.is_str()) resolve_drop(monster, drop, raw.s, quantity);
    }
  }

  bool task_unlocked(const Dict& branch, Sym name, Sym source) const {
    const Value* locations = branch.find(name);
    if (locations == nullptr || locations->as_dict() == nullptr) return true;
    const Value* required = locations->dict->find(source);
    if (required == nullptr || required->as_list() == nullptr) return true;
    for (const Value& entry : *required->list) {
      if (entry.as_dict() == nullptr) continue;
      for (const auto& [task, skill] : *entry.dict) {
        if (!skill.is_str()) continue;
        const auto* valid = in_.valid_tasks.find(skill.s);
        if (valid == nullptr || !valid->contains(task)) return false;
      }
    }
    return true;
  }

  void add_shop(Sym shop) {
    const Value* stock = shop_items_.find(shop);
    if (stock == nullptr || stock->as_dict() == nullptr || held_back(backlog_shops_, shop)) return;
    if (minigame_shops_.contains(shop) && !minigame_) return;
    for (const auto& [item, _] : *stock->dict)
      if (!held_back(backlog_items_, item)) out_.items[item][shop] = shop_tag_;
  }

  void place(const Dict& entry, Sym source) {
    for (const auto& [monster, _] : mapping(entry, k_monster_))
      if (task_unlocked(unlock_monsters_, monster, source)) resolve_monster(monster, source);
    for (const auto& [shop, _] : mapping(entry, k_shop_)) {
      if (!task_unlocked(unlock_shops_, shop, source)) continue;
      add_shop(shop);
      if (!held_back(backlog_shops_, shop)) out_.shops[shop][source] = kNoSym;
    }
    for (const auto& [spawn, _] : mapping(entry, k_spawn_))
      if (!held_back(backlog_items_, spawn) && task_unlocked(unlock_spawns_, spawn, source))
        out_.items[spawn][source] = spawn_tag_;
    for (const auto& [object, _] : mapping(entry, k_object_))
      if (!held_back(backlog_objects_, object) && task_unlocked(unlock_objects_, object, source))
        out_.objects[object][source] = kNoSym;
    for (const auto& [npc, _] : mapping(entry, k_npc_))
      if (!held_back(backlog_npcs_, npc) && task_unlocked(unlock_npcs_, npc, source))
        out_.npcs[npc][source] = kNoSym;
  }

  void manual() {
    const Sym source = intern("Manually Added*");
    const Sym primary = intern("primary-Nonskill"), secondary = intern("secondary-Nonskill");
    const Dict& manual = in_.manual_monsters;
    for (const auto& [item, is_primary] : mapping(manual, "Items"))
      if (!held_back(backlog_items_, item))
        out_.items[item][source] = is_primary.truthy() ? primary : secondary;
    for (const auto& [monster, _] : mapping(manual, "Monsters")) resolve_monster(monster, source);
    for (const auto& [npc, _] : mapping(manual, "NPCs"))
      if (!held_back(backlog_npcs_, npc)) out_.npcs[npc][source] = kNoSym;
    for (const auto& [object, _] : mapping(manual, "Objects"))
      if (!held_back(backlog_objects_, object)) out_.objects[object][source] = kNoSym;
    for (const auto& [shop, _] : mapping(manual, "Shops"))
      if (!held_back(backlog_shops_, shop)) {
        out_.shops[shop][source] = kNoSym;
        add_shop(shop);
      }
  }

  void task_unlocks() {
    for (const ItemUnlock& unlock : info_.item_unlocks()) {
      bool met = false;
      for (const ChalId id : unlock.any_of) {
        const Challenge& task = info_.at(id);
        const auto* valid = in_.valid_tasks.find(task.skill);
        met = met || (valid != nullptr && valid->contains(task.name));
      }
      if (met) continue;
      if (unlock.monster == kNoSym) {
        out_.items.erase(unlock.item);
        continue;
      }
      Sources* sources = out_.items.find(unlock.item);
      if (sources == nullptr) continue;
      std::vector<Sym> gone;
      for (const auto& [source, _] : *sources)
        if (unlock_gates_source(unlock, source)) gone.push_back(source);
      for (const Sym source : gone) sources->erase(source);
      if (sources->empty()) out_.items.erase(unlock.item);
    }
  }

  const ChunkInfo& info_;
  const GatherInputs& in_;
  const Dict &drops_, &drop_tables_, &bosses_, &minigame_shops_, &shop_items_, &slayer_tables_,
      &unlocks_;
  const Dict &backlog_items_, &backlog_monsters_, &backlog_shops_, &backlog_objects_,
      &backlog_npcs_;
  const Dict &unlock_monsters_ = mapping(unlocks_, "Monsters"),
             &unlock_shops_ = mapping(unlocks_, "Shops"),
             &unlock_spawns_ = mapping(unlocks_, "Spawns"),
             &unlock_objects_ = mapping(unlocks_, "Objects"),
             &unlock_npcs_ = mapping(unlocks_, "NPCs");
  bool rare_drop_, rdt_, boss_, skiller_, minigame_, multiply_ = true;
  double rare_drop_num_ = 0, secondary_num_ = 0;
  long long secondary_denominator_ = 0;
  Sym slayer_ = kNoSym;
  const Sym primary_drop_ = intern("primary-drop"), secondary_drop_ = intern("secondary-drop"),
            shop_tag_ = intern("shop"),
            spawn_tag_ = intern(flag(in_.rules, "Primary Spawns") ? "primary-spawn"
                                                                  : "secondary-spawn");
  const Sym rdt_table_ = intern("RareDropTable+"), gem_table_ = intern("GemDropTable+"),
            legends_table_ = intern("GemDropTableLegends+");
  const Sym k_monster_ = intern("Monster"), k_shop_ = intern("Shop"), k_spawn_ = intern("Spawn"),
            k_object_ = intern("Object"), k_npc_ = intern("NPC");
  OMap<Dict> overridden_;
  OMap<Sym> outputs_;
  const OMap<Value>* valid_slayer_ = nullptr;
  std::unordered_map<Sym, Ratio> ratios_;
  std::unordered_map<std::uint64_t, Sym> fractions_, rounded_fractions_, quantities_;
  std::unordered_map<Sym, std::vector<Table>> tables_;
  std::unordered_map<Sym, bool> resolved_;
  SourceIndex out_;
};

}  // namespace

bool unlock_gates_source(const ItemUnlock& unlock, Sym source) {
  if (source == unlock.monster) return true;
  const std::string& text = str(source);
  return text.find("Slay") != std::string::npos &&
         py::lower(text).find(unlock.lowered) != std::string::npos;
}

LootTable loot_table(const ChunkInfo& info, const Dict& rules, const Dict& backlogged_sources,
                     const Dict& table, Sym entity, bool multiply_quantities) {
  static const Nested none;
  const GatherInputs in{kEmptyDict, none,       rules,      backlogged_sources, kEmptyDict,
                        kEmptyDict, kEmptyDict, kEmptyDict, none};
  return Gather(info, in).measure(table, entity, multiply_quantities);
}

namespace {
void unlock_pairs(const Value& node, std::vector<std::pair<Sym, Sym>>& out) {
  if (node.as_dict() != nullptr) {
    for (const auto& [key, value] : *node.dict)
      if (value.is_str()) out.emplace_back(value.s, key); else unlock_pairs(value, out);
  } else if (node.as_list() != nullptr) {
    for (const Value& value : *node.list) unlock_pairs(value, out);
  }
}
}  // namespace

std::vector<std::pair<Sym, Sym>> task_unlock_pairs(const ChunkInfo& info) {
  std::vector<std::pair<Sym, Sym>> out;
  unlock_pairs(Value::of(&mapping(info.data(), "taskUnlocks")), out);
  return out;
}

bool slayer_gate_can_bite(const ChunkInfo& info) {
  for (const auto& [monster, _] : mapping(info.skill_items(), "Slayer"))
    if (info.slayer_monsters().contains(monster)) return true;
  return false;
}

OMap<Sym> slayer_output_tasks(const ChunkInfo& info) {
  OMap<Sym> out;
  if (const Category* category = info.category(intern("Slayer")))
    for (const ChalId id : category->members) {
      const Challenge& c = info.at(id);
      if (c.output != kNoSym && !out.contains(c.output)) out[c.output] = c.name;
    }
  return out;
}

SourceIndex gather_chunks_info(const ChunkInfo& info, const GatherInputs& in) {
  return Gather(info, in).run();
}

}  // namespace chunksim
