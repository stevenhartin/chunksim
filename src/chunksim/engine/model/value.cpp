#include "model/value.hpp"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace chunksim {
namespace {

// Append-only and chunked, so `str()` needs no lock: a block never moves once
// published, and a caller can only hold a `Sym` that has already been written.
//
// **Finding a name takes no lock either**, because nearly every call finds one:
// a reader-writer lock is still one counter every thread writes to, and passing
// it round sixteen of them was a seventh of a batch. A slot holds half the hash
// beside the id and is written last, so whoever sees one sees its text. A table
// that fills up is replaced rather than moved, and the old ones are kept for
// whoever is still reading them; a reader missing a name that is only in the
// new one asks again under the lock.
class Interner {
 public:
  Interner() { publish(std::size_t{1} << 15); }
  Sym intern(std::string_view text) {
    const std::uint64_t hash = hash_of(text);
    if (const Sym found = look(*table_.load(std::memory_order_acquire), text, hash); found != kNoSym) return found;
    const std::scoped_lock lock(mutex_);
    Table* table = table_.load(std::memory_order_relaxed);
    if (const Sym found = look(*table, text, hash); found != kNoSym) return found;
    const std::size_t block = count_ >> kBits;
    if (block >= blocks_.size()) throw std::length_error("chunksim: too many distinct strings");
    if (blocks_[block].load(std::memory_order_relaxed) == nullptr) {
      owned_.push_back(std::make_unique<std::string[]>(kBlock));
      blocks_[block].store(owned_.back().get(), std::memory_order_release);
    }
    blocks_[block].load(std::memory_order_relaxed)[count_ & (kBlock - 1)].assign(text);
    const Sym id = count_++;
    if (std::size_t{count_} * 2 > table->mask + 1) publish((table->mask + 1) * 2);
    else place(*table, id, hash);
    return id;
  }
  Sym find(std::string_view text) {
    const std::uint64_t hash = hash_of(text);
    Table* table = table_.load(std::memory_order_acquire);
    if (const Sym found = look(*table, text, hash); found != kNoSym) return found;
    // The table can only have been replaced; a name is never taken out of one.
    Table* now = table_.load(std::memory_order_acquire);
    return now == table ? kNoSym : look(*now, text, hash);
  }
  const std::string& at(Sym id) const {
    return blocks_[id >> kBits].load(std::memory_order_acquire)[id & (kBlock - 1)];
  }

 private:
  struct Table {
    explicit Table(std::size_t size) : mask(size - 1), slots(std::make_unique<std::atomic<std::uint64_t>[]>(size)) {}
    std::size_t mask;
    std::unique_ptr<std::atomic<std::uint64_t>[]> slots;  // half the hash, then the id + 1; 0 is empty
  };
  static std::uint64_t hash_of(std::string_view text) {
    return std::hash<std::string_view>{}(text) * 0x9E3779B97F4A7C15ull;
  }
  Sym look(const Table& table, std::string_view text, std::uint64_t hash) const {
    for (std::size_t slot = (hash >> 20) & table.mask;; slot = (slot + 1) & table.mask) {
      const std::uint64_t held = table.slots[slot].load(std::memory_order_acquire);
      if (held == 0) return kNoSym;
      if (held >> 32 != hash >> 32) continue;
      const Sym id = static_cast<Sym>(held) - 1;
      if (at(id) == text) return id;
    }
  }
  static void place(Table& table, Sym id, std::uint64_t hash) {
    std::size_t slot = (hash >> 20) & table.mask;
    while (table.slots[slot].load(std::memory_order_relaxed) != 0) slot = (slot + 1) & table.mask;
    table.slots[slot].store((hash >> 32) << 32 | (std::uint64_t{id} + 1), std::memory_order_release);
  }
  void publish(std::size_t size) {
    tables_.push_back(std::make_unique<Table>(size));
    for (Sym id = 0; id < count_; ++id) place(*tables_.back(), id, hash_of(at(id)));
    table_.store(tables_.back().get(), std::memory_order_release);
  }

  static constexpr unsigned kBits = 14;
  static constexpr std::size_t kBlock = std::size_t{1} << kBits;
  std::mutex mutex_;
  std::atomic<Table*> table_ = nullptr;
  std::vector<std::unique_ptr<Table>> tables_;
  std::array<std::atomic<std::string*>, 8192> blocks_{};
  std::vector<std::unique_ptr<std::string[]>> owned_;
  Sym count_ = 0;
};

Interner& interner() {
  static Interner instance;
  return instance;
}

}  // namespace

const Dict kEmptyDict{};

Sym intern(std::string_view text) { return interner().intern(text); }
Sym find_sym(std::string_view text) { return interner().find(text); }
const std::string& str(Sym sym) { return interner().at(sym); }

bool Value::truthy() const {
  switch (type) {
    case Type::Null: return false;
    case Type::Bool: return b;
    case Type::Int: return i != 0;
    case Type::Float: return f != 0;
    case Type::Str: return !str(s).empty();
    case Type::List: return !list->empty();
    case Type::Dict: return !dict->empty();
  }
  return false;
}

bool scalar_equal(const Value& a, const Value& b) {
  if (a.is_num() && b.is_num()) {
    if (a.type == Value::Type::Int && b.type == Value::Type::Int) return a.i == b.i;
    return a.num() == b.num();
  }
  if (a.type != b.type) return false;
  switch (a.type) {
    case Value::Type::Null: return true;
    case Value::Type::Str: return a.s == b.s;
    case Value::Type::List: return a.list == b.list;
    case Value::Type::Dict: return a.dict == b.dict;
    default: return false;
  }
}

bool deep_equal(const Dict& a, const Dict& b) {
  if (&a == &b) return true;
  if (a.size() != b.size()) return false;
  for (const auto& [key, value] : a) {
    const Value* other = b.find(key);
    if (other == nullptr || !deep_equal(value, *other)) return false;
  }
  return true;
}
bool deep_equal(const Value& a, const Value& b) {
  if (a.as_dict() != nullptr && b.as_dict() != nullptr) return deep_equal(*a.dict, *b.dict);
  if (a.as_list() != nullptr && b.as_list() != nullptr) {
    if (a.list->size() != b.list->size()) return false;
    for (std::size_t i = 0; i < a.list->size(); ++i)
      if (!deep_equal((*a.list)[i], (*b.list)[i])) return false;
    return true;
  }
  return scalar_equal(a, b);
}

Value deep_copy(const Value& value, Arena& arena) {
  if (value.as_dict() != nullptr) {
    Dict* out = arena.dict();
    for (const auto& [key, item] : *value.dict) (*out)[key] = deep_copy(item, arena);
    return Value::of(out);
  }
  if (value.as_list() != nullptr) {
    List* out = arena.list();
    for (const Value& item : *value.list) out->push_back(deep_copy(item, arena));
    return Value::of(out);
  }
  return value;
}

const Dict& sub(const Nested& table, Sym key) {
  const Dict* found = table.find(key);
  return found == nullptr ? kEmptyDict : *found;
}
Nested merge_nested(const Nested& first, const Nested& second) {
  Nested out = first;
  for (const auto& [key, entries] : second) {
    Dict& held = out[key];
    for (const auto& [name, value] : entries) held[name] = value;
  }
  return out;
}
Nested to_nested(const Dict& table) {
  Nested out;
  for (const auto& [key, entries] : table)
    if (entries.as_dict() != nullptr) out[key] = *entries.dict;
  return out;
}

const Value* get(const Dict& node, std::string_view key) {
  const Sym sym = find_sym(key);
  return sym == kNoSym ? nullptr : node.find(sym);
}
const Dict& mapping(const Dict& node, Sym key) {
  const Value* found = node.find(key);
  return found != nullptr && found->as_dict() != nullptr ? *found->dict : kEmptyDict;
}
const Dict& mapping(const Dict& node, std::string_view key) {
  const Value* found = get(node, key);
  return found != nullptr && found->as_dict() != nullptr ? *found->dict : kEmptyDict;
}
bool flag(const Dict& node, std::string_view key) {
  const Value* found = get(node, key);
  return found != nullptr && found->is_true();
}

}  // namespace chunksim
