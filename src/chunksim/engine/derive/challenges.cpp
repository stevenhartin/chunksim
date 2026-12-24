#include "derive/challenges.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

#include "derive/boosts.hpp"
#include "model/rates.hpp"

namespace chunksim {
namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

constexpr const char* kProcessingSkills[] = {"Runecraft", "Magic",    "Herblore",
                                             "Cooking",   "Firemaking", "Fletching",
                                             "Smithing",  "Crafting", "Construction"};
constexpr const char* kCombatSkills[] = {"Attack", "Strength", "Defence", "Hitpoints",
                                         "Ranged", "Magic",    "Prayer"};
constexpr const char* kSkills[] = {
    "Slayer",   "Thieving",    "Attack",     "Defence",   "Strength", "Hitpoints", "Ranged",
    "Prayer",   "Runecraft",   "Sailing",    "Magic",     "Farming",  "Herblore",  "Hunter",
    "Cooking",  "Woodcutting", "Firemaking", "Fletching", "Fishing",  "Mining",    "Smithing",
    "Crafting", "Agility",     "Construction", "Combat"};
constexpr const char* kPets[][2] = {
    {"Fishing", "Heron"},     {"Mining", "Rock golem"},   {"Woodcutting", "Beaver"},
    {"Agility", "Giant squirrel"}, {"Farming", "Tangleroot"}, {"Thieving", "Rocky"},
    {"Runecraft", "Rift guardian"}, {"Sailing", "Soup"}};
constexpr const char* kClueTiers[] = {"beginner", "easy", "medium", "hard", "elite", "master"};

bool sources_equal(const Sources& a, const Sources& b) {
  if (&a == &b) return true;
  if (a.size() != b.size()) return false;
  for (const auto& [source, tag] : a) {
    const Sym* other = b.find(source);
    if (other == nullptr || *other != tag) return false;
  }
  return true;
}

// A table of sources, and where each name stands in it.
struct SeedBase {
  const SourceTable& table;
  std::vector<std::uint32_t> at;  // by name: position + 1, and 0 for one it has not got

  explicit SeedBase(const SourceTable& from) : table(from) {
    Sym top = 0;
    for (const auto& [name, _] : from) top = std::max(top, name);
    at.resize(top + 1, 0);
    std::uint32_t next = 0;
    for (const auto& [name, _] : from) at[name] = ++next;
  }
};

// `{name: dict(sources)}` over an immutable base, copying only what is
// written. Every pass reseeds from the base, and almost none of it changes, so
// `reset` keeps the room the last pass took.
class Seeded {
 public:
  explicit Seeded(const SeedBase& base) : base_(&base) { reset(); }
  void reset() {
    slots_.clear();
    slots_.reserve(base_->table.size() + 256);
    for (const auto& [name, sources] : base_->table) slots_.push_back({name, &sources, -1});
    alive_ = slots_.size();
    used_ = 0;
    extra_.clear();
  }

  const Sources* find(Sym name) const {
    const std::ptrdiff_t at = locate(name);
    return at < 0 ? nullptr : slots_[static_cast<std::size_t>(at)].sources;
  }
  bool contains(Sym name) const { return locate(name) >= 0; }
  bool empty() const { return alive_ == 0; }

  Sources& writable(Sym name) {
    std::ptrdiff_t at = locate(name);
    if (at < 0) {
      at = static_cast<std::ptrdiff_t>(slots_.size());
      slots_.push_back({name, nullptr, -1});
      extra_[name] = static_cast<std::uint32_t>(at);
      ++alive_;
    }
    Slot& slot = slots_[static_cast<std::size_t>(at)];
    if (slot.owned < 0) {
      slot.owned = static_cast<std::int32_t>(used_);
      if (used_ == owned_.size()) owned_.emplace_back();
      Sources& own = owned_[used_++];
      if (slot.sources != nullptr) own = *slot.sources; else own.clear();
      slot.sources = &own;
    }
    return owned_[static_cast<std::size_t>(slot.owned)];
  }
  void erase(Sym name) {
    const std::ptrdiff_t at = locate(name);
    if (at < 0) return;
    slots_[static_cast<std::size_t>(at)].sources = nullptr;
    extra_.erase(name);
    --alive_;
  }

  bool operator==(const Seeded& other) const {
    if (alive_ != other.alive_) return false;
    for (const Slot& slot : slots_) {
      if (slot.sources == nullptr) continue;
      const Sources* theirs = other.find(slot.name);
      if (theirs == nullptr || !sources_equal(*slot.sources, *theirs)) return false;
    }
    return true;
  }
  SourceTable materialise() const {
    SourceTable out;
    out.reserve(alive_);
    for (const Slot& slot : slots_)
      if (slot.sources != nullptr) out[slot.name] = *slot.sources;
    return out;
  }

  Seeded(Seeded&&) = default;
  Seeded& operator=(Seeded&&) = default;
  Seeded(const Seeded&) = delete;

 private:
  struct Slot {
    Sym name;
    const Sources* sources;  // null once erased
    std::int32_t owned;
  };
  std::ptrdiff_t locate(Sym name) const {
    // A base entry keeps its position for as long as it lives; one erased
    // and seeded again has moved to the end, as a Python dict would.
    if (name < base_->at.size())
      if (const std::uint32_t at = base_->at[name]; at != 0 && slots_[at - 1].sources != nullptr)
        return static_cast<std::ptrdiff_t>(at - 1);
    if (extra_.empty()) return -1;
    const std::uint32_t* at = extra_.find(name);
    return at == nullptr ? -1 : static_cast<std::ptrdiff_t>(*at);
  }

  const SeedBase* base_;
  std::vector<Slot> slots_;
  std::deque<Sources> owned_;  // the first `used_` of them are this pass's
  std::size_t used_ = 0;
  OMap<std::uint32_t> extra_;
  std::size_t alive_ = 0;
};

// `dict[category, dict[name, value]]`, with membership as a byte per challenge.
struct Valid {
  struct Names {
    Sym skill;
    std::vector<std::pair<ChalId, Value>> names;
  };
  std::vector<Names> categories;
  std::vector<std::uint8_t> has;
  // Where each held name stands in its category: a map of every chunk forces
  // tens of thousands of names, and each may replace one already there.
  std::vector<std::uint32_t> where;

  explicit Valid(std::size_t count) : has(count, 0), where(count, 0) {}

  Names* find(Sym skill) {
    for (Names& names : categories) if (names.skill == skill) return &names;
    return nullptr;
  }
  const Names* find(Sym skill) const { return const_cast<Valid*>(this)->find(skill); }
  Names& at(Sym skill) {
    if (!categories.empty() && categories.back().skill == skill) return categories.back();
    if (Names* found = find(skill)) return *found;
    return categories.emplace_back(Names{skill, {}});
  }
  void set(Names& names, ChalId id, const Value& value) {
    if (has[id]) {
      names.names[where[id]].second = value;
      return;
    }
    has[id] = 1;
    where[id] = static_cast<std::uint32_t>(names.names.size());
    names.names.emplace_back(id, value);
  }
  // Drops every name `gone` says to, in order, then the category if empty.
  template <class F>
  void drop_if(Names& names, F gone) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < names.names.size(); ++i) {
      if (gone(names.names[i])) {
        has[names.names[i].first] = 0;
        continue;
      }
      where[names.names[i].first] = static_cast<std::uint32_t>(kept);
      names.names[kept++] = names.names[i];
    }
    names.names.resize(kept);
  }
  void drop_empty() {
    std::erase_if(categories, [](const Names& names) { return names.names.empty(); });
  }
};

struct Candidate {
  const Challenge* c;
  ChalId id;
  bool waived;       // the source-quality rule does not bite
  bool simple;       // presence alone decides every item
  bool multi_guard;  // `Multi Step Processing` applies
  std::uint32_t deferred_from = 0, deferred_count = 0;
};

class Solver {
 public:
  Solver(const ChunkInfo& info, const ChallengeInputs& in)
      : info_(info), in_(in), all_(info.challenges()) {
    const auto rule = [&in](const char* name) { return flag(in.rules, name); };
    boosting_ = rule("Boosting");
    multi_step_ = rule("Multi Step Processing");
    clue_log_ = rule("Collection Log Clues");
    farming_primary_ = rule("Farming Primary");
    any_diary_ = rule("Show Diary Tasks Any");
    secondary_mta_ = rule("Secondary MTA");
    boss_ = rule("Boss");
    skilling_pets_ = rule("Skilling Pets");
    highest_level_ = rule("Highest Level");
    smelting_ = rule("Smithing by Smelting");
    clue_num_ = rates::build_clue_complete_num(get(in.rules, "Collection Log Clues Amount"));
    for (const char* skill : kSkills) trainable_[intern(skill)] = false;
    for (const char* skill : kCombatSkills) combat_.push_back(intern(skill));
    std::ranges::sort(combat_, {}, [](Sym s) { return str(s); });
    for (const char* tier : kClueTiers) clue_[intern(tier)] = {};
    flags();
    static_sources();
    choose_candidates();
  }

  ChallengeResult run();

 private:
  struct Clue {
    double total = 0, possible = kNan;
  };
  using Best = boosts::Best;

  // --- once per call ---------------------------------------------------------

  void flags();
  void static_sources();
  void choose_candidates();
  bool static_gates(const Challenge& c, const std::vector<std::uint8_t>& refused_category) const;
  bool chunk_open(const ChunkRef& ref) const;
  bool present(const std::vector<Group<Sym>>& groups, const SourceTable& index) const;

  // --- item sources ---------------------------------------------------------

  enum : std::uint8_t { kKnown = 1, kMulti = 2, kShop = 4, kQuality = 8, kSecondary = 16, kFarming = 32 };
  std::uint8_t tag(Sym sym) const {
    if (sym >= tags_.size()) tags_.resize(sym + 1024, 0);
    std::uint8_t& bits = tags_[sym];
    if (bits == 0) bits = describe(sym);
    return bits;
  }
  std::uint8_t describe(Sym sym) const;
  bool usable(const Candidate& k, const Sources& sources) const;
  bool items_met(const Candidate& k, const Seeded& items) const;
  bool multi_step_met(const Challenge& c, const Seeded& items) const;
  bool secondary(const Challenge& c, const Seeded& items) const;

  // --- trainability ---------------------------------------------------------

  Best best_boost(Sym skill, const Challenge& c, double level, const Seeded& items) const;
  bool primary_task(Sym skill, const Valid& valid, const Seeded& items) const;
  bool primary_method(Sym skill, const Valid& valid, const Seeded& items, const Seeded& objects,
                      bool from_combat = false) const;
  std::optional<double> floor_above_one(Sym skill) const {
    const Value* passive = in_.passive_skill.find(skill);
    if (passive == nullptr || !passive->is_strict_num() || passive->num() <= 1) return std::nullopt;
    return passive->num();
  }

  // --- one pass -------------------------------------------------------------

  void totals(const Valid& valid);
  bool dynamic_gates(const Candidate& k, const Valid& now, const Valid& before,
                     const Seeded& items, const Seeded& objects) const;
  bool tasks_met(const Challenge& c, const Valid& now, const Valid& before) const;
  bool level_attainable(const Challenge& c, const Seeded& items) const;
  void inject(Valid& valid) const;
  void drop_superseded(Valid& now, const Valid& before) const;
  void drop_outclassed(Valid& valid) const;
  void prune_untrainable(Valid& valid, const Seeded& items, const Seeded& objects) const;
  void drop_unattainable(Valid& valid, const Seeded& items, const Seeded& objects) const;
  void drop_subskills(Valid& valid, const Seeded& items, const Seeded& objects) const;
  void count_clues(const Valid& valid);

  void seed_items(const Valid& valid, const std::vector<std::uint8_t>& deferred, Seeded& items) const;
  void seed_objects(const Valid& valid, Seeded& objects) const;
  Valid group(const Valid& valid, const Seeded& items) const;

  const ChunkInfo& info_;
  const ChallengeInputs& in_;
  const std::vector<const Challenge*>& all_;
  bool boosting_, multi_step_, clue_log_, farming_primary_, any_diary_, secondary_mta_, boss_,
      skilling_pets_, highest_level_, smelting_;
  double clue_num_;
  std::vector<std::uint8_t> effective_primary_, backlogged_, backlogged_either_, manual_;
  std::vector<double> highest_completed_;  // by category position
  std::vector<Candidate> candidates_;
  std::vector<const Group<Sym>*> deferred_;
  std::vector<Sym> combat_;
  OMap<bool> trainable_;
  OMap<Clue> clue_;
  bool clues_counted_ = false, no_nonskill_ = false;
  bool bones_ = false, ranged_ = false;
  double quest_points_ = 0, combat_points_ = 0, kudos_ = 0, skill_total_ = 0;
  bool combat_reachable_ = false;
  mutable std::vector<std::uint8_t> tags_;
  const Sym magic_ = intern("Magic"), extra_ = intern("Extra"), diary_ = intern("Diary"),
            quest_ = intern("Quest"), bis_ = intern("BiS"), nonskill_ = intern("Nonskill"),
            smithing_ = intern("Smithing"), construction_ = intern("Construction"),
            combat_skill_ = intern("Combat"), slayer_ = intern("Slayer"),
            hitpoints_ = intern("Hitpoints"), ranged_skill_ = intern("Ranged"),
            prayer_ = intern("Prayer"), anvil_ = intern("Anvil"), rusted_ = intern("Rusted anvil"),
            forced_primary_ =
                intern("Participate in all parts of the ~|Magic Training Arena|~");
};

bool is_combat(const std::vector<Sym>& combat, Sym skill) {
  return std::ranges::find(combat, skill) != combat.end();
}

void Solver::flags() {
  effective_primary_.assign(all_.size(), 0);
  backlogged_.assign(all_.size(), 0);
  backlogged_either_.assign(all_.size(), 0);
  manual_.assign(all_.size(), 0);
  std::unordered_set<Sym> maybe;
  std::unordered_set<Sym> granted;
  for (const char* name : {"Normal Farming", "Sulphurous Fertiliser", "Shortcut", "InsidePOH Primary"}) {
    maybe.insert(intern(name));
    if (flag(in_.rules, name)) granted.insert(intern(name));
  }
  for (std::size_t i = 0; i < all_.size(); ++i) {
    const Challenge& c = *all_[i];
    bool primary = c.primary;
    for (const Sym category : c.categories)
      if (maybe.contains(category)) primary = c.primary && granted.contains(category);
    effective_primary_[i] = primary;
  }
  for (std::size_t i = 0; i < all_.size(); ++i) {
    const Challenge& c = *all_[i];
    if (const Dict& held = mapping(in_.backlog, c.skill); !held.empty()) {
      backlogged_[i] = held.contains(c.name);
      backlogged_either_[i] = backlogged_[i] || held.contains(c.alt);
    }
    if (const Dict& held = mapping(in_.manual_tasks, c.skill); !held.empty())
      manual_[i] = held.contains(c.name);
  }
  for (const Category& category : info_.categories()) {
    double best = 0;
    for (const auto& [task, _] : mapping(in_.completed_challenges, category.name)) {
      const ChalId id = info_.find(category.name, task);
      if (id == kNoChal || !all_[id]->defined || !all_[id]->level.is_strict_num()) continue;
      best = std::max(best, all_[id]->level.num());
    }
    highest_completed_.push_back(best);
  }
  if (const Category* nonskill = info_.category(nonskill_)) {
    for (const ChalId id : nonskill->members)
      if (all_[id]->clue_tier != kNoSym)
        if (Clue* clue = clue_.find(all_[id]->clue_tier)) clue->total += 1;
  } else {
    no_nonskill_ = true;
  }
}

void Solver::static_sources() {
  for (const Sym bone : info_.bones()) bones_ = bones_ || in_.index.items.contains(bone);
  for (const auto& [ammo, launchers] : mapping(info_.code_items(), "ammoTools")) {
    if (launchers.as_dict() == nullptr || str(ammo) == "No ammo") continue;
    if (!in_.index.items.contains(ammo)) continue;
    for (const auto& [weapon, _] : *launchers.dict)
      ranged_ = ranged_ || in_.index.items.contains(weapon);
  }
}

bool Solver::chunk_open(const ChunkRef& ref) const {
  if (ref.section == kNoSym) return in_.chunk_ids.contains(ref.whole);
  if (!in_.chunk_ids.contains(ref.base)) return false;
  const Value* open = sub(in_.reachable_sections, ref.base).find(ref.section);
  return open != nullptr && open->truthy();
}

bool Solver::present(const std::vector<Group<Sym>>& groups, const SourceTable& index) const {
  for (const Group<Sym>& group : groups) {
    if (!group.known) {
      if (group.wildcard && !index.empty()) continue;
      return false;
    }
    if (std::ranges::none_of(group.members, [&](Sym m) { return index.contains(m); })) return false;
  }
  return true;
}

bool Solver::static_gates(const Challenge& c, const std::vector<std::uint8_t>& refused) const {
  if (in_.construction_locked && c.mahogany_contract) return false;
  if (c.level.is_num())
    if (const Value* cap = in_.max_skill.find(c.skill); cap != nullptr && c.level.num() > cap->num())
      return false;
  if (c.not_f2p && flag(in_.rules, "F2P")) return false;
  if (c.not_skiller && flag(in_.rules, "Skiller")) return false;
  for (const Sym category : c.categories) {
    const std::uint8_t verdict = refused[category];
    if (verdict == 1) return false;
    if (verdict == 2 && c.level.is_num() && c.level.num() > 1) return false;
  }
  for (const Group<ChunkRef>& group : c.chunks) {
    if (!group.known) return false;
    long long open = 0;
    for (const ChunkRef& ref : group.members) open += chunk_open(ref);
    if (open < group.needed) return false;
  }
  if (!present(c.monsters, in_.index.monsters) || !present(c.npcs, in_.index.npcs)) return false;
  for (const Group<Sym>& group : c.mix)
    if (!group.known || std::ranges::none_of(group.members, [&](Sym m) {
          return in_.index.monsters.contains(m) || in_.index.npcs.contains(m);
        }))
      return false;
  return true;
}

void Solver::choose_candidates() {
  std::unordered_set<Sym> seedable;
  Sym top = 0;
  for (const Challenge* c : all_) {
    if (c->output_object != kNoSym) seedable.insert(c->output_object);
    for (const Sym category : c->categories) top = std::max(top, category);
  }
  // What a `Category` says: 0 lets it through, 1 refuses, 2 refuses above
  // level 1. Decided once per category rather than once per challenge.
  std::vector<std::uint8_t> refused(top + 1, 0);
  const Value* amount = get(in_.rules, "Secondary Primary Amount");
  const bool amount_set = amount != nullptr && rates::py_str(*amount) != "1";
  for (const auto& [rule, value] : in_.rules) {
    if (rule > top || value.is_true()) continue;
    if (str(rule) == "Secondary Primary" && amount_set) continue;
    refused[rule] = 1;
  }
  for (const char* name : {"Normal Farming", "Sulphurous Fertiliser", "Shortcut", "InsidePOH Primary"})
    if (const Sym sym = intern(name); sym <= top) refused[sym] = 0;
  if (const Sym sym = intern("InsidePOH Primary"); sym <= top && !flag(in_.rules, "InsidePOH"))
    refused[sym] = 2;

  const bool crafted = flag(in_.rules, "Wield Crafted Items");
  for (const Category& category : info_.categories()) {
    if (category.name == bis_) continue;
    const bool combat = is_combat(combat_, category.name);
    for (const ChalId id : category.members) {
      const Challenge& c = *all_[id];
      if (!static_gates(c, refused)) continue;
      Candidate k{&c, id, false, false, false};
      k.deferred_from = static_cast<std::uint32_t>(deferred_.size());
      bool open = true;
      for (const Group<Sym>& group : c.objects) {
        if (!group.known) {
          if (group.wildcard && !in_.index.objects.empty()) continue;
          open = false;
          break;
        }
        const auto here = [&](Sym m) { return in_.index.objects.contains(m); };
        if (std::ranges::any_of(group.members, here)) continue;
        if (std::ranges::none_of(group.members, [&](Sym m) { return seedable.contains(m); })) {
          open = false;
          break;
        }
        deferred_.push_back(&group);
      }
      if (!open) {
        deferred_.resize(k.deferred_from);
        continue;
      }
      k.deferred_count = static_cast<std::uint32_t>(deferred_.size()) - k.deferred_from;
      const bool quality = combat || c.bis_skilling;
      k.waived = !quality || c.not_equip || crafted || category.name == magic_;
      k.simple = !c.non_shop && !quality && !c.allowed.restricts;
      k.multi_guard = multi_step_ && c.has_items &&
                      (category.name == extra_ || (combat && !c.not_equip));
      candidates_.push_back(k);
    }
  }
}

std::uint8_t Solver::describe(Sym sym) const {
  if (sym == kNoSym) return kKnown;
  const std::string& text = str(sym);
  std::uint8_t bits = kKnown;
  if (text.starts_with("multi-")) bits |= kMulti;
  if (text == "shop") bits |= kShop;
  if (text.starts_with("secondary-")) bits |= kSecondary;
  if (text.find("-Farming") != std::string::npos) bits |= kFarming;
  const std::size_t dash = text.find('-');
  const Sym skill = dash == std::string::npos ? kNoSym : find_sym(std::string_view(text).substr(dash + 1));
  if (skill == kNoSym || skill == slayer_ || !trainable_.contains(skill)) bits |= kQuality;
  return bits;
}

bool Solver::usable(const Candidate& k, const Sources& sources) const {
  const Challenge& c = *k.c;
  if (c.non_shop) {
    bool only_shop = true;
    for (const auto& [_, label] : sources) only_shop = only_shop && (tag(label) & kShop);
    if (only_shop) return false;
  }
  if (c.allowed.restricts &&
      std::ranges::none_of(c.allowed.names, [&](Sym s) { return sources.contains(s); }))
    return false;
  const bool quality = c.bis_skilling || is_combat(combat_, c.skill);
  if (!quality) return true;
  if (k.waived) return !sources.empty();
  for (const auto& [_, label] : sources)
    if (tag(label) & kQuality) return true;
  return false;
}

bool Solver::items_met(const Candidate& k, const Seeded& items) const {
  const bool locks = !in_.locked_equipment.empty() && is_combat(combat_, k.c->skill);
  for (const Group<Sym>& group : k.c->items) {
    if (!group.known) return false;
    long long met = 0;
    for (const Sym member : group.members) {
      if (locks && std::ranges::find(in_.locked_equipment, member) != in_.locked_equipment.end())
        continue;
      const Sources* sources = items.find(member);
      if (sources != nullptr && (k.simple || usable(k, *sources)) && ++met >= group.needed) break;
    }
    if (met < group.needed) return false;
  }
  return true;
}

bool Solver::multi_step_met(const Challenge& c, const Seeded& items) const {
  const bool locks = !in_.locked_equipment.empty() && is_combat(combat_, c.skill);
  for (const Group<Sym>& group : c.items) {
    if (!group.known) continue;
    // `sources.update(...)` over the family: a source two members share is
    // read off the later one.
    bool any = false, all_multi = true;
    for (std::size_t i = 0; i < group.members.size() && all_multi; ++i) {
      const Sym member = group.members[i];
      if (locks && std::ranges::find(in_.locked_equipment, member) != in_.locked_equipment.end())
        continue;
      const Sources* sources = items.find(member);
      if (sources == nullptr) continue;
      for (const auto& [source, label] : *sources) {
        if (source == c.name) continue;
        any = true;
        if (tag(label) & kMulti) continue;
        bool overridden = false;
        for (std::size_t j = i + 1; j < group.members.size() && !overridden; ++j) {
          if (locks && std::ranges::find(in_.locked_equipment, group.members[j]) != in_.locked_equipment.end())
            continue;
          const Sources* later = items.find(group.members[j]);
          overridden = later != nullptr && later->contains(source);
        }
        if (!overridden) {
          all_multi = false;
          break;
        }
      }
    }
    if (any && all_multi) return false;
  }
  return true;
}

bool Solver::secondary(const Challenge& c, const Seeded& items) const {
  for (const Group<Sym>& group : c.secondary) {
    bool cleared = false;
    for (const Sym member : group.members) {
      const Sources* sources = items.find(member);
      if (sources == nullptr) continue;
      for (const auto& [_, label] : *sources) {
        const std::uint8_t bits = tag(label);
        if (label == kNoSym || (!group.plus && (bits & kFarming) && !farming_primary_)) continue;
        if (!(bits & kSecondary)) {
          cleared = true;
          break;
        }
      }
      if (cleared) break;
    }
    if (!cleared) return true;
  }
  return false;
}

Solver::Best Solver::best_boost(Sym skill, const Challenge& c, double level,
                                const Seeded& items) const {
  if (!boosting_ || c.no_boost) return {};
  return boosts::best(info_.boosts(skill), skill == construction_ && c.wants_saw, c.name, level, items,
                      in_.index);
}

bool Solver::primary_task(Sym skill, const Valid& valid, const Seeded& items) const {
  const Valid::Names* names = valid.find(skill);
  if (names == nullptr) return false;
  const Value* passive = in_.passive_skill.find(skill);
  const bool floored = passive != nullptr && passive->is_num() && passive->num() > 1;
  for (const auto& [id, _] : names->names) {
    const Challenge& c = *all_[id];
    if (!c.defined || !effective_primary_[id] || backlogged_[id]) continue;
    if (!c.level.is_num() || c.level.num() == 1) {
      if (!secondary(c, items)) return true;
      continue;
    }
    if (!floored) continue;
    const Best boost = best_boost(skill, c, c.level.num(), items);
    if (c.level.num() <= passive->num() + boost.best + boost.saw && !secondary(c, items)) return true;
  }
  return false;
}

bool Solver::primary_method(Sym skill, const Valid& valid, const Seeded& items,
                            const Seeded& objects, bool from_combat) const {
  if (!trainable_.contains(skill)) return true;
  if (skill == combat_skill_) {
    if (!from_combat)
      for (const Sym other : combat_)
        if (primary_method(other, valid, items, objects, true)) return true;
  } else if (skill == ranged_skill_) {
    if (ranged_ && !in_.index.monsters.empty()) return true;
  } else if (is_combat(combat_, skill) && skill != magic_ && skill != prayer_) {
    if (!in_.index.monsters.empty()) return true;
  } else {
    if (primary_task(skill, valid, items)) return true;
    if (skill == prayer_ && bones_) return true;
  }
  const Dict& manual = mapping(in_.manual_tasks, skill);
  if (manual.empty()) return false;
  if (skill == smithing_ && !smelting_ && !objects.contains(anvil_) && !objects.contains(rusted_))
    return false;
  for (const auto& [name, _] : manual) {
    const ChalId id = info_.find(skill, name);
    if (id == kNoChal || !all_[id]->defined || backlogged_[id] || !effective_primary_[id]) continue;
    if (!secondary(*all_[id], items)) return true;
  }
  return false;
}

void Solver::totals(const Valid& valid) {
  quest_points_ = 1;
  combat_points_ = kudos_ = 0;
  for (const Valid::Names& names : valid.categories)
    for (const auto& [id, _] : names.names) {
      const Challenge& c = *all_[id];
      if (!c.defined) continue;
      kudos_ += c.kudos;
      if (names.skill == quest_ && !backlogged_either_[id]) quest_points_ += c.quest_points;
      if (names.skill == diary_ && !backlogged_either_[id]) combat_points_ += c.combat_points;
    }
  quest_points_ = std::trunc(quest_points_);
  combat_points_ = std::trunc(combat_points_);
  kudos_ = std::trunc(kudos_);
  skill_total_ = 0;
  for (const auto& [skill, trainable] : trainable_) {
    if (skill == combat_skill_) continue;
    const Value* passive = in_.passive_skill.find(skill);
    if (skill == slayer_ && in_.slayer_locked_level) skill_total_ += *in_.slayer_locked_level;
    else if (trainable) skill_total_ += 99;
    else if (passive != nullptr && passive->truthy()) skill_total_ += std::max(1.0, passive->num());
    else skill_total_ += skill == hitpoints_ ? 10 : 1;
  }
  combat_reachable_ = false;
  for (const Sym skill : combat_) combat_reachable_ = combat_reachable_ || *trainable_.find(skill);
}

bool Solver::tasks_met(const Challenge& c, const Valid& now, const Valid& before) const {
  const auto done = [&](ChalId id) { return now.has[id] || before.has[id]; };
  for (const TaskNeed& need : c.tasks) {
    // A diary tier's reward does not wait for the tier below it.
    if (c.skill == diary_ && need.skill == diary_ && !c.has_reward_key) {
      const Challenge& other = *all_[need.task];
      if (other.defined && other.has_reward_key && (any_diary_ || other.combat_achievement)) continue;
    }
    if (!need.group.plus) {
      if (!done(need.task)) return false;
      continue;
    }
    if (!need.group.known) return false;
    long long found = 0;
    for (const ChalId member : need.group.members)
      if (done(member) && ++found >= need.group.needed) break;
    if (found < need.group.needed) return false;
  }
  return true;
}

bool Solver::dynamic_gates(const Candidate& k, const Valid& now, const Valid& before,
                           const Seeded& items, const Seeded& objects) const {
  const Challenge& c = *k.c;
  // Every gate has to pass and none moves anything, so the cheap ones go first.
  if (!tasks_met(c, now, before)) return false;
  for (std::uint32_t i = 0; i < k.deferred_count; ++i)
    if (std::ranges::none_of(deferred_[k.deferred_from + i]->members,
                             [&](Sym m) { return objects.contains(m); }))
      return false;
  if (clue_log_ && c.clue_reward_gate) {
    const Clue* clue = clues_counted_ && c.clue_reward_tier != kNoSym ? clue_.find(c.clue_reward_tier) : nullptr;
    if (clue == nullptr || clue->possible < clue_num_) return false;
  }
  for (const SkillNeed& need : c.skills) {
    const bool* trainable = trainable_.find(need.skill);
    if (trainable == nullptr || !*trainable) return false;
    if (need.level.is_num())
      if (const Value* cap = in_.max_skill.find(need.skill); cap != nullptr && need.level.num() > cap->num())
        return false;
  }
  if (const auto& need = c.quest_points_needed)
    if (quest_points_ <= 0 || (need->is_num() && quest_points_ < need->num())) return false;
  if (const auto& need = c.combat_points_needed)
    if (combat_points_ <= 0 || (need->is_num() && combat_points_ < need->num())) return false;
  if (c.kudos_needed.is_num() && c.kudos_needed.truthy() && kudos_ < c.kudos_needed.num()) return false;
  if (const auto& need = c.total_level_needed)
    if (need->is_num() && skill_total_ < need->num()) return false;
  if (c.combat_level_needed && !combat_reachable_) return false;
  if (!items_met(k, items)) return false;
  if (k.multi_guard && !multi_step_met(c, items)) return false;
  return !(c.name == forced_primary_ && c.skill == magic_ && !secondary_mta_ && secondary(c, items));
}

bool Solver::level_attainable(const Challenge& c, const Seeded& items) const {
  const bool* trainable = trainable_.find(c.skill);
  if (trainable == nullptr || *trainable) return true;
  if (!c.level.is_strict_num() || c.level.num() <= 1 || c.manual_valid_true) return true;
  const double level = c.level.num();
  if (const auto floor = floor_above_one(c.skill)) {
    const Best boost = best_boost(c.skill, c, level, items);
    if (level - (boost.best + boost.saw) <= *floor) return true;
  }
  double done = 0;
  for (std::size_t i = 0; i < info_.categories().size(); ++i)
    if (info_.categories()[i].name == c.skill) done = highest_completed_[i];
  return !(done <= 1 || done < level);
}

void Solver::inject(Valid& valid) const {
  for (const auto& [skill, entries] : in_.manual_tasks) {
    if (skill == bis_ || entries.as_dict() == nullptr) continue;
    for (const auto& [name, value] : *entries.dict)
      if (const ChalId id = info_.find(skill, name); id != kNoChal && all_[id]->defined)
        valid.set(valid.at(skill), id, value);
  }
  for (const auto& [skill, entries] : in_.forced_valid) {
    Valid::Names& names = valid.at(skill);
    if (entries.as_dict() == nullptr) continue;
    for (const auto& [name, value] : *entries.dict) {
      const ChalId id = info_.find(skill, name);
      if (id == kNoChal) throw std::logic_error("forced challenge is not defined: " + str(name));
      valid.set(names, id, value);
    }
  }
}

void Solver::drop_superseded(Valid& now, const Valid& before) const {
  for (Valid::Names& names : now.categories)
    now.drop_if(names, [&](const std::pair<ChalId, Value>& entry) {
      const Challenge& c = *all_[entry.first];
      if (!c.defined || c.backup_parent == kNoChal || c.manual_valid || manual_[entry.first]) return false;
      return now.has[c.backup_parent] || before.has[c.backup_parent] || backlogged_either_[c.backup_parent];
    });
  now.drop_empty();
}

void Solver::drop_outclassed(Valid& valid) const {
  Valid::Names* names = valid.find(extra_);
  const Category* extra = info_.category(extra_);
  if (names == nullptr || extra == nullptr) return;
  OMap<Value> incumbent;
  std::unordered_set<ChalId> gone;
  for (const ChalId id : extra->members) {
    if (!valid.has[id]) continue;
    const Challenge& c = *all_[id];
    if (c.set == kNoSym) continue;
    if (backlogged_either_[id]) {
      gone.insert(id);
      continue;
    }
    Value* held = incumbent.find(c.set);
    if (held == nullptr) {
      incumbent[c.set] = c.priority;
      continue;
    }
    const bool exempt = c.manual_valid || manual_[id];
    const bool lower = c.priority.is_strict_num() && held->is_strict_num() && c.priority.num() < held->num();
    if (exempt) continue;
    if (lower) *held = c.priority; else gone.insert(id);
  }
  if (gone.empty()) return;
  valid.drop_if(*names, [&](const auto& entry) { return gone.contains(entry.first); });
  valid.drop_empty();
}

void Solver::prune_untrainable(Valid& valid, const Seeded& items, const Seeded& objects) const {
  for (Valid::Names& names : valid.categories) {
    if (names.skill == bis_ || primary_method(names.skill, valid, items, objects)) continue;
    if (floor_above_one(names.skill)) continue;
    valid.drop_if(names, [](const auto& entry) {
      return !(entry.second.is_strict_num() && entry.second.num() == 1);
    });
  }
  valid.drop_empty();
}

void Solver::drop_unattainable(Valid& valid, const Seeded& items, const Seeded& objects) const {
  std::vector<Sym> skills;
  for (const Valid::Names& names : valid.categories)
    if (names.skill != bis_) skills.push_back(names.skill);
  std::ranges::sort(skills, {}, [](Sym s) { return str(s); });
  for (const Sym skill : skills) {
    std::size_t at = 0;
    while (at < info_.categories().size() && info_.categories()[at].name != skill) ++at;
    if (at == info_.categories().size() || primary_method(skill, valid, items, objects)) continue;
    const double done = highest_completed_[at];
    const auto floor = floor_above_one(skill);
    Valid::Names& names = *valid.find(skill);
    valid.drop_if(names, [&](const auto& entry) {
      const Challenge& c = *all_[entry.first];
      if (!c.defined || c.manual_valid_true || !c.level.is_strict_num() || c.level.num() <= 1) return false;
      const double level = c.level.num();
      if (floor) {
        const Best boost = best_boost(skill, c, level, items);
        if (level - (boost.best + boost.saw) <= *floor) return false;
      }
      return done <= 1 || done < level;
    });
  }
  valid.drop_empty();
}

void Solver::drop_subskills(Valid& valid, const Seeded& items, const Seeded& objects) const {
  // Deleting from these four categories cannot change whether a skill is
  // trainable, so each skill is asked about once.
  OMap<bool> trainable;
  for (const Sym category : {bis_, diary_, extra_, quest_}) {
    Valid::Names* names = valid.find(category);
    if (names == nullptr || info_.category(category) == nullptr) continue;
    valid.drop_if(*names, [&](const auto& entry) {
      const Challenge& c = *all_[entry.first];
      if (!c.defined || manual_[entry.first]) return false;
      for (const SkillNeed& need : c.skills) {
        if (!need.level.is_strict_num()) continue;
        const double level = need.level.num();
        const Value* cap = in_.max_skill.find(need.skill);
        if (cap != nullptr && cap->is_num() && level > cap->num()) return true;
        const bool* known = trainable.find(need.skill);
        const bool open = known != nullptr ? *known : primary_method(need.skill, valid, items, objects);
        if (known == nullptr) trainable[need.skill] = open;
        if (open) continue;
        const Best boost = best_boost(need.skill, c, level, items);
        const Value* floor = in_.passive_skill.find(need.skill);
        if (floor == nullptr || !floor->is_num() || floor->num() < level - (boost.best + boost.saw)) return true;
      }
      return false;
    });
  }
  valid.drop_empty();
}

void Solver::count_clues(const Valid& valid) {
  clues_counted_ = true;
  OMap<double> possible;
  if (const Valid::Names* names = valid.find(nonskill_))
    for (const auto& [id, _] : names->names)
      if (all_[id]->clue_tier != kNoSym) possible[all_[id]->clue_tier] += 1;
  for (auto& [tier, clue] : clue_) {
    const double* count = possible.find(tier);
    clue.possible = no_nonskill_ || clue.total == 0 ? kNan : (count == nullptr ? 0 : *count) / clue.total * 100;
  }
}

void Solver::seed_items(const Valid& valid, const std::vector<std::uint8_t>& deferred, Seeded& items) const {
  items.reset();
  const Dict& backlogged = mapping(in_.backlogged_sources, "items");
  const auto held = [&](Sym item) {
    const Value* found = backlogged.empty() ? nullptr : backlogged.find(item);
    return found != nullptr && found->is_true();
  };
  for (const Valid::Names& names : valid.categories) {
    const Category* category = info_.category(names.skill);
    if (category == nullptr) continue;
    for (const auto& [id, _] : names.names) {
      const Challenge& c = *all_[id];
      if (c.output == kNoSym) continue;
      const bool back = !deferred.empty() && deferred[id];
      if (back && !multi_step_) continue;
      if (!held(c.output)) items.writable(c.output)[c.name] = back ? category->multi_tag : category->primary_tag;
      if (c.output_table == nullptr || (!boss_ && c.output_is_boss)) continue;
      for (const auto& [item, _] : *c.output_table) {
        if (held(item)) continue;
        Sources& sources = items.writable(item);
        if (!sources.contains(c.name)) sources[c.name] = c.output_tag;
      }
    }
  }
  for (const Valid::Names& names : valid.categories) {
    const Category* category = info_.category(names.skill);
    if (category == nullptr) continue;
    for (const auto& [id, _] : names.names) {
      const Challenge& c = *all_[id];
      if (c.rewards.empty() || backlogged_either_[id]) continue;
      for (const Sym reward : c.rewards)
        if (!held(reward)) items.writable(reward)[c.name] = category->secondary_tag;
    }
  }
  for (const ItemUnlock& unlock : info_.item_unlocks()) {
    if (std::ranges::any_of(unlock.any_of, [&](ChalId id) { return valid.has[id]; })) continue;
    if (unlock.monster == kNoSym) {
      items.erase(unlock.item);
      continue;
    }
    const Sources* sources = items.find(unlock.item);
    if (sources == nullptr) continue;
    std::vector<Sym> gone;
    for (const auto& [source, _] : *sources)
      if (unlock_gates_source(unlock, source)) gone.push_back(source);
    if (gone.size() == sources->size()) {
      items.erase(unlock.item);
    } else if (!gone.empty()) {
      Sources& own = items.writable(unlock.item);
      for (const Sym source : gone) own.erase(source);
    }
  }
  if (skilling_pets_) {
    const Sym by_hand = intern("Manually Added*");
    for (const auto& [skill_name, pet] : kPets) {
      const Sym skill = intern(skill_name);
      if (!*trainable_.find(skill)) continue;
      const Valid::Names* names = valid.find(skill);
      if (names != nullptr && std::ranges::any_of(names->names, [&](const auto& entry) {
            return all_[entry.first]->defined && !all_[entry.first]->no_pet;
          }))
        items.writable(intern(pet))[by_hand] = intern(std::string("secondary-") + skill_name);
    }
  }
}

void Solver::seed_objects(const Valid& valid, Seeded& objects) const {
  objects.reset();
  for (const Valid::Names& names : valid.categories) {
    const Category* category = info_.category(names.skill);
    if (category == nullptr) continue;
    for (const auto& [id, _] : names.names) {
      const Challenge& c = *all_[id];
      if (c.output_object != kNoSym && !backlogged_either_[id])
        objects.writable(c.output_object)[c.name] = category->primary_tag;
    }
  }
}

Valid Solver::group(const Valid& valid, const Seeded& items) const {
  if (highest_level_) return valid;
  Valid out(all_.size());
  out.where = valid.where;
  std::vector<Sym> processing;
  for (const char* skill : kProcessingSkills) processing.push_back(intern(skill));
  for (const Valid::Names& names : valid.categories) {
    if (std::ranges::find(processing, names.skill) != processing.end()) continue;
    out.categories.push_back(names);
    for (const auto& [id, _] : names.names) out.has[id] = 1;
  }
  for (const Sym skill : processing) {
    const Valid::Names* names = valid.find(skill);
    if (names == nullptr || names->names.empty()) continue;
    // The easiest method for each ingredient; the first wins a tie.
    struct Winner { const std::pair<ChalId, Value>* entry; double level; };
    OMap<Winner> groups;
    Valid::Names winners{skill, {}};
    for (const auto& entry : names->names) {
      const Challenge& c = *all_[entry.first];
      if (!c.defined || c.no_item_refs) {
        out.set(winners, entry.first, entry.second);
        continue;
      }
      double level = kInf;
      if (c.level.is_num()) {
        const Best boost = best_boost(skill, c, c.level.num(), items);
        level = std::max(c.level.num() - (boost.best + boost.saw), 1.0);
      }
      for (const Sym ingredient : c.ingredients) {
        if (!items.contains(ingredient)) continue;
        Winner* held = groups.find(ingredient);
        if (held == nullptr) groups[ingredient] = {&entry, level};
        else if (level < held->level) *held = {&entry, level};
      }
    }
    for (const auto& [_, winner] : groups) out.set(winners, winner.entry->first, winner.entry->second);
    if (!winners.names.empty()) out.categories.push_back(std::move(winners));
  }
  return out;
}

ChallengeResult Solver::run() {
  const SeedBase item_base(in_.index.items), object_base(in_.index.objects);
  Seeded items(item_base), objects(object_base), reseeded(item_base), reseeded_objects(object_base);
  Valid valid(all_.size()), grouped(all_.size());
  std::vector<std::uint8_t> deferred(all_.size(), 0);
  bool pruning = false;
  for (int outer = 0; outer < in_.max_iterations; ++outer) {
    const std::vector<std::uint8_t> settled = valid.has;
    for (int inner = 0; inner < in_.max_iterations; ++inner) {
      for (auto& [skill, trainable] : trainable_) trainable = primary_method(skill, valid, items, objects);
      totals(valid);
      Valid next(all_.size());
      for (const Candidate& k : candidates_) {
        if (pruning && !level_attainable(*k.c, items)) continue;
        if (dynamic_gates(k, next, valid, items, objects)) next.set(next.at(k.c->skill), k.id, k.c->value);
      }
      inject(next);
      drop_superseded(next, valid);
      drop_outclassed(next);
      if (pruning) {
        prune_untrainable(next, items, objects);
        drop_subskills(next, items, objects);
      }
      count_clues(next);
      if (next.has == valid.has) break;
      valid = std::move(next);
      seed_items(valid, deferred, items);
      seed_objects(valid, objects);
    }
    prune_untrainable(valid, items, objects);
    drop_unattainable(valid, items, objects);
    drop_subskills(valid, items, objects);
    drop_outclassed(valid);
    grouped = group(valid, items);
    std::vector<std::uint8_t> lost(all_.size(), 0);
    for (std::size_t i = 0; i < lost.size(); ++i) lost[i] = valid.has[i] && !grouped.has[i];
    // Not to be skipped where neither has moved: a pet follows `trainable_`, which has.
    seed_items(valid, lost, reseeded);
    seed_objects(valid, reseeded_objects);
    if (valid.has == settled && lost == deferred && reseeded == items && reseeded_objects == objects) break;
    std::swap(items, reseeded);
    std::swap(objects, reseeded_objects);
    deferred = std::move(lost);
    pruning = true;
  }
  ChallengeResult out;
  const Seeded unbuilt(object_base);
  for (const char* skill : kSkills)
    out.primary[intern(skill)] = primary_method(intern(skill), grouped, items, unbuilt);
  out.slayer_trainable = primary_method(slayer_, grouped, items, objects);
  for (const Valid::Names& names : grouped.categories) {
    auto& table = out.valid[names.skill];
    table.reserve(names.names.size());
    for (const auto& [id, value] : names.names) table[all_[id]->name] = value;
  }
  out.available_items = items.materialise();
  out.available_objects = objects.materialise();
  return out;
}

}  // namespace

bool effective_primary(const Challenge& c, const Dict& rules) {
  bool primary = c.primary;
  for (const Sym category : c.categories)
    for (const char* name : {"Normal Farming", "Sulphurous Fertiliser", "Shortcut", "InsidePOH Primary"})
      if (str(category) == name) primary = c.primary && flag(rules, name);
  return primary;
}
bool is_processing_skill(Sym skill) {
  return std::ranges::any_of(kProcessingSkills, [&](const char* s) { return str(skill) == s; });
}
bool is_skill(Sym skill) {
  return std::ranges::any_of(kSkills, [&](const char* s) { return str(skill) == s; });
}

ChallengeResult calc_challenges(const ChunkInfo& info, const ChallengeInputs& in) {
  return Solver(info, in).run();
}

}  // namespace chunksim
