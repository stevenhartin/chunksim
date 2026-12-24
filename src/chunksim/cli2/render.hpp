#pragma once
#include <span>
#include <string>
#include <vector>

#include "cli2/common.hpp"
#include "derive/task_names.hpp"
#include "model/pycompat.hpp"

// Turning answers into lines, in the shapes more than one subcommand prints.
namespace chunksim::cli {

using Limit = std::optional<std::int64_t>;  // `--limit`: nothing is all of it

// How many of `count` rows a limit leaves, a negative one counting from the end as a slice does.
std::size_t capped(Limit limit, std::size_t count);
// `limit or len(rows)`: a zero means no limit at all.
std::size_t capped_or_all(Limit limit, std::size_t count);

inline std::string plain(Sym name) { return strip_task_markup(str(name)); }
std::string name_or_none(Sym name);
std::vector<std::string> display_tasks(const std::vector<Sym>& names);
std::string joined(const std::vector<Sym>& names, std::string_view between = ", ");
std::string comma(std::size_t count);  // `{count:,}`

void print_capped(const std::vector<std::string>& names, Limit limit);
// `task_text`, marked where the current chunk's work finished it.
std::string completed_text(const CategoryTasks& tasks, Sym name, const Challenge* challenge);
void print_grouped(const CategoryTasks& tasks, const ChunkInfo& info, bool completed, Limit limit);

}  // namespace chunksim::cli
