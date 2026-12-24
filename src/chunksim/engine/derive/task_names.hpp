// Task names are markup-bearing keys: `~|...|~` is part of the key everywhere,
// and stripping it is for display only.
#pragma once
#include <string>
#include <string_view>

namespace chunksim {

inline std::string strip_task_markup(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (const char c : name)
    if (c != '~' && c != '|') out += c;
  return out;
}

// What a task ticked during the chunk in play is shown with.
inline constexpr std::string_view kCurrentChunkSuffix = "(Active)";

}  // namespace chunksim
