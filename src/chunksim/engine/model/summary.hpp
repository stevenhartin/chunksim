// Derive counts from a raw map payload.
//
// Deliberately free of I/O so the later simulation work can reuse these directly.
// Extend this layer rather than `cli.py`.
//
// Firebase omits empty containers rather than storing them, so every lookup
// here must tolerate a missing branch - `_mapping` exists for that, and is
// worth reusing (`chunkinfo.py` does too, over the export instead of a map
// payload).
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "model/value.hpp"

namespace chunksim {

// Headline figures for one map's state.
struct Summary {
  std::size_t unlocked_chunks = 0;
  std::size_t chunk_order_entries = 0;
  std::vector<std::pair<std::string, std::size_t>> active_tasks;  // by category, sorted
  std::size_t rules_enabled = 0, rules_total = 0;
  // The Slayer task the player is stuck on, and the level it holds them
  // at, or `None`. Worth a headline of its own because it is the one piece
  // of map state that stops a *skill* rather than gating a task, and
  // nothing else in the summary would hint at it - see
  // `pipeline.SlayerLock` and `costing/slayer.py` on the way out.
  std::optional<std::pair<std::string, std::int64_t>> slayer_locked;
  std::size_t active_task_total() const;
};
// Reduce a raw map payload to its headline counts.
Summary summarise(const Dict& payload);

// `datetime.fromisoformat(text)` in seconds since 1970, or nothing. A stamp
// with no zone is read as UTC.
std::optional<double> parse_stamp(std::string_view text);
// `datetime.now(UTC).isoformat()`.
std::string now_stamp();
// `datetime.fromtimestamp(seconds, UTC).isoformat()`, from whole microseconds.
std::string stamp_of(std::int64_t microseconds);
double now_seconds();
// Render an ISO-8601 timestamp as a rough age, or `"unknown"`.
//
// Here rather than in `cli.py` because both apps render ages - a map's, a
// scrape's, and now an install's (`build_info.py`) - and two copies of a
// bucketing rule is two copies that can disagree about what "3h ago" means.
// Tolerant of anything unparseable, since every one of those timestamps
// arrives from a file that something else wrote.
std::string format_age(std::string_view stamp);

}  // namespace chunksim
