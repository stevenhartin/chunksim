// Results as bytes, and back: what `cache/derived/` holds.
//
// Each struct names its fields once, in `fields`, and both directions walk that
// one list - so a field cannot be written and not read. Interned names go in as
// text the first time and by number after, since a `Sym` means nothing outside
// the process that made it. **Changing a list below changes the format: bump
// `derived_cache::kFormat`.**
//
// Reading checks every length against what is left, so a truncated file is a
// `Malformed` and never a crash.
#pragma once
#include <bit>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "costing/inputs.hpp"
#include "derive/pipeline.hpp"

namespace chunksim::archive {

struct Malformed : std::runtime_error {
  using std::runtime_error::runtime_error;
};

class Writer {
 public:
  static constexpr bool kReads = false;
  std::string bytes;

  void number(std::uint64_t value) {
    for (; value >= 0x80; value >>= 7) bytes += static_cast<char>(value | 0x80);
    bytes += static_cast<char>(value);
  }
  void raw(const void* data, std::size_t size) { bytes.append(static_cast<const char*>(data), size); }
  void text(const std::string& value) {
    number(value.size());
    bytes += value;
  }
  void sym(Sym value) {
    if (value == kNoSym) return number(0);
    const auto [at, fresh] = seen_.try_emplace(value, seen_.size() + 1);
    number(at->second);
    if (fresh) text(str(value));
  }

 private:
  std::unordered_map<Sym, std::size_t> seen_;
};

class Reader {
 public:
  static constexpr bool kReads = true;
  Reader(std::string_view bytes, Arena& arena) : arena(arena), left_(bytes) {}
  Arena& arena;

  std::uint64_t number() {
    std::uint64_t value = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      const auto byte = static_cast<unsigned char>(take(1)[0]);
      value |= std::uint64_t{byte & 0x7Fu} << shift;
      if (byte < 0x80) return value;
    }
    throw Malformed("a number ran on");
  }
  // How many entries follow; each is at least a byte, so more than that is a lie.
  std::size_t count() {
    const std::uint64_t value = number();
    if (value > left_.size()) throw Malformed("a length past the end");
    return static_cast<std::size_t>(value);
  }
  std::string_view take(std::size_t size) {
    if (size > left_.size()) throw Malformed("cut short");
    const std::string_view out = left_.substr(0, size);
    left_.remove_prefix(size);
    return out;
  }
  Sym sym() {
    const std::uint64_t at = number();
    if (at == 0) return kNoSym;
    if (at == seen_.size() + 1) seen_.push_back(intern(take(count())));
    if (at > seen_.size()) throw Malformed("a name nobody wrote");
    return seen_[at - 1];
  }
  bool done() const { return left_.empty(); }

 private:
  std::string_view left_;
  std::vector<Sym> seen_;
};

// --- the plain parts ---

template <class A>
void io(A& a, std::uint64_t& v) {
  if constexpr (A::kReads) v = a.number();
  else a.number(v);
}
template <class A>
void io(A& a, std::int64_t& v) {
  auto folded = static_cast<std::uint64_t>(v) << 1 ^ static_cast<std::uint64_t>(v >> 63);
  io(a, folded);
  if constexpr (A::kReads) v = static_cast<std::int64_t>(folded >> 1) ^ -static_cast<std::int64_t>(folded & 1);
}
template <class A>
void io(A& a, int& v) {
  std::int64_t wide = v;
  io(a, wide);
  if constexpr (A::kReads) v = static_cast<int>(wide);
}
template <class A>
void io(A& a, bool& v) {
  std::uint64_t wide = v;
  io(a, wide);
  if constexpr (A::kReads) v = wide != 0;
}
template <class A>
void io(A& a, double& v) {
  if constexpr (A::kReads) std::memcpy(&v, a.take(sizeof v).data(), sizeof v);
  else a.raw(&v, sizeof v);
}
template <class A>
void io(A& a, std::string& v) {
  if constexpr (A::kReads) v = a.take(a.count());
  else a.text(v);
}
template <class A>
void io(A& a, Sym& v) {
  if constexpr (A::kReads) v = a.sym();
  else a.sym(v);
}
template <class A>
void io(A& a, Value& v);
template <class A, class T, class U>
void io(A& a, std::pair<T, U>& v);
template <class A, class T>
void io(A& a, std::optional<T>& v);
template <class A, class T>
void io(A& a, std::vector<T>& v);
template <class A>
void io(A& a, std::unordered_set<Sym>& v);
template <class A, class V>
void io(A& a, OMap<V>& v);

// --- the results themselves ---

template <class A> void fields(A& a, SourceIndex& v) {
  a(v.items, v.objects, v.monsters, v.npcs, v.shops, v.drop_rates, v.drop_quantities);
}
template <class A> void fields(A& a, ChallengeResult& v) {
  a(v.valid, v.available_items, v.available_objects, v.primary, v.slayer_trainable);
}
template <class A> void fields(A& a, BisResult& v) {
  a(v.picks, v.tasks, v.completed, v.active, v.outdated, v.slots, v.current_chunk);
}
template <class A> void fields(A& a, SkillTasks& v) { a(v.active, v.obsolete, v.completed, v.primary); }
template <class A> void fields(A& a, TaskGroup& v) { a(v.name, v.active, v.completed); }
template <class A> void fields(A& a, CategoryTasks& v) {
  a(v.category, v.groups, v.active_total, v.completed_total, v.current_chunk);
}
template <class A> void fields(A& a, Derived& v) {
  a(v.reachable, v.expanded, v.index, v.challenges, v.bis, v.tasks, v.other, v.injected);
}

template <class A> void fields(A& a, costing::Rate& v) { a(v.value, v.source, v.match); }
template <class A> void fields(A& a, costing::ComputedMethod& v) { a(v.method, v.xp_per_hour, v.level, v.match, v.knob); }
template <class A> void fields(A& a, costing::QuestRate& v) { a(v.hours, v.length, v.difficulty, v.source); }
template <class A> void fields(A& a, costing::SlayerTask& v) {
  a(v.mean_count, v.xp_per_kill, v.kills_per_hour, v.source, v.extended_count, v.extended);
}
template <class A> void fields(A& a, costing::Superior& v) { a(v.name, v.base, v.spawn_rate); }
template <class A> void fields(A& a, costing::MaterialCost& v) { a(v.experience, v.items, v.kind, v.ticks); }
template <class A> void fields(A& a, costing::ShopPrice& v) { a(v.price, v.currency, v.stock, v.restock_seconds); }
template <class A> void fields(A& a, costing::MonsterStats& v) { a(v.name, v.hitpoints, v.experience_bonus, v.combat_level); }
template <class A> void fields(A& a, costing::AttackSpell& v) { a(v.name, v.level, v.experience, v.spellbook); }
template <class A> void fields(A& a, costing::Bone& v) { a(v.name, v.experience, v.level); }
template <class A> void fields(A& a, costing::Altar& v) { a(v.name, v.base, v.lit); }
template <class A> void fields(A& a, costing::Crop& v) {
  a(v.name, v.patch, v.level, v.experience, v.plant_experience, v.seed, v.seeds_per_patch);
}
template <class A> void fields(A& a, costing::Pickpocket& v) { a(v.level, v.experience, v.low, v.high); }
template <class A> void fields(A& a, costing::Heuristics& v) {
  a(v.quests, v.monsters, v.superiors, v.training, v.pinned, v.slayer, v.wait_hours, v.rarities, v.master_points,
    v.master_skip_costs, v.boss_monsters, v.slayer_monsters, v.monster_stats, v.spells, v.spell_costs, v.combat,
    v.computed, v.material_seconds_per_xp, v.bones, v.altars, v.crops, v.farming_schedule, v.shop_prices,
    v.action_seconds, v.run_seconds, v.harvest_yield, v.material_xp_per_xp, v.gotr, v.burning, v.pickpockets,
    v.conversion_fees, v.currency_per_hour, v.combat_damage, v.unroutable, v.refused);
}
template <class A> void fields(A& a, costing::dps_bridge::Coverage& v) {
  a(v.monsters, v.offered, v.slayer_tasks, v.styles, v.pinned);
}

// `a(...)` inside `fields`: every argument in order.
template <class A>
struct Each {
  A& to;
  template <class... T>
  void operator()(T&... parts) { (io(to, parts), ...); }
};
template <class A, class T>
void io(A& a, T& v) {
  Each<A> each{a};
  fields(each, v);
}

template <class A, class T, class U>
void io(A& a, std::pair<T, U>& v) {
  io(a, v.first);
  io(a, v.second);
}
template <class A, class T>
void io(A& a, std::optional<T>& v) {
  bool held = v.has_value();
  io(a, held);
  if constexpr (A::kReads) v = held ? std::optional<T>(T{}) : std::nullopt;
  if (held) io(a, *v);
}
template <class A, class T>
void io(A& a, std::vector<T>& v) {
  if constexpr (A::kReads) v.resize(a.count());
  else a.number(v.size());
  for (T& entry : v) io(a, entry);
}
template <class A>
void io(A& a, std::unordered_set<Sym>& v) {
  std::vector<Sym> names;
  if constexpr (!A::kReads) names.assign(v.begin(), v.end());
  io(a, names);
  if constexpr (A::kReads) v = {names.begin(), names.end()};
}
template <class A, class V>
void io(A& a, OMap<V>& v) {
  if constexpr (A::kReads) {
    const std::size_t size = a.count();
    v = {};
    v.reserve(size);
    for (std::size_t i = 0; i < size; ++i) io(a, v[a.sym()]);
  } else {
    a.number(v.size());
    for (auto& [key, value] : v) {
      a.sym(key);
      io(a, value);
    }
  }
}
template <class A>
void io(A& a, Value& v) {
  auto type = static_cast<std::uint64_t>(v.type);
  io(a, type);
  if constexpr (A::kReads) {
    if (type > static_cast<std::uint64_t>(Value::Type::Dict)) throw Malformed("a value of no known type");
    v.type = static_cast<Value::Type>(type);
  }
  switch (v.type) {
    case Value::Type::Null: return;
    case Value::Type::Bool: return io(a, v.b);
    case Value::Type::Int: return io(a, v.i);
    case Value::Type::Float: return io(a, v.f);
    case Value::Type::Str: return io(a, v.s);
    case Value::Type::List:
      if constexpr (A::kReads) {
        List* made = a.arena.list();
        io(a, *made);
        v.list = made;
      } else {
        io(a, const_cast<List&>(*v.list));
      }
      return;
    case Value::Type::Dict:
      if constexpr (A::kReads) {
        Dict* made = a.arena.dict();
        io(a, *made);
        v.dict = made;
      } else {
        io(a, const_cast<Dict&>(*v.dict));
      }
  }
}

template <class T>
std::string pack(const T& value) {
  Writer out;
  io(out, const_cast<T&>(value));  // a writer changes nothing
  return std::move(out.bytes);
}

}  // namespace chunksim::archive
