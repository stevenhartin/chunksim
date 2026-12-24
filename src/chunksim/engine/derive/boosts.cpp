#include "derive/boosts.hpp"

namespace chunksim::boosts {

Best best_boost(const Context& in, Sym skill, const Challenge* challenge, double level) {
  if (!flag(in.rules, "Boosting") || (challenge != nullptr && challenge->no_boost)) return {};
  const bool saw = challenge != nullptr && challenge->wants_saw && str(skill) == "Construction";
  return best(in.info.boosts(skill), saw, challenge == nullptr ? intern("") : challenge->name, level,
              in.items, in.index);
}

double real_level(const Context& in, Sym skill, const Challenge& challenge, double level) {
  const Best boost = best_boost(in, skill, &challenge, level);
  return std::max(level - (boost.best + boost.saw), 1.0);
}

Value recorded_level(const Context& in, Sym skill, const Challenge& challenge, double level) {
  const Best boost = best_boost(in, skill, &challenge, level);
  const double reached = level - (boost.best + boost.saw);
  return reached < 1 ? Value::integer(1) : Value::real(reached);
}

double completed_ceiling(const Context& in, Sym skill, const Challenge& challenge, double level) {
  Best boost = best_boost(in, skill, &challenge, level);
  if (level - (boost.best + boost.saw) < 1) boost.best = std::trunc(level) - 1;
  return level - (boost.best + boost.saw);
}

double combat_boost(const ChunkInfo& info, Sym skill, double level, const SourceTable& items,
                    const SourceIndex& index) {
  const BoostTable* table = info.boosts(skill);
  double out = 0;
  if (table == nullptr) return out;
  for (const Boost& boost : table->boosts) {
    if (boost.crystal_saw || !boost.usable) continue;
    const double possible = worth(boost, level);
    if (possible > out && available(boost, items, index)) out = std::trunc(possible);
  }
  return out;
}

}  // namespace chunksim::boosts
