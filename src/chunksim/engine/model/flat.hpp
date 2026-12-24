// A hash map in two flat arrays, for the lookups a walk makes by the million.
//
// `std::unordered_map` allocates a node per entry and chases a pointer per
// probe, which was a sixth of pricing a world - and freeing those nodes was
// most of the cost of throwing one away. Entries here sit in a vector in the
// order they were added and a second array of slots finds them, as in `OMap`,
// which is this for a `Sym` key alone.
//
// **A pointer into one is good until the next insertion**, unlike a node
// map's. There is no erase, because nothing that wants this forgets anything.
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace chunksim {

template <class K, class V, class Hash>
class FlatMap {
 public:
  std::size_t size() const { return entries_.size(); }
  const V* find(const K& key) const {
    if (slots_.empty()) return nullptr;
    const std::uint32_t slot = slots_[probe(key, Hash{}(key))];
    return slot == 0 ? nullptr : &entries_[slot - 1].second;
  }
  // The value held for `key`, and whether this call is what put it there.
  std::pair<V*, bool> try_emplace(const K& key, V value) {
    if ((entries_.size() + 1) * 2 > slots_.size()) grow();
    std::uint32_t& slot = slots_[probe(key, Hash{}(key))];
    if (slot != 0) return {&entries_[slot - 1].second, false};
    entries_.emplace_back(key, std::move(value));
    slot = static_cast<std::uint32_t>(entries_.size());
    return {&entries_.back().second, true};
  }

 private:
  // The slot holding `key`, or the empty one it would go in.
  std::size_t probe(const K& key, std::size_t hash) const {
    const std::size_t mask = slots_.size() - 1;
    std::size_t at = hash & mask;
    while (slots_[at] != 0 && !(entries_[slots_[at] - 1].first == key)) at = (at + 1) & mask;
    return at;
  }
  void grow() {
    slots_.assign(slots_.empty() ? 64 : slots_.size() * 2, 0);
    for (std::uint32_t i = 0; i < entries_.size(); ++i) {
      const std::size_t at = probe(entries_[i].first, Hash{}(entries_[i].first));
      slots_[at] = i + 1;
    }
  }

  std::vector<std::pair<K, V>> entries_;
  std::vector<std::uint32_t> slots_;  // entry + 1; 0 is empty
};

// Mixes an id or a packed pair of them, so that neighbours land apart.
struct MixHash {
  std::size_t operator()(std::uint64_t key) const {
    key *= 0x9E3779B97F4A7C15ull;
    return static_cast<std::size_t>(key ^ key >> 32);
  }
};

}  // namespace chunksim
