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
