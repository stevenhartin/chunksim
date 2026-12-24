#include "model/value.hpp"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <unordered_map>

namespace chunksim {
namespace {

// Append-only and chunked, so `str()` needs no lock: a block never moves once
// published, and a caller can only hold a `Sym` that has already been written.
class Interner {
 public:
  Sym intern(std::string_view text) {
    {
      std::shared_lock lock(mutex_);
      if (const auto it = ids_.find(text); it != ids_.end()) return it->second;
    }
    std::unique_lock lock(mutex_);
    if (const auto it = ids_.find(text); it != ids_.end()) return it->second;
    const std::size_t block = count_ >> kBits;
    if (block >= blocks_.size()) throw std::length_error("chunksim: too many distinct strings");
    if (blocks_[block].load(std::memory_order_relaxed) == nullptr) {
      owned_.push_back(std::make_unique<std::string[]>(kBlock));
      blocks_[block].store(owned_.back().get(), std::memory_order_release);
    }
    std::string& slot = blocks_[block].load(std::memory_order_relaxed)[count_ & (kBlock - 1)];
    slot.assign(text);
    const Sym id = count_++;
    ids_.emplace(std::string_view(slot), id);
    return id;
  }
  Sym find(std::string_view text) {
    std::shared_lock lock(mutex_);
    const auto it = ids_.find(text);
    return it == ids_.end() ? kNoSym : it->second;
  }
  const std::string& at(Sym id) const {
    return blocks_[id >> kBits].load(std::memory_order_acquire)[id & (kBlock - 1)];
  }

 private:
  static constexpr unsigned kBits = 14;
  static constexpr std::size_t kBlock = std::size_t{1} << kBits;
  std::shared_mutex mutex_;
  std::unordered_map<std::string_view, Sym> ids_;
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
