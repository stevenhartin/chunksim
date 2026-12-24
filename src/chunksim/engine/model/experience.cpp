#include "model/experience.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace chunksim {

std::int64_t xp_for_level(int level) {
  if (level < 1 || level > kMaxLevel)
    throw std::invalid_argument("level out of range: " + std::to_string(level) + " (expected 1.." +
                                std::to_string(kMaxLevel) + ")");
  std::int64_t total = 0;
  for (int step = 1; step < level; ++step)
    total += static_cast<std::int64_t>(step + 300 * std::pow(2.0, step / 7.0));
  return total / 4;
}

std::int64_t xp_between(std::int64_t current, std::int64_t target) {
  if (target <= current) return 0;
  const auto held = static_cast<int>(std::clamp<std::int64_t>(current, 1, kMaxLevel));
  return xp_for_level(static_cast<int>(target)) - xp_for_level(held);
}

int level_for_xp(std::int64_t xp) {
  static const auto thresholds = [] {
    std::array<std::int64_t, kMaxLevel> out{};
    for (int level = 1; level <= kMaxLevel; ++level) out[level - 1] = xp_for_level(level);
    return out;
  }();
  const auto reached = std::ranges::upper_bound(thresholds, xp) - thresholds.begin();
  return static_cast<int>(std::clamp<std::ptrdiff_t>(reached, 1, kMaxLevel));
}

}  // namespace chunksim
