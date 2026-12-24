// The export, and every challenge in it compiled once.
//
// Python re-read each challenge's requirements out of nested dicts on every
// pass - 7.6 million `dict.get` calls per derivation. Everything about a
// challenge that does not depend on a map is resolved here instead: families
// expanded, `[+]xN` counts parsed, task dependencies turned into challenge
// ids. A pass then compares integers.
//
// **`with_challenges` is an overlay, not a recompile.** Injected challenges
// are per map, so a `ChunkInfo` made from another shares the compiled records
// and adds only the new ones.
//
// **Every `(skill, name)` anybody mentions gets an id, defined or not.** A
// task may depend on a name no challenge defines; `Challenge::defined` says
// which, and an undefined one is simply never valid.
#pragma once
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "model/value.hpp"

namespace chunksim {

using ChalId = std::uint32_t;
inline constexpr ChalId kNoChal = 0xffffffffu;

struct ChunkRef {
  Sym whole = kNoSym;    // the reference as written
  Sym base = kNoSym;     // the chunk, when it names a section
  Sym section = kNoSym;  // `kNoSym` when it is a whole chunk
};

// `family` unset means upstream has no such group, which is a refusal.
template <class T>
struct Group {
  std::vector<T> members;
  bool known = true;
  bool plus = false;      // came from a `[+]` name
  bool wildcard = false;  // `Monster[+]`: any at all
  long long needed = 1;
};

struct SkillNeed {
  Sym skill;
  Value level;
};
struct TaskNeed {
  Sym skill;
  Sym name;
  ChalId task = kNoChal;  // for a plain name
  Group<ChalId> group;    // for a `[+]` one
};
struct AllowedSources {
  bool restricts = false;  // a non-empty list
  std::vector<Sym> names;
};

struct Challenge {
  Sym skill = kNoSym;
  Sym name = kNoSym;
  Sym alt = kNoSym;  // `name.replace('#', '/')`, the other backlog spelling
  bool defined = false;
  const Dict* raw = nullptr;

  Value level;  // Null when absent
  Value value;  // `_challenge_value`: what `valid` records
  bool primary = false, not_f2p = false, not_skiller = false, not_equip = false;
  bool non_shop = false, manual_valid_true = false, manual_valid = false;
  bool no_boost = false, wants_saw = false, no_pet = false, combat_achievement = false;
  bool has_reward_key = false, mahogany_contract = false, bis_skilling = false;
  bool clue_reward_gate = false;
  Sym clue_tier = kNoSym;         // `ClueTier`
  Sym clue_reward_tier = kNoSym;  // `ClueRewardTier`, when a string
  std::vector<Sym> categories;    // `Category`, in order

  std::vector<Group<ChunkRef>> chunks;
  std::vector<Group<Sym>> monsters, npcs, mix, objects;
  bool has_items = false;
  std::vector<Group<Sym>> items;
  std::vector<Group<Sym>> secondary;  // only the `*` references
  AllowedSources allowed;
  std::vector<Sym> ingredients;  // grouping keys; empty with `no_item_refs`
  bool no_item_refs = true;
  std::vector<SkillNeed> skills;
  bool has_skills = false;
  std::vector<TaskNeed> tasks;

  std::optional<Value> quest_points_needed, combat_points_needed, total_level_needed;
  bool combat_level_needed = false;
  Value kudos_needed;
  double quest_points = 0, combat_points = 0, kudos = 0;

  Sym output = kNoSym, output_object = kNoSym;
  Sym output_tag = kNoSym;  // what `Output`'s table entries are tagged
  const Dict* output_table = nullptr;
  bool output_is_boss = false;
  std::vector<Sym> rewards;
  ChalId backup_parent = kNoChal;
  Sym set = kNoSym;
  Value priority;
};

struct Category {
  Sym name = kNoSym;
  std::vector<ChalId> members;  // in the export's order
  Sym primary_tag = kNoSym, secondary_tag = kNoSym, multi_tag = kNoSym;
};

struct Boost {
  Sym raw = kNoSym;
  Sym name = kNoSym;
  enum class Where : std::uint8_t { Items, SourceItems, Objects, Monsters, Npcs, Shops, Nowhere };
  Where where = Where::Items;
  bool crystal_saw = false;
  // `"15%+2"` is a share of the level plus a flat amount; anything else that
  // is a string is no boost at all.
  bool percentage = false, usable = false;
  double percent = 0, flat = 0;
};
struct BoostTable {
  std::vector<Boost> boosts;
  OMap<std::vector<Sym>> bans;  // challenge name -> boosts it refuses
};

struct ItemUnlock {  // one `taskUnlocks.Items` entry
  Sym item = kNoSym;
  Sym monster = kNoSym;  // `kNoSym` locks the item whatever its source
  std::string lowered;
  std::vector<ChalId> any_of;
};

// One section of a chunk, and what opens it.
struct SectionDef {
  struct Ref {
    Sym whole = kNoSym, chunk = kNoSym, section = kNoSym;  // `section` unset without a dash
  };
  Sym id = kNoSym;
  bool base = false;             // section `0`, which every held chunk has
  bool water = false;            // a `W` section
  bool unresolved_only = false;  // every connection is upstream's `???`
  std::vector<Ref> refs;
  std::vector<Sym> connects;     // `Sections.<id>.Connect`, as area names
};
struct ChunkSections {
  Sym chunk = kNoSym;
  std::vector<SectionDef> sections;
};

enum class Stat : std::uint8_t {
  AttackCrush, AttackSlash, AttackStab, AttackMagic, AttackRanged,
  DefenceCrush, DefenceMagic, DefenceRanged, DefenceSlash, DefenceStab,
  MeleeStrength, RangedStrength, MagicDamage, Prayer, AttackSpeed, Weight, Count
};
struct Equip {
  Sym name = kNoSym, slot = kNoSym, formatted = kNoSym;
  bool has_weight = false, consumable = false;
  std::array<double, static_cast<std::size_t>(Stat::Count)> stats{};
  std::vector<std::pair<Sym, double>> requirements;  // levels above 1
  const Dict* raw = nullptr;
  double operator[](Stat stat) const { return stats[static_cast<std::size_t>(stat)]; }
};

class ChunkInfo {
 public:
  explicit ChunkInfo(std::shared_ptr<const Arena> arena, const Dict* data);
  // `ChunkInfo.with_challenges`: entries replace in place or append.
  std::shared_ptr<ChunkInfo> with_challenges(std::shared_ptr<const Arena> arena,
                                             const Dict& extra) const;

  const Dict& data() const { return *data_; }
  const Dict& chunks() const { return *chunks_; }
  const Dict& code_items() const { return *code_items_; }
  const Dict& skill_items() const { return *skill_items_; }
  const Dict& slayer_monsters() const { return *slayer_monsters_; }

  const std::vector<const Challenge*>& challenges() const { return challenges_; }
  const Challenge& at(ChalId id) const { return *challenges_[id]; }
  const std::vector<Category>& categories() const { return categories_; }
  const Category* category(Sym skill) const;
  ChalId find(Sym skill, Sym name) const;
  const BoostTable* boosts(Sym skill) const { return boosts_->find(skill); }
  const std::vector<ItemUnlock>& item_unlocks() const { return *item_unlocks_; }
  const std::vector<Sym>& bones() const { return *bones_; }
  const std::vector<ChunkSections>& sections() const { return *sections_; }
  const OMap<Equip>& equipment() const { return *equipment_; }
  // `ChunkInfo.chunk`: the entry, or an empty one.
  const Dict& chunk(Sym id) const { return mapping(*chunks_, id); }
  // The defined challenge at a name, or null.
  const Challenge* challenge(Sym skill, Sym name) const {
    const ChalId id = find(skill, name);
    return id != kNoChal && challenges_[id]->defined ? challenges_[id] : nullptr;
  }

 private:
  ChunkInfo(const ChunkInfo&) = default;
  ChalId intern_key(Sym skill, Sym name);
  void compile(ChalId id, const Dict& raw);
  void add_category(Sym skill, const Dict& entries);

  std::vector<std::shared_ptr<const Arena>> arenas_;
  const Dict* data_;
  const Dict *chunks_, *code_items_, *skill_items_, *slayer_monsters_;
  std::vector<const Challenge*> challenges_;
  std::vector<Category> categories_;
  // Lookups fall through to the map this one overlays.
  using KeyMap = std::unordered_map<std::uint64_t, ChalId>;
  std::shared_ptr<const KeyMap> base_keys_;
  std::shared_ptr<KeyMap> keys_;
  std::vector<std::shared_ptr<std::deque<Challenge>>> records_;
  std::shared_ptr<OMap<BoostTable>> boosts_;
  std::shared_ptr<std::vector<ItemUnlock>> item_unlocks_;
  std::shared_ptr<std::vector<Sym>> bones_;
  std::shared_ptr<const std::vector<ChunkSections>> sections_;
  std::shared_ptr<const OMap<Equip>> equipment_;
};

// A requirement's `Chunks`: every group has to be met. `code` is `codeItems`.
std::vector<Group<ChunkRef>> chunk_groups(const Dict& raw, const Dict& code);

bool contains_sections(std::string_view ref);

}  // namespace chunksim
