// What a drinkable boost takes off a level requirement.
//
// Port of `derive/boosts.py`. **Items are the caller's**: reachable items are
// `ChallengeResult::available_items`, never `SourceIndex::items`, which omits
// anything that has to be made. The table's `~monsters`-style suffixes are the
// exception, and read the index.
#pragma once
#include <algorithm>
#include <cmath>

#include "derive/sources.hpp"

namespace chunksim::boosts {

struct Best {
  double best = 0;
  double saw = 0;  // the crystal saw stacks, and only for a `Saw[+]` recipe
};

template <class Items>
bool available(const Boost& boost, const Items& items, const SourceIndex& index) {
  switch (boost.where) {
    case Boost::Where::Items: return items.contains(boost.name);
    case Boost::Where::SourceItems: return index.items.contains(boost.name);
    case Boost::Where::Objects: return index.objects.contains(boost.name);
    case Boost::Where::Monsters: return index.monsters.contains(boost.name);
    case Boost::Where::Npcs: return index.npcs.contains(boost.name);
    case Boost::Where::Shops: return index.shops.contains(boost.name);
    case Boost::Where::Nowhere: break;
  }
  return false;
}

inline double worth(const Boost& boost, double level) {
  if (!boost.percentage) return boost.flat;
  const double full = std::floor(level * boost.percent / 100 + boost.flat);
  return std::floor((level - full) * boost.percent / 100 + boost.flat);
}

template <class Items>
Best best(const BoostTable* table, bool saw_helps, Sym name, double level, const Items& items,
          const SourceIndex& index) {
  Best out;
  if (table == nullptr) return out;
  const std::vector<Sym>* bans = table->bans.empty() ? nullptr : table->bans.find(name);
  for (const Boost& boost : table->boosts) {
    const double possible = worth(boost, level);
    if (!boost.crystal_saw && (!boost.usable || possible <= out.best)) continue;
    if (!available(boost, items, index)) continue;
    if (bans != nullptr && std::ranges::find(*bans, boost.raw) != bans->end()) continue;
    if (boost.crystal_saw) {
      if (saw_helps) out.saw = 3;
      continue;
    }
    out.best = std::trunc(possible);
  }
  return out;
}

// Everything a boost question needs besides the challenge.
struct Context {
  const ChunkInfo& info;
  const Dict& rules;
  const SourceTable& items;
  const SourceIndex& index;
};

Best best_boost(const Context& in, Sym skill, const Challenge* challenge, double level);
// The level a player actually has to hold: never below 1.
double real_level(const Context& in, Sym skill, const Challenge& challenge, double level);
// The same as a ledger records it: the floor is the whole number `1`, anything above it a float.
Value recorded_level(const Context& in, Sym skill, const Challenge& challenge, double level);
// The level a finished challenge proves, which upstream clamps differently.
double completed_ceiling(const Context& in, Sym skill, const Challenge& challenge, double level);
// The best boost in a fight, where no challenge is there to ban one.
double combat_boost(const ChunkInfo& info, Sym skill, double level, const SourceTable& items,
                    const SourceIndex& index);

}  // namespace chunksim::boosts
