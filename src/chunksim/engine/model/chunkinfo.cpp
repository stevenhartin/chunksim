#include "model/chunkinfo.hpp"

#include <stdexcept>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

std::uint64_t key_of(Sym skill, Sym name) { return (std::uint64_t{skill} << 32) | name; }

bool has(const Dict& raw, std::string_view key) { return get(raw, key) != nullptr; }
Value value_of(const Dict& raw, std::string_view key) {
  const Value* found = get(raw, key);
  return found == nullptr ? Value{} : *found;
}
const List* list_of(const Dict& raw, std::string_view key) {
  const Value* found = get(raw, key);
  return found == nullptr ? nullptr : found->as_list();
}
Sym string_of(const Dict& raw, std::string_view key) {
  const Value* found = get(raw, key);
  return found != nullptr && found->is_str() ? found->s : kNoSym;
}
double strict_points(const Dict& raw, std::string_view key) {
  const Value* found = get(raw, key);
  return found != nullptr && found->is_strict_num() ? found->num() : 0.0;
}
bool numeric(std::string_view text) { return py::parse_float(text).has_value(); }

// A `[+]` name splits into its family and, after `[+]x`, how many are needed.
struct PlusName {
  std::string family;
  std::optional<std::string> count;
};
PlusName split_plus(std::string_view name) {
  const std::size_t at = name.find("[+]x");
  if (at == std::string_view::npos) return {std::string(name), std::nullopt};
  return {std::string(name.substr(0, at)) + "[+]", std::string(name.substr(at + 4))};
}
long long required_count(const std::optional<std::string>& count) {
  if (!count) return 1;
  const auto parsed = py::parse_int(*count);
  if (!parsed) throw std::invalid_argument("invalid literal for int(): '" + *count + "'");
  return *parsed;
}

const List* family_of(const Dict& code_items, std::string_view branch, const std::string& name) {
  const Value* found = get(mapping(code_items, branch), name);
  return found == nullptr ? nullptr : found->as_list();
}

ChunkRef chunk_ref(Sym whole) {
  ChunkRef out{whole};
  const std::string& text = str(whole);
  if (contains_sections(text)) {
    const std::size_t dash = text.find('-');
    out.base = intern(std::string_view(text).substr(0, dash));
    out.section = intern(std::string_view(text).substr(dash + 1));
  }
  return out;
}

std::vector<Group<Sym>> presence(const Dict& raw, std::string_view field, const Dict& code_items,
                                 std::string_view plus_key, bool wildcards) {
  std::vector<Group<Sym>> out;
  const List* names = list_of(raw, field);
  if (names == nullptr) return out;
  for (const Value& name : *names) {
    if (!name.is_str()) continue;
    Group<Sym> group;
    const std::string& text = str(name.s);
    if (text.find("[+]") == std::string::npos) {
      group.members.push_back(name.s);
    } else {
      group.plus = true;
      if (const List* family = family_of(code_items, plus_key, text)) {
        for (const Value& member : *family)
          if (member.is_str()) group.members.push_back(member.s);
      } else {
        group.known = false;
        group.wildcard = wildcards && text == "Monster[+]";
      }
    }
    out.push_back(std::move(group));
  }
  return out;
}

// `parts = value.split('%+')`, then `float(parts[0])` and JS `parseInt` of the
// next part, which reads leading digits and ignores the rest.
void percent_boost(const std::string& text, Boost& boost) {
  const std::size_t at = text.find("%+");
  if (at == std::string::npos) return;
  const auto percent = py::parse_float(std::string_view(text).substr(0, at));
  const std::string_view rest = py::strip(std::string_view(text).substr(at + 2));
  std::size_t end = !rest.empty() && (rest[0] == '+' || rest[0] == '-') ? 1 : 0;
  const std::size_t start = end;
  while (end < rest.size() && rest[end] >= '0' && rest[end] <= '9') ++end;
  if (!percent || end == start) return;
  boost.usable = boost.percentage = true;
  boost.percent = *percent;
  boost.flat = static_cast<double>(*py::parse_int(rest.substr(0, end)));
}

Boost::Where where_of(std::string_view category) {
  if (category.empty()) return Boost::Where::Items;
  if (category == "items") return Boost::Where::SourceItems;
  if (category == "objects") return Boost::Where::Objects;
  if (category == "monsters") return Boost::Where::Monsters;
  if (category == "npcs") return Boost::Where::Npcs;
  if (category == "shops") return Boost::Where::Shops;
  return Boost::Where::Nowhere;
}

std::shared_ptr<const std::vector<ChunkSections>> compile_sections(const Dict& data, const Dict& chunks) {
  constexpr const char* kUnconnected[] = {"Zanaris", "Puro-Puro", "Player-owned house"};
  auto out = std::make_shared<std::vector<ChunkSections>>();
  for (const auto& [chunk, declared] : mapping(data, "sections")) {
    if (declared.as_dict() == nullptr) continue;
    ChunkSections& entry = out->emplace_back();
    entry.chunk = chunk;
    const Dict& bodies = mapping(mapping(chunks, chunk), "Sections");
    for (const auto& [id, refs] : *declared.dict) {
      SectionDef& section = entry.sections.emplace_back();
      section.id = id;
      section.base = str(id) == "0";
      section.water = str(id).find('W') != std::string::npos;
      if (refs.as_list() != nullptr) {
        section.unresolved_only = !refs.list->empty();
        for (const Value& ref : *refs.list) {
          if (!ref.is_str()) {
            section.unresolved_only = false;
            continue;
          }
          const std::string& text = str(ref.s);
          if (text.find("???") == std::string::npos) section.unresolved_only = false;
          SectionDef::Ref target{ref.s};
          if (const std::size_t dash = text.find('-'); dash != std::string::npos) {
            target.chunk = intern(std::string_view(text).substr(0, dash));
            target.section = intern(std::string_view(text).substr(dash + 1));
          }
          section.refs.push_back(target);
        }
      }
      for (const auto& [target, _] : mapping(mapping(bodies, id), "Connect")) {
        const Sym name = string_of(mapping(chunks, target), "Name");
        if (name == kNoSym) continue;
        bool skip = false;
        for (const char* area : kUnconnected) skip = skip || str(name) == area;
        if (!skip) section.connects.push_back(name);
      }
    }
  }
  return out;
}

std::shared_ptr<const OMap<Equip>> compile_equipment(const Dict& data) {
  constexpr const char* kStats[] = {
      "attack_crush",  "attack_slash",   "attack_stab",    "attack_magic",  "attack_ranged",
      "defence_crush", "defence_magic",  "defence_ranged", "defence_slash", "defence_stab",
      "melee_strength", "ranged_strength", "magic_damage", "prayer", "attack_speed", "weight"};
  auto out = std::make_shared<OMap<Equip>>();
  for (const auto& [name, body] : mapping(data, "equipment")) {
    if (body.as_dict() == nullptr) continue;
    Equip& item = (*out)[name];
    item.name = name;
    item.raw = body.dict;
    item.slot = string_of(*body.dict, "slot");
    const Sym formatted = string_of(*body.dict, "formatted_name");
    item.formatted = formatted != kNoSym ? formatted : intern(py::lower(str(name)));
    item.has_weight = has(*body.dict, "weight");
    item.consumable = flag(*body.dict, "is_consumable");
    for (std::size_t i = 0; i < item.stats.size(); ++i)
      if (const Value* stat = get(*body.dict, kStats[i]); stat != nullptr && stat->is_num())
        item.stats[i] = stat->num();
    for (const auto& [skill, level] : mapping(*body.dict, "requirements"))
      if (level.is_num() && level.num() > 1) item.requirements.emplace_back(skill, level.num());
  }
  return out;
}

}  // namespace

bool contains_sections(std::string_view ref) {
  const std::size_t dash = ref.find('-');
  if (dash == std::string_view::npos || !numeric(ref.substr(0, dash))) return false;
  const std::string_view section = ref.substr(dash + 1);
  if (numeric(section)) return true;
  return section.starts_with('W') && numeric(section.substr(1));
}

ChunkInfo::ChunkInfo(std::shared_ptr<const Arena> arena, const Dict* data)
    : arenas_{std::move(arena)},
      data_(data),
      chunks_(&mapping(*data, "chunks")),
      code_items_(&mapping(*data, "codeItems")),
      skill_items_(&mapping(*data, "skillItems")),
      slayer_monsters_(&mapping(*data, "slayerMonsters")),
      keys_(std::make_shared<KeyMap>()),
      boosts_(std::make_shared<OMap<BoostTable>>()),
      item_unlocks_(std::make_shared<std::vector<ItemUnlock>>()),
      bones_(std::make_shared<std::vector<Sym>>()),
      sections_(compile_sections(*data, *chunks_)),
      equipment_(compile_equipment(*data)) {
  records_.push_back(std::make_shared<std::deque<Challenge>>());
  for (const auto& [skill, entries] : mapping(*data, "challenges"))
    if (entries.as_dict() != nullptr) add_category(skill, *entries.dict);

  for (const auto& [skill, table] : mapping(*code_items_, "boostItems")) {
    if (table.as_dict() == nullptr) continue;
    BoostTable& out = (*boosts_)[skill];
    for (const auto& [raw, amount] : *table.dict) {
      const std::string& text = str(raw);
      const std::size_t tilde = text.find('~');
      Boost boost;
      boost.raw = raw;
      boost.name = intern(std::string_view(text).substr(0, tilde));
      boost.where = where_of(tilde == std::string::npos ? std::string_view{}
                                                        : std::string_view(text).substr(tilde + 1));
      boost.crystal_saw = text == "Crystal saw";
      if (amount.is_num()) {
        boost.usable = true;
        boost.flat = amount.num();
      } else if (amount.is_str()) {
        percent_boost(str(amount.s), boost);
      }
      out.boosts.push_back(boost);
    }
    for (const auto& [name, banned] : mapping(mapping(*code_items_, "boostTaskBans"), skill)) {
      if (banned.as_list() == nullptr) continue;
      for (const Value& boost : *banned.list)
        if (boost.is_str()) out.bans[name].push_back(boost.s);
    }
  }
  for (const auto& [bone, _] : mapping(*code_items_, "boneItems")) bones_->push_back(bone);

  for (const auto& [key, required] : mapping(mapping(*data, "taskUnlocks"), "Items")) {
    if (required.as_list() == nullptr) continue;
    const std::string& text = str(key);
    const std::size_t caret = text.find('^');
    if (caret == std::string::npos) continue;
    const std::string_view monster = std::string_view(text).substr(caret + 1);
    if (monster.find("-npc") != std::string_view::npos) continue;
    ItemUnlock unlock;
    unlock.item = intern(std::string_view(text).substr(0, caret));
    if (!monster.empty()) {
      unlock.monster = intern(monster);
      unlock.lowered = py::lower(monster);
    }
    for (const Value& entry : *required.list) {
      if (entry.as_dict() == nullptr) continue;
      for (const auto& [task, skill] : *entry.dict)
        if (skill.is_str()) unlock.any_of.push_back(intern_key(skill.s, task));
    }
    item_unlocks_->push_back(std::move(unlock));
  }
}

std::shared_ptr<ChunkInfo> ChunkInfo::with_challenges(std::shared_ptr<const Arena> arena,
                                                      const Dict& extra) const {
  std::shared_ptr<ChunkInfo> out(new ChunkInfo(*this));
  out->arenas_.push_back(std::move(arena));
  if (base_keys_ == nullptr) {
    out->base_keys_ = keys_;
    out->keys_ = std::make_shared<KeyMap>();
  } else {
    out->keys_ = std::make_shared<KeyMap>(*keys_);
  }
  out->records_.push_back(std::make_shared<std::deque<Challenge>>());
  for (const auto& [skill, entries] : extra)
    if (entries.as_dict() != nullptr) out->add_category(skill, *entries.dict);
  return out;
}

const Category* ChunkInfo::category(Sym skill) const {
  for (const Category& category : categories_)
    if (category.name == skill) return &category;
  return nullptr;
}

ChalId ChunkInfo::find(Sym skill, Sym name) const {
  const std::uint64_t key = key_of(skill, name);
  if (const auto it = keys_->find(key); it != keys_->end()) return it->second;
  if (base_keys_ != nullptr)
    if (const auto it = base_keys_->find(key); it != base_keys_->end()) return it->second;
  return kNoChal;
}

ChalId ChunkInfo::intern_key(Sym skill, Sym name) {
  if (const ChalId known = find(skill, name); known != kNoChal) return known;
  const auto id = static_cast<ChalId>(challenges_.size());
  Challenge& record = records_.back()->emplace_back();
  record.skill = skill;
  record.name = name;
  const std::string& text = str(name);
  record.alt = text.find('#') == std::string::npos ? name : intern(py::replace_all(text, "#", "/"));
  challenges_.push_back(&record);
  keys_->emplace(key_of(skill, name), id);
  return id;
}

void ChunkInfo::add_category(Sym skill, const Dict& entries) {
  Category* category = nullptr;
  for (Category& existing : categories_)
    if (existing.name == skill) category = &existing;
  if (category == nullptr) {
    category = &categories_.emplace_back();
    category->name = skill;
    category->primary_tag = intern("primary-" + str(skill));
    category->secondary_tag = intern("secondary-" + str(skill));
    category->multi_tag = intern("multi-" + str(skill));
  }
  for (const auto& [name, body] : entries) {
    const ChalId id = intern_key(skill, name);
    const bool listed = challenges_[id]->defined;
    if (body.as_dict() == nullptr) continue;
    compile(id, *body.dict);
    if (!listed) category->members.push_back(id);
  }
}

std::vector<Group<ChunkRef>> chunk_groups(const Dict& raw, const Dict& code) {
  std::vector<Group<ChunkRef>> out;
  if (const List* refs = list_of(raw, "Chunks")) {
    for (const Value& ref : *refs) {
      if (!ref.is_str()) continue;
      Group<ChunkRef> group;
      const std::string& text = str(ref.s);
      if (text.find("[+]") == std::string::npos) {
        group.members.push_back(chunk_ref(ref.s));
      } else {
        const PlusName plus = split_plus(text);
        group.plus = true;
        if (const List* family = family_of(code, "chunksPlus", plus.family)) {
          for (const Value& member : *family)
            if (member.is_str()) group.members.push_back(chunk_ref(member.s));
          group.needed = required_count(plus.count);
        } else {
          group.known = false;
        }
      }
      out.push_back(std::move(group));
    }
  }
  return out;
}

void ChunkInfo::compile(ChalId id, const Dict& raw) {
  // A record another `ChunkInfo` can see is replaced, never edited.
  const Sym skill = challenges_[id]->skill, name = challenges_[id]->name, alt = challenges_[id]->alt;
  Challenge& c = records_.back()->emplace_back();
  challenges_[id] = &c;
  c.skill = skill;
  c.name = name;
  c.alt = alt;
  c.defined = true;
  c.raw = &raw;
  const Dict& code = *code_items_;
  const std::string& category = str(skill);

  c.level = value_of(raw, "Level");
  if (category == "Quest" || category == "Diary") {
    c.value = Value::boolean(true);
  } else if (c.level.type == Value::Type::Int || c.level.is_bool() || c.level.is_str()) {
    c.value = c.level;
  } else {
    const Sym label = string_of(raw, "Label");
    c.value = label != kNoSym ? Value::string(label) : Value::boolean(true);
  }
  c.primary = flag(raw, "Primary");
  c.not_f2p = flag(raw, "Not F2P");
  c.not_skiller = flag(raw, "Not Skiller");
  c.not_equip = flag(raw, "Not Equip");
  c.non_shop = flag(raw, "NonShop");
  c.manual_valid = value_of(raw, "ManualValid").truthy();
  c.manual_valid_true = flag(raw, "ManualValid");
  c.no_boost = has(raw, "NoBoost");
  c.no_pet = has(raw, "NoPet") || has(raw, "Description");
  c.has_reward_key = has(raw, "Reward");
  c.mahogany_contract = str(name).find("contract for ~|Mahogany Homes|~") != std::string::npos;
  if (const Sym base = string_of(raw, "BaseQuest"); base != kNoSym)
    c.combat_achievement = str(base) == "Combat Achievements";

  if (const List* categories = list_of(raw, "Category")) {
    bool clues = false;
    for (const Value& entry : *categories) {
      if (!entry.is_str()) continue;
      c.categories.push_back(entry.s);
      if (str(entry.s) == "BIS Skilling") c.bis_skilling = true;
      if (str(entry.s) == "Collection Log Clues") clues = true;
    }
    c.clue_reward_gate = clues && has(raw, "ClueRewardTier");
  }
  c.clue_tier = string_of(raw, "ClueTier");
  c.clue_reward_tier = string_of(raw, "ClueRewardTier");

  c.chunks = chunk_groups(raw, code);
  c.monsters = presence(raw, "Monsters", code, "monstersPlus", true);
  c.npcs = presence(raw, "NPCs", code, "npcsPlus", true);
  c.mix = presence(raw, "Mix", code, "mixPlus", false);
  c.objects = presence(raw, "Objects", code, "objectsPlus", true);

  if (const List* refs = list_of(raw, "Items")) {
    c.has_items = true;
    c.no_item_refs = refs->empty();
    for (const Value& ref : *refs) {
      if (!ref.is_str()) continue;
      const std::string& written = str(ref.s);
      if (written == "Saw[+]") c.wants_saw = true;
      const std::string bare = py::replace_all(written, "*", "");
      Group<Sym> group;
      if (bare.find("[+]") == std::string::npos) {
        group.members.push_back(intern(bare));
      } else {
        const PlusName plus = split_plus(bare);
        group.plus = true;
        group.needed = required_count(plus.count);
        if (const List* family = family_of(code, "itemsPlus", plus.family)) {
          for (const Value& member : *family)
            if (member.is_str()) group.members.push_back(member.s);
        } else {
          group.known = false;
        }
      }
      if (written.find('*') != std::string::npos) c.secondary.push_back(group);
      c.items.push_back(std::move(group));
      c.ingredients.push_back(intern(std::string_view(bare).substr(0, bare.find("[+]x"))));
    }
  }
  if (const List* allowed = list_of(raw, "AllowedSources"); allowed != nullptr && !allowed->empty()) {
    c.allowed.restricts = true;
    for (const Value& source : *allowed)
      if (source.is_str()) c.allowed.names.push_back(source.s);
  }

  if (const Value* skills = get(raw, "Skills"); skills != nullptr && skills->as_dict() != nullptr) {
    c.has_skills = true;
    for (const auto& [sub, level] : *skills->dict) c.skills.push_back({sub, level});
  }
  for (const auto& [task, task_skill] : mapping(raw, "Tasks")) {
    if (!task_skill.is_str()) continue;
    TaskNeed need;
    need.skill = task_skill.s;
    need.name = task;
    need.task = intern_key(task_skill.s, task);
    const std::string& text = str(task);
    if (text.find("[+]") != std::string::npos) {
      const PlusName plus = split_plus(text);
      need.group.plus = true;
      const bool digits = plus.count && !plus.count->empty() &&
                          plus.count->find_first_not_of("0123456789") == std::string::npos;
      need.group.needed = digits ? *py::parse_int(*plus.count) : 1;
      if (const List* family = family_of(code, "tasksPlus", plus.family)) {
        for (const Value& member : *family)
          if (member.is_str()) need.group.members.push_back(intern_key(task_skill.s, member.s));
      } else {
        need.group.known = false;
      }
    }
    c.tasks.push_back(std::move(need));
  }

  const auto optional = [&raw](std::string_view key) -> std::optional<Value> {
    const Value* found = get(raw, key);
    return found == nullptr ? std::nullopt : std::optional<Value>(*found);
  };
  c.quest_points_needed = optional("QuestPointsNeeded");
  c.combat_points_needed = optional("CombatPointsNeeded");
  c.total_level_needed = optional("TotalLevelNeeded");
  c.combat_level_needed = has(raw, "CombatLevelNeeded");
  c.kudos_needed = value_of(raw, "KudosNeeded");
  c.quest_points = strict_points(raw, "QuestPoints");
  c.combat_points = strict_points(raw, "CombatPoints");
  c.kudos = strict_points(raw, "Kudos");

  c.output = string_of(raw, "Output");
  c.output_object = string_of(raw, "Output Object");
  if (c.output != kNoSym) {
    if (const Value* table = mapping(*skill_items_, skill).find(c.output))
      c.output_table = table->as_dict();
    c.output_is_boss = mapping(code, "bossLogs").contains(c.output);
    const Sym source = string_of(raw, "Source");
    c.output_tag = intern("primary-" + (source != kNoSym && !str(source).empty() ? str(source) : category));
  }
  if (const List* rewards = list_of(raw, "Reward"))
    for (const Value& reward : *rewards)
      if (reward.is_str()) c.rewards.push_back(reward.s);
  if (const Sym parent = string_of(raw, "BackupParent"); parent != kNoSym)
    c.backup_parent = intern_key(skill, parent);
  c.set = string_of(raw, "Set");
  c.priority = value_of(raw, "Priority");
}

}  // namespace chunksim
