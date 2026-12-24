// The export and every map branch as typed values over interned strings.
//
// **Names are interned once and compared as integers.** The Python this
// replaces spent its time hashing strings and asking `isinstance`; here a name
// is a `Sym` and a type is a tag.
//
// **A `Sym` is an identity, never an ordering.** Ids are handed out in
// first-seen order, which depends on which thread got there first, so nothing
// may sort by one. Sort by `str(sym)`. The interner is the engine's only
// global, and that rule is what keeps `--jobs` from ever changing an answer.
//
// **Insertion order is part of the data.** Python dicts preserve it, and
// several passes break ties by "first one wins", so `Dict` and `OMap` do too.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chunksim {

using Sym = std::uint32_t;
inline constexpr Sym kNoSym = 0xffffffffu;

Sym intern(std::string_view text);
// The symbol if this text has ever been interned, else `kNoSym`.
Sym find_sym(std::string_view text);
const std::string& str(Sym sym);

// Insertion-ordered map keyed by `Sym`. Linear while small, hashed after.
template <class V>
class OMap {
 public:
  using Entry = std::pair<Sym, V>;

  std::size_t size() const { return entries_.size(); }
  bool empty() const { return entries_.empty(); }
  auto begin() const { return entries_.begin(); }
  auto end() const { return entries_.end(); }
  auto begin() { return entries_.begin(); }
  auto end() { return entries_.end(); }
  void reserve(std::size_t n) { entries_.reserve(n); }
  // Empty, with the room it had.
  void clear() {
    entries_.clear();
    index_.clear();
  }

  const V* find(Sym key) const {
    const auto at = locate(key);
    return at < 0 ? nullptr : &entries_[static_cast<std::size_t>(at)].second;
  }
  V* find(Sym key) {
    const auto at = locate(key);
    return at < 0 ? nullptr : &entries_[static_cast<std::size_t>(at)].second;
  }
  bool contains(Sym key) const { return locate(key) >= 0; }

  // `d.setdefault(key, V())`.
  V& operator[](Sym key) {
    const auto at = locate(key);
    if (at >= 0) return entries_[static_cast<std::size_t>(at)].second;
    entries_.emplace_back(key, V{});
    if (!index_.empty() && entries_.size() * 2 <= index_.size()) {
      place(static_cast<std::uint32_t>(entries_.size() - 1));
    } else if (entries_.size() > kLinear) {
      rebuild();
    }
    return entries_.back().second;
  }

  bool erase(Sym key) {
    const auto at = locate(key);
    if (at < 0) return false;
    entries_.erase(entries_.begin() + at);
    if (entries_.size() > kLinear) rebuild(); else index_.clear();
    return true;
  }

 private:
  static constexpr std::size_t kLinear = 12;

  static std::size_t mix(Sym key) { return key * 0x9E3779B1u; }

  std::ptrdiff_t locate(Sym key) const {
    if (index_.empty()) {
      for (std::size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].first == key) return static_cast<std::ptrdiff_t>(i);
      return -1;
    }
    const std::size_t mask = index_.size() - 1;
    for (std::size_t at = (mix(key) >> 7) & mask;; at = (at + 1) & mask) {
      const std::uint32_t slot = index_[at];
      if (slot == 0) return -1;
      if (entries_[slot - 1].first == key) return static_cast<std::ptrdiff_t>(slot - 1);
    }
  }
  void place(std::uint32_t entry) {
    const std::size_t mask = index_.size() - 1;
    std::size_t at = (mix(entries_[entry].first) >> 7) & mask;
    while (index_[at] != 0) at = (at + 1) & mask;
    index_[at] = entry + 1;
  }
  void rebuild() {
    std::size_t want = 32;
    while (want < entries_.size() * 4) want *= 2;
    index_.assign(want, 0);
    for (std::uint32_t i = 0; i < entries_.size(); ++i) place(i);
  }

  std::vector<Entry> entries_;
  std::vector<std::uint32_t> index_;  // entry + 1; 0 is empty
};

struct Value;
using Dict = OMap<Value>;
using List = std::vector<Value>;

struct Value {
  enum class Type : std::uint8_t { Null, Bool, Int, Float, Str, List, Dict };
  Type type = Type::Null;
  union {
    bool b;
    std::int64_t i = 0;
    double f;
    Sym s;
    const chunksim::List* list;
    const chunksim::Dict* dict;
  };

  static Value boolean(bool v) { Value o; o.type = Type::Bool; o.b = v; return o; }
  static Value integer(std::int64_t v) { Value o; o.type = Type::Int; o.i = v; return o; }
  static Value real(double v) { Value o; o.type = Type::Float; o.f = v; return o; }
  static Value string(Sym v) { Value o; o.type = Type::Str; o.s = v; return o; }
  static Value of(const chunksim::List* v) { Value o; o.type = Type::List; o.list = v; return o; }
  static Value of(const chunksim::Dict* v) { Value o; o.type = Type::Dict; o.dict = v; return o; }

  bool is_str() const { return type == Type::Str; }
  bool is_bool() const { return type == Type::Bool; }
  // `value is True`
  bool is_true() const { return type == Type::Bool && b; }
  // `isinstance(value, (int, float))` - which a Python `bool` satisfies.
  bool is_num() const { return type == Type::Int || type == Type::Float || type == Type::Bool; }
  // The same with `and not isinstance(value, bool)`.
  bool is_strict_num() const { return type == Type::Int || type == Type::Float; }
  double num() const {
    return type == Type::Int ? static_cast<double>(i) : type == Type::Float ? f : b ? 1.0 : 0.0;
  }
  const chunksim::Dict* as_dict() const { return type == Type::Dict ? dict : nullptr; }
  const chunksim::List* as_list() const { return type == Type::List ? list : nullptr; }
  bool truthy() const;
};

// Python `==` on scalars: `1 == True == 1.0`, and a string equals only itself.
bool scalar_equal(const Value& a, const Value& b);

// Python `==` on anything: containers by content, dicts whatever their order.
bool deep_equal(const Value& a, const Value& b);
bool deep_equal(const Dict& a, const Dict& b);

// Owns the containers that `Value`s point into.
class Arena {
 public:
  Dict* dict() { return &dicts_.emplace_back(); }
  List* list() { return &lists_.emplace_back(); }

 private:
  std::deque<Dict> dicts_;
  std::deque<List> lists_;
};

// The value again, owned by another arena.
Value deep_copy(const Value& value, Arena& arena);

extern const Dict kEmptyDict;

// `dict[str, dict[str, value]]` by value: valid tasks by skill, sections by chunk.
using Nested = OMap<Dict>;
// `table.get(key, {})`
const Dict& sub(const Nested& table, Sym key);
// `{key: {**first.get(key, {}), **second.get(key, {})}}` over both sets of keys.
Nested merge_nested(const Nested& first, const Nested& second);
Nested to_nested(const Dict& table);

// `summary._mapping`: the nested dict at `key`, or an empty one.
const Dict& mapping(const Dict& node, std::string_view key);
const Dict& mapping(const Dict& node, Sym key);
const Value* get(const Dict& node, std::string_view key);
// `node.get(key) is True`
bool flag(const Dict& node, std::string_view key);

}  // namespace chunksim
