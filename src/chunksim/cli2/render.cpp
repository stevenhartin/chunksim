#include "cli2/render.hpp"

#include <algorithm>
#include <cctype>

namespace chunksim::cli {

std::size_t capped(Limit limit, std::size_t count) {
  if (!limit) return count;
  if (*limit >= 0) return std::min(static_cast<std::size_t>(*limit), count);
  const auto dropped = static_cast<std::size_t>(-(*limit + 1)) + 1;
  return dropped < count ? count - dropped : 0;
}
std::size_t capped_or_all(Limit limit, std::size_t count) { return limit == 0 ? count : capped(limit, count); }

std::string name_or_none(Sym name) { return name == kNoSym || str(name).empty() ? "(none)" : plain(name); }

std::vector<std::string> display_tasks(const std::vector<Sym>& names) {
  std::vector<std::string> out;
  for (const Sym name : names) out.push_back(plain(name));
  std::ranges::sort(out);
  return out;
}

std::string joined(const std::vector<Sym>& names, std::string_view between) {
  std::string out;
  for (std::size_t i = 0; i < names.size(); ++i) (out += i > 0 ? between : "") += str(names[i]);
  return out;
}

std::string comma(std::size_t count) { return py::int_grouped(static_cast<double>(count)); }

void print_capped(const std::vector<std::string>& names, Limit limit) {
  for (std::size_t i = 0; i < capped(limit, names.size()); ++i) say("  " + names[i]);
  if (limit && static_cast<std::int64_t>(names.size()) > *limit)
    say("  ... and " + std::to_string(static_cast<std::int64_t>(names.size()) - *limit) + " more (--limit " +
        std::to_string(names.size()) + " to see all)");
}

// `task_text`, marked where the current chunk's work finished it.
std::string completed_text(const CategoryTasks& tasks, Sym name, const Challenge* challenge) {
  std::string text = task_text(name, challenge);
  if (std::ranges::contains(tasks.current_chunk, name)) (text += ' ') += kCurrentChunkSuffix;
  return text;
}

void print_grouped(const CategoryTasks& tasks, const ChunkInfo& info, bool completed, Limit limit) {
  const auto names_in = [&](const TaskGroup& group) -> const std::vector<Sym>& { return completed ? group.completed : group.active; };
  std::int64_t shown = 0;
  for (const TaskGroup& group : tasks.groups) {
    const std::vector<Sym>& names = names_in(group);
    if (names.empty()) continue;
    if (limit && shown >= *limit) {
      std::int64_t remaining = -shown;
      for (const TaskGroup& each : tasks.groups) remaining += static_cast<std::int64_t>(names_in(each).size());
      say("  ... and " + std::to_string(remaining) + " more (--limit " + std::to_string(shown + remaining) + " to see all)");
      return;
    }
    say("  " + group.name);
    for (const Sym name : names) {
      if (limit && shown >= *limit) break;
      const Challenge* challenge = info.challenge(tasks.category, name);
      say("    " + (completed ? completed_text(tasks, name, challenge) : task_text(name, challenge)));
      ++shown;
    }
  }
}

}  // namespace chunksim::cli
