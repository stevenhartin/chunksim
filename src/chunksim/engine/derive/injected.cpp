#include "derive/injected.hpp"

#include <algorithm>
#include <unordered_set>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

Value text(std::string_view s) { return Value::string(intern(s)); }
Value names(Arena& arena, std::initializer_list<Sym> values) {
  List* out = arena.list();
  for (const Sym value : values) out->push_back(Value::string(value));
  return Value::of(out);
}
bool has(std::string_view in, std::string_view what) { return in.find(what) != std::string_view::npos; }

struct EntitySuffix {
  const char *field, *suffix;
};
constexpr EntitySuffix kEntitySuffixes[] = {{"Mix", "-mix"}, {"NPCs", "-npc"}, {"Objects", "-object"}};
constexpr std::string_view kThieving = "[Thieving] ";

std::string without(std::string_view s, std::string_view what) { return py::replace_all(s, what, ""); }

// `line.split('|')[1]`
Sym between_bars(std::string_view line) {
  const std::size_t from = line.find('|') + 1;
  return intern(line.substr(from, line.find('|', from) - from));
}

// `.*: ~\|.*\|~ \(.*\)`, anchored at the start.
bool names_a_drop(std::string_view line) {
  const std::size_t open = line.find(": ~|");
  if (open == std::string_view::npos) return false;
  const std::size_t rate = line.find("|~ (", open + 4);
  return rate != std::string_view::npos && line.find(')', rate + 4) != std::string_view::npos;
}
// `.*: .+ ~\|.*\|~ \(.*\) \(.*\)`
bool names_a_row(std::string_view line) {
  const std::size_t head = line.find(": ");
  if (head == std::string_view::npos) return false;
  const std::size_t open = line.find(" ~|", head + 3);
  if (open == std::string_view::npos) return false;
  const std::size_t first = line.find("|~ (", open + 3);
  if (first == std::string_view::npos) return false;
  const std::size_t second = line.find(") (", first + 4);
  return second != std::string_view::npos && line.find(')', second + 3) != std::string_view::npos;
}

std::vector<Sym> sorted_names(const auto& table) {
  std::vector<Sym> out;
  for (const auto& [name, _] : table) out.push_back(name);
  std::ranges::sort(out, {}, [](Sym s) { return str(s); });
  return out;
}

}  // namespace

Nested injected_challenges(const ChunkInfo& info, const Dict& unlocked, const Dict& rules, Arena& arena) {
  Nested out;
  const auto add = [&](std::string_view category, std::string_view name) {
    Dict* entry = arena.dict();
    out[intern(category)][intern(name)] = Value::of(entry);
    return entry;
  };
  if (flag(rules, "Skillcape") && get(unlocked, "11063") != nullptr) {
    Dict& cape = *add("Extra", "Buy the ~|Max cape|~");
    cape[intern("Category")] = names(arena, {intern("Skillcape")});
    cape[intern("Chunks")] = names(arena, {intern("11063-3")});
    cape[intern("ChunksDetails")] = names(arena, {intern("11063-3")});
    cape[intern("Label")] = text("Skillcapes");
    cape[intern("NPCs")] = names(arena, {intern("Mac")});
    cape[intern("Output")] = text("Max cape");
    cape[intern("TotalLevelNeeded")] = Value::integer(2376);
    cape[intern("Permanent")] = Value::boolean(false);
  }
  if (get(unlocked, "12338") != nullptr) {
    std::int64_t total = 0;
    if (const Category* quests = info.category(intern("Quest")))
      for (const ChalId id : quests->members) total += static_cast<std::int64_t>(info.at(id).quest_points);
    Dict& cape = *add("Nonskill", "Buy the quest point cape*");
    cape[intern("Chunks")] = names(arena, {intern("12338")});
    cape[intern("ChunksDetails")] = names(arena, {intern("12338")});
    cape[intern("NPCs")] = names(arena, {intern("Wise Old Man")});
    cape[intern("Output")] = text("Quest point cape (t)");
    cape[intern("QuestPointsNeeded")] = Value::integer(total);
    cape[intern("Permanent")] = Value::boolean(false);
    cape[intern("Not F2P")] = Value::boolean(true);
  }
  return out;
}

Synthesiser::Synthesiser(std::shared_ptr<const ChunkInfo> info, const Dict& rules, Arena& arena)
    : owner_(std::move(info)),
      info_(*owner_),
      rules_(rules),
      arena_(arena),
      shops_(flag(rules, "All Shops")),
      nests_(flag(rules, "All Droptables Nest")),
      tables_(flag(rules, "All Droptables")),
      drops_(flag(rules, "Every Drop")),
      kills_(flag(rules, "Kill X")) {}

// The common shape: one category, one thing it is about, and a label.
Dict* Synthesiser::entry(std::string_view label, std::string_view items_key, std::string_view details_key,
                         Sym name) {
  Dict* out = arena_.dict();
  (*out)[intern("Category")] = names(arena_, {intern(label)});
  (*out)[intern(items_key)] = names(arena_, {name});
  (*out)[intern(details_key)] = names(arena_, {name});
  (*out)[intern("Label")] = text(label);
  (*out)[intern("Permanent")] = Value::boolean(false);
  return out;
}

const Challenge* Synthesiser::output_of(Sym category, Sym source, Sym& output) const {
  const Challenge* c = info_.challenge(category, source);
  if (c != nullptr) output = c->output;
  return c;
}

void Synthesiser::all_shops(const SynthesisInputs& in) {
  for (const auto& [item, sources] : in.items) {
    if (has(str(item), "^^")) continue;
    for (const auto& [source, tag] : sources) {
      if (tag == kNoSym || str(tag) != "shop") continue;
      std::string shop = str(source);
      if (has(shop, "~|") && has(shop, "|~")) {
        shop = shop.substr(shop.find("~|") + 2);
        shop = shop.substr(0, shop.find("~|"));
        shop = shop.substr(0, shop.find("|~"));
      }
      built_[intern(shop + ": ~|" + without(str(item), "*") + "|~")] =
          Value::of(entry("All Shops", "Items", "ItemsDetails", item));
    }
  }
}

void Synthesiser::nest_loot(const SynthesisInputs& in) {
  const Sym nonskill = intern("Nonskill");
  const Dict& tables = mapping(info_.skill_items(), nonskill);
  for (const auto& [nest, _] : in.items) {
    if (!has(str(nest), "Bird nest (")) continue;
    const Sym key = intern(str(nest) + " loot");
    const Dict& table = mapping(tables, key);
    const Challenge* c = info_.challenge(nonskill, key);
    if (c == nullptr || (flag(rules_, "F2P") && get(*c->raw, "Not F2P") != nullptr)) continue;
    for (const auto& [drop, quantities] : table) {
      if (quantities.as_dict() == nullptr) continue;
      for (const auto& [quantity, rate] : *quantities.dict) {
        const std::string& count = str(quantity);
        Dict* made = entry("All Droptables", "Items", "ItemsDetails", drop);
        made->erase(intern("Label"));
        made->erase(intern("Permanent"));
        (*made)[intern("Monsters")] = names(arena_, {intern(str(nest) + "-object")});
        (*made)[intern("Label")] = text("All Droptables");
        (*made)[intern("Permanent")] = Value::boolean(false);
        built_[intern(without(str(nest), "[+]") + ": ~|" + str(drop) + "|~ (" + (count.empty() ? "N/A" : count) +
                      ") (" + (rate.is_str() ? str(rate.s) : "") + ")")] = Value::of(made);
      }
    }
  }
}

Sym Synthesiser::slayer_task_for(Sym monster) {
  if (const Sym* known = assignments_.find(monster)) return *known;
  Sym found = kNoSym;
  const std::string marked = "~|" + str(monster) + "|~", lowered = py::lower(marked);
  if (const Category* slayer = info_.category(intern("Slayer"))) {
    const auto about = [&](const Challenge& c) { return c.output == monster || has(str(c.name), marked); };
    if (std::ranges::any_of(slayer->members, [&](ChalId id) { return about(info_.at(id)); }))
      for (const ChalId id : slayer->members) {
        const Challenge& c = info_.at(id);
        const std::string& name = str(c.name);
        if ((c.output != monster && !has(py::lower(name), lowered)) || has(name, "|~ alt")) continue;
        found = c.name;
        break;
      }
  }
  return assignments_[monster] = found;
}

void Synthesiser::kill_x(const SynthesisInputs& in) {
  const Dict& bosses = mapping(info_.code_items(), "bossMonsters");
  const bool boss_ok = flag(rules_, "Kill X Boss");
  for (const Sym monster : sorted_names(in.index.monsters)) {
    const Value* required = info_.slayer_monsters().find(monster);
    if (required != nullptr && required->is_strict_num()) {
      const double level = required->num();
      const bool locked = in.slayer_trainable && (!in.slayer_cap || level <= *in.slayer_cap + in.best_slayer_boost);
      const bool passive = in.passive_slayer && *in.passive_slayer + in.best_slayer_boost >= level;
      if (!locked && !passive) continue;
    }
    if (!boss_ok && bosses.contains(monster)) continue;
    const std::string& text_ = str(monster);
    const Sym name = intern("Kill X ~|" + text_ + "|~");
    if (in.backlog.contains(name) ||
        in.backlog.contains(intern("Kill X ~|" + py::replace_all(text_, "#", "/") + "|~")))
      continue;
    Dict* made = entry("Kill X", "Monsters", "MonstersDetails", monster);
    if (in.slayer_has_tasks)
      if (const Sym task = slayer_task_for(monster); task != kNoSym) {
        Dict* tasks = arena_.dict();
        (*tasks)[task] = text("Slayer");
        (*made)[intern("Tasks")] = Value::of(tasks);
      }
    built_[name] = Value::of(made);
  }
}

void Synthesiser::every_drop(const SynthesisInputs& in) {
  std::unordered_set<Sym> done;
  for (const auto& [line, _] : in.completed_extra)
    if (names_a_drop(str(line))) done.insert(between_bars(str(line)));
  const Dict& drop_tables = mapping(info_.code_items(), "dropTables");
  const Sym slayer = intern("Slayer"), thieving = intern("Thieving"), hunter = intern("Hunter");
  const bool implings = flag(rules_, "Every Drop Implings");
  OMap<OMap<Sym>> measured;
  for (const Sym item : sorted_names(in.items)) {
    const Sym bare = intern(without(str(item), "*"));
    if (done.contains(item) || done.contains(bare) || drop_tables.contains(bare) || has(str(bare), "^")) continue;
    for (const auto& [source, label] : *in.items.find(item)) {
      const std::string& tag = str(label);
      const std::string& from = str(source);
      if (!has(tag, "-drop") && !has(tag, "-Slayer") && !has(tag, "-Thieving") && !has(tag, "-Hunter")) continue;
      Sym key = kNoSym, real = kNoSym, table_of = kNoSym;
      if (has(from, "Slay ")) {
        output_of(slayer, source, key);
      } else {
        if (has(tag, "-Thieving")) {
          output_of(thieving, source, real);
          if (real != kNoSym) {
            key = intern(std::string(kThieving) + str(real));
            table_of = thieving;
          }
        }
        if (key == kNoSym && implings && has(tag, "-Hunter") && has(from, "impling")) {
          output_of(hunter, source, real);
          if (real != kNoSym) {
            key = intern(without(str(real), " jar"));
            table_of = hunter;
          }
        }
      }
      if (key == kNoSym) key = intern(without(from, "*"));
      const OMap<Sym>* rates = in.index.drop_rates.find(key);
      if (rates == nullptr) rates = measured.find(key);
      if (rates == nullptr && table_of != kNoSym) {
        const Value* table = mapping(info_.skill_items(), table_of).find(real);
        if (table != nullptr && table->as_dict() != nullptr) {
          measured[key] = loot_table(info_, rules_, in.backlogged_sources, *table->dict, real).rates;
          rates = measured.find(key);
        }
      }
      const Sym* rate = rates == nullptr ? nullptr : rates->find(bare);
      if (rate == nullptr) continue;
      built_[intern(without(str(key), "[+]") + ": ~|" + str(bare) + "|~ (" + str(*rate) + ")")] =
          Value::of(entry("Every Drop", "Items", "ItemsDetails", bare));
    }
  }
}

void Synthesiser::all_droptables(const SynthesisInputs& in) {
  const Sym slayer = intern("Slayer"), thieving = intern("Thieving"), hunter = intern("Hunter");
  QuantityTable extra;
  const auto measure = [&](Sym key, Sym entity, Sym skill, bool multiply) {
    if (in.index.drop_quantities.contains(key) || extra.contains(key)) return;
    const Value* table = mapping(info_.skill_items(), skill).find(entity);
    if (table == nullptr || table->as_dict() == nullptr) return;
    LootTable loot = loot_table(info_, rules_, in.backlogged_sources, *table->dict, entity, multiply);
    if (!loot.quantities.empty()) extra[key] = std::move(loot.quantities);
  };
  for (const Sym item : sorted_names(in.items)) {
    if (has(str(item), "^")) continue;
    for (const auto& [source, label] : *in.items.find(item)) {
      const std::string& tag = str(label);
      Sym output = kNoSym;
      if (has(str(source), "Slay ")) {
        output_of(slayer, source, output);
        if (output != kNoSym) measure(output, output, slayer, true);
      }
      if (has(tag, "-Thieving")) {
        output = kNoSym;
        const Challenge* c = output_of(thieving, source, output);
        if (output != kNoSym) {
          std::string suffix;
          for (const EntitySuffix& entity : kEntitySuffixes)
            if (get(*c->raw, entity.field) != nullptr) {
              suffix = entity.suffix;
              break;
            }
          measure(intern(std::string(kThieving) + str(output) + suffix), output, thieving, false);
        }
      }
      if (has(tag, "-Hunter") && has(str(source), "impling")) {
        output = kNoSym;
        output_of(hunter, source, output);
        if (output != kNoSym) measure(intern(without(str(output), " jar") + "-npc"), output, hunter, false);
      }
    }
  }

  std::unordered_set<std::string> done;  // entity, item and quantity
  for (const auto& [line_, _] : in.completed_extra) {
    const std::string& line = str(line_);
    if (!names_a_row(line)) continue;
    const std::string entity = line.substr(0, line.find(':'));
    std::string head = line.substr(0, line.find(" ~"));
    const std::size_t colon = head.find(": ");
    if (colon == std::string::npos) continue;
    head = head.substr(colon + 2);
    head = head.substr(0, head.find(": "));
    done.insert(entity + '\0' + str(between_bars(line)) + '\0' + head);
  }

  const auto emit = [&](const QuantityTable& tables) {
    for (const auto& [entity, table] : tables) {
      const std::string& name = str(entity);
      if (const std::size_t dash = name.find('-'); dash != std::string::npos) {
        const Sym suffix = intern(std::string_view(name).substr(dash + 1));
        if (is_skill(suffix) || str(suffix) == "Nonskill") continue;
      }
      std::string bare = name;
      const EntitySuffix* kind = nullptr;
      for (const EntitySuffix& entity_kind : kEntitySuffixes)
        if (has(name, entity_kind.suffix)) {
          kind = &entity_kind;
          bare = without(name, entity_kind.suffix);
          break;
        }
      const Sym bare_name = intern(bare);
      const bool mix = kind != nullptr && std::string_view(kind->field) == "Mix";
      const std::string title = without(bare, "[+]");
      for (const auto& [item, rows] : table) {
        if (has(str(item), "^")) continue;
        for (const auto& [quantity, rate] : rows) {
          const std::string& count = str(quantity);
          if (!done.empty() && done.contains(name + '\0' + str(item) + '\0' + count)) continue;
          Dict* made = entry("All Droptables", "Items", "ItemsDetails", item);
          const Sym monster = mix ? bare_name : entity;
          (*made)[intern("Monsters")] = names(arena_, {monster});
          (*made)[intern("MonsterDetails")] = names(arena_, {monster});
          if (kind != nullptr) {
            const std::string field = mix ? "NPCs" : kind->field;
            (*made)[intern(field)] = names(arena_, {bare_name});
            (*made)[intern(field + "Details")] = names(arena_, {bare_name});
          }
          built_[intern(title + ": ~|" + str(item) + "|~ (" + (count.empty() ? "N/A" : count) + ") (" + str(rate) +
                        ")")] = Value::of(made);
        }
      }
    }
  };
  emit(in.index.drop_quantities);
  emit(extra);
}

Nested Synthesiser::build(const SynthesisInputs& in) {
  Nested out;
  built_ = Dict{};
  if (shops_) all_shops(in);
  if (nests_) nest_loot(in);
  if (tables_) all_droptables(in);
  if (drops_) every_drop(in);
  if (kills_) kill_x(in);
  if (!built_.empty()) out[intern("Extra")] = std::move(built_);
  return out;
}

Dict forced_valid_from(const Nested& definitions, Arena& arena) {
  Dict out;
  const Sym label = intern("Label");
  for (const auto& [category, entries] : definitions) {
    Dict* forced = arena.dict();
    for (const auto& [name, entry] : entries) {
      const Value* found = entry.as_dict() == nullptr ? nullptr : entry.dict->find(label);
      (*forced)[name] = found != nullptr ? *found : text("");
    }
    out[category] = Value::of(forced);
  }
  return out;
}

}  // namespace chunksim
